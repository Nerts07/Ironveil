// Makes the windows of Steam for Windows visible in Wine on a Mac. Milestone B6.
//
// Steam draws its windows with a browser, steamwebhelper.exe. The browser draws in a process of its own (its "GPU process")
// into a window of another one, which Wine's Mac driver cannot do, so the windows stay black. The browser has an option to
// draw inside its main process, but Steam does not pass it on. So this program takes the place of steamwebhelper.exe, and
// starts Steam's own one, renamed to steamwebhelper_real.exe, with that option. SteamRunner.swift puts it there.
//
// The second option turns off the browser's measuring of itself. For that, the browser stops one of its threads for a
// moment, and looks at its stack. In Wine that crashes at times, and the stopped thread never goes on: Steam hangs while it
// starts, or later while it starts a game.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <string>

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    std::wstring real(32768, L'\0');
    real.resize(GetModuleFileNameW(nullptr, real.data(), static_cast<DWORD>(real.size())));
    const size_t dot = real.rfind(L'.');
    if (real.empty() || dot == std::wstring::npos) return 1;
    real.insert(dot, L"_real");

    // Everything after the name of the program, which may stand in quotes, goes on as it is.
    const wchar_t* rest = GetCommandLineW();
    if (*rest == L'"') {
        ++rest;
        while (*rest && *rest != L'"') ++rest;
        if (*rest) ++rest;
    } else {
        while (*rest && *rest != L' ') ++rest;
    }
    std::wstring command = L"\"" + real + L"\"" + rest;
    // The browser starts its helpers with a type. Only the main process needs the options.
    if (command.find(L"--type=") == std::wstring::npos) command += L" --in-process-gpu --disable-stack-profiler";

    // Wine for ARM64 gets the name for the Dock from our driver, tools/driver, in the program that starts another one. Wine only
    // loads it for a program with a window, and this one has none. With Rosetta there is no such file, which does not matter.
    LoadLibraryW(L"wineironveil.drv");

    // Steam ends its browser by ending this process. The job then ends the real one, too.
    const HANDLE job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits = {};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof limits);
    STARTUPINFOW startup;
    GetStartupInfoW(&startup);
    PROCESS_INFORMATION process;
    if (!CreateProcessW(real.c_str(), command.data(), nullptr, nullptr, TRUE, CREATE_SUSPENDED, nullptr, nullptr, &startup, &process))
        return 1;
    AssignProcessToJobObject(job, process.hProcess);
    ResumeThread(process.hThread);
    WaitForSingleObject(process.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(process.hProcess, &code);
    return static_cast<int>(code);
}
