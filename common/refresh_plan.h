// Decides when a game that does not wait for the display should begin its next picture, so that each refresh shows a new one.
//
// A display with 60 Hz shows 60 pictures a second. When a game makes 100, their moments lie 10 ms apart, but those that are shown
// lie 10 or 20 ms apart, by turns. Walking hides that. Turning the camera moves the whole picture, and it stutters. With one
// picture for each refresh, all steps are equal. Each begins as late as possible, so that it knows the newest input.
//
// common/pacer.h has the same aim for games that draw with Metal, where macOS says when a picture was shown. For OpenGL it says
// nothing, so this only needs the time of the refreshes. It only calculates: no clock, no threads and no lock.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <functional>

namespace ironveil {

class RefreshPlan {
public:
    // The display takes a new picture at `refresh`, and every `period` seconds before and after it. All times are seconds.
    void Display(double refresh, double period) { refresh_ = refresh, period_ = period; }

    // Whether to wait for the graphics chip before asking `Next`. That shows the whole work, and there is time for it. A game that
    // is slower than the display would only get slower, so it is asked just now and then.
    bool WantsMeasure() const { return count_ < kWarmUp || HasRoom() || pictures_ % kAskAgain == 0; }

    // A picture is `ready` for the display. The answer is when to begin the one after it. A time in the past means at once.
    // `measured`: the graphics chip has finished it, too. `most`: so many pictures a second are wanted, or 0 for one each refresh.
    double Next(double ready, bool measured, double most) {
        ++pictures_;
        const double work = ready - began_;
        // A picture that takes more than two refreshes is a pause, such as loading. The next ones will not be like it.
        if (measured && began_ > 0 && work < 2 * each_ * period_) {
            if (count_ >= kWarmUp && !HasRoom() && work < Work() / 2) count_ = 0;  // a hard part of the game is over
            work_[count_++ % work_.size()] = work;
        }
        double begin = ready;
        if (period_ > 0) {
            each_ = most > 0 ? std::max(1.0, std::round(1 / (period_ * most))) : 1;
            const double taken = refresh_ + std::ceil((ready - refresh_) / period_) * period_;
            // A game that is slower than the display must not wait. It would only lose pictures.
            if (count_ >= kWarmUp && Work() < each_ * period_) begin = std::max(ready, taken + each_ * period_ - kReserve - Work());
        }
        began_ = begin;  // a thread that wakes up late counts as slow work, so the plan leaves room for it
        return begin;
    }

private:
    // Kept free between the end of the work and the moment when the display takes the picture. Smaller ones come too late at times,
    // and a picture that comes too late is the very stutter that this is about.
    static constexpr double kReserve = 0.003;
    static constexpr size_t kWarmUp = 8, kAskAgain = 64;

    // How long the game and the graphics chip need for a picture: the second longest of the last ones, because one is chance.
    double Work() const {
        std::array<double, 32> sorted = work_;
        const size_t count = std::min(count_, sorted.size());
        if (count < 2) return 0;
        std::nth_element(sorted.begin(), sorted.begin() + 1, sorted.begin() + static_cast<std::ptrdiff_t>(count), std::greater<>());
        return sorted[1];
    }
    bool HasRoom() const { return Work() < 0.7 * each_ * period_; }

    double refresh_ = 0, period_ = 0;
    double began_ = 0;
    double each_ = 1;  // so many refreshes show the same picture
    std::array<double, 32> work_ = {};
    size_t count_ = 0, pictures_ = 0;
};

}  // namespace ironveil
