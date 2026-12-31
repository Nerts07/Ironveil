// Checks tools/windows_wheel.h with events of a wheel and a trackpad that only this program gets, in a window that nobody sees. Takes a second.
//   xcrun clang++ -std=c++20 -fobjc-arc -Icommon tests/tools/wheel_check.mm -framework AppKit -o /tmp/wheel_check && /tmp/wheel_check
#include "../../tools/windows_wheel.h"

#include <algorithm>
#include <cstdio>

namespace {

// Where macOS keeps what NSEvent calls directionInvertedFromDevice and windowNumber
constexpr auto kInverted = static_cast<CGEventField>(137), kWindow = static_cast<CGEventField>(51);
int failed = 0;

struct Wheel {
    int up, left;
    bool natural = false, shift = false, pixels = false;
};

NSEvent* Make(const Wheel& wheel, NSInteger window) {
    const CGEventRef event = CGEventCreateScrollWheelEvent(nullptr, wheel.pixels ? kCGScrollEventUnitPixel : kCGScrollEventUnitLine, 2, wheel.up, wheel.left);
    CGEventSetIntegerValueField(event, kInverted, wheel.natural);
    CGEventSetFlags(event, wheel.shift ? kCGEventFlagMaskShift : CGEventFlags{});
    CGEventSetTimestamp(event, 12'000'000'000);
    CGEventSetIntegerValueField(event, kWindow, window);
    NSEvent* const made = [NSEvent eventWithCGEvent:event];
    CFRelease(event);
    return made;
}

// The same steps as handleScrollWheel in Wine 11.23, with its usual settings.
int ToWindows(double lines) {
    const double way = 6 * 10 * lines;
    return way > 0 ? static_cast<int>(std::max(way, 120.0)) : way < 0 ? static_cast<int>(std::min(way, -120.0)) : 0;
}

void Check(const char* name, const Wheel& wheel, NSInteger window, int up, int left) {
    NSEvent* const before = Make(wheel, window);
    NSEvent* const after = AsWindowsWheel(before);
    const bool same = after.windowNumber == before.windowNumber && after.window == before.window && after.timestamp == before.timestamp &&
                      (after.modifierFlags | NSEventModifierFlagShift) == (before.modifierFlags | NSEventModifierFlagShift) && NSEqualPoints(after.locationInWindow, before.locationInWindow);
    const bool fits = CGEventGetDoubleValueField(after.CGEvent, kCGScrollWheelEventFixedPtDeltaAxis1) == after.deltaY;
    const int got_up = ToWindows(after.deltaY), got_left = ToWindows(after.deltaX);
    const bool good = got_up == up && got_left == left && same && fits;
    failed += !good;
    printf("%s  %-42s Wine alone %5d %5d   now %5d %5d%s\n", good ? "pass" : "FAIL", name, ToWindows(before.deltaY), ToWindows(before.deltaX), got_up,
           got_left, same ? "" : "   window, time or keys differ");
}

void Report(const char* name, bool good, const char* more = "") {
    failed += !good;
    printf("%s  %-42s%s\n", good ? "pass" : "FAIL", name, more);
}

// Fast fingers for some events, 120 a second, and then half a second in which the page would roll on. `wanted`: notches up or down.
void CheckSwipe(const char* name, NSPoint way, int events, bool inverted, NSInteger window, int wanted) {
    Trackpad trackpad;
    trackpad.Set(ironveil::TrackpadSteps::kNormal, inverted);
    int notches = 0, alone = 0;
    bool good = true;
    for (int i = 0; i < events + 60; ++i) {
        const CGEventRef event = CGEventCreateScrollWheelEvent(nullptr, kCGScrollEventUnitPixel, 2, static_cast<int>(way.y * 40), static_cast<int>(way.x * 40));
        CGEventSetIntegerValueField(event, kInverted, 1);
        CGEventSetIntegerValueField(event, kWindow, window);
        CGEventSetTimestamp(event, 12'000'000'000 + i * 8'333'333ULL);
        // As in kCGScrollPhase and kCGMomentumScrollPhase: 1 begins, 2 goes on
        CGEventSetIntegerValueField(event, i < events ? kCGScrollWheelEventScrollPhase : kCGScrollWheelEventMomentumPhase, i == 0 || i == events ? 1 : 2);
        NSEvent* const before = [NSEvent eventWithCGEvent:event];
        CFRelease(event);
        ++alone;  // Wine alone hands each of them on
        NSEvent* const after = trackpad.AsWheel(before);
        if (!after) continue;
        const int up = ToWindows(after.deltaY);
        good = good && std::abs(up) == 120 && !after.deltaX && !after.hasPreciseScrollingDeltas && after.window == before.window && after.timestamp == before.timestamp;
        notches += up / 120;
    }
    char more[80];
    snprintf(more, sizeof more, " Wine alone %3d events   now %2d notches", alone, notches);
    Report(name, good && notches == wanted, more);
}

}  // namespace

int main() {
    @autoreleasepool {
        [NSApplication sharedApplication];
        NSWindow* const window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 200, 200) styleMask:NSWindowStyleMaskBorderless
                                                               backing:NSBackingStoreBuffered defer:NO];
        const NSInteger number = window.windowNumber;
        // Otherwise the checks of the window below would prove nothing.
        const bool known = number > 0 && Make({1, 0}, number).window == window;
        failed += !known;
        printf("%s  the event knows its window\n", known ? "pass" : "FAIL");
        Check("one notch forward", {1, 0}, number, 120, 0);
        Check("one notch back", {-1, 0}, number, -120, 0);
        Check("a fast notch, which macOS counts as ten", {10, 0}, number, 120, 0);
        Check("forward with natural scrolling", {-1, 0, true}, number, 120, 0);
        Check("fast and back with natural scrolling", {7, 0, true}, number, -120, 0);
        Check("forward while Shift is held", {1, 0, false, true}, number, 120, 0);
        Check("forward, Shift and natural scrolling", {-4, 0, true, true}, number, 120, 0);
        Check("the wheel pushed to the side", {0, 3}, number, 0, 120);

        // Swipes as a trackpad sends them, with "Natural scrolling": the page follows the fingers, so up is a negative number.
        NSEvent* const still = Make({37, 0, true, false, true}, number);
        Report("only the trackpad's own part changes it", AsWindowsWheel(still) == still);
        CheckSwipe("a short swipe up", {0, -1}, 14, false, number, 1);
        CheckSwipe("a short swipe down", {0, 1}, 14, false, number, -1);
        CheckSwipe("to the right, to the next item", {1, 0}, 14, false, number, -1);
        CheckSwipe("to the left, to the one before", {-1, 0}, 14, false, number, 1);
        CheckSwipe("a short swipe up, inverted", {0, -1}, 14, true, number, -1);
        CheckSwipe("a swipe of a second", {0, -1}, 120, false, number, 7);
    }
    return failed != 0;
}
