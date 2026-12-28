#pragma once
#include "../common/bridge_object.h"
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
class Factory final : public DxgiObject<IDXGIFactory6, IDXGIFactory5, IDXGIFactory4, IDXGIFactory3, IDXGIFactory2, IDXGIFactory1, IDXGIFactory> {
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
    HRESULT STDMETHODCALLTYPE CheckFeatureSupport(DXGI_FEATURE feature, void* data, UINT size) override;
    HRESULT STDMETHODCALLTYPE EnumAdapterByGpuPreference(UINT index, DXGI_GPU_PREFERENCE preference, REFIID riid, void** adapter) override;

private:
    const UINT flags_;
    std::atomic<HWND> window_{};
};

// Describes the GPU and says how much memory is in use. It never changes.
class Adapter final : public DxgiObject<IDXGIAdapter3, IDXGIAdapter2, IDXGIAdapter1, IDXGIAdapter> {
public:
    static HRESULT Create(Factory& factory, Adapter** result);
    const DXGI_ADAPTER_DESC1& Desc() const { return desc_; }

    HRESULT STDMETHODCALLTYPE GetParent(REFIID riid, void** parent) override { return factory_->QueryInterface(riid, parent); }
#ifdef _WIN32
    HRESULT STDMETHODCALLTYPE EnumOutputs(UINT index, IDXGIOutput** output) override;  // in output.cpp
#else
    HRESULT STDMETHODCALLTYPE EnumOutputs(UINT, IDXGIOutput**) override { return NotImplemented("IDXGIAdapter::EnumOutputs outside of Windows"); }
#endif
    HRESULT STDMETHODCALLTYPE GetDesc(DXGI_ADAPTER_DESC* desc) override;
    HRESULT STDMETHODCALLTYPE CheckInterfaceSupport(REFGUID, LARGE_INTEGER*) override { return NotImplemented("IDXGIAdapter::CheckInterfaceSupport"); }
    HRESULT STDMETHODCALLTYPE GetDesc1(DXGI_ADAPTER_DESC1* desc) override;
    HRESULT STDMETHODCALLTYPE GetDesc2(DXGI_ADAPTER_DESC2* desc) override;
    HRESULT STDMETHODCALLTYPE RegisterHardwareContentProtectionTeardownStatusEvent(HANDLE, DWORD*) override { return NotImplemented("IDXGIAdapter3::RegisterHardwareContentProtectionTeardownStatusEvent"); }
    void STDMETHODCALLTYPE UnregisterHardwareContentProtectionTeardownStatus(DWORD) override { NotImplemented("IDXGIAdapter3::UnregisterHardwareContentProtectionTeardownStatus"); }
    HRESULT STDMETHODCALLTYPE QueryVideoMemoryInfo(UINT node, DXGI_MEMORY_SEGMENT_GROUP group, DXGI_QUERY_VIDEO_MEMORY_INFO* info) override;
    HRESULT STDMETHODCALLTYPE SetVideoMemoryReservation(UINT, DXGI_MEMORY_SEGMENT_GROUP, UINT64) override { return NotImplemented("IDXGIAdapter3::SetVideoMemoryReservation"); }
    HRESULT STDMETHODCALLTYPE RegisterVideoMemoryBudgetChangeNotificationEvent(HANDLE, DWORD*) override { return NotImplemented("IDXGIAdapter3::RegisterVideoMemoryBudgetChangeNotificationEvent"); }
    void STDMETHODCALLTYPE UnregisterVideoMemoryBudgetChangeNotification(DWORD) override { NotImplemented("IDXGIAdapter3::UnregisterVideoMemoryBudgetChangeNotification"); }

private:
    Adapter(Factory& factory, BridgeObject device) : factory_(&factory), device_(std::move(device)) {}
    ComPtr<Factory> factory_;
    BridgeObject device_;  // a device of its own, only to ask it questions
    DXGI_ADAPTER_DESC1 desc_ = {};
};

}  // namespace ironveil
