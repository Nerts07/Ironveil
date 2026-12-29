// A stand-in for Steam in tests of the Dock: two programs in one, by the name of the file. See tools/steam_dock.c.
//
//   Steam\steam.exe shows a window for two seconds and then goes on without one. It starts the browser program, and starts
//   it again whenever that ends. After ten seconds it shows its window again, for two seconds.
//   Steam\steam.exe -shutdown asks the first one to end everything.
//   Steam\steam.exe steam://open/main asks the browser program to show its window.
//   Steam\bin\cef\cef.win64\steamwebhelper_real.exe shows a window until steam.exe has hidden its own for the second time. Then it
//   hides it, as Steam does after the red button.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdio>
#include <string>

static HWND make_window(const wchar_t* title) {
    WNDCLASSW type = {};
    type.lpfnWndProc = DefWindowProcW;
    type.hInstance = GetModuleHandleW(nullptr);
    type.lpszClassName = L"two_programs";
    type.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    RegisterClassW(&type);
    return CreateWindowW(type.lpszClassName, title, WS_OVERLAPPEDWINDOW, 100, 100, 400, 200, nullptr, nullptr, type.hInstance, nullptr);
}

// Returns true when `end` was set.
static bool wait(HANDLE end, HANDLE other, DWORD milliseconds) {
    const ULONGLONG until = GetTickCount64() + milliseconds;
    const HANDLE both[2] = {end, other};
    for (;;) {
        const ULONGLONG now = GetTickCount64();
        if (now >= until) return false;
        const DWORD result = MsgWaitForMultipleObjects(other ? 2 : 1, both, FALSE, static_cast<DWORD>(until - now), QS_ALLINPUT);
        if (result == WAIT_OBJECT_0) return true;
        if (other && result == WAIT_OBJECT_0 + 1) return false;
        MSG message;
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            if (message.message == WM_QUIT) return true;
            DispatchMessageW(&message);
        }
    }
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR words, int) {
    const HANDLE end = CreateEventW(nullptr, TRUE, FALSE, L"two_programs_end");
    if (std::wstring(words).find(L"-shutdown") != std::wstring::npos) {
        SetEvent(end);
        return 0;
    }
    const HANDLE hide = CreateEventW(nullptr, FALSE, FALSE, L"two_programs_hide");
    const HANDLE open = CreateEventW(nullptr, FALSE, FALSE, L"two_programs_open");
    if (std::wstring(words).find(L"steam://open/main") != std::wstring::npos) {
        SetEvent(open);
        return 0;
    }
    std::wstring path(MAX_PATH, L'\0');
    path.resize(GetModuleFileNameW(nullptr, path.data(), MAX_PATH));
    if (path.find(L"steamwebhelper") != std::wstring::npos) {
        const HWND browser = make_window(L"browser");
        ShowWindow(browser, SW_SHOW);
        if (wait(end, hide, 60000)) return 0;
        ShowWindow(browser, SW_HIDE);
        if (wait(end, open, 60000)) return 0;
        ShowWindow(browser, SW_SHOW);
        wait(end, nullptr, 60000);
        return 0;
    }
    const std::wstring browser = path.substr(0, path.rfind(L'\\')) + L"\\bin\\cef\\cef.win64\\steamwebhelper_real.exe";
    const HWND window = make_window(L"loading");
    ShowWindow(window, SW_SHOW);
    if (wait(end, nullptr, 2000)) return 1;
    int starts = 0;
    bool ended = false;
    const ULONGLONG begin = GetTickCount64();
    while (!ended && GetTickCount64() - begin < 60000) {
        STARTUPINFOW startup = {};
        startup.cb = sizeof startup;
        PROCESS_INFORMATION process;
        if (!CreateProcessW(browser.c_str(), nullptr, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &process)) return 2;
        ++starts;
        ShowWindow(window, SW_HIDE);
        if (starts == 1 && !(ended = wait(end, process.hProcess, 8000))) {
            ShowWindow(window, SW_SHOW);
            if (!(ended = wait(end, process.hProcess, 2000))) {
                ShowWindow(window, SW_HIDE);
                Sleep(3000);
                SetEvent(hide);
            }
        }
        if (!ended) ended = wait(end, process.hProcess, 60000);
        WaitForSingleObject(process.hProcess, 5000);
    }
    printf("%s browser starts=%d\n", ended ? "ENDED" : "TIMEOUT", starts);
    fflush(stdout);
    return ended ? 0 : 3;
}
