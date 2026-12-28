// Checks that every font Windows lists can be opened. A program with a browser inside waits forever for one that cannot.
// See docs/DECISIONS.md, 51.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <dwrite.h>
#include <wrl/client.h>
#include <cstdio>
#include <string>
using Microsoft::WRL::ComPtr;

// DirectWrite is what browsers use. True when it finds the family and can read the file behind it.
static bool Opens(const wchar_t* family) {
    ComPtr<IDWriteFactory> factory;
    ComPtr<IDWriteFontCollection> fonts;
    ComPtr<IDWriteFontFamily> found;
    ComPtr<IDWriteFont> font;
    ComPtr<IDWriteFontFace> face;
    UINT32 index = 0;
    BOOL exists = FALSE;
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), &factory))) return false;
    if (FAILED(factory->GetSystemFontCollection(&fonts))) return false;
    if (FAILED(fonts->FindFamilyName(family, &index, &exists)) || !exists) return false;
    if (FAILED(fonts->GetFontFamily(index, &found))) return false;
    if (FAILED(found->GetFirstMatchingFont(DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STRETCH_NORMAL, DWRITE_FONT_STYLE_NORMAL, &font)))
        return false;
    return SUCCEEDED(font->CreateFontFace(&face)) && face->GetGlyphCount() > 100;
}

int main() {
    HKEY key;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"Software\\Microsoft\\Windows NT\\CurrentVersion\\Fonts", 0, KEY_READ, &key)) {
        printf("FAIL there is no list of fonts\n");
        return 1;
    }
    wchar_t windows[MAX_PATH], name[1024], file[1024];
    GetWindowsDirectoryW(windows, MAX_PATH);
    int listed = 0, ours = 0, missing = 0;
    for (DWORD index = 0;; ++index) {
        DWORD name_size = 1024, file_size = sizeof file, type = 0;
        if (RegEnumValueW(key, index, name, &name_size, nullptr, &type, reinterpret_cast<BYTE*>(file), &file_size)) break;
        ++listed;
        const std::wstring path = file;
        // Wine names the Mac's own fonts like this. It opens them itself, without a drive.
        if (path.starts_with(L"\\??\\unix\\")) continue;
        ++ours;
        const std::wstring full = path.find(L'\\') == std::wstring::npos ? std::wstring(windows) + L"\\Fonts\\" + path : path;
        // Wine lists a few of its own bitmap fonts that it finds elsewhere.
        if (path.ends_with(L".fon") || GetFileAttributesW(full.c_str()) != INVALID_FILE_ATTRIBUTES) continue;
        ++missing;
        printf("missing: %ls = %ls\n", name, file);
    }
    RegCloseKey(key);
    const bool good = listed > 100 && ours >= 30 && missing == 0 && Opens(L"Arial") && Opens(L"Times New Roman") && Opens(L"Tahoma");
    printf("%s %d fonts listed, %d of them in Windows, %d missing\nDONE\n", good ? "PASS" : "FAIL", listed, ours, missing);
    return !good;
}
