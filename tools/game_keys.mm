// Lets macOS's shortcuts rest while a Windows game is in front, so that every key reaches the game, as on a Windows laptop.
//
// Otherwise Ctrl+Space changes the language of the keyboard, Ctrl with an arrow key leaves the game, and F11 pushes it aside.
// While Cmd is held, the shortcuts work, so Cmd+Tab does what it always does.
//
// Ironveil itself turns fn into Ctrl, see FnKey.swift, and lets the Touch Bar show F1 to F12, see TouchBar.swift.
//
// The wheel of the mouse and swipes on a trackpad come the same way as the keys, so they are put right here, too, see windows_wheel.h. For the way of the mouse
// itself, see ExactMouse.swift.
//
// Both kinds of Wine load this library into programs with a window, see tools/late_load.h. Nothing in Wine's files changes.
#import <AppKit/AppKit.h>
#import <objc/runtime.h>
#include <dlfcn.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "windows_wheel.h"

namespace {

// Everything here belongs to the main thread, where macOS hands out events.
void (*send_event)(id, SEL, NSEvent*);
bool windows_mouse = true;
Trackpad trackpad;

// The same calls that SDL makes for games that want the whole keyboard. macOS undoes it when the program ends, also by a crash.
void LetShortcutsRest(bool rest) {
    static const auto connection = reinterpret_cast<int (*)()>(dlsym(RTLD_DEFAULT, "CGSMainConnectionID"));
    static const auto set_mode = reinterpret_cast<int (*)(int, int)>(dlsym(RTLD_DEFAULT, "CGSSetGlobalHotKeyOperatingMode"));
    static bool rests = false;
    if (!connection || !set_mode || rest == rests) return;
    rests = rest;
    enum { enabled = 0, disabled = 1 };
    set_mode(connection(), rest ? disabled : enabled);
}

// The choices in Ironveil's settings. The player may have changed them while the game was not in front.
void ReadSettings() {
    const CFStringRef app = CFSTR("app.ironveil.Ironveil");
    CFPreferencesAppSynchronize(app);
    const auto number = [&](CFStringRef name, long usual) {
        const id value = (__bridge_transfer id)CFPreferencesCopyAppValue(name, app);  // a switch is saved as a number, too
        return [value isKindOfClass:[NSNumber class]] ? [value integerValue] : usual;
    };
    using ironveil::TrackpadSteps;
    windows_mouse = number(CFSTR("windowsMouse"), 1);
    const long pace = number(CFSTR("trackpadPace"), 1);
    trackpad.Set(pace <= 0 ? TrackpadSteps::kSlow : pace == 1 ? TrackpadSteps::kNormal : TrackpadSteps::kFast, number(CFSTR("invertsTrackpad"), 0));
}

void GameIsInFront() {
    LetShortcutsRest(!(NSEvent.modifierFlags & NSEventModifierFlagCommand));
    ReadSettings();
}

void SendEvent(id self, SEL name, NSEvent* event) {
    if (event.type == NSEventTypeFlagsChanged) LetShortcutsRest(NSApp.active && !(event.modifierFlags & NSEventModifierFlagCommand));
    if (windows_mouse && event.type == NSEventTypeScrollWheel) event = event.hasPreciseScrollingDeltas ? trackpad.AsWheel(event) : AsWindowsWheel(event);
    if (event) send_event(self, name, event);
}

void StepIn() {
    const Method method = class_getInstanceMethod([NSApp class], @selector(sendEvent:));
    if (!method || send_event) return;
    send_event = reinterpret_cast<void (*)(id, SEL, NSEvent*)>(method_getImplementation(method));
    method_setImplementation(method, reinterpret_cast<IMP>(SendEvent));
    NSNotificationCenter* const center = NSNotificationCenter.defaultCenter;
    [center addObserverForName:NSApplicationDidBecomeActiveNotification object:nil queue:nil usingBlock:^(NSNotification*) { GameIsInFront(); }];
    [center addObserverForName:NSApplicationDidResignActiveNotification object:nil queue:nil usingBlock:^(NSNotification*) { LetShortcutsRest(false); }];
    if (NSApp.active) GameIsInFront();

    const char* const log = getenv("IRONVEIL_LOG");
    if (log && !strcmp(log, "info")) fprintf(stderr, "ironveil: info: game keys: ready\n");
}

__attribute__((constructor)) void Start(int count, char** words) {
    // The windows of Steam and of the Epic Games launcher are no game. The second word can be missing, see tools/less_lag.mm.
    for (int i = 0; i < std::min(count, 2) && words[i]; ++i)
        if (strcasestr(words[i], "steamwebhelper") || strcasestr(words[i], "\\steam.exe") || strcasestr(words[i], "EpicGamesLauncher")) return;
    dispatch_async(dispatch_get_main_queue(), ^{
        if (NSApp) return StepIn();
        // Asking for the app would make one, and it would not be Wine's.
        [NSNotificationCenter.defaultCenter addObserverForName:NSApplicationDidFinishLaunchingNotification object:nil queue:nil
                                                    usingBlock:^(NSNotification*) { StepIn(); }];
    });
}

}  // namespace
