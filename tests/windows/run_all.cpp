// Runs every command line of a text file, four at a time, and waits for all of them. Starting Wine once for many small
// programs is much faster than starting it for each. Usage: run_all FILE    The status is the number of failures.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

int main(int argc, char** argv) {
    if (argc != 2) return 1;
    std::ifstream file(argv[1]);
    std::vector<std::string> commands;
    for (std::string line; std::getline(file, line);)
        if (!line.empty()) commands.push_back(line);
    if (commands.empty()) return 1;

    int failures = 0;
    size_t next = 0;
    std::vector<HANDLE> running;
    std::vector<std::string> names;
    while (next < commands.size() || !running.empty()) {
        while (next < commands.size() && running.size() < 4) {
            std::string command = commands[next++];
            STARTUPINFOA start = {};
            start.cb = sizeof start;
            PROCESS_INFORMATION process = {};
            if (!CreateProcessA(nullptr, command.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &start, &process)) {
                printf("cannot start: %s\n", command.c_str());
                ++failures;
                continue;
            }
            CloseHandle(process.hThread);
            running.push_back(process.hProcess);
            names.push_back(command);
        }
        if (running.empty()) continue;
        const DWORD done = WaitForMultipleObjects(static_cast<DWORD>(running.size()), running.data(), FALSE, INFINITE) - WAIT_OBJECT_0;
        if (done >= running.size()) return 1;
        DWORD status = 1;
        GetExitCodeProcess(running[done], &status);
        if (status) {
            printf("failed with %lu: %s\n", status, names[done].c_str());
            ++failures;
        }
        CloseHandle(running[done]);
        running.erase(running.begin() + static_cast<ptrdiff_t>(done));
        names.erase(names.begin() + static_cast<ptrdiff_t>(done));
    }
    fflush(stdout);
    return failures;
}
