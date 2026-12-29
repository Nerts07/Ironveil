// Decides when a game should begin its next picture, so that input reaches the screen quickly.
//
// A game that is faster than the display gets ahead of it. Its finished pictures then wait in a queue, and each one that waits
// makes the game feel slower by one refresh of the display. So the game has to wait instead, and the best moment for that is
// just before it looks for input. This class knows from the last pictures how long the game works on one and when the display
// takes the next. From that it says when to begin.
//
// It only calculates. It has no clock, no threads and no lock, so tests can play a game of ten minutes in no time. Whoever uses
// it from several threads must protect it.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace ironveil {

class Pacer {
public:
    // ---- What happens to a picture, in this order. Pictures count from 1. All times are seconds of one clock. ----

    // The game begins a picture. It looks for input after this. When it had to wait, `when` is the planned end of the wait. So
    // a thread that wakes up late counts as slow work, and the plan leaves room for it.
    void Began(uint64_t picture, double when);
    // The game is done with it and has called Present.
    void HandedOver(uint64_t picture, double when);
    // It got an image of the window to draw into, after waiting for one since `asked`.
    void GotImage(uint64_t picture, double asked, double when);
    // How long each picture has to stay on the display at least, and how long a refresh takes. A `duration` of 0 means that
    // the game does not wait for the display.
    void MustStay(double duration, double refresh);
    // The graphics chip has finished it.
    void Finished(uint64_t picture, double when);
    // It appeared on the display, or never did, with a time of 0.
    void Shown(uint64_t picture, double when);

    // ---- The answers. A time in the past, or 0, means at once. ----

    // For the thread that calls Present: when to begin the picture after this one. The caller first waits until the graphics
    // chip has finished the picture before this one, so that at most one waits for the chip.
    double NextStart(uint64_t picture);
    // For a thread that presents and shows no sign of life before it does so again: `picture` is ready, and the thread has just
    // called Present. When to hand it over to the graphics chip. Waiting here is second best, because the picture is made already.
    double NextHandover(uint64_t picture, double now);
    // For a game that looks for input on another thread: when that thread should go on. Call it once for each picture that the
    // thread begins. The thread that presents still follows `NextStart`.
    double NextInput(double now);
    // Forgets how `NextInput` was getting on, for example because another thread takes over.
    void RestartInput() { input_ = 0; }

    // How long the display takes a finished picture before it shows it: one refresh, measured on macOS 27, in a window and in
    // full screen. The real time is about 1 ms shorter, which is a reserve.
    double Lead() const { return refresh_; }
    // Seconds from one picture to the next, when the game is fast enough.
    double Interval() const { return refresh_ * refreshes_; }

private:
    struct Record {
        uint64_t picture = 0;
        double began = 0, handed_over = 0, blocked = 0, finished = 0, shown = 0;
        double queued = 0;   // how long it waited for the graphics chip
        double planned = 0;  // when it should be on the display, if there was a plan
    };
    // The last values of something. `At(0)` is the newest one.
    template <size_t kSize>
    class Last {
    public:
        void Add(double value) { values_[count_++ % kSize] = static_cast<float>(value); }
        size_t Count() const { return count_ < kSize ? count_ : kSize; }
        double At(size_t age) const { return values_[(count_ - 1 - age) % kSize]; }
        double Middle(size_t of) const;  // of the newest ones
        double Average(size_t of) const;
        double Largest(size_t of) const;
        double Smallest(size_t of) const;
        double SecondLargest() const;
        double Change(size_t of) const;  // how much each differs from the one before, on average

    private:
        std::array<float, kSize> values_ = {};
        size_t count_ = 0;
    };

    // When `picture` will be on the display, or 0 when that cannot be known.
    double Display(uint64_t picture, double work, double chip) const;
    // How long the thread that presents usually takes for a picture, when the picture is ready in time.
    double Usual() const;
    Record& Get(uint64_t picture);
    const Record* Find(uint64_t picture) const;

    std::array<Record, 32> records_ = {};
    uint64_t last_shown_ = 0;
    double refresh_ = 0;  // 0: nothing is known, or the game does not wait for the display
    int refreshes_ = 1;   // how many refreshes each picture stays
    double reserve_ = 0;  // grows when pictures come later than planned, and goes away when none has done so for a while
    int on_time_ = 0;     // pictures since the last one that came late
    int hold_ = 600;      // so many of them before `reserve_` gets smaller
    int only_behind_ = 0;  // pictures that were late only because others were. Forgotten slowly
    uint64_t last_late_ = 0;
    uint64_t newest_planned_ = 0, last_planned_ = 0;  // the newest picture with a plan, now and when `reserve_` last grew

    Last<256> work_;   // of the game and the chip together, for each picture
    Last<128> game_;   // only of the thread that calls Present, with its wait for the picture
    Last<16> chip_;    // from there on, until the graphics chip has finished
    Last<16> steps_;   // from the end of one picture to the end of the next
    Last<16> queued_;  // see Record
    Last<8> slack_;    // how long the finished pictures waited for the display, on top of `Lead`
    double extra_ = 0;  // see NextStart

    // For `NextInput`
    double input_ = 0;       // when the thread began its last picture, by plan
    uint64_t inputs_ = 0;    // how many it has begun
    int never_waited_ = 0;   // how many pictures in a row were ready before the thread that presents wanted them
    Last<8> early_;          // how much earlier than necessary pictures were ready, when they are held back in Present
    bool held_ = false;      // that is how it is done for the newest picture
};

}  // namespace ironveil
