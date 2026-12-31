// Lets the wheel of a mouse turn in Windows games as it does on Windows. A part of tools/game_keys.mm.
//
// macOS changes the wheel in three ways before Wine sees it, and Wine hands that on to the game:
//
//   the faster it turns, the more each notch counts     so one notch can change the weapon three times
//   it goes with "Natural scrolling" of the trackpad    so forward is backward
//   it goes sideways while Shift is held                so a player who runs cannot change the weapon
//
// Here each turn of the wheel becomes one notch again, forward is up, and Shift changes nothing.
//
// A trackpad counts in pixels. Wine hands each small movement on, and many games take each one for a notch. So swipes become notches,
// too, see common/trackpad_steps.h.
#pragma once
#import <AppKit/AppKit.h>

#include <utility>

#include "trackpad_steps.h"

// The same event as one of a wheel. Wine makes 60 of a line, and Windows calls 120 a notch, so a notch has two lines.
inline NSEvent* AsNotch(NSEvent* event, CGEventRef before, int up, int left) {
    const CGEventRef after = CGEventCreateCopy(before);
    if (!after) return event;
    CGEventSetIntegerValueField(after, kCGScrollWheelEventIsContinuous, 0);
    CGEventSetIntegerValueField(after, kCGScrollWheelEventScrollPhase, 0);
    CGEventSetIntegerValueField(after, kCGScrollWheelEventMomentumPhase, 0);
    // macOS changes the other numbers for the same way along with these.
    CGEventSetIntegerValueField(after, kCGScrollWheelEventDeltaAxis1, 2 * up);
    CGEventSetIntegerValueField(after, kCGScrollWheelEventDeltaAxis2, 2 * left);
    // Or it would go sideways again. Wine knows from the keyboard that Shift is held.
    CGEventSetFlags(after, CGEventGetFlags(after) & ~kCGEventFlagMaskShift);
    NSEvent* const changed = [NSEvent eventWithCGEvent:after];
    CFRelease(after);
    // Wine needs to know the window. A wheel that is a little wrong is better than one that does nothing.
    return changed && changed.windowNumber == event.windowNumber ? changed : event;
}

// What Wine shall see instead, or the event itself when nothing is wrong with it.
inline NSEvent* AsWindowsWheel(NSEvent* event) {
    if (event.type != NSEventTypeScrollWheel || event.hasPreciseScrollingDeltas) return event;
    const CGEventRef before = event.CGEvent;
    if (!before) return event;
    const int notch = event.directionInvertedFromDevice ? -1 : 1;
    const auto way = [&](CGEventField axis) {
        const double lines = CGEventGetDoubleValueField(before, axis);
        return lines > 0 ? notch : lines < 0 ? -notch : 0;
    };
    int up = way(kCGScrollWheelEventFixedPtDeltaAxis1), left = way(kCGScrollWheelEventFixedPtDeltaAxis2);
    if (!up && !left) return event;
    // AppKit has already turned it. A wheel that can really be pushed to the side is rare, and rarely used with Shift.
    if (!up && CGEventGetFlags(before) & kCGEventFlagMaskShift) std::swap(up, left);
    return AsNotch(event, before, up, left);
}

// The same for the fingers on a trackpad or on Apple's Magic Mouse. Nil when they have not made a step, so that Wine sees nothing.
class Trackpad {
public:
    void Set(ironveil::TrackpadSteps::Pace pace, bool inverted) { steps_.SetPace(pace), inverted_ = inverted; }

    NSEvent* AsWheel(NSEvent* event) {
        // macOS lets a page roll on after the fingers are gone. A game would run on through its items.
        if (event.momentumPhase != NSEventPhaseNone) return nil;
        if (event.phase & (NSEventPhaseMayBegin | NSEventPhaseBegan | NSEventPhaseEnded | NSEventPhaseCancelled)) steps_.Reset();
        const CGEventRef before = event.CGEvent;
        if (!before) return event;
        // With "Natural scrolling", the page follows the fingers, and points count from the top left.
        const double way = event.directionInvertedFromDevice ? -1 : 1;
        const int step = steps_.Move(way * event.scrollingDeltaY, -way * event.scrollingDeltaX, event.timestamp);
        return step ? AsNotch(event, before, inverted_ ? -step : step, 0) : nil;
    }

private:
    ironveil::TrackpadSteps steps_;
    bool inverted_ = false;
};
