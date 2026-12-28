#include "platform.h"

namespace platform {
namespace {
HWND window = nullptr;
bool open = true;

LRESULT CALLBACK Procedure(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_CLOSE) {
        open = false;  // the program closes the window itself, after the GPU has finished
        return 0;
    }
    return DefWindowProcA(hwnd, message, wparam, lparam);
}
}  // namespace

bool OpenWindow(const char* title, UINT width, UINT height, bool background) {
    WNDCLASSA type = {};
    type.lpfnWndProc = Procedure;
    type.hInstance = GetModuleHandleA(nullptr);
    type.lpszClassName = "IronveilTriangle";
    RegisterClassA(&type);
    window = CreateWindowExA(0, type.lpszClassName, title, WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 640, 480, nullptr, nullptr, type.hInstance, nullptr);
    if (!window) return false;
    ResizeWindow(width, height);
    ShowWindow(window, background ? SW_SHOWNOACTIVATE : SW_SHOW);
    return true;
}
HWND WindowHandle() { return window; }
bool PumpEvents() {
    MSG message;
    while (PeekMessageA(&message, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&message);
        DispatchMessageA(&message);
    }
    return open;
}
void WindowSize(UINT& width, UINT& height) {
    RECT client = {};
    GetClientRect(window, &client);
    width = static_cast<UINT>(client.right);
    height = static_cast<UINT>(client.bottom);
}
void ResizeWindow(UINT width, UINT height) {
    RECT rect = {0, 0, static_cast<LONG>(width), static_cast<LONG>(height)};
    AdjustWindowRect(&rect, WS_OVERLAPPEDWINDOW, FALSE);
    SetWindowPos(window, nullptr, 0, 0, rect.right - rect.left, rect.bottom - rect.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}
void HideWindow(bool hide) { ShowWindow(window, hide ? SW_HIDE : SW_SHOWNOACTIVATE); }
void CloseWindow() { DestroyWindow(window); }
int ShownAt(int, int) { return -1; }
int WaitsForDisplay() { return -1; }
double DisplayRate() {
    DEVMODEA mode = {};
    mode.dmSize = sizeof mode;
    return EnumDisplaySettingsA(nullptr, ENUM_CURRENT_SETTINGS, &mode) ? mode.dmDisplayFrequency : 0;
}
double Seconds() {
    LARGE_INTEGER now, frequency;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&frequency);
    return static_cast<double>(now.QuadPart) / static_cast<double>(frequency.QuadPart);
}

}  // namespace platform
