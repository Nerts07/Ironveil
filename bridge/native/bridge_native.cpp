// The native bridge: frontend and backend are in one program, so a call is just a call.
#include "backend.h"
#include "bridge.h"
#include "native_window.h"

#include <map>
#include <mutex>

namespace {
// Protects the list of windows, because swap chains can be made on any thread.
std::mutex windows_mutex;
std::map<int32_t, CA::MetalLayer*> windows;
int32_t next_window = 1;
}  // namespace

namespace ironveil {

int32_t RegisterNativeWindow(CA::MetalLayer* layer) {
    const std::lock_guard lock(windows_mutex);
    windows[next_window] = layer;
    return next_window++;
}

void UnregisterNativeWindow(int32_t window) {
    const std::lock_guard lock(windows_mutex);
    windows.erase(window);
}

namespace metal {
namespace {
class NativeSurface final : public WindowSurface {
public:
    explicit NativeSurface(CA::MetalLayer* layer) : layer_(NS::RetainPtr(layer)) {}
    CA::MetalLayer* Layer() override { return layer_.get(); }

private:
    NS::SharedPtr<CA::MetalLayer> layer_;
};
}  // namespace

std::unique_ptr<WindowSurface> OpenWindowSurface(uint64_t window) {
    const std::lock_guard lock(windows_mutex);
    const auto found = windows.find(static_cast<int32_t>(window));
    return found == windows.end() ? nullptr : std::make_unique<NativeSurface>(found->second);
}
}  // namespace metal
}  // namespace ironveil

iv_status iv_call(uint32_t function, void* params) { return ironveil::metal::Dispatch(function, params); }
