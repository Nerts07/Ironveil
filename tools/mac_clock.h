// The clock of macOS in seconds, and a sleep that ends on time. For the parts of ours that wait for the display.
#pragma once
#include <mach/mach_time.h>
#include <sys/event.h>
#include <unistd.h>

#include <cerrno>
#include <cstdint>

namespace {

double Seconds(uint64_t ticks) {
    static const mach_timebase_info_data_t base = [] { mach_timebase_info_data_t value; mach_timebase_info(&value); return value; }();
    return static_cast<double>(ticks) * base.numer / base.denom / 1e9;
}
double Now() { return Seconds(mach_absolute_time()); }

// macOS wakes most threads up to a few milliseconds late, to save power. A timer that is marked as critical is on time.
void SleepUntil(double time) {
    struct Queue {
        const int file = kqueue();
        ~Queue() { close(file); }
    };
    static thread_local const Queue queue;
    for (double left = time - Now(); left > 0.00002; left = time - Now()) {
        struct kevent64_s timer, fired;
        EV_SET64(&timer, 1, EVFILT_TIMER, EV_ADD | EV_ONESHOT, NOTE_NSECONDS | NOTE_CRITICAL, static_cast<int64_t>(left * 1e9), 0, 0, 0);
        if (kevent64(queue.file, &timer, 1, &fired, 1, 0, nullptr) < 0 && errno != EINTR) return;  // a signal of Wine is no reason to stop
    }
}

}  // namespace
