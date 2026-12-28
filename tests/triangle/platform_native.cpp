#include "platform.h"

#include <chrono>
#include <memory>

#include "native_window.h"
#include "window.h"

namespace platform {
namespace {
std::unique_ptr<Window> window;
HWND handle = 0;
}  // namespace

bool OpenWindow(const char* title, UINT width, UINT height, bool background) {
    window = std::make_unique<Window>(title, static_cast<int>(width), static_cast<int>(height),
                                      background ? Window::Start::kInBackground : Window::Start::kInFront);
    handle = ironveil::RegisterNativeWindow(window->Layer());
    return true;
}
HWND WindowHandle() { return handle; }
bool PumpEvents() { return window->PumpEvents(0); }
void WindowSize(UINT& width, UINT& height) {
    int w = 0, h = 0;
    window->Size(w, h);
    width = static_cast<UINT>(w);
    height = static_cast<UINT>(h);
}
void ResizeWindow(UINT width, UINT height) { window->Resize(static_cast<int>(width), static_cast<int>(height)); }
int ShownAt(int x, int y) { return window->ShownAt(x, y); }
int WaitsForDisplay() { return window->WaitsForDisplay(); }
void HideWindow(bool hide) { window->Hide(hide); }
void CloseWindow() {
    ironveil::UnregisterNativeWindow(handle);
    window.reset();
}
double DisplayRate() { return window->DisplayRate(); }
double Seconds() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

}  // namespace platform
