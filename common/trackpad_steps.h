// Turns swipes on a trackpad into notches of a wheel, for games.
//
// macOS sends up to 120 small movements a second, faster ones enlarged, and goes on for a while after the fingers are gone. Many
// games take each of them for a notch, so one swipe runs through all items. Here it is like holding a key: a short swipe is one step,
// and a longer one goes on after a moment, always at the same pace, however fast the fingers are.
//
// It only calculates: no clock, no events and no lock. All times are seconds, and all ways are points on the display.
#pragma once

#include <algorithm>
#include <cmath>

namespace ironveil {

class TrackpadSteps {
public:
    struct Pace {
        double first;     // from the first step to the second one, so that a short swipe stays one step
        double next;      // from each further one to the next
        double distance;  // the fingers have to go on so far for another step
    };
    static constexpr Pace kSlow{0.34, 0.20, 36}, kNormal{0.25, 0.12, 24}, kFast{0.17, 0.07, 14};

    void SetPace(Pace pace) { pace_ = pace; }

    // The fingers were put down, or are gone.
    void Reset() { *this = TrackpadSteps(pace_); }

    // The fingers moved. The answer is 1 for a notch forward, -1 for one back, or 0. To the right is back, because that is the next item.
    int Move(double up, double right, double time) {
        if (time - moved_at_ > kPause) Reset();  // who rests and goes on wants the next step at once
        moved_at_ = time;
        if (!direction_) {
            up_ += up, right_ += right;
            const bool sideways = std::abs(right_) > std::abs(up_);
            const double way = sideways ? -right_ : up_;
            if (std::abs(way) < kStart) return 0;  // a finger that only rests trembles a little
            sideways_ = sideways;
            return Step(way > 0 ? 1 : -1, time);
        }
        // The first way counts for the whole swipe. Nobody swipes quite straight.
        const double way = (sideways_ ? -right : up) * direction_;
        if (way < 0) {
            back_ -= way;
            // One step too far, and back again: that must not wait.
            return back_ >= kStart ? Step(-direction_, time) : 0;
        }
        back_ = 0;
        on_ = std::min(on_ + way, pace_.distance);
        if (on_ < pace_.distance || time - stepped_at_ < (steps_ == 1 ? pace_.first : pace_.next)) return 0;
        return Step(direction_, time);
    }

    TrackpadSteps() = default;

private:
    static constexpr double kStart = 10, kPause = 0.3;

    explicit TrackpadSteps(Pace pace) : pace_(pace) {}

    int Step(int direction, double time) {
        steps_ = direction == direction_ ? steps_ + 1 : 1;
        direction_ = direction, stepped_at_ = time, on_ = back_ = 0;
        return direction;
    }

    Pace pace_ = kNormal;
    double up_ = 0, right_ = 0;    // before the first step
    double on_ = 0, back_ = 0;     // since the last step, forwards and backwards
    double moved_at_ = -1, stepped_at_ = 0;
    int direction_ = 0, steps_ = 0;
    bool sideways_ = false;
};

}  // namespace ironveil
