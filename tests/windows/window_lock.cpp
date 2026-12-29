// Shows a deadlock in Wine's Mac driver, seen in Wine 11.23 with the loading picture of Unreal Engine games.
//
// Two threads change one layered window. SetWindowPos takes the driver's lock and then the lock for all windows.
// SetLayeredWindowAttributes redraws the window, and takes them the other way round. When both happen at the same moment,
// each thread waits for the other one forever. Windows itself has no problem with this.
//
// usage: window_lock.exe [seconds] [seconds to wait when frozen]. Ends with 0 when both threads kept going, and with 1 when they stood still.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <atomic>
#include <cstdio>
#include <cstdlib>

static std::atomic<unsigned> moves, fades;
static std::atomic<bool> done;
static HWND window;

static LRESULT CALLBACK proc(HWND w, UINT message, WPARAM a, LPARAM b) {
    if (message == WM_PAINT) {
        PAINTSTRUCT paint;
        BeginPaint(w, &paint);
        RECT all;
        GetClientRect(w, &all);
        const HBRUSH brush = CreateSolidBrush(RGB(moves % 256, 80, 160));
        FillRect(paint.hdc, &all, brush);
        DeleteObject(brush);
        EndPaint(w, &paint);
        return 0;
    }
    return DefWindowProcW(w, message, a, b);
}

static DWORD WINAPI owner(void* ready) {
    WNDCLASSW type = {};
    type.lpfnWndProc = proc;
    type.hInstance = GetModuleHandleW(nullptr);
    type.lpszClassName = L"window_lock";
    RegisterClassW(&type);
    window = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW, type.lpszClassName, L"window_lock", WS_POPUP, 100, 100, 600, 200,
                             nullptr, nullptr, type.hInstance, nullptr);
    SetLayeredWindowAttributes(window, 0, 255, LWA_ALPHA);
    ShowWindow(window, SW_SHOWNOACTIVATE);
    SetEvent(ready);
    while (!done) {
        const int step = moves % 40;
        SetWindowPos(window, HWND_TOP, 100 + step, 100, 600 + step, 200, SWP_NOACTIVATE | SWP_FRAMECHANGED);
        InvalidateRect(window, nullptr, FALSE);
        MSG message;
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&message);
        ++moves;
    }
    return 0;
}

static DWORD WINAPI fade(void*) {
    while (!done) {
        SetLayeredWindowAttributes(window, 0, static_cast<BYTE>(200 + fades % 50), LWA_ALPHA);
        ++fades;
        Sleep(1);  // without a pause, this thread alone would keep the locks busy
    }
    return 0;
}

int main(int count, char** words) {
    const int seconds = count > 1 ? atoi(words[1]) : 5;
    const HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    CreateThread(nullptr, 0, owner, ready, 0, nullptr);
    WaitForSingleObject(ready, INFINITE);
    CreateThread(nullptr, 0, fade, nullptr, 0, nullptr);
    // Only when neither thread goes on, it is a deadlock.
    unsigned long long before = 0;
    int still = 0;
    for (int i = 0; i < seconds * 4 && still < 8; ++i) {
        Sleep(250);
        const unsigned long long now = static_cast<unsigned long long>(moves) + fades;
        still = now == before ? still + 1 : 0;
        before = now;
    }
    printf("%s moves=%u fades=%u\n", still >= 8 ? "FROZEN" : "PASS", moves.load(), fades.load());
    fflush(stdout);
    if (still >= 8 && count > 2) Sleep(1000 * atoi(words[2]));
    // The threads may hold locks that a normal end needs.
    TerminateProcess(GetCurrentProcess(), still >= 8 ? 1 : 0);
}
