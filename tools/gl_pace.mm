// Lets old OpenGL games from Windows show one new picture for each refresh of the display, so that turning the camera is smooth.
// common/refresh_plan.h says why, and when each picture begins.
//
// Wine shows each finished picture with -[NSOpenGLContext flushBuffer], on the thread of the game. This steps in there: behind it,
// the thread sleeps until it is time for the next picture. Most games look for input right after that.
//
// It is the setting "Frame rate" for these games, in IRONVEIL_FRAME_RATE. With "Max", it is not loaded, and games do as they like.
// A game that waits for the display itself (VSync) is left alone, if it really does. For DirectX, DXMT and Mullion have the setting.
#define GL_SILENCE_DEPRECATION
#include <OpenGL/OpenGL.h>
#include <OpenGL/gl.h>
#import <AppKit/AppKit.h>
#import <CoreVideo/CoreVideo.h>
#import <objc/runtime.h>
#include <os/lock.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "mac_clock.h"
#include "refresh_plan.h"

// macOS has a newer clock for refreshes, but it needs a window and its thread. This one is for any thread.
#pragma clang diagnostic ignored "-Wdeprecated-declarations"

namespace {

double most = 0;  // pictures a second
bool talks = false;
void (*flush_buffer)(id, SEL);

os_unfair_lock lock = OS_UNFAIR_LOCK_INIT;  // protects the two numbers below. The thread of the clock writes them
double last_refresh = 0, period = 0;

CVReturn Refresh(CVDisplayLinkRef, const CVTimeStamp*, const CVTimeStamp* next, CVOptionFlags, CVOptionFlags*, void*) {
    if (!(next->flags & kCVTimeStampHostTimeValid) || next->videoTimeScale <= 0) return kCVReturnSuccess;
    os_unfair_lock_lock(&lock);
    last_refresh = Seconds(next->hostTime);
    period = static_cast<double>(next->videoRefreshPeriod) / next->videoTimeScale;
    os_unfair_lock_unlock(&lock);
    return kCVReturnSuccess;
}

// For the display that has the window. On the main thread.
void Follow(CVDisplayLinkRef clock) {
    NSScreen* const screen = NSApp.keyWindow.screen;
    if (NSNumber* const number = screen.deviceDescription[@"NSScreenNumber"]) CVDisplayLinkSetCurrentCGDisplay(clock, number.unsignedIntValue);
}

void StartClock() {
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        CVDisplayLinkRef clock = nullptr;
        if (CVDisplayLinkCreateWithActiveCGDisplays(&clock) || !clock) return;  // then games run as before
        CVDisplayLinkSetOutputCallback(clock, Refresh, nullptr);
        CVDisplayLinkStart(clock);
        dispatch_async(dispatch_get_main_queue(), ^{
            Follow(clock);
            for (NSNotificationName name in @[NSWindowDidBecomeKeyNotification, NSWindowDidChangeScreenNotification])
                [NSNotificationCenter.defaultCenter addObserverForName:name object:nil queue:nil usingBlock:^(NSNotification*) { Follow(clock); }];
        });
        if (talks) fprintf(stderr, "ironveil: info: gl pace: ready, at most %g pictures a second\n", most);
    });
}

// Whether VSync is on and works. Wine for ARM64 takes the picture off its window and puts it back each time, and then macOS shows it
// at once, although VSync is on. macOS turns it on for each new context, so the game does not even have to want it.
class VSync {
public:
    bool Waits(CGLContextObj context, double now, double period) {
        GLint interval = 0;
        if (CGLGetParameter(context, kCGLCPSwapInterval, &interval) || !interval) {
            pictures_ = 0;
            return false;
        }
        if (!pictures_++) begin_ = now;
        if (pictures_ <= kPictures || period <= 0) return true;
        const bool too_fast = now - begin_ < 0.9 * kPictures * period;
        pictures_ = 0;
        if (!too_fast) return true;
        // It would only be in the way of the plan, if it began to work one day.
        interval = 0;
        CGLSetParameter(context, kCGLCPSwapInterval, &interval);
        return false;
    }

private:
    static constexpr int kPictures = 32;
    int pictures_ = 0;  // since `begin_`
    double begin_ = 0;
};

void FlushBuffer(id self, SEL name) {
    flush_buffer(self, name);
    // One plan for each thread that shows pictures. With several windows on one thread, it would wait for each of them.
    static thread_local struct { ironveil::RefreshPlan plan; VSync vsync; const void* window = nullptr; } mine;
    if (mine.window != (__bridge const void*)self) {
        mine = {{}, {}, (__bridge const void*)self};
        return;
    }
    const CGLContextObj context = CGLGetCurrentContext();
    if (!context) return;
    StartClock();
    os_unfair_lock_lock(&lock);
    const double refresh = last_refresh, length = period;
    os_unfair_lock_unlock(&lock);
    if (mine.vsync.Waits(context, Now(), length) || length <= 0) return;
    mine.plan.Display(refresh, length);
    const bool measured = mine.plan.WantsMeasure();
    if (measured) glFinish();
    const double ready = Now(), begin = mine.plan.Next(ready, measured, most);
    if (begin > ready) SleepUntil(std::min(begin, ready + 0.1));
}

__attribute__((constructor)) void Start() {
    const char *const wanted = getenv("IRONVEIL_FRAME_RATE"), *const log = getenv("IRONVEIL_LOG");
    talks = log && !strcmp(log, "info");
    most = wanted ? atof(wanted) : 0;
    const Method method = class_getInstanceMethod(objc_getClass("NSOpenGLContext"), sel_registerName("flushBuffer"));
    if (!method || most <= 0) return;
    flush_buffer = reinterpret_cast<void (*)(id, SEL)>(method_getImplementation(method));
    method_setImplementation(method, reinterpret_cast<IMP>(FlushBuffer));
}

}  // namespace
