// Starts another program and waits for it, like a store or the launcher of a game. For scripts/test-arm64.sh, which looks at the
// names that macOS shows for the programs.
// Usage: start_program.exe window|hidden <program> [its options]...
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdio>
#include <string>

int wmain(int count, wchar_t** words) {
    if (count < 3) return 2;
    HWND window = nullptr;
    // With a window, Wine loads its graphics driver, and ours with it.
    if (!wcscmp(words[1], L"window")) window = CreateWindowExW(0, L"STATIC", L"Start", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 900, 100, 200, 100, nullptr, nullptr, nullptr, nullptr);
    std::wstring command;
    for (int i = 2; i < count; ++i) command += (i > 2 ? L" \"" : L"\"") + std::wstring(words[i]) + L"\"";
    STARTUPINFOW startup = {};
    startup.cb = sizeof startup;
    PROCESS_INFORMATION process;
    if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &startup, &process)) {
        printf("FAIL could not start it, error %lu\n", GetLastError());
        return 1;
    }
    for (MSG message; MsgWaitForMultipleObjects(1, &process.hProcess, FALSE, INFINITE, QS_ALLINPUT) != WAIT_OBJECT_0;)
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&message);
    DWORD code = 1;
    GetExitCodeProcess(process.hProcess, &code);
    if (window) DestroyWindow(window);
    return static_cast<int>(code);
}
