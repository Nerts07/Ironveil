// Stands in for a game's setup program: it copies itself to the C: drive as a game with an uninstaller.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

int main() {
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    CreateDirectoryW(L"C:\\Games", nullptr);
    CreateDirectoryW(L"C:\\Games\\Sample", nullptr);
    if (!CopyFileW(self, L"C:\\Games\\Sample\\Sample.exe", FALSE)) return 1;
    if (!CopyFileW(self, L"C:\\Games\\Sample\\unins000.exe", FALSE)) return 1;
    return 0;
}
