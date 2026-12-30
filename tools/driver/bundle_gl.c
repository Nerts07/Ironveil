// Makes old OpenGL games from Windows faster on Wine for ARM64, and so their input lag shorter. The 32-bit half.
//
// Such games draw with one call for each corner of each wall, and in Wine every single call goes from Windows code to Mac code
// and back. Half-Life makes tens of thousands of them for a picture. Here, simple calls that give no answer only go into a list.
// Before anything else of OpenGL happens, the Mac half (bundle_gl.cpp) carries the list out in order. So a program cannot tell
// the difference: every answer, every error and every picture comes after the calls before it.
//
// Each function of Wine's opengl32.dll begins with five bytes that are meant for a jump to somewhere else. The simple ones jump
// to the functions below. This changes Wine in memory only. When a function looks different, it stays as it is.
//
// tools/bundle_gl.cpp does the same for Wine with Rosetta, where it has to come in from the Mac side.
//
// This half also answers for a few functions that Apple's OpenGL only has under a name of its own, see below.
#include "driver.h"
#include "gl_calls.h"

#define API __declspec(dllimport)
API void* __stdcall VirtualAlloc(void* address, size_t size, DWORD type, DWORD protection);
API BOOL __stdcall VirtualFree(void* address, size_t size, DWORD type);
API BOOL __stdcall VirtualProtect(void* address, size_t size, DWORD protection, DWORD* before);
API BOOL __stdcall FlushInstructionCache(HANDLE process, const void* address, size_t size);
API HANDLE __stdcall GetModuleHandleW(const WCHAR* name);
API void* __stdcall GetProcAddress(HANDLE module, const char* name);
API LONG __stdcall LdrRegisterDllNotification(uint32_t flags, void* function, void* context, void** cookie);

static uint64_t mac_half;
static LONG(__stdcall** dispatcher)(uint64_t library, uint32_t function, void* arguments);
static LONG ask(uint32_t function, void* arguments) { return (*dispatcher)(mac_half, function, arguments); }

// ---- The list of this thread ----

// A place in the block of a thread that belongs to OpenGL and that Wine does not use. It holds the address of the list. A small
// number says how often there was none to get, because the thread had no picture to draw on, or not one of Apple's OpenGL.
#define LIST (*(uint32_t __seg_fs*)0xbd8)
enum { kGiveUp = 1000 };

static GLList* prepare(void) {
    uint32_t now = LIST;
    if (now > kGiveUp) {  // it is full
        ask(kAskCarryOut, 0);
        return (GLList*)now;
    }
    if (now == kGiveUp) return 0;
    GLList* const list = VirtualAlloc(0, sizeof *list, 0x3000, 0x04);
    if (list) list->used = sizeof list->used;
    uint32_t address = (uint32_t)list;
    if (list && !ask(kAskNewList, &address)) {
        LIST = address;
        return list;
    }
    if (list) VirtualFree(list, 0, 0x8000);
    LIST = now + 1;
    return 0;
}

// The place for the numbers of one call, or none.
static inline __attribute__((always_inline)) uint32_t* room(uint32_t number, uint32_t words) {
    GLList* list = (GLList*)LIST;
    if (__builtin_expect((uint32_t)list <= kGiveUp || list->used > GL_LIST_FULL, 0)) {
        if (!(list = prepare())) return 0;
    }
    uint32_t* const at = (uint32_t*)((uint8_t*)list + list->used);
    list->used += 4 + 4 * words;
    at[0] = number;
    return at + 1;
}

void bundle_gl_thread_ends(void) {
    if (LIST > kGiveUp) VirtualFree((void*)LIST, 0, 0x8000);
    LIST = 0;
}
void bundle_gl_thread_begins(void) { LIST = 0; }  // Wine uses the block of a thread again

// ---- The calls ----

static void* wine[kCallCount];  // goes on in Wine's own function
typedef union { float f; uint32_t i; } Word;
static inline uint32_t bits(float value) { return (Word){.f = value}.i; }

#define MAKE(name, words, types, values, ...) \
    static void __stdcall my_##name types { \
        uint32_t* const to = room(kCall_##name, words); \
        if (!to) { ((void(__stdcall*) types)wine[kCall_##name])values; return; } \
        __VA_ARGS__ \
    }
#define COPY(count) for (uint32_t k = 0; k < (count); ++k)
#define CALL_NONE(name, words) MAKE(name, words, (void), (), (void)to;)
#define CALL_I(name, words) MAKE(name, words, (uint32_t a), (a), to[0] = a;)
#define CALL_II(name, words) MAKE(name, words, (uint32_t a, uint32_t b), (a, b), to[0] = a, to[1] = b;)
#define CALL_III(name, words) MAKE(name, words, (uint32_t a, uint32_t b, uint32_t c), (a, b, c), to[0] = a, to[1] = b, to[2] = c;)
#define CALL_B(name, words) MAKE(name, words, (uint8_t a), (a), to[0] = a;)
#define CALL_BBB(name, words) MAKE(name, words, (uint8_t a, uint8_t b, uint8_t c), (a, b, c), to[0] = a, to[1] = b, to[2] = c;)
#define CALL_BBBB(name, words) MAKE(name, words, (uint8_t a, uint8_t b, uint8_t c, uint8_t d), (a, b, c, d), to[0] = a, to[1] = b, to[2] = c, to[3] = d;)
#define CALL_FF(name, words) MAKE(name, words, (float a, float b), (a, b), to[0] = bits(a), to[1] = bits(b);)
#define CALL_FFF(name, words) MAKE(name, words, (float a, float b, float c), (a, b, c), to[0] = bits(a), to[1] = bits(b), to[2] = bits(c);)
#define CALL_FFFF(name, words) MAKE(name, words, (float a, float b, float c, float d), (a, b, c, d), to[0] = bits(a), to[1] = bits(b), to[2] = bits(c), to[3] = bits(d);)
#define CALL_IF(name, words) MAKE(name, words, (uint32_t a, float b), (a, b), to[0] = a, to[1] = bits(b);)
#define CALL_IIF(name, words) MAKE(name, words, (uint32_t a, uint32_t b, float c), (a, b, c), to[0] = a, to[1] = b, to[2] = bits(c);)
#define CALL_IFF(name, words) MAKE(name, words, (uint32_t a, float b, float c), (a, b, c), to[0] = a, to[1] = bits(b), to[2] = bits(c);)
#define CALL_P(name, words) MAKE(name, words, (const uint32_t* from), (from), COPY(words) to[k] = from[k];)
#define CALL_IP(name, words) MAKE(name, words, (uint32_t a, const uint32_t* from), (a, from), to[0] = a; COPY(words - 1) to[1 + k] = from[k];)
#define CALL(name, kind, words) CALL_##kind(name, words)
GL_CALLS(CALL)
#undef CALL

static const struct { const char* name; void* function; } calls[] = {
#define CALL(name, kind, words) {#name, (void*)my_##name},
    GL_CALLS(CALL)
#undef CALL
};

// ---- Stepping in ----

static const uint8_t beginning[] = {0x66, 0x90, 0x55, 0x89, 0xe5};  // of every function: nop ; push %ebp ; mov %esp,%ebp

static BOOL same(const void* one, const void* other, size_t size) {
    const uint8_t *a = one, *b = other;
    while (size && *a == *b) ++a, ++b, --size;
    return !size;
}

// A function by its name: one that every program can see, or one of the additions that programs ask for. Wine lists those as:
// address of the name, address of the function.
static uint8_t* find(uint8_t* library, const char* name) {
    uint8_t* found = GetProcAddress(library, name);
    const uint8_t* const header = library + *(uint32_t*)(library + 0x3c);
    const uint8_t* const sections = header + 24 + *(uint16_t*)(header + 20);
    const uint32_t size = *(uint32_t*)(header + 24 + 56);
    size_t length = 1;
    while (name[length - 1]) ++length;
    for (int i = 0; !found && i < *(uint16_t*)(header + 6); ++i) {
        if (!same(sections + 40 * i, ".rdata", 6)) continue;
        uint8_t *const begin = library + *(uint32_t*)(sections + 40 * i + 12), *const end = begin + *(uint32_t*)(sections + 40 * i + 8);
        for (uint8_t* text = begin; !found && text + length <= end; ++text) {
            if ((text > begin && text[-1]) || !same(text, name, length)) continue;
            for (uint32_t* at = (uint32_t*)begin; !found && (uint8_t*)(at + 2) <= end; ++at)
                if (at[0] == (uint32_t)text) found = (uint8_t*)at[1];
        }
    }
    return found > library && found < library + size - 16 && same(found, beginning, sizeof beginning) ? found : 0;
}

static void write_jump(uint8_t* at, const void* target) {
    at[0] = 0xe9;
    *(uint32_t*)(at + 1) = (uint32_t)target - ((uint32_t)at + 5);
}

// Lets a function of Wine jump to ours. `way` gets 16 bytes that lead into the old one, and `old` their address.
static void step_in(uint8_t* library, const char* name, const void* ours, uint8_t* way, void** old) {
    uint8_t* const function = find(library, name);
    DWORD before;
    if (!function || !VirtualProtect(function, 5, 0x40, &before)) return;
    // The way into Wine's function does first what the jump writes over.
    way[0] = 0x55, way[1] = 0x89, way[2] = 0xe5;
    write_jump(way + 3, function + sizeof beginning);
    FlushInstructionCache(CURRENT_PROCESS, way, 16);
    *old = way;
    write_jump(function, ours);
    VirtualProtect(function, 5, before, &before);
    FlushInstructionCache(CURRENT_PROCESS, function, 5);
}

// ---- What Apple calls by another name ----

// Apple's old OpenGL has vertex arrays only as an addition of its own, which does the same. Every Windows driver knows the usual
// names, so some programs call them without asking whether they are there. Steam's overlay does so for a screenshot, and F12 then
// ended every old OpenGL game.
static const char* const vertex_arrays[][2] = {
    {"glGenVertexArrays", "glGenVertexArraysAPPLE"}, {"glBindVertexArray", "glBindVertexArrayAPPLE"},
    {"glDeleteVertexArrays", "glDeleteVertexArraysAPPLE"}, {"glIsVertexArray", "glIsVertexArrayAPPLE"},
};

static void* wine_look_up;
static void* __stdcall my_look_up(const char* name) {
    void*(__stdcall* const look_up)(const char*) = wine_look_up;
    void* const function = look_up(name);
    for (int i = 0; name && !function && i < 4; ++i) {
        size_t length = 1;
        while (vertex_arrays[i][0][length - 1]) ++length;
        if (same(name, vertex_arrays[i][0], length)) return look_up(vertex_arrays[i][1]);
    }
    return function;
}

static void change(uint8_t* library) {
    static BOOL done;
    if (done) return;
    done = 1;
    uint8_t* const ways = VirtualAlloc(0, 16 * (kCallCount + 1), 0x3000, 0x40);
    if (!ways) return;
    step_in(library, "wglGetProcAddress", (void*)my_look_up, ways + 16 * kCallCount, &wine_look_up);
    if (ask(kAskStart, 0)) return;
    for (int i = 0; i < kCallCount; ++i) step_in(library, calls[i].name, calls[i].function, ways + 16 * i, &wine[i]);
}

typedef struct { uint32_t flags; const UNICODE_STRING *path, *name; void* library; } LOADED;

static void __stdcall library_loaded(uint32_t reason, const LOADED* data, void* context) {
    static const WCHAR wanted[] = L"opengl32.dll";
    (void)context;
    if (reason != 1 || data->name->length != sizeof wanted - sizeof(WCHAR)) return;
    for (int i = 0; i < 12; ++i) {
        const WCHAR letter = data->name->text[i];
        if ((letter >= 'A' && letter <= 'Z' ? letter + 32 : letter) != wanted[i]) return;
    }
    change(data->library);
}

void bundle_gl_start(uint64_t functions) {
    static const WCHAR ntdll[] = L"ntdll.dll", opengl[] = L"opengl32.dll";
    void *cookie, *library;
    mac_half = functions;
    if (!(dispatcher = GetProcAddress(GetModuleHandleW(ntdll), "__wine_unix_call_dispatcher"))) return;
    if ((library = GetModuleHandleW(opengl))) change(library);
    else LdrRegisterDllNotification(0, library_loaded, 0, &cookie);
}
