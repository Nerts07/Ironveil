#pragma once
#include "../common/com.h"

namespace ironveil {

// What every DXGI object can do.
template <typename Main, typename... Others>
class DxgiObject : public ComObject<Main, Others..., IDXGIObject> {
public:
    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID name, UINT size, const void* data) override { return private_.Set(name, size, data); }
    HRESULT STDMETHODCALLTYPE SetPrivateDataInterface(REFGUID name, const IUnknown* data) override { return private_.SetInterface(name, data); }
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID name, UINT* size, void* data) override { return private_.Get(name, size, data); }

private:
    PrivateData private_;
};

// Finds the GPU and makes swap chains. Any thread may call it.
class Factory final : public DxgiObject<IDXGIFactory4, IDXGIFactory3, IDXGIFactory2, IDXGIFactory1, IDXGIFactory> {
public:
    explicit Factory(UINT flags) : flags_(flags) {}

    HRESULT STDMETHODCALLTYPE GetParent(REFIID, void** parent) override {
        if (parent) *parent = nullptr;
        return E_NOINTERFACE;  // nothing is above a factory
    }
    HRESULT STDMETHODCALLTYPE EnumAdapters(UINT index, IDXGIAdapter** adapter) override;
    HRESULT STDMETHODCALLTYPE MakeWindowAssociation(HWND window, UINT flags) override;
    HRESULT STDMETHODCALLTYPE GetWindowAssociation(HWND* window) override;
    HRESULT STDMETHODCALLTYPE CreateSwapChain(IUnknown* device, DXGI_SWAP_CHAIN_DESC* desc, IDXGISwapChain** swapchain) override;
    HRESULT STDMETHODCALLTYPE CreateSoftwareAdapter(HMODULE, IDXGIAdapter**) override { return NotImplemented("IDXGIFactory::CreateSoftwareAdapter"); }
    HRESULT STDMETHODCALLTYPE EnumAdapters1(UINT index, IDXGIAdapter1** adapter) override;
    BOOL STDMETHODCALLTYPE IsCurrent() override { return TRUE; }  // the GPU of a Mac does not change
    BOOL STDMETHODCALLTYPE IsWindowedStereoEnabled() override { return FALSE; }
    HRESULT STDMETHODCALLTYPE CreateSwapChainForHwnd(IUnknown* device, HWND window, const DXGI_SWAP_CHAIN_DESC1* desc, const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* fullscreen,
                                                     IDXGIOutput* output, IDXGISwapChain1** swapchain) override;
    HRESULT STDMETHODCALLTYPE CreateSwapChainForCoreWindow(IUnknown*, IUnknown*, const DXGI_SWAP_CHAIN_DESC1*, IDXGIOutput*, IDXGISwapChain1**) override { return NotImplemented("IDXGIFactory2::CreateSwapChainForCoreWindow"); }
    HRESULT STDMETHODCALLTYPE GetSharedResourceAdapterLuid(HANDLE, LUID*) override { return NotImplemented("IDXGIFactory2::GetSharedResourceAdapterLuid"); }
    HRESULT STDMETHODCALLTYPE RegisterStereoStatusWindow(HWND, UINT, DWORD*) override { return NotImplemented("IDXGIFactory2::RegisterStereoStatusWindow"); }
    HRESULT STDMETHODCALLTYPE RegisterStereoStatusEvent(HANDLE, DWORD*) override { return NotImplemented("IDXGIFactory2::RegisterStereoStatusEvent"); }
    void STDMETHODCALLTYPE UnregisterStereoStatus(DWORD) override { NotImplemented("IDXGIFactory2::UnregisterStereoStatus"); }
    HRESULT STDMETHODCALLTYPE RegisterOcclusionStatusWindow(HWND, UINT, DWORD*) override { return NotImplemented("IDXGIFactory2::RegisterOcclusionStatusWindow"); }
    HRESULT STDMETHODCALLTYPE RegisterOcclusionStatusEvent(HANDLE, DWORD*) override { return NotImplemented("IDXGIFactory2::RegisterOcclusionStatusEvent"); }
    void STDMETHODCALLTYPE UnregisterOcclusionStatus(DWORD) override { NotImplemented("IDXGIFactory2::UnregisterOcclusionStatus"); }
    HRESULT STDMETHODCALLTYPE CreateSwapChainForComposition(IUnknown*, const DXGI_SWAP_CHAIN_DESC1*, IDXGIOutput*, IDXGISwapChain1**) override { return NotImplemented("IDXGIFactory2::CreateSwapChainForComposition"); }
    UINT STDMETHODCALLTYPE GetCreationFlags() override { return flags_; }
    HRESULT STDMETHODCALLTYPE EnumAdapterByLuid(LUID luid, REFIID riid, void** adapter) override;
    HRESULT STDMETHODCALLTYPE EnumWarpAdapter(REFIID, void**) override { return NotImplemented("IDXGIFactory4::EnumWarpAdapter"); }

private:
    const UINT flags_;
    std::atomic<HWND> window_{};
};

// Describes the GPU. It never changes.
class Adapter final : public DxgiObject<IDXGIAdapter1, IDXGIAdapter> {
public:
    static HRESULT Create(Factory& factory, Adapter** result);
    const DXGI_ADAPTER_DESC1& Desc() const { return desc_; }

    HRESULT STDMETHODCALLTYPE GetParent(REFIID riid, void** parent) override { return factory_->QueryInterface(riid, parent); }
    HRESULT STDMETHODCALLTYPE EnumOutputs(UINT, IDXGIOutput**) override { return NotImplemented("IDXGIAdapter::EnumOutputs"); }
    HRESULT STDMETHODCALLTYPE GetDesc(DXGI_ADAPTER_DESC* desc) override;
    HRESULT STDMETHODCALLTYPE CheckInterfaceSupport(REFGUID, LARGE_INTEGER*) override { return NotImplemented("IDXGIAdapter::CheckInterfaceSupport"); }
    HRESULT STDMETHODCALLTYPE GetDesc1(DXGI_ADAPTER_DESC1* desc) override;

private:
    explicit Adapter(Factory& factory) : factory_(&factory) {}
    ComPtr<Factory> factory_;
    DXGI_ADAPTER_DESC1 desc_ = {};
};

}  // namespace ironveil
