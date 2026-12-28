// Starts a game and plays it with the keyboard, for games that have no test mode of their own.
// The keys go only to programs in the same Wine prefix, never to the Mac.
// Usage: play_keys.exe <game.exe> <seconds> [confirm key times in seconds, such as 12,18,24]
//
// It presses C at the given times to get through the menus, then runs, jumps and dashes until the time is up.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>

struct Search { DWORD process; HWND window; };

static BOOL CALLBACK FindWindowOf(HWND hwnd, LPARAM param) {
    auto* search = reinterpret_cast<Search*>(param);
    DWORD process = 0;
    GetWindowThreadProcessId(hwnd, &process);
    if (process != search->process || !IsWindowVisible(hwnd)) return TRUE;
    search->window = hwnd;
    return FALSE;
}

static void Key(WORD key, bool down) {
    INPUT input = {};
    input.type = INPUT_KEYBOARD;
    input.ki.wVk = key;
    input.ki.wScan = static_cast<WORD>(MapVirtualKeyW(key, MAPVK_VK_TO_VSC));
    input.ki.dwFlags = down ? 0 : KEYEVENTF_KEYUP;
    SendInput(1, &input, sizeof input);
}

int main(int argc, char** argv) {
    if (argc < 3) return 2;
    const double seconds = atof(argv[2]);
    double confirm[8];
    int confirms = 0;
    if (argc > 3)
        for (char* word = strtok(argv[3], ","); word && confirms < 8; word = strtok(nullptr, ",")) confirm[confirms++] = atof(word);

    STARTUPINFOA startup = {};
    startup.cb = sizeof startup;
    startup.dwFlags = STARTF_USESTDHANDLES;  // so that what the game and the engine write reaches our log
    startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    startup.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    PROCESS_INFORMATION game = {};
    char command[MAX_PATH + 2];
    snprintf(command, sizeof command, "\"%s\"", argv[1]);
    if (!CreateProcessA(nullptr, command, nullptr, nullptr, TRUE, 0, nullptr, nullptr, &startup, &game)) {
        printf("PLAY could not start %s, error %lu\n", argv[1], GetLastError());
        return 1;
    }

    const ULONGLONG start = GetTickCount64();
    const auto now = [&] { return static_cast<double>(GetTickCount64() - start) / 1000.0; };
    Search search = {game.dwProcessId, nullptr};
    const WORD directions[] = {'W', 'D', 'W', 'A', 'W', 'S'};
    const WORD arrows[] = {VK_UP, VK_RIGHT, VK_UP, VK_LEFT, VK_UP, VK_DOWN};
    int next_confirm = 0, step = 0, held = -1;
    double next_step = confirms ? confirm[confirms - 1] + 8 : 0, last_focus = -10, next_note = 60;
    DWORD exit_code = STILL_ACTIVE;

    while (now() < seconds) {
        if (WaitForSingleObject(game.hProcess, 50) == WAIT_OBJECT_0) break;
        if (!search.window) {
            EnumWindows(FindWindowOf, reinterpret_cast<LPARAM>(&search));
            if (search.window) { printf("PLAY window after %.1f s\n", now()); fflush(stdout); }
            continue;
        }
        if (now() - last_focus > 5) {
            if (GetForegroundWindow() != search.window) SetForegroundWindow(search.window);
            last_focus = now();
        }
        if (next_confirm < confirms) {
            if (now() < confirm[next_confirm]) continue;
            Key('C', true); Sleep(120); Key('C', false);
            printf("PLAY pressed C at %.1f s\n", now()); fflush(stdout);
            ++next_confirm;
            continue;
        }
        if (now() < next_step) continue;
        // One step: change direction, jump, and dash on every third step.
        if (held >= 0) { Key(directions[held], false); Key(arrows[held], false); }
        held = step % 6;
        Key(directions[held], true); Key(arrows[held], true);
        Key(VK_SPACE, true); Sleep(250); Key(VK_SPACE, false);
        if (step % 3 == 0) { Key('X', true); Sleep(100); Key('X', false); }
        ++step;
        next_step = now() + 0.9;
        if (now() > next_note) { printf("PLAY %.0f s, %d moves\n", now(), step); fflush(stdout); next_note += 60; }
    }
    if (held >= 0) { Key(directions[held], false); Key(arrows[held], false); }

    GetExitCodeProcess(game.hProcess, &exit_code);
    if (exit_code != STILL_ACTIVE) {
        printf("PLAY the game ended by itself after %.1f s with code %lu\n", now(), exit_code);
        return 1;
    }
    PostMessageW(search.window, WM_CLOSE, 0, 0);
    if (WaitForSingleObject(game.hProcess, 15000) != WAIT_OBJECT_0) {
        printf("PLAY the game did not close when asked\n");
        TerminateProcess(game.hProcess, 1);
        return 1;
    }
    GetExitCodeProcess(game.hProcess, &exit_code);
    printf("PLAY DONE %.0f s, %d moves, the game closed with code %lu\n", now(), step, exit_code);
    return exit_code == 0 ? 0 : 1;
}
