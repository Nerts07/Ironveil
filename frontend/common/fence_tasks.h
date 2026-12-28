// Runs small tasks when fences reach a value, such as setting the event that a program waits for. One thread does this for
// all fences. It used to be one thread for each wait, but when many begin and end at once, GCC's thread library sometimes
// never runs one of them, and then the program waits forever.
#pragma once
#ifdef _WIN32
#include <functional>

#include "bridge_object.h"

namespace ironveil {

// The task must be short, because all others wait for it. It also runs when the device is lost.
HRESULT WhenFenceReaches(iv_object fence, uint64_t value, std::function<void()> task);

}  // namespace ironveil
#endif
