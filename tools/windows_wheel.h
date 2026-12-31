// Lets the wheel of a mouse turn in Windows games as it does on Windows. A part of tools/game_keys.mm.
//
// macOS changes the wheel in three ways before Wine sees it, and Wine hands that on to the game:
//
//   the faster it turns, the more each notch counts     so one notch can change the weapon three times
//   it goes with "Natural scrolling" of the trackpad    so forward is backward
//   it goes sideways while Shift is held                so a player who runs cannot change the weapon
//
// Here each turn of the wheel becomes one notch again, forward is up, and Shift changes nothing.
#pragma once
#import <AppKit/AppKit.h>

#include <utility>

// What Wine shall see instead, or the event itself when nothing is wrong with it.
inline NSEvent* AsWindowsWheel(NSEvent* event) {
    // Trackpads and Apple's Magic Mouse count in pixels, not in notches. They feel right as they are.
    if (event.type != NSEventTypeScrollWheel || event.hasPreciseScrollingDeltas) return event;
    const CGEventRef before = event.CGEvent;
    if (!before) return event;
    // Wine makes 60 of a line, and Windows calls 120 a notch.
    const int notch = event.directionInvertedFromDevice ? -2 : 2;
    const auto lines = [&](CGEventField axis) {
        const double way = CGEventGetDoubleValueField(before, axis);
        return way > 0 ? notch : way < 0 ? -notch : 0;
    };
    int up = lines(kCGScrollWheelEventFixedPtDeltaAxis1), left = lines(kCGScrollWheelEventFixedPtDeltaAxis2);
    if (!up && !left) return event;
    // AppKit has already turned it. A wheel that can really be pushed to the side is rare, and rarely used with Shift.
    if (!up && CGEventGetFlags(before) & kCGEventFlagMaskShift) std::swap(up, left);

    const CGEventRef after = CGEventCreateCopy(before);
    if (!after) return event;
    // macOS changes the other numbers for the same way along with these.
    CGEventSetIntegerValueField(after, kCGScrollWheelEventDeltaAxis1, up);
    CGEventSetIntegerValueField(after, kCGScrollWheelEventDeltaAxis2, left);
    // Or it would go sideways again. Wine knows from the keyboard that Shift is held.
    CGEventSetFlags(after, CGEventGetFlags(after) & ~kCGEventFlagMaskShift);
    NSEvent* const changed = [NSEvent eventWithCGEvent:after];
    CFRelease(after);
    // Wine needs to know the window. A wheel that is a little wrong is better than one that does nothing.
    return changed && changed.windowNumber == event.windowNumber ? changed : event;
}
