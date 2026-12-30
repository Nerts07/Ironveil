// The Mac half of Ironveil's driver for Wine for ARM64, wineironveil.so. Wine loads it into every program with a window, see
// driver.c. Everything in it changes Wine in memory only.
#include "mac.h"

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "../gl_display_load.h"
#include "gl_calls.h"

void Say(const char* text, ...) {
    static const bool talks = [] { const char* const level = getenv("IRONVEIL_LOG"); return level && !strcmp(level, "info"); }();
    if (!talks) return;
    char line[512];
    va_list values;
    va_start(values, text);
    vsnprintf(line, sizeof line, text, values);
    va_end(values);
    fprintf(stderr, "ironveil: info: %s\n", line);
}

// What the Windows half can call. Wine finds the tables by these names.
extern "C" {
using Function = int32_t (*)(void* arguments);
__attribute__((visibility("default"))) extern const Function __wine_unix_call_wow64_funcs[kAskCount] = {BundleGLStart, BundleGLNewList, BundleGLCarryOut};
__attribute__((visibility("default"))) extern const Function __wine_unix_call_funcs[kAskCount] = {};  // nothing for 64-bit programs
}

__attribute__((constructor)) static void Start() {
    Say("driver: ready");
    NamesStart();
    gl_display_start();
}
