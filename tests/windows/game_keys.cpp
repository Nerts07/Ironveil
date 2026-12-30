// Presses K and L by turns at random moments, and writes down when. For scripts/measure-half-life.py, where these keys
// change the view. The keys go only to programs in the same Wine prefix, never to the Mac.
// Usage: game_keys.exe <title of the window> <seconds> <key that comes twice at the end, or -> <file>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdio>
#include <cstdlib>

static double Now() {
    LARGE_INTEGER count, rate;
    QueryPerformanceCounter(&count);
    QueryPerformanceFrequency(&rate);
    return double(count.QuadPart) / double(rate.QuadPart);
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
    if (argc != 5) return 2;
    const HWND window = FindWindowA(nullptr, argv[1]);
    FILE* file = fopen(argv[4], "w");
    if (!window || !file) return 1;
    SetForegroundWindow(window);
    Sleep(1500);
    fprintf(file, "CLOCK %.6f\nFRONT %d\n", Now(), GetForegroundWindow() == window);
    srand(GetTickCount());
    const double end = Now() + atof(argv[2]);
    for (int i = 0; Now() < end; ++i) {
        const WORD key = i % 2 ? 'L' : 'K';
        fprintf(file, "E %d %.6f\n", i, Now());
        Key(key, true);
        Sleep(60);
        Key(key, false);
        Sleep(200 + rand() % 100);
    }
    for (int i = 0; i < 2 && argv[3][0] != '-'; ++i) {
        Key(static_cast<WORD>(argv[3][0]), true);
        Sleep(60);
        Key(static_cast<WORD>(argv[3][0]), false);
        Sleep(3000);
    }
    fprintf(file, "END %.6f\n", Now());
    fclose(file);
    return 0;
}
