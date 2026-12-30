// Makes old OpenGL games from Windows faster, and so their input lag shorter.
//
// Such games draw with one call for each corner of each wall. In Wine, every single call goes from Windows code to Mac code and
// back, which takes 0.4 microseconds, no matter how little it does. Half-Life makes tens of thousands of them for a picture. It
// looks at the mouse first, and then needs a whole refresh of the display only for these ways.
//
// This library lets 32-bit programs cross over once with many calls. Simple calls, which give no answer, only go into a list, by
// a few lines of 32-bit code that this library writes. Before anything else of OpenGL happens, the list is carried out in order.
// So a program cannot tell the difference: every answer, every error and every picture comes after the calls before it.
//
// Ironveil lets macOS load it into Wine's programs (DYLD_INSERT_LIBRARIES). Nothing in Wine's files changes. In memory, it steps in
// when Wine connects its 32-bit opengl32.dll with opengl32.so:
//
//   Wine asks for the table of functions in opengl32.so     It gets a copy that first carries out the list
//   the functions in opengl32.dll                           Wine begins each of them with five bytes that are meant for a jump to
//                                                           somewhere else. The simple ones jump to our code
//
// When one of these looks different, for example with another Wine, nothing is changed.
//
// Each thread has a list of its own, so nothing here needs a lock.
#include <mach-o/dyld.h>
#include <sys/mman.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <vector>

#include "replace_import.h"

namespace {

bool talks = false;  // IRONVEIL_LOG=info

// ---- The simple calls ----

// What a call gets: whole numbers (I), numbers with a point (F), or the address of numbers (P).
enum class Kind : uint8_t { kNone, kI, kII, kIII, kIIII, kF2, kF3, kF4, kIF, kIIF, kIF2, kP, kIP };

struct Call {
    const char* name;
    Kind kind;
    uint8_t words;  // 32-bit words on the stack
    uint8_t copied;  // words behind the address, for kP and kIP
};
// Only calls that Wine hands on as they are. Its Windows part gives textures other numbers, for example, so glBindTexture is not
// here, and it keeps notes about glEnable, glDisable, glDepthFunc and glShadeModel.
constexpr Call kCalls[] = {
    {"glBegin", Kind::kI, 1, 0}, {"glEnd", Kind::kNone, 0, 0},
    {"glVertex2f", Kind::kF2, 2, 0}, {"glVertex3f", Kind::kF3, 3, 0}, {"glVertex4f", Kind::kF4, 4, 0}, {"glVertex2i", Kind::kII, 2, 0}, {"glVertex3i", Kind::kIII, 3, 0},
    {"glVertex2fv", Kind::kP, 1, 2}, {"glVertex3fv", Kind::kP, 1, 3}, {"glVertex4fv", Kind::kP, 1, 4},
    {"glTexCoord2f", Kind::kF2, 2, 0}, {"glTexCoord3f", Kind::kF3, 3, 0}, {"glTexCoord4f", Kind::kF4, 4, 0}, {"glTexCoord2fv", Kind::kP, 1, 2},
    {"glNormal3f", Kind::kF3, 3, 0}, {"glNormal3fv", Kind::kP, 1, 3},
    {"glColor3f", Kind::kF3, 3, 0}, {"glColor4f", Kind::kF4, 4, 0}, {"glColor3fv", Kind::kP, 1, 3}, {"glColor4fv", Kind::kP, 1, 4},
    {"glColor3ub", Kind::kIII, 3, 0}, {"glColor4ub", Kind::kIIII, 4, 0}, {"glColor4ubv", Kind::kP, 1, 1},
    {"glMultiTexCoord2f", Kind::kIF2, 3, 0}, {"glMultiTexCoord2fARB", Kind::kIF2, 3, 0}, {"glMultiTexCoord2fv", Kind::kIP, 2, 2}, {"glMultiTexCoord2fvARB", Kind::kIP, 2, 2},
    {"glActiveTexture", Kind::kI, 1, 0}, {"glActiveTextureARB", Kind::kI, 1, 0},
    {"glBlendFunc", Kind::kII, 2, 0}, {"glAlphaFunc", Kind::kIF, 2, 0}, {"glDepthMask", Kind::kI, 1, 0}, {"glColorMask", Kind::kIIII, 4, 0},
    {"glTexEnvf", Kind::kIIF, 3, 0}, {"glTexEnvi", Kind::kIII, 3, 0}, {"glTexParameterf", Kind::kIIF, 3, 0}, {"glTexParameteri", Kind::kIII, 3, 0},
    {"glCullFace", Kind::kI, 1, 0}, {"glPolygonOffset", Kind::kF2, 2, 0}, {"glFogf", Kind::kIF, 2, 0}, {"glFogi", Kind::kII, 2, 0},
    {"glMatrixMode", Kind::kI, 1, 0}, {"glPushMatrix", Kind::kNone, 0, 0}, {"glPopMatrix", Kind::kNone, 0, 0}, {"glLoadIdentity", Kind::kNone, 0, 0},
    {"glLoadMatrixf", Kind::kP, 1, 16}, {"glMultMatrixf", Kind::kP, 1, 16}, {"glTranslatef", Kind::kF3, 3, 0}, {"glRotatef", Kind::kF4, 4, 0}, {"glScalef", Kind::kF3, 3, 0},
};
constexpr size_t kCount = std::size(kCalls);
void* functions[kCount];  // of macOS

// ---- The list ----

struct List {
    uint32_t used;  // bytes, with this word
    uint32_t words[65536];
};
constexpr uint32_t kFull = sizeof(List) - 256;
thread_local List* list = nullptr;  // of this thread, once it has one
void* (*current_context)();  // of macOS

union Word {
    int32_t i;
    float f;
};

void CarryOut() {
    const uint32_t used = list->used;
    list->used = sizeof(uint32_t);
    // Without a context, Wine ignores such calls, too.
    if (!current_context()) return;
    const uint32_t* const end = &list->used + used / 4;
    for (const uint32_t* at = list->words; at < end;) {
        const uint32_t number = *at++;
        void* const f = functions[number];
        const Word* const w = reinterpret_cast<const Word*>(at);
        const Call& call = kCalls[number];
        switch (call.kind) {
        case Kind::kNone: reinterpret_cast<void (*)()>(f)(); break;
        case Kind::kI: reinterpret_cast<void (*)(int)>(f)(w[0].i); break;
        case Kind::kII: reinterpret_cast<void (*)(int, int)>(f)(w[0].i, w[1].i); break;
        case Kind::kIII: reinterpret_cast<void (*)(int, int, int)>(f)(w[0].i, w[1].i, w[2].i); break;
        case Kind::kIIII: reinterpret_cast<void (*)(int, int, int, int)>(f)(w[0].i, w[1].i, w[2].i, w[3].i); break;
        case Kind::kF2: reinterpret_cast<void (*)(float, float)>(f)(w[0].f, w[1].f); break;
        case Kind::kF3: reinterpret_cast<void (*)(float, float, float)>(f)(w[0].f, w[1].f, w[2].f); break;
        case Kind::kF4: reinterpret_cast<void (*)(float, float, float, float)>(f)(w[0].f, w[1].f, w[2].f, w[3].f); break;
        case Kind::kIF: reinterpret_cast<void (*)(int, float)>(f)(w[0].i, w[1].f); break;
        case Kind::kIIF: reinterpret_cast<void (*)(int, int, float)>(f)(w[0].i, w[1].i, w[2].f); break;
        case Kind::kIF2: reinterpret_cast<void (*)(int, float, float)>(f)(w[0].i, w[1].f, w[2].f); break;
        case Kind::kP: reinterpret_cast<void (*)(const Word*)>(f)(w); break;
        case Kind::kIP: reinterpret_cast<void (*)(int, const Word*)>(f)(w[0].i, w + 1); break;
        }
        at += call.kind == Kind::kP ? call.copied : call.kind == Kind::kIP ? 1 + call.copied : call.words;
    }
}

// ---- Wine's table of functions in opengl32.so ----

using Status = int32_t;  // NTSTATUS
using Function = Status (*)(void* arguments);
const Function* functions_of_wine;

// Places in the 32-bit block of a thread that belong to OpenGL and that Wine does not use.
constexpr uint32_t kList = 0xbd8, kWish = 0xbd4;
constexpr uint32_t kMagic = 0x49764c74;  // our 32-bit code wants the list to be carried out, or a new one

uint8_t* Pointer(uint32_t address) { return reinterpret_cast<uint8_t*>(static_cast<uintptr_t>(address)); }
uint32_t Address(const void* pointer) { return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(pointer)); }

// Memory that 32-bit code can reach, in the way that Wine knows of it.
void* Allocate(size_t size, bool code) {
    static const auto allocate = reinterpret_cast<Status (*)(void*, void**, uintptr_t, size_t*, uint32_t, uint32_t)>(dlsym(RTLD_DEFAULT, "NtAllocateVirtualMemory"));
    void* memory = nullptr;
    const Status status = allocate ? allocate(reinterpret_cast<void*>(-1), &memory, 0x7fffffff, &size, 0x3000, code ? 0x40 : 0x04) : -1;
    return status || reinterpret_cast<uintptr_t>(memory) >> 32 ? nullptr : memory;
}

Status Step(void* arguments, uint32_t number) {
    if (list && list->used > sizeof(uint32_t)) CarryOut();
    const auto* words = static_cast<const uint32_t*>(arguments);
    if (words[1] == kMagic) {
        uint32_t& wish = *reinterpret_cast<uint32_t*>(Pointer(words[0]) + kWish);
        if (wish == kMagic) {
            wish = 0;
            if (!list && (list = static_cast<List*>(Allocate(sizeof(List), false)))) list->used = sizeof(uint32_t);
            *reinterpret_cast<uint32_t*>(Pointer(words[0]) + kList) = Address(list);
            return 0;
        }
    }
    return functions_of_wine[number](arguments);
}

// A copy of Wine's table, in which each function goes through `Step`.
const Function* MakeTable(const Function* table) {
    Dl_info info;
    if (!dladdr(reinterpret_cast<const void*>(table[0]), &info)) return nullptr;
    const void* const library = info.dli_fbase;
    size_t count = 0;
    // Nothing says how long the table is. What follows may count as well, because it is never used.
    while (count < 20000 && dladdr(reinterpret_cast<const void*>(table[count]), &info) && info.dli_fbase == library) ++count;
    if (count < 1000) return nullptr;
    const size_t size = 16 + count * 16;
    auto* const code = static_cast<uint8_t*>(mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0));
    auto* const copy = new Function[count];
    if (code == MAP_FAILED) return nullptr;
    const auto step = reinterpret_cast<uint64_t>(&Step);
    memcpy(code, &step, sizeof step);
    for (uint32_t i = 0; i < count; ++i) {
        uint8_t* const at = code + 16 + i * 16;
        const int32_t distance = static_cast<int32_t>(code - (at + 11));
        at[0] = 0xbe, memcpy(at + 1, &i, 4);                            // mov $i,%esi
        at[5] = 0xff, at[6] = 0x25, memcpy(at + 7, &distance, 4);       // jmp *step(%rip)
        copy[i] = reinterpret_cast<Function>(at);
    }
    if (mprotect(code, size, PROT_READ | PROT_EXEC)) return nullptr;
    functions_of_wine = table;
    return copy;
}

// ---- The 32-bit code ----

class Writer {
public:
    explicit Writer(uint8_t* at) : at_(at) {}
    Writer& Bytes(std::initializer_list<int> bytes) {
        for (int byte : bytes) *at_++ = static_cast<uint8_t>(byte);
        return *this;
    }
    Writer& Word(uint32_t word) { memcpy(at_, &word, 4), at_ += 4; return *this; }
    Writer& Distance(uint32_t target) { return Word(target - (Address(at_) + 4)); }  // the end of a jump or a call
    uint8_t* at() const { return at_; }

private:
    uint8_t* at_;
};

constexpr uint8_t kBeginning[] = {0x66, 0x90, 0x55, 0x89, 0xe5};  // of every function: nop ; push %ebp ; mov %esp,%ebp
constexpr size_t kSpace = 256;  // bytes of code for each call. The longest needs 194

// Writes what a call jumps to. `function` is Wine's one, and `ask` one of Wine's that crosses over. Returns whether it fits.
bool WriteCode(uint8_t* at, uint32_t number, uint32_t function, uint32_t ask) {
    const Call& call = kCalls[number];
    if (4 * call.words + 6 * call.copied > 120) return false;  // before anything is written over
    const uint32_t copied = call.kind == Kind::kP ? call.copied : call.kind == Kind::kIP ? 1u + call.copied : call.words, size = 4 + 4 * copied;
    // Without a list, or when it is full
    Writer code(at);
    code.Bytes({0x64, 0xa1}).Word(0x18);                            // mov %fs:0x18,%eax       the block of this thread
    code.Bytes({0xc7, 0x80}).Word(kWish).Word(kMagic);              // movl $magic,wish(%eax)
    code.Bytes({0x68}).Word(kMagic).Bytes({0xe8}).Distance(ask);    // push $magic ; call ask
    code.Bytes({0x64, 0xa1}).Word(0x18);
    code.Bytes({0x83, 0xb8}).Word(kList).Bytes({0x00, 0x75, 0x08});  // cmpl $0,list(%eax) ; jne begin
    code.Bytes({0x55, 0x89, 0xe5, 0xe9}).Distance(function + sizeof kBeginning);  // still none: go on as without us
    // begin:
    code.Bytes({0x64, 0xa1}).Word(0x18);
    code.Bytes({0x8b, 0x80}).Word(kList);                           // mov list(%eax),%eax
    code.Bytes({0x85, 0xc0, 0x74});                                 // test %eax,%eax ; je at
    code.Bytes({static_cast<int>(at - (code.at() + 1))});
    code.Bytes({0x8b, 0x08, 0x81, 0xf9}).Word(kFull);               // mov (%eax),%ecx ; cmp $full,%ecx
    code.Bytes({0x77}).Bytes({static_cast<int>(at - (code.at() + 1))});  // ja at
    code.Bytes({0x8d, 0x91}).Word(size).Bytes({0x89, 0x10});        // lea size(%ecx),%edx ; mov %edx,(%eax)
    code.Bytes({0x01, 0xc8, 0xc7, 0x00}).Word(number);              // add %ecx,%eax ; movl $number,(%eax)
    uint8_t to = 4;
    if (call.kind == Kind::kP || call.kind == Kind::kIP) {
        if (call.kind == Kind::kIP) code.Bytes({0x8b, 0x4c, 0x24, 0x04, 0x89, 0x48, to}), to += 4;
        code.Bytes({0x8b, 0x54, 0x24, call.words * 4});             // mov the address,%edx
        for (uint8_t i = 0; i < call.copied; ++i, to += 4) code.Bytes({0x8b, 0x4a, i * 4, 0x89, 0x48, to});  // mov i(%edx),%ecx ; mov %ecx,to(%eax)
    } else {
        for (uint8_t i = 0; i < call.words; ++i, to += 4) code.Bytes({0x8b, 0x4c, 0x24, 4 + i * 4, 0x89, 0x48, to});
    }
    if (call.words) code.Bytes({0xc2, call.words * 4, 0x00});       // ret
    else code.Bytes({0xc3});
    return code.at() <= at + kSpace;
}
constexpr uint32_t kBegin = 6 + 10 + 10 + 6 + 9 + 8;  // where `begin` is

// ---- Wine's opengl32.dll ----

template <typename Type>
Type Read(uint32_t address) {
    Type value;
    memcpy(&value, Pointer(address), sizeof value);
    return value;
}

// The 32-bit library in this program, or 0. `block` is the one of the thread.
uint32_t FindLibrary(uint32_t block, const char* name) {
    const uint32_t loader = Read<uint32_t>(Read<uint32_t>(block + 0x30) + 0x0c), first = loader + 0x0c;
    int left = 1000;
    for (uint32_t entry = Read<uint32_t>(first); entry && entry != first && left--; entry = Read<uint32_t>(entry)) {
        const uint16_t length = Read<uint16_t>(entry + 0x2c) / 2;
        const uint32_t text = Read<uint32_t>(entry + 0x30);
        bool same = text && length == strlen(name);
        for (uint32_t i = 0; same && i < length; ++i) same = (Read<uint16_t>(text + 2 * i) | 0x20) == (name[i] | 0x20);
        if (same) return Read<uint32_t>(entry + 0x18);
    }
    return 0;
}

struct Library {
    uint32_t base, size, data, data_size;  // `data` is the section with constants

    explicit Library(uint32_t base) : base(base) {
        const uint32_t header = base + Read<uint32_t>(base + 0x3c), sections = header + 24 + Read<uint16_t>(header + 20);
        size = Read<uint32_t>(header + 24 + 56);
        data = data_size = 0;
        for (uint32_t i = 0; i < Read<uint16_t>(header + 6); ++i)
            if (!memcmp(Pointer(sections + 40 * i), ".rdata", 6)) data = base + Read<uint32_t>(sections + 40 * i + 12), data_size = Read<uint32_t>(sections + 40 * i + 8);
        exports = base + Read<uint32_t>(header + 24 + 96);
    }
    uint32_t exports;

    // A function by its name: one that every program can see, or one of the additions that programs ask for.
    uint32_t Find(const char* name) const {
        const uint32_t names = base + Read<uint32_t>(exports + 32), numbers = base + Read<uint32_t>(exports + 36), places = base + Read<uint32_t>(exports + 28);
        for (uint32_t i = 0; i < Read<uint32_t>(exports + 24); ++i)
            if (!strcmp(reinterpret_cast<const char*>(Pointer(base + Read<uint32_t>(names + 4 * i))), name))
                return Check(base + Read<uint32_t>(places + 4 * Read<uint16_t>(numbers + 2 * i)));
        // Wine lists the additions as: address of the name, address of the function.
        const size_t length = strlen(name) + 1;
        const uint8_t* const begin = Pointer(data);
        for (const uint8_t* at = begin; (at = static_cast<const uint8_t*>(memmem(at, begin + data_size - at, name, length))); ++at) {
            if (at > begin && at[-1]) continue;
            const uint32_t text = Address(at);
            for (uint32_t i = 0; i + 8 <= data_size; i += 4)
                if (Read<uint32_t>(data + i) == text)
                    if (const uint32_t function = Check(Read<uint32_t>(data + i + 4))) return function;
        }
        return 0;
    }
    uint32_t Check(uint32_t function) const {
        return function > base && function < base + size - 16 && !memcmp(Pointer(function), kBeginning, sizeof kBeginning) ? function : 0;
    }
};

bool ChangeFunctions() {
    static const auto get_block = reinterpret_cast<uint8_t* (*)()>(dlsym(RTLD_DEFAULT, "NtCurrentTeb"));
    if (!get_block) return false;
    uint8_t* const wide = get_block();
    int32_t distance;  // from the 64-bit block of the thread to the 32-bit one
    memcpy(&distance, wide + 0x180c, sizeof distance);
    if (!distance) return false;
    const uint32_t base = FindLibrary(Address(wide + distance), "opengl32.dll");
    if (!base) return false;
    const Library library(base);
    const uint32_t ask = library.Find("glIsEnabled");
    auto* const code = static_cast<uint8_t*>(Allocate(kCount * kSpace, true));
    void* const macos = dlopen("/System/Library/Frameworks/OpenGL.framework/OpenGL", RTLD_LAZY);
    current_context = macos ? reinterpret_cast<void* (*)()>(dlsym(macos, "CGLGetCurrentContext")) : nullptr;
    if (!ask || !code || !current_context) return false;

    int changed = 0;
    for (uint32_t i = 0; i < kCount; ++i) {
        const uint32_t function = library.Find(kCalls[i].name);
        functions[i] = dlsym(macos, kCalls[i].name);
        if (!function || !functions[i]) continue;
        uint8_t* const at = code + i * kSpace;
        if (!WriteCode(at, i, function, ask)) continue;
        const auto page = reinterpret_cast<vm_address_t>(Pointer(function)) & ~static_cast<vm_address_t>(0xfff);
        const vm_size_t size = ((function & 0xfff) + 5 + 0xfff) & ~0xfffu;
        if (vm_protect(mach_task_self(), page, size, FALSE, VM_PROT_READ | VM_PROT_WRITE | VM_PROT_COPY)) continue;
        Writer(Pointer(function)).Bytes({0xe9}).Distance(Address(at) + kBegin);
        vm_protect(mach_task_self(), page, size, FALSE, VM_PROT_READ | VM_PROT_EXECUTE);
        ++changed;
    }
    if (talks) fprintf(stderr, "ironveil: info: bundle gl: ready, %d calls\n", changed);
    return changed > 0;
}

// ---- Stepping in ----

void* (*find_function)(void* library, const char* name);
void* FindFunction(void* library, const char* name) {
    void* const found = find_function(library, name);
    Dl_info info;
    if (!found || !name || strcmp(name, "__wine_unix_call_wow64_funcs") || !dladdr(found, &info) || !info.dli_fname) return found;
    const char* const file = strrchr(info.dli_fname, '/');
    if (!file || strcmp(file, "/opengl32.so")) return found;
    static const void* result = nullptr;
    if (result) return const_cast<void*>(result);
    result = found;
    // The table first: the 32-bit code needs it, and without that code it does no harm.
    const Function* const table = MakeTable(static_cast<const Function*>(found));
    if (table && ChangeFunctions()) result = table;
    else fprintf(stderr, "ironveil: warn: bundle gl: this Wine is not known\n");
    return const_cast<void*>(result);
}

void ImageLoaded(const mach_header* header, intptr_t slide) {
    Dl_info info;
    if (!dladdr(header, &info) || !info.dli_fname) return;
    const char* const name = strrchr(info.dli_fname, '/');
    if (!name || strcmp(name, "/ntdll.so")) return;
    find_function = dlsym;
    if (!ReplaceImport(reinterpret_cast<const mach_header_64*>(header), slide, "_dlsym", reinterpret_cast<void*>(FindFunction)))
        fprintf(stderr, "ironveil: warn: bundle gl: this Wine is not known\n");
}

__attribute__((constructor)) void Start() {
#if defined(__x86_64__)
    const char* const wish = getenv("IRONVEIL_LESS_LAG");
    if (wish && !strcmp(wish, "off")) return;
    const char* const log = getenv("IRONVEIL_LOG");
    talks = log && !strcmp(log, "info");
    _dyld_register_func_for_add_image(ImageLoaded);
#endif
}

}  // namespace
