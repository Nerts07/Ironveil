// The little that a Direct3D program needs from its system: a window and a clock. Everything else in the triangle test
// is Direct3D 12 and DXGI, so the same source runs natively on the Mac and as a Windows program.
#pragma once
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIDL_EXPLICIT_AGGREGATE_RETURNS  // GCC and MSVC return small structs differently; this picks the MSVC way
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#else
#include "common/windows_api.h"
#endif

namespace platform {

// `background` keeps the window from taking the keyboard, for tests.
bool OpenWindow(const char* title, UINT width, UINT height, bool background);
HWND WindowHandle();
bool PumpEvents();  // false once the window is closed
void WindowSize(UINT& width, UINT& height);
void ResizeWindow(UINT width, UINT height);
void CloseWindow();
void HideWindow(bool hide);  // takes it off the screen, or puts it back without giving it the keyboard
double Seconds();
double DisplayRate();  // how often the display shows a new picture in a second
int ShownAt(int x, int y);  // the colour that the window really shows there, as 0xRRGGBB, or -1 when it is not known
int WaitsForDisplay();  // whether the window has vsync: 1 or 0, or -1 when this system does not tell

}  // namespace platform
