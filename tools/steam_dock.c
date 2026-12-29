// Gives Steam one icon in the Dock instead of two, with a "Quit" that ends Steam. `app_name.c` calls this in Wine's programs.
//
// Steam is two programs. steam.exe only shows a small window while it loads, and the browser program shows all others. Wine
// puts each program into the Dock with its first window and never takes it out. So:
//
//   - steam.exe leaves the Dock when it has no window any more. With its next one, Wine puts it back.
//   - "Quit" on the browser program would only end that, and Steam would start it again. So it asks Steam to end itself, in
//     the way that Steam has for it: `steam.exe -shutdown`.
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

#define SEND(result, ...) ((result(*)(id, SEL, ##__VA_ARGS__))objc_msgSend)

static char steam[PATH_MAX];  // the Windows path of steam.exe
static CFRunLoopTimerRef check;
static long (*wine_should_terminate)(id, SEL, id);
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
    // The windows of a hidden app are not visible, but the player can still bring them back.
    if (SEND(BOOL)(app(), sel_getUid("isHidden")) || has_window()) return;
    if (SEND(long)(app(), sel_getUid("activationPolicy")) != regular) return;
    SEND(BOOL, long)(app(), sel_getUid("setActivationPolicy:"), accessory);
}

// A program often closes one window right before it opens the next, so look a moment later.
static void window_changed(CFNotificationCenterRef center, void* observer, CFNotificationName event, const void* object,
                           CFDictionaryRef details) {
    (void)center, (void)observer, (void)event, (void)object, (void)details;
    CFRunLoopTimerSetNextFireDate(check, CFAbsoluteTimeGetCurrent() + 1.5);
}

static bool end_steam(void) {
    char self[PATH_MAX];
    uint32_t size = sizeof self;
    if (_NSGetExecutablePath(self, &size)) return false;
    char option[] = "-shutdown";
    char* words[] = {self, steam, option, NULL};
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
    pid_t child;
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
    if (!end_steam()) return wine_should_terminate(self, name, sender);
    asked = now;
    return cancel;
}

static void launched_steam(CFNotificationCenterRef center, void* observer, CFNotificationName event, const void* object,
                           CFDictionaryRef details) {
    (void)observer, (void)event, (void)object, (void)details;
    check = CFRunLoopTimerCreate(NULL, CFAbsoluteTimeGetCurrent() + 1e9, 1e9, 0, 0, leave_dock, NULL);
    if (!check) return;
    CFRunLoopAddTimer(CFRunLoopGetMain(), check, kCFRunLoopCommonModes);
    CFNotificationCenterAddObserver(center, &check, window_changed, CFSTR("NSWindowDidChangeOcclusionStateNotification"), NULL,
                                    CFNotificationSuspensionBehaviorDeliverImmediately);
    CFNotificationCenterAddObserver(center, &check, window_changed, CFSTR("NSWindowWillCloseNotification"), NULL,
                                    CFNotificationSuspensionBehaviorDeliverImmediately);
}

static void launched_browser(CFNotificationCenterRef center, void* observer, CFNotificationName event, const void* object,
                             CFDictionaryRef details) {
    (void)center, (void)observer, (void)event, (void)object, (void)details;
    const id delegate = SEND(id)(app(), sel_getUid("delegate"));
    const Method method = delegate ? class_getInstanceMethod(object_getClass(delegate), sel_getUid("applicationShouldTerminate:")) : NULL;
    if (!method || wine_should_terminate) return;
    wine_should_terminate = (long(*)(id, SEL, id))method_getImplementation(method);
    method_setImplementation(method, (IMP)should_terminate);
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
