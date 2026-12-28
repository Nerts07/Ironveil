// Normal Direct3D 11, which our engine does not have: d3d11.dll passes it on to Mullion, whose DLLs Wine has in its system folder.
//
// Mullion's d3d11.dll asks dxgi.dll for a GPU and accepts only one from its own. Beside our engine it finds ours. So load both of
// Mullion's DLLs by their full names, and give it a GPU from the right one. WINEDLLOVERRIDES must allow that: "d3d11,dxgi=n,b".
#include <string>

#include "../common/windows_api.h"
#include <d3d11.h>

#include "../common/com.h"

namespace ironveil {
namespace {

struct Mullion {
    PFN_D3D11_CREATE_DEVICE_AND_SWAP_CHAIN create = nullptr;
    HRESULT(WINAPI* make_factory)(REFIID, void**) = nullptr;
};

HMODULE LoadFromSystem(const wchar_t* name) {
    wchar_t folder[MAX_PATH];
    const UINT length = GetSystemDirectoryW(folder, MAX_PATH);
    if (!length || length >= MAX_PATH) return nullptr;
    return LoadLibraryW((std::wstring(folder) + L"\\" + name).c_str());
}

// Loaded when first needed, and kept until the program ends. nullptr when that fails.
const Mullion* GetMullion() {
    static const Mullion mullion = [] {
        Mullion result;
        // Windows gives a program that asks for a DLL by its short name the one that came first. That must stay ours.
        LoadLibraryW(L"dxgi.dll");
        const HMODULE dxgi = LoadFromSystem(L"dxgi.dll"), d3d11 = dxgi ? LoadFromSystem(L"d3d11.dll") : nullptr;
        if (!d3d11) return result;
        result.make_factory = reinterpret_cast<decltype(result.make_factory)>(reinterpret_cast<void*>(GetProcAddress(dxgi, "CreateDXGIFactory1")));
        result.create = reinterpret_cast<decltype(result.create)>(reinterpret_cast<void*>(GetProcAddress(d3d11, "D3D11CreateDeviceAndSwapChain")));
        return result;
    }();
    if (mullion.create && mullion.make_factory) return &mullion;
    Log(LogLevel::kError, "Mullion's Direct3D 11 could not be loaded. WINEDLLOVERRIDES needs d3d11,dxgi=n,b");
    return nullptr;
}

HRESULT Create(IDXGIAdapter* adapter, D3D_DRIVER_TYPE type, HMODULE software, UINT flags, const D3D_FEATURE_LEVEL* levels, UINT level_count, UINT sdk,
               const DXGI_SWAP_CHAIN_DESC* desc, IDXGISwapChain** swapchain, ID3D11Device** device, D3D_FEATURE_LEVEL* level, ID3D11DeviceContext** context) {
    // Direct3D's rules: with a GPU the type must be "unknown", and only then. The others are left to Mullion, which gives the GPU
    // for every type apart from a software driver of the program.
    if ((adapter != nullptr) != (type == D3D_DRIVER_TYPE_UNKNOWN) || type == D3D_DRIVER_TYPE_SOFTWARE) return E_INVALIDARG;
    const Mullion* mullion = GetMullion();
    if (!mullion) return E_FAIL;
    // A Mac has one GPU, so whichever the program chose is this one.
    ComPtr<IDXGIFactory1> factory;
    ComPtr<IDXGIAdapter> same;
    if (const HRESULT hr = mullion->make_factory(IID_PPV_ARGS(&factory)); FAILED(hr)) return hr;
    if (const HRESULT hr = factory->EnumAdapters(0, &same); FAILED(hr)) return hr;
    return mullion->create(same.Get(), D3D_DRIVER_TYPE_UNKNOWN, software, flags, levels, level_count, sdk, desc, swapchain, device, level, context);
}

}  // namespace
}  // namespace ironveil

extern "C" HRESULT WINAPI D3D11CreateDeviceAndSwapChain(IDXGIAdapter* adapter, D3D_DRIVER_TYPE type, HMODULE software, UINT flags, const D3D_FEATURE_LEVEL* levels,
                                                        UINT level_count, UINT sdk, const DXGI_SWAP_CHAIN_DESC* desc, IDXGISwapChain** swapchain, ID3D11Device** device,
                                                        D3D_FEATURE_LEVEL* level, ID3D11DeviceContext** context) {
    if (swapchain) *swapchain = nullptr;
    if (device) *device = nullptr;
    if (context) *context = nullptr;
    return ironveil::Guard([&] { return ironveil::Create(adapter, type, software, flags, levels, level_count, sdk, desc, swapchain, device, level, context); });
}
extern "C" HRESULT WINAPI D3D11CreateDevice(IDXGIAdapter* adapter, D3D_DRIVER_TYPE type, HMODULE software, UINT flags, const D3D_FEATURE_LEVEL* levels, UINT level_count,
                                            UINT sdk, ID3D11Device** device, D3D_FEATURE_LEVEL* level, ID3D11DeviceContext** context) {
    return D3D11CreateDeviceAndSwapChain(adapter, type, software, flags, levels, level_count, sdk, nullptr, nullptr, device, level, context);
}
