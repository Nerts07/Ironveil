// Keeps 32-bit Windows programs from crashing in Rosetta.
//
// A 32-bit program in Wine switches to 64-bit code for every call into Wine, and back. Wine's wow64cpu.dll does both with a far
// jump, an instruction that also chooses the kind of code. Rosetta translates code when it first runs. When a program frees or
// changes code while another thread is in such a switch, Rosetta sometimes goes on with the wrong kind, and the program crashes.
// This hit half of all starts with DirectX 9. See docs/DECISIONS.md, 46 and 61.
//
// Rosetta does not make this mistake with far calls and far returns. So this library changes the switches in the memory of
// each program, before any 32-bit code runs. Wine's files stay as they are. That a call and a return help was found by
// CodeWeavers, the makers of CrossOver. The code here is our own.
//
// Ironveil lets macOS load it into Wine's programs (DYLD_INSERT_LIBRARIES). Wine keeps both switches at the beginning of a page
// of their own:
//
//   jmp far [place]   place: <address in wow64cpu.dll> <number of the 64-bit code segment>
//
// and makes that page executable when it is ready. This is the moment to step in. When anything looks different, for example
// with another Wine, nothing is changed.
#include <mach-o/dyld.h>
#include <sys/mman.h>
#include <sys/sysctl.h>

#include <atomic>
#include <cstddef>
#include <cstdio>
#include <cstdlib>

#include "replace_import.h"

namespace {

bool talks = false;  // IRONVEIL_LOG=info

constexpr size_t kPage = 0x1000;  // as Windows programs see it
constexpr size_t kEntry = 64, kBack = 128;  // our code in Wine's page, behind the switches
constexpr size_t kLongest = 0x200;  // bytes from the beginning of Wine's 64-bit code to its way back. Really less than 0xa0

#pragma pack(push, 1)
struct Switch {
    uint8_t code[2];
    uint32_t place, target;
    uint16_t segment;
};
#pragma pack(pop)

constexpr uint8_t kJump[] = {0xff, 0x2d}, kCall[] = {0xff, 0x1d};

// Wine's way back:  mov 0xc4(%r13),%r14d    the stack of the 32-bit code
//                   xchg %r14,%rsp
//                   ljmp *(%r14)            where it goes on, and its segment
constexpr uint8_t kWineBack[] = {0x45, 0x8b, 0xb5, 0xc4, 0, 0, 0, 0x49, 0x87, 0xe6, 0x41, 0xff, 0x2e};
// Ours begins the same. Then both words go to the stack for a far return. %edx is free, because Wine has just used it, too.
//                   mov 4(%r14),%edx ; push %rdx ; mov (%r14),%edx ; push %rdx ; lretq
constexpr uint8_t kOurBack[] = {0x45, 0x8b, 0xb5, 0xc4, 0, 0, 0, 0x49, 0x87, 0xe6, 0x41, 0x8b, 0x56, 0x04, 0x52, 0x41, 0x8b, 0x16, 0x52, 0x48, 0xcb};
// A far call leaves two words on the stack of the 32-bit code that Wine does not expect:  lea 8(%rsp),%esp ; jmp ...
constexpr uint8_t kOurEntry[] = {0x8d, 0x64, 0x24, 0x08, 0xe9};

uint8_t* Pointer(uint32_t address) { return reinterpret_cast<uint8_t*>(static_cast<uintptr_t>(address)); }
uint32_t Address(const void* pointer) { return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(pointer)); }

// Writes the last part of a near jump, whose distance is at `at`.
void JumpTo(uint8_t* at, uint32_t target) {
    const uint32_t distance = target - (Address(at) + 4);
    memcpy(at, &distance, sizeof distance);
}

// Where Wine's 64-bit code goes back, or nullptr.
uint8_t* FindBack(uint8_t* code) {
    for (size_t i = 0; i + sizeof kWineBack <= kLongest; ++i)
        if (!memcmp(code + i, kWineBack, sizeof kWineBack)) return code + i;
    return nullptr;
}

bool Protect(uint8_t* code, size_t size, vm_prot_t protection) {
    const auto first = reinterpret_cast<vm_address_t>(code) & ~static_cast<vm_address_t>(kPage - 1);
    const auto end = (reinterpret_cast<vm_address_t>(code) + size + kPage - 1) & ~static_cast<vm_address_t>(kPage - 1);
    return vm_protect(mach_task_self(), first, end - first, FALSE, protection) == KERN_SUCCESS;
}

// Whether Wine is about to finish the page with its switches. Nobody else begins a page with two such jumps.
bool AreSwitches(const void* page) {
    // Programs protect many pages, also ones that nobody may read at the moment. So ask macOS for a copy.
    Switch switches[2];
    vm_size_t size = 0;
    if (vm_read_overwrite(mach_task_self(), reinterpret_cast<vm_address_t>(page), sizeof switches, reinterpret_cast<vm_address_t>(switches), &size) || size != sizeof switches) return false;
    for (int i = 0; i < 2; ++i) {
        const Switch& one = switches[i];
        if (memcmp(one.code, kJump, sizeof kJump) || one.place != Address(page) + i * sizeof(Switch) + offsetof(Switch, target) || one.segment != switches[0].segment) return false;
        // Wine's code lies in the same library, a few pages before.
        if (one.target >= Address(page) || Address(page) - one.target > 0x10000) return false;
    }
    return true;
}

bool Change(uint8_t* page) {
    auto* const switches = reinterpret_cast<Switch*>(page);
    uint8_t* backs[2];
    for (int i = 0; i < 2; ++i)
        if (!(backs[i] = FindBack(Pointer(switches[i].target)))) return false;
    for (size_t i = kEntry; i < kBack + sizeof kOurBack; ++i)
        if (page[i]) return false;  // Wine uses more of this page than we know

    memcpy(page + kBack, kOurBack, sizeof kOurBack);
    for (uint8_t* back : backs) {
        if (!Protect(back, sizeof kWineBack, VM_PROT_READ | VM_PROT_WRITE | VM_PROT_COPY)) return false;
        back[0] = 0xe9;  // jmp
        JumpTo(back + 1, Address(page + kBack));
        Protect(back, sizeof kWineBack, VM_PROT_READ | VM_PROT_EXECUTE);
    }
    for (int i = 0; i < 2; ++i) {
        uint8_t* const entry = page + kEntry + 16 * i;
        memcpy(entry, kOurEntry, sizeof kOurEntry);
        JumpTo(entry + sizeof kOurEntry, switches[i].target);
        switches[i].target = Address(entry);
        memcpy(switches[i].code, kCall, sizeof kCall);
    }
    return true;
}

int (*protect_memory)(void* address, size_t size, int protection);
int ProtectMemory(void* address, size_t size, int protection) {
    static std::atomic<bool> done = false;  // Wine does it once in each program, before there is a second thread
    if (!done && protection & PROT_EXEC && !(protection & PROT_WRITE) && size == kPage && reinterpret_cast<uintptr_t>(address) >> 32 == 0 && AreSwitches(address)) {
        done = true;
        const bool changed = Change(static_cast<uint8_t*>(address));
        if (!changed) fprintf(stderr, "ironveil: warn: keep mode: this Wine is not known\n");
        else if (talks) fprintf(stderr, "ironveil: info: keep mode: ready\n");
    }
    return protect_memory(address, size, protection);
}

void ImageLoaded(const mach_header* header, intptr_t slide) {
    Dl_info info;
    if (!dladdr(header, &info) || !info.dli_fname) return;
    const char* const name = strrchr(info.dli_fname, '/');
    if (!name || strcmp(name, "/ntdll.so")) return;
    // Now, and not a moment later: 32-bit code begins soon.
    protect_memory = mprotect;
    if (!ReplaceImport(reinterpret_cast<const mach_header_64*>(header), slide, "_mprotect", reinterpret_cast<void*>(ProtectMemory)))
        fprintf(stderr, "ironveil: warn: keep mode: this Wine is not known\n");
}

__attribute__((constructor)) void Start() {
    const char* const log = getenv("IRONVEIL_LOG");
    talks = log && !strcmp(log, "info");
    int translated = 0;
    size_t size = sizeof translated;
    // A real Intel processor and Wine for ARM do not need this.
    if (sysctlbyname("sysctl.proc_translated", &translated, &size, nullptr, 0) || !translated) return;
    _dyld_register_func_for_add_image(ImageLoaded);
}

}  // namespace
