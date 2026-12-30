// Makes old OpenGL games from Windows faster on Wine for ARM64. The Mac half, see bundle_gl.c for the other one.
//
// Wine's 32-bit opengl32.dll reaches its Mac part through a table of functions in opengl32.so. Each entry is replaced in memory by
// one that first carries out the list of the thread. Wine's files stay as they are.
//
// Each thread has a list of its own, so nothing here needs a lock.
#include <dlfcn.h>
#include <mach/mach.h>

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <string>
#include <utility>

#include "gl_calls.h"
#include "mac.h"

namespace {

void* functions[kCallCount];  // of macOS
void* (*current_context)();
thread_local GLList* list = nullptr;  // of this thread, once it has one

union Word {
    int32_t i;
    float f;
};

// How a call gets its numbers from the list
#define TAKE_NONE(way, w) reinterpret_cast<void (*)()>(way)()
#define TAKE_I(way, w) reinterpret_cast<void (*)(int)>(way)(w[0].i)
#define TAKE_II(way, w) reinterpret_cast<void (*)(int, int)>(way)(w[0].i, w[1].i)
#define TAKE_III(way, w) reinterpret_cast<void (*)(int, int, int)>(way)(w[0].i, w[1].i, w[2].i)
#define TAKE_B TAKE_I  // bytes come as whole numbers, which is what macOS expects of them on ARM
#define TAKE_BBB TAKE_III
#define TAKE_BBBB(way, w) reinterpret_cast<void (*)(int, int, int, int)>(way)(w[0].i, w[1].i, w[2].i, w[3].i)
#define TAKE_FF(way, w) reinterpret_cast<void (*)(float, float)>(way)(w[0].f, w[1].f)
#define TAKE_FFF(way, w) reinterpret_cast<void (*)(float, float, float)>(way)(w[0].f, w[1].f, w[2].f)
#define TAKE_FFFF(way, w) reinterpret_cast<void (*)(float, float, float, float)>(way)(w[0].f, w[1].f, w[2].f, w[3].f)
#define TAKE_IF(way, w) reinterpret_cast<void (*)(int, float)>(way)(w[0].i, w[1].f)
#define TAKE_IIF(way, w) reinterpret_cast<void (*)(int, int, float)>(way)(w[0].i, w[1].i, w[2].f)
#define TAKE_IFF(way, w) reinterpret_cast<void (*)(int, float, float)>(way)(w[0].i, w[1].f, w[2].f)
#define TAKE_P(way, w) reinterpret_cast<void (*)(const Word*)>(way)(w)
#define TAKE_IP(way, w) reinterpret_cast<void (*)(int, const Word*)>(way)(w[0].i, w + 1)

void CarryOut() {
    const uint32_t used = list->used;
    list->used = sizeof(uint32_t);
    // Without a context, Wine ignores such calls, too.
    if (used > sizeof(GLList) || !current_context()) return;
    const uint32_t* const end = &list->used + used / 4;
    for (const uint32_t* at = list->words; at < end;) {
        const uint32_t number = *at++;
        const Word* const w = reinterpret_cast<const Word*>(at);
        switch (number) {
#define CALL(name, kind, words) \
    case kCall_##name: TAKE_##kind(functions[number], w); at += words; break;
            GL_CALLS(CALL)
#undef CALL
        default: return;  // not a list of ours any more
        }
    }
}

// ---- Wine's table ----

using Function = int32_t (*)(void* arguments);
constexpr size_t kMost = 4096;  // Wine 12.0-rc3 has 3123
Function wines[kMost];

template <size_t number>
int32_t Step(void* arguments) {
    if (list && list->used > sizeof(uint32_t)) CarryOut();
    return wines[number](arguments);
}
template <size_t... numbers>
constexpr auto MakeSteps(std::index_sequence<numbers...>) { return std::array<Function, sizeof...(numbers)>{Step<numbers>...}; }
constexpr auto kSteps = MakeSteps(std::make_index_sequence<kMost>());

bool ChangeTable() {
    Dl_info info;
    // Wine's opengl32.so lies beside its ntdll.so. It is loaded a moment later anyway.
    if (!dladdr(dlsym(RTLD_DEFAULT, "NtCurrentTeb"), &info) || !info.dli_fname) return false;
    std::string path = info.dli_fname;
    path = path.substr(0, path.rfind('/') + 1) + "opengl32.so";
    void* const library = dlopen(path.c_str(), RTLD_NOW);
    auto* const table = library ? static_cast<Function*>(dlsym(library, "__wine_unix_call_wow64_funcs")) : nullptr;
    if (!table || !dladdr(table, &info)) return false;
    const void* const base = info.dli_fbase;
    size_t count = 0;
    // Nothing says how long the table is, but another one or something else follows.
    while (count < kMost && dladdr(reinterpret_cast<const void*>(table[count]), &info) && info.dli_fbase == base && info.dli_saddr == reinterpret_cast<void*>(table[count])) ++count;
    if (count < 1000 || count == kMost) return false;
    const auto begin = reinterpret_cast<vm_address_t>(table) & ~vm_page_mask, end = (reinterpret_cast<vm_address_t>(table + count) + vm_page_mask) & ~vm_page_mask;
    if (vm_protect(mach_task_self(), begin, end - begin, FALSE, VM_PROT_READ | VM_PROT_WRITE | VM_PROT_COPY)) return false;
    memcpy(wines, table, count * sizeof *table);
    memcpy(table, kSteps.data(), count * sizeof *table);
    vm_protect(mach_task_self(), begin, end - begin, FALSE, VM_PROT_READ);
    Say("bundle gl: ready, %zu functions of Wine", count);
    return true;
}

}  // namespace

// ---- What the 32-bit half asks for ----

int32_t BundleGLStart(void*) {
    const char* const wish = getenv("IRONVEIL_LESS_LAG");
    if (wish && !strcmp(wish, "off")) return -1;
    void* const macos = dlopen("/System/Library/Frameworks/OpenGL.framework/OpenGL", RTLD_LAZY);
    if (!macos || !(current_context = reinterpret_cast<void* (*)()>(dlsym(macos, "CGLGetCurrentContext")))) return -1;
    static const char* const names[] = {
#define CALL(name, kind, words) #name,
        GL_CALLS(CALL)
#undef CALL
    };
    for (size_t i = 0; i < std::size(names); ++i)
        if (!(functions[i] = dlsym(macos, names[i]))) return -1;
    if (ChangeTable()) return 0;
    fprintf(stderr, "ironveil: warn: bundle gl: this Wine is not known\n");
    return -1;
}

int32_t BundleGLNewList(void* arguments) {
    // Only for Apple's OpenGL. Mach9 can also draw with Mesa, which knows nothing of our functions.
    if (!current_context()) return -1;
    if (list && list->used > sizeof(uint32_t)) CarryOut();
    list = reinterpret_cast<GLList*>(static_cast<uintptr_t>(*static_cast<const uint32_t*>(arguments)));
    return 0;
}

int32_t BundleGLCarryOut(void*) {
    if (list) CarryOut();
    return 0;
}
