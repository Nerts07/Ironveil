// Loads our small parts that only a program with a window needs: tools/game_keys.mm for the keyboard, tools/gl_pace.mm for even
// pictures in OpenGL games, and tools/gl_display.mm for those who want to see how fast these run. For both kinds of Wine.
#pragma once
#include <dispatch/dispatch.h>
#include <dlfcn.h>
#include <mach-o/dyld.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void late_load_open(void* path) {
    if (!dlopen((const char*)path, RTLD_NOW | RTLD_LOCAL)) fprintf(stderr, "ironveil: warn: %s\n", dlerror());
}

static void late_load_image_loaded(const struct mach_header* header, intptr_t slide) {
    static bool done;
    Dl_info info;
    (void)slide;
    if (done || !dladdr(header, &info) || !info.dli_fname) return;
    const char* const name = strrchr(info.dli_fname, '/');
    // Only programs with a window load this part of Wine.
    if (!name || strcmp(name, "/winemac.so")) return;
    done = true;
    // The same variable turns on Apple's display for DirectX games, see PerformanceDisplay.swift.
    const char *const display = getenv("MTL_HUD_ENABLED"), *const rate = getenv("IRONVEIL_FRAME_RATE");
    char* const parts[] = {
        getenv("IRONVEIL_GAME_KEYS"), rate && *rate ? getenv("IRONVEIL_GL_PACE") : NULL,
        display && !strcmp(display, "1") ? getenv("IRONVEIL_GL_DISPLAY") : NULL,
    };
    // Not at once: macOS is still busy with loading here.
    for (int i = 0; i < 3; ++i)
        if (parts[i]) dispatch_async_f(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), parts[i], late_load_open);
}

static inline void late_load_start(void) {
    if (getenv("IRONVEIL_GAME_KEYS") || getenv("IRONVEIL_GL_PACE") || getenv("IRONVEIL_GL_DISPLAY")) _dyld_register_func_for_add_image(late_load_image_loaded);
}
