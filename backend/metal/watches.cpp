// Tells the frontend when fences have reached a value. See IV_FENCE_WATCH in bridge.h.
#include "backend.h"

#include <chrono>
#include <condition_variable>
#include <deque>

namespace ironveil::metal {
namespace {

// All watches of the program, for all devices. It is never destroyed, because Metal may still call at the very end.
struct Watches {
    struct Watch { SharedStatus status; uint64_t ticket; };

    NS::SharedPtr<MTL::SharedEventListener> listener = Own(MTL::SharedEventListener::alloc()->init());
    std::mutex mutex;  // protects everything below: Metal calls on a thread of its own
    std::condition_variable changed;
    std::map<uint64_t, Watch> open;  // by a number of their own, because tickets may repeat
    uint64_t last = 0;
    std::deque<uint64_t> done;  // tickets

    void Close(uint64_t number) {
        {
            const std::lock_guard lock(mutex);
            const auto found = open.find(number);
            if (found == open.end()) return;  // the device was lost before
            done.push_back(found->second.ticket);
            open.erase(found);
        }
        changed.notify_one();
    }
};
Watches& All() {
    static auto* watches = new Watches;
    return *watches;
}

}  // namespace

iv_status WatchFence(const iv_fence_watch_params& params) {
    auto* fence = Get<Fence>(params.fence);
    if (!fence) return IV_ERROR_INVALID;
    Watches& watches = All();
    uint64_t number;
    {
        const std::lock_guard lock(watches.mutex);
        number = ++watches.last;
        watches.open[number] = {fence->status, params.ticket};
    }
    watches.changed.notify_one();  // the other side may sleep without looking for lost devices
    // Metal calls also when the fence already has the value.
    fence->metal->notifyListener(watches.listener.get(), params.value, [&watches, number](MTL::SharedEvent*, uint64_t) { watches.Close(number); });
    return IV_OK;
}

iv_status NextFence(iv_fence_next_params& params) {
    Watches& watches = All();
    std::unique_lock lock(watches.mutex);
    while (watches.done.empty()) {
        if (watches.open.empty()) {
            watches.changed.wait(lock);
            continue;
        }
        if (watches.changed.wait_for(lock, std::chrono::milliseconds(250)) == std::cv_status::no_timeout) continue;
        // A lost GPU never reaches a value, so look for that now and then.
        std::erase_if(watches.open, [&](const auto& entry) {
            if (entry.second.status->load() == IV_OK) return false;
            watches.done.push_back(entry.second.ticket);
            return true;
        });
    }
    params.ticket = watches.done.front();
    watches.done.pop_front();
    return IV_OK;
}

}  // namespace ironveil::metal
