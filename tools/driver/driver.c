// The Windows half of Ironveil's own driver for Wine for ARM64. See docs/DECISIONS.md, 65.
//
// Wine loads a graphics driver into every program with a window, and lets the user choose it: HKCU\Software\Wine\Drivers,
// Graphics. Ironveil chooses "ironveil,mac". This driver draws nothing. It only brings our Mac library in, wineironveil.so,
// and then loads Wine's own driver for the Mac, which does the work. When ours fails, Wine goes on with its own by itself.
//
// It is built three times, for ARM, 64-bit and 32-bit x86 programs. Wine takes the one that fits the program.
#include "driver.h"

BOOL __stdcall DllMain(HANDLE self, DWORD reason, void* reserved) {
    (void)self;
    (void)reserved;
#ifdef __i386__
    if (reason == 2) bundle_gl_thread_begins();
    if (reason == 3) bundle_gl_thread_ends();
#endif
    if (reason != 1) return 1;  // a program starts
    static WCHAR name[] = L"wineironveil.drv";
    UNICODE_STRING text = {sizeof name - sizeof(WCHAR), sizeof name, name};
    UNIX_LIBRARY library = {0, 0};
    const LONG status = NtQueryVirtualMemory(CURRENT_PROCESS, &text, LOAD_UNIX_LIBRARY, &library, sizeof library, 0);
#ifdef __i386__
    if (!status) bundle_gl_start(library.functions);
#else
    (void)status;
#endif
    return LoadLibraryW(L"winemac.drv") != 0;
}
