// Comes before everything else in each of Microsoft's samples. It lets GCC accept code that was written for Microsoft's
// compiler, and puts capture.cpp between the sample and the system. The samples themselves stay as they are.
#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <sal.h>

#include <d3d12.h>
#include <d3dcompiler.h>
#include <dxgi1_6.h>
#include <wrl.h>

#include <DirectXColors.h>
#include <DirectXMath.h>
#include <DirectXPackedVector.h>
#include <d3dx12.h>

#include <algorithm>
#include <stdexcept>
#include <string>

#define _uuidof __uuidof
#ifndef _Use_decl_annotations_
#define _Use_decl_annotations_
#endif
#undef UNREFERENCED_PARAMETER  // GCC's version assigns the value to itself, which not every type allows
#define UNREFERENCED_PARAMETER(x) ((void)(x))

// Microsoft's windows.h defines these as macros. As functions they cannot disturb the C++ library.
template <typename A, typename B> constexpr auto min(const A& a, const B& b) { return b < a ? b : a; }
template <typename A, typename B> constexpr auto max(const A& a, const B& b) { return a < b ? b : a; }

// The samples write L#x to make a wide text out of a name. Microsoft's compiler joins the two parts and GCC does not. So
// a single L becomes an object that turns the text behind it into a wide one. DirectXMath has variables with this name,
// so it must come before.
struct WideText {};
inline LPCWSTR operator+(WideText, const char* text) { return _wcsdup(std::wstring(text, text + strlen(text)).c_str()); }
#define L WideText{} +

extern "C" HRESULT WINAPI DXGIDeclareAdapterRemovalSupport();

// Parts of Microsoft's library that GCC's version does not have: one closes a file by itself, and one locks a mutex.
namespace Microsoft::WRL::Wrappers {
class Mutex {
public:
    class SyncLock {
    public:
        explicit SyncLock(HANDLE mutex) : mutex_(mutex) { WaitForSingleObject(mutex_, INFINITE); }
        SyncLock(const SyncLock&) = delete;
        ~SyncLock() { ReleaseMutex(mutex_); }

    private:
        HANDLE mutex_;
    };
    static SyncLock Lock(HANDLE mutex) { return SyncLock(mutex); }
};
class FileHandle {
public:
    explicit FileHandle(HANDLE handle = INVALID_HANDLE_VALUE) : handle_(handle) {}
    FileHandle(const FileHandle&) = delete;
    ~FileHandle() { if (handle_ != INVALID_HANDLE_VALUE) CloseHandle(handle_); }
    HANDLE Get() const { return handle_; }

private:
    HANDLE handle_;
};
}  // namespace Microsoft::WRL::Wrappers

// See capture.cpp.
HRESULT WINAPI CaptureCreateFactory(UINT flags, REFIID riid, void** factory);
BOOL WINAPI CaptureClock(LARGE_INTEGER* now);
#define CreateDXGIFactory2 CaptureCreateFactory
#define QueryPerformanceCounter CaptureClock
int WINAPI CaptureMessageBox(HWND owner, LPCWSTR text, LPCWSTR title, UINT type);
#undef MessageBox
#define MessageBox CaptureMessageBox
