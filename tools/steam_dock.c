// Gives Steam one icon in the Dock instead of two, with a click that shows its window and a "Quit" that ends Steam. `app_name.c` calls this in Wine's programs.
//
// Steam is two programs. steam.exe only shows a small window while it loads, and the browser program shows all others. Wine
// puts each program into the Dock with its first window and never takes it out. So:
//
//   - steam.exe leaves the Dock when it has no window any more. With its next one, Wine puts it back.
//   - "Quit" on the browser program would only end that, and Steam would start it again. So it asks Steam to end itself, in
//     the way that Steam has for it: `steam.exe -shutdown`.
//   - The red button only hides Steam's window, and Wine then has nothing to show after a click on the icon. So the click
//     asks Steam to open its window: `steam.exe steam://open/main`.
//
// Everything of AppKit is looked up at run time, because most of Wine's programs never load it.
#include "steam_dock.h"
#include <CoreFoundation/CoreFoundation.h>
#include <fcntl.h>
#include <limits.h>
#include <mach-o/dyld.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <string.h>
#include <crt_externs.h>
#include <sys/wait.h>

#define SEND(result, ...) ((result(*)(id, SEL, ##__VA_ARGS__))objc_msgSend)

static char steam[PATH_MAX];  // the Windows path of steam.exe
static long (*wine_should_terminate)(id, SEL, id);
static BOOL (*wine_should_reopen)(id, SEL, id, BOOL);
static CFAbsoluteTime asked;

static id app(void) { return SEND(id)((id)objc_getClass("NSApplication"), sel_getUid("sharedApplication")); }

static bool has_window(void) {
    const CFArrayRef windows = (CFArrayRef)SEND(id)(app(), sel_getUid("windows"));
    for (CFIndex i = 0; windows && i < CFArrayGetCount(windows); ++i) {
        const id window = (id)CFArrayGetValueAtIndex(windows, i);
        if (SEND(BOOL)(window, sel_getUid("isVisible")) || SEND(BOOL)(window, sel_getUid("isMiniaturized"))) return true;
    }
    return false;
}

static void leave_dock(CFRunLoopTimerRef timer, void* info) {
    (void)timer, (void)info;
    enum { regular = 0, accessory = 1 };
    static int without;
    // The windows of a hidden app are not visible, but the player can still bring them back.
    const bool in_dock = SEND(long)(app(), sel_getUid("activationPolicy")) == regular;
    if (!in_dock || SEND(BOOL)(app(), sel_getUid("isHidden")) || has_window()) {
        without = 0;
        return;
    }
    // A program often closes one window right before it opens the next, so only the second time counts.
    if (++without < 2) return;
    without = 0;
    SEND(BOOL, long)(app(), sel_getUid("setActivationPolicy:"), accessory);
}

// Starts steam.exe once more. It hands the request to the Steam that already runs, and ends.
static bool tell_steam(const char* request) {
    char self[PATH_MAX];
    uint32_t size = sizeof self;
    if (_NSGetExecutablePath(self, &size)) return false;
    // If Steam has just ended, this becomes a new Steam. Without the option, that would repair itself, see SteamRunner.swift.
    char* words[] = {self, steam, "-noverifyfiles", (char*)request, NULL};
    posix_spawnattr_t how;
    posix_spawn_file_actions_t files;
    sigset_t none, all;
    sigemptyset(&none);
    sigfillset(&all);
    if (posix_spawnattr_init(&how)) return false;
    if (posix_spawn_file_actions_init(&files)) return posix_spawnattr_destroy(&how), false;
    // Nothing of this program may pass on: not its open files, and not the signals that Wine has changed.
    posix_spawnattr_setflags(&how, POSIX_SPAWN_CLOEXEC_DEFAULT | POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF);
    posix_spawnattr_setsigmask(&how, &none);
    posix_spawnattr_setsigdefault(&how, &all);
    for (int file = 0; file < 3; ++file) posix_spawn_file_actions_addopen(&files, file, "/dev/null", O_RDWR, 0);
    static pid_t child;
    if (child > 0) waitpid(child, NULL, WNOHANG);  // the one before has ended long ago
    const int error = posix_spawn(&child, self, &files, &how, words, *_NSGetEnviron());
    posix_spawn_file_actions_destroy(&files);
    posix_spawnattr_destroy(&how);
    return !error;
}

static long should_terminate(id self, SEL name, id sender) {
    enum { cancel = 0 };
    // macOS gives a reason when the player logs out or shuts down. Wine knows what to do then, and must not hold it up.
    const id manager = SEND(id)((id)objc_getClass("NSAppleEventManager"), sel_getUid("sharedAppleEventManager"));
    const id event = SEND(id)(manager, sel_getUid("currentAppleEvent"));
    const id reason = event ? SEND(id, uint32_t)(event, sel_getUid("attributeDescriptorForKeyword:"), 'why?') : NULL;
    if (reason && SEND(int32_t)(reason, sel_getUid("int32Value"))) return wine_should_terminate(self, name, sender);
    // Steam needs a few seconds. Asked again after that, end at least this program, as before.
    const CFAbsoluteTime now = CFAbsoluteTimeGetCurrent();
    if (asked && now - asked > 20) return wine_should_terminate(self, name, sender);
    if (asked) return cancel;
    if (!tell_steam("-shutdown")) return wine_should_terminate(self, name, sender);
    asked = now;
    return cancel;
}

// Wine brings back a window that is in the Dock, so this is only for hidden ones.
static BOOL should_reopen(id self, SEL name, id sender, BOOL visible) {
    static CFAbsoluteTime opened;
    const CFAbsoluteTime now = CFAbsoluteTimeGetCurrent();
    if (!asked && !has_window() && now - opened > 2 && tell_steam("steam://open/main")) opened = now;
    return wine_should_reopen(self, name, sender, visible);
}

static void launched_steam(CFNotificationCenterRef center, void* observer, CFNotificationName event, const void* object,
                           CFDictionaryRef details) {
    (void)center, (void)observer, (void)event, (void)object, (void)details;
    // macOS reports a window that goes away only when nothing covered it before. So look, which costs nothing beside Steam.
    const CFRunLoopTimerRef timer = CFRunLoopTimerCreate(NULL, CFAbsoluteTimeGetCurrent() + 1, 1, 0, 0, leave_dock, NULL);
    if (!timer) return;
    CFRunLoopTimerSetTolerance(timer, 0.3);
    CFRunLoopAddTimer(CFRunLoopGetMain(), timer, kCFRunLoopCommonModes);
    CFRelease(timer);
}

static void launched_browser(CFNotificationCenterRef center, void* observer, CFNotificationName event, const void* object,
                             CFDictionaryRef details) {
    (void)center, (void)observer, (void)event, (void)object, (void)details;
    const id delegate = SEND(id)(app(), sel_getUid("delegate"));
    const Class type = delegate ? object_getClass(delegate) : NULL;
    const Method end = class_getInstanceMethod(type, sel_getUid("applicationShouldTerminate:"));
    if (end && !wine_should_terminate) {
        wine_should_terminate = (long(*)(id, SEL, id))method_getImplementation(end);
        method_setImplementation(end, (IMP)should_terminate);
    }
    const Method reopen = class_getInstanceMethod(type, sel_getUid("applicationShouldHandleReopen:hasVisibleWindows:"));
    if (reopen && !wine_should_reopen) {
        wine_should_reopen = (BOOL(*)(id, SEL, id, BOOL))method_getImplementation(reopen);
        method_setImplementation(reopen, (IMP)should_reopen);
    }
}

static bool ends_with(const char* text, const char* end) {
    const size_t all = strlen(text), part = strlen(end);
    return all >= part && !strcasecmp(text + all - part, end);
}

void steam_dock_start(const char* program) {
    CFNotificationCallback launched = NULL;
    if (ends_with(program, "\\Steam\\steam.exe")) {
        launched = launched_steam;
    } else if (ends_with(program, "\\bin\\cef\\cef.win64\\steamwebhelper_real.exe")) {
        const char* folder = strcasestr(program, "\\bin\\cef\\");
        if (snprintf(steam, sizeof steam, "%.*s\\steam.exe", (int)(folder - program), program) >= (int)sizeof steam) return;
        launched = launched_browser;
    }
    if (!launched) return;
    CFNotificationCenterAddObserver(CFNotificationCenterGetLocalCenter(), &steam, launched,
                                    CFSTR("NSApplicationDidFinishLaunchingNotification"), NULL,
                                    CFNotificationSuspensionBehaviorDeliverImmediately);
}
