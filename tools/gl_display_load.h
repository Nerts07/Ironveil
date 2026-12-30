// Loads the performance display for OpenGL games, tools/gl_display.mm. For our small parts in both kinds of Wine.
#pragma once
#include <dispatch/dispatch.h>
#include <dlfcn.h>
#include <mach-o/dyld.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void gl_display_open(void* path) {
    if (!dlopen((const char*)path, RTLD_NOW | RTLD_LOCAL)) fprintf(stderr, "ironveil: warn: performance display: %s\n", dlerror());
}

static void gl_display_image_loaded(const struct mach_header* header, intptr_t slide) {
    static bool done;
    Dl_info info;
    (void)slide;
    if (done || !dladdr(header, &info) || !info.dli_fname) return;
    const char* const name = strrchr(info.dli_fname, '/');
    // Only programs with a window load this part of Wine. Not at once: macOS is still busy with loading here.
    if (!name || strcmp(name, "/winemac.so")) return;
    done = true;
    dispatch_async_f(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), getenv("IRONVEIL_GL_DISPLAY"), gl_display_open);
}

// The same variable turns on Apple's display for DirectX games, see PerformanceDisplay.swift.
static inline void gl_display_start(void) {
    const char* const wanted = getenv("MTL_HUD_ENABLED");
    if (wanted && !strcmp(wanted, "1") && getenv("IRONVEIL_GL_DISPLAY")) _dyld_register_func_for_add_image(gl_display_image_loaded);
}
