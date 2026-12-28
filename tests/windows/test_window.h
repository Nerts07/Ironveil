// Shared by the Windows test programs: a window, command-line options, a frame counter and pixel checks.
#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

struct Options {
    double seconds = 0;   // 0 = run until the window is closed
    bool vsync = true;
    bool resize = false;  // resize the window while running, then check the pixels again
};

struct TestWindow {
    HWND hwnd = nullptr;
    UINT width = 640;
    UINT height = 480;
    bool resized = false;
    bool open = true;
};

// The colours both programs draw, as 8-bit RGBA. Exact values make a wrong render easy to detect.
constexpr float kClear[4] = {51 / 255.0f, 102 / 255.0f, 153 / 255.0f, 1.0f};
constexpr uint8_t kClearBytes[3] = {51, 102, 153};
constexpr uint8_t kTriangleBytes[3] = {255, 128, 0};

inline const char* kShaderSource = R"(
float4 vs_main(uint id : SV_VertexID) : SV_Position {
    float2 p[3] = { float2(0.0, 0.75), float2(0.75, -0.75), float2(-0.75, -0.75) };
    return float4(p[id], 0.0, 1.0);
}
float4 ps_main() : SV_Target { return float4(1.0, 128.0 / 255.0, 0.0, 1.0); }
)";

inline void Log(const char* format, ...) {
    va_list args;
    va_start(args, format);
    vprintf(format, args);
    va_end(args);
    printf("\n");
    fflush(stdout);
}

[[noreturn]] inline void Fail(const char* what, HRESULT hr) {
    Log("FAIL %s (HRESULT 0x%08lx)", what, static_cast<unsigned long>(hr));
    ExitProcess(1);
}

#define CHECK_HR(expr)                              \
    do {                                            \
        HRESULT check_hr_ = (expr);                 \
        if (FAILED(check_hr_)) Fail(#expr, check_hr_); \
    } while (0)

inline Options ParseOptions(int argc, char** argv) {
    Options options;
    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--seconds") && i + 1 < argc) options.seconds = atof(argv[++i]);
        else if (!strcmp(argv[i], "--no-vsync")) options.vsync = false;
        else if (!strcmp(argv[i], "--resize")) options.resize = true;
        else { Log("FAIL unknown option %s", argv[i]); ExitProcess(2); }
    }
    return options;
}

inline LRESULT CALLBACK TestWindowProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    auto* window = reinterpret_cast<TestWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (message) {
    case WM_SIZE:
        if (window && wparam != SIZE_MINIMIZED && LOWORD(lparam) && HIWORD(lparam)) {
            window->resized |= window->width != LOWORD(lparam) || window->height != HIWORD(lparam);
            window->width = LOWORD(lparam);
            window->height = HIWORD(lparam);
        }
        return 0;
    case WM_DESTROY:
        if (window) window->open = false;
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

inline void ResizeClient(HWND hwnd, UINT width, UINT height) {
    RECT rect = {0, 0, static_cast<LONG>(width), static_cast<LONG>(height)};
    AdjustWindowRect(&rect, WS_OVERLAPPEDWINDOW, FALSE);
    SetWindowPos(hwnd, nullptr, 0, 0, rect.right - rect.left, rect.bottom - rect.top,
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

inline void OpenTestWindow(TestWindow& window, const wchar_t* title) {
    WNDCLASSW wc = {};
    wc.lpfnWndProc = TestWindowProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_ARROW));
    wc.lpszClassName = L"IronveilTest";
    RegisterClassW(&wc);
    window.hwnd = CreateWindowExW(0, wc.lpszClassName, title, WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                                  640, 480, nullptr, nullptr, wc.hInstance, nullptr);
    if (!window.hwnd) Fail("CreateWindowExW", HRESULT_FROM_WIN32(GetLastError()));
    SetWindowLongPtrW(window.hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&window));
    ResizeClient(window.hwnd, 640, 480);
    ShowWindow(window.hwnd, SW_SHOW);
    RECT client;
    GetClientRect(window.hwnd, &client);
    window.width = client.right;
    window.height = client.bottom;
    window.resized = false;
}

inline void PumpMessages() {
    MSG message;
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
}

// Decides when to check pixels, when to resize and when to stop. Prints the frame rate at the end.
class FrameClock {
public:
    explicit FrameClock(const Options& options) : options_(options) {
        QueryPerformanceFrequency(&frequency_);
        QueryPerformanceCounter(&start_);
    }
    double Elapsed() const {
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        return static_cast<double>(now.QuadPart - start_.QuadPart) / static_cast<double>(frequency_.QuadPart);
    }
    // True on the frames whose pixels must be read back: an early one, and one after the resize.
    bool ShouldCheck() const { return frame_ == 5 || frame_ == resize_frame_ + 10; }
    void EndFrame(TestWindow& window) {
        ++frame_;
        if (options_.resize && frame_ == 30) {
            ResizeClient(window.hwnd, 800, 600);
            resize_frame_ = frame_;
        }
        // Even a very short run checks the pixels once.
        if (options_.seconds > 0 && Elapsed() >= options_.seconds && frame_ > 5 && window.open) DestroyWindow(window.hwnd);
    }
    void Report() const {
        const double seconds = Elapsed();
        Log("frames=%u seconds=%.2f fps=%.1f", frame_, seconds, frame_ / seconds);
    }

private:
    Options options_;
    LARGE_INTEGER frequency_, start_;
    unsigned frame_ = 0;
    unsigned resize_frame_ = 0xffffff00u;
};

inline bool Near(const uint8_t* pixel, const uint8_t* expected) {
    for (int i = 0; i < 3; ++i)
        if (abs(pixel[i] - expected[i]) > 2) return false;
    return true;
}

// `rows` points at RGBA8 pixels. The centre must be triangle, the corners must be background.
inline void CheckPixels(const uint8_t* rows, size_t pitch, UINT width, UINT height) {
    const auto at = [&](UINT x, UINT y) { return rows + y * pitch + x * 4; };
    struct { const char* name; const uint8_t* pixel; const uint8_t* expected; } points[] = {
        {"centre", at(width / 2, height / 2), kTriangleBytes},
        {"top left", at(4, 4), kClearBytes},
        {"top right", at(width - 5, 4), kClearBytes},
        {"bottom left", at(4, height - 5), kClearBytes},
        // Inside the wide base of the triangle, so an upside-down image fails.
        {"lower left of triangle", at(width / 4, height * 4 / 5), kTriangleBytes},
        {"upper left", at(width / 4, height / 5), kClearBytes},
    };
    bool ok = true;
    for (const auto& p : points) {
        if (Near(p.pixel, p.expected)) continue;
        ok = false;
        Log("wrong pixel at %s: got %u,%u,%u expected %u,%u,%u", p.name, p.pixel[0], p.pixel[1], p.pixel[2],
            p.expected[0], p.expected[1], p.expected[2]);
    }
    Log("%s pixels %ux%u", ok ? "PASS" : "FAIL", width, height);
    if (!ok) ExitProcess(1);
}

// Direct3D 8 and 9 store blue first. The check wants red first.
inline void CheckBgraPixels(const void* bits, int pitch, UINT width, UINT height) {
    std::vector<uint8_t> pixels(size_t{width} * height * 4);
    uint8_t* to = pixels.data();
    for (UINT y = 0; y < height; ++y) {
        const uint8_t* from = static_cast<const uint8_t*>(bits) + static_cast<ptrdiff_t>(y) * pitch;
        for (UINT x = 0; x < width; ++x, from += 4, to += 4) {
            to[0] = from[2], to[1] = from[1], to[2] = from[0], to[3] = 255;
        }
    }
    CheckPixels(pixels.data(), size_t{width} * 4, width, height);
}

inline void LogModule(const wchar_t* name) {
    wchar_t path[MAX_PATH] = L"not loaded";
    if (HMODULE module = GetModuleHandleW(name)) GetModuleFileNameW(module, path, MAX_PATH);
    Log("module %ls = %ls", name, path);
}
