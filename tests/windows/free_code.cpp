// Shows the fault in Rosetta that makes 32-bit programs crash: one thread frees code that has run, while another calls
// Wine. Rosetta then runs Wine's 64-bit code as if it were 32-bit code. Built for 64 bits, the same program is fine.
// Without tools/keep_mode.cpp, the 32-bit version crashes within the first hundred calls. See docs/DECISIONS.md, 46 and 61.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <atomic>
#include <cstdio>

static std::atomic<bool> stop{false};

static DWORD WINAPI FreeCode(void*) {
    constexpr SIZE_T kSize = 65536;
    while (!stop) {
        void* memory = VirtualAlloc(nullptr, kSize, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
        if (!memory) continue;
        *static_cast<BYTE*>(memory) = 0xc3;  // "return", the shortest function there is
        reinterpret_cast<void (*)()>(memory)();
        VirtualFree(memory, 0, MEM_RELEASE);
    }
    return 0;
}

int main() {
    const HANDLE thread = CreateThread(nullptr, 0, FreeCode, nullptr, 0, nullptr);
    if (!thread) return printf("FAIL CreateThread\n"), 1;
    FILETIME times[4];
    for (int i = 0; i < 60000; ++i) GetThreadTimes(GetCurrentThread(), &times[0], &times[1], &times[2], &times[3]);
    stop = true;
    WaitForSingleObject(thread, INFINITE);
    CloseHandle(thread);
    printf("PASS calls beside freed code\nDONE\n");
    return 0;
}
