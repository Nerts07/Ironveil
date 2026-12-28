#include "factory.h"

#ifndef _WIN32
#include <unistd.h>
#endif

#include "../common/bridge_object.h"
#include "../d3d12/command_list.h"
#include "swapchain.h"

namespace ironveil {
namespace {
uint64_t AllMemory() {
#ifdef _WIN32
    MEMORYSTATUSEX status = {};
    status.dwLength = sizeof status;
    return GlobalMemoryStatusEx(&status) ? status.ullTotalPhys : 0;
#else
    return static_cast<uint64_t>(sysconf(_SC_PHYS_PAGES)) * static_cast<uint64_t>(sysconf(_SC_PAGESIZE));
#endif
}
}  // namespace

HRESULT Adapter::Create(Factory& factory, Adapter** result) {
    iv_device_create_params params = {};
    if (const iv_status status = iv_call(IV_DEVICE_CREATE, &params); status != IV_OK) return ToHresult(status);
    BridgeObject handle(params.device);
    auto* adapter = new Adapter(factory, std::move(handle));
    DXGI_ADAPTER_DESC1& desc = adapter->desc_;
    for (size_t i = 0; i + 1 < std::size(desc.Description) && params.name[i]; ++i)
        desc.Description[i] = static_cast<wchar_t>(static_cast<unsigned char>(params.name[i]));  // GPU names are plain ASCII
    desc.VendorId = 0x106b;  // Apple
    // Apple's GPU shares the memory of the CPU and has none of its own. But programs judge a GPU by this number, and
    // choose poor textures when it is small, so give the amount that the GPU may use.
    desc.DedicatedVideoMemory = static_cast<SIZE_T>(params.memory_size);
    // Some programs, such as Unity, read this one instead when CPU and GPU share their memory. Windows says half of all memory.
    desc.SharedSystemMemory = static_cast<SIZE_T>(AllMemory() / 2);
    desc.AdapterLuid = {static_cast<DWORD>(params.adapter_id), static_cast<LONG>(params.adapter_id >> 32)};
    *result = adapter;
    return S_OK;
}

// Programs ask this for the version of the driver. It answers only for IDXGIDevice, as Windows does for Direct3D 12.
HRESULT Adapter::CheckInterfaceSupport(REFGUID name, LARGE_INTEGER* version) {
    static constexpr GUID kDxgiDevice = {0x54ec77fa, 0x1377, 0x44e6, {0x8c, 0x32, 0x88, 0xfd, 0x5f, 0x44, 0xc8, 0x4c}};
    if (memcmp(&name, &kDxgiDevice, sizeof name)) return DXGI_ERROR_UNSUPPORTED;
    if (version) version->QuadPart = int64_t{1} << 48;  // 1.0.0.0, four parts of 16 bits
    return S_OK;
}

HRESULT Adapter::GetDesc1(DXGI_ADAPTER_DESC1* desc) {
    if (!desc) return E_INVALIDARG;
    *desc = desc_;
    return S_OK;
}

HRESULT Adapter::GetDesc(DXGI_ADAPTER_DESC* desc) {
    if (!desc) return E_INVALIDARG;
    static_assert(offsetof(DXGI_ADAPTER_DESC1, Flags) >= offsetof(DXGI_ADAPTER_DESC, AdapterLuid) + sizeof(LUID));
    memcpy(static_cast<void*>(desc), &desc_, offsetof(DXGI_ADAPTER_DESC1, Flags));  // the newer one only adds the flags
    return S_OK;
}

HRESULT Adapter::GetDesc2(DXGI_ADAPTER_DESC2* desc) {
    if (!desc) return E_INVALIDARG;
    static_assert(offsetof(DXGI_ADAPTER_DESC2, GraphicsPreemptionGranularity) >= offsetof(DXGI_ADAPTER_DESC2, Flags) + sizeof(UINT) && offsetof(DXGI_ADAPTER_DESC2, Flags) == offsetof(DXGI_ADAPTER_DESC1, Flags));
    *desc = {};
    memcpy(static_cast<void*>(desc), &desc_, offsetof(DXGI_ADAPTER_DESC1, Flags) + sizeof desc_.Flags);
    // Between which pieces of work the GPU can change to another program. Metal does not say, so claim the least.
    desc->GraphicsPreemptionGranularity = DXGI_GRAPHICS_PREEMPTION_DMA_BUFFER_BOUNDARY;
    desc->ComputePreemptionGranularity = DXGI_COMPUTE_PREEMPTION_DMA_BUFFER_BOUNDARY;
    return S_OK;
}

HRESULT Adapter::QueryVideoMemoryInfo(UINT node, DXGI_MEMORY_SEGMENT_GROUP group, DXGI_QUERY_VIDEO_MEMORY_INFO* info) {
    if (!info || node || (group != DXGI_MEMORY_SEGMENT_GROUP_LOCAL && group != DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL)) return E_INVALIDARG;
    *info = {};
    if (group == DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL) return S_OK;  // Apple's GPU has only one kind of memory
    iv_device_memory_params params = {device_.Get(), 0, 0};
    if (const iv_status status = iv_call(IV_DEVICE_MEMORY, &params); status != IV_OK) return ToHresult(status);
    info->Budget = params.budget;
    info->CurrentUsage = params.usage;
    return S_OK;  // nothing can be reserved
}

HRESULT Factory::EnumAdapters1(UINT index, IDXGIAdapter1** result) {
    if (!result) return DXGI_ERROR_INVALID_CALL;
    *result = nullptr;
    if (index) return DXGI_ERROR_NOT_FOUND;  // a Mac with Apple silicon has one GPU
    return Guard([&] {
        Adapter* adapter = nullptr;
        if (const HRESULT hr = Adapter::Create(*this, &adapter); FAILED(hr)) return hr;
        *result = adapter;
        return S_OK;
    });
}

HRESULT Factory::EnumAdapters(UINT index, IDXGIAdapter** result) {
    IDXGIAdapter1* adapter = nullptr;
    const HRESULT hr = EnumAdapters1(index, result ? &adapter : nullptr);
    if (result) *result = adapter;
    return hr;
}

HRESULT Factory::EnumAdapterByLuid(LUID luid, REFIID riid, void** result) {
    if (!result) return DXGI_ERROR_INVALID_CALL;
    *result = nullptr;
    ComPtr<IDXGIAdapter1> adapter;
    if (const HRESULT hr = EnumAdapters1(0, &adapter); FAILED(hr)) return hr;
    const LUID& known = static_cast<Adapter*>(adapter.Get())->Desc().AdapterLuid;
    if (known.LowPart != luid.LowPart || known.HighPart != luid.HighPart) return DXGI_ERROR_NOT_FOUND;
    return adapter->QueryInterface(riid, result);
}

HRESULT Factory::EnumAdapterByGpuPreference(UINT index, DXGI_GPU_PREFERENCE, REFIID riid, void** result) {
    if (!result) return DXGI_ERROR_INVALID_CALL;
    *result = nullptr;
    ComPtr<IDXGIAdapter1> adapter;  // there is only one, so every order is right
    const HRESULT hr = EnumAdapters1(index, &adapter);
    return FAILED(hr) ? hr : adapter->QueryInterface(riid, result);
}

HRESULT Factory::CheckFeatureSupport(DXGI_FEATURE feature, void* data, UINT size) {
    if (!data) return DXGI_ERROR_INVALID_CALL;
    if (feature != DXGI_FEATURE_PRESENT_ALLOW_TEARING) return NotImplemented("IDXGIFactory5::CheckFeatureSupport for an unknown feature");
    if (size != sizeof(BOOL)) return DXGI_ERROR_INVALID_CALL;
    // Pictures can go to the display without waiting for it. That is what this question is about.
    *static_cast<BOOL*>(data) = TRUE;
    return S_OK;
}

HRESULT Factory::MakeWindowAssociation(HWND window, UINT flags) {
    if (flags & ~UINT{DXGI_MWA_VALID}) return DXGI_ERROR_INVALID_CALL;
    // DXGI switches to full screen on Alt+Enter unless it is told not to. We never do, so only that wish is fulfilled.
    if (window && !(flags & (DXGI_MWA_NO_ALT_ENTER | DXGI_MWA_NO_WINDOW_CHANGES))) return NotImplemented("full screen with Alt+Enter");
    window_ = window;
    return S_OK;
}

HRESULT Factory::GetWindowAssociation(HWND* window) {
    if (!window) return DXGI_ERROR_INVALID_CALL;
    *window = window_;
    return S_OK;
}

HRESULT Factory::CreateSwapChain(IUnknown* device, DXGI_SWAP_CHAIN_DESC* desc, IDXGISwapChain** swapchain) {
    if (!desc || !swapchain) return DXGI_ERROR_INVALID_CALL;
    *swapchain = nullptr;
    if (!desc->Windowed) return NotImplemented("an exclusive full screen swap chain");
    const DXGI_SWAP_CHAIN_DESC1 newer = {desc->BufferDesc.Width, desc->BufferDesc.Height, desc->BufferDesc.Format, FALSE, desc->SampleDesc, desc->BufferUsage,
                                         desc->BufferCount, DXGI_SCALING_STRETCH, desc->SwapEffect, DXGI_ALPHA_MODE_UNSPECIFIED, desc->Flags};
    IDXGISwapChain1* made = nullptr;
    const HRESULT hr = CreateSwapChainForHwnd(device, desc->OutputWindow, &newer, nullptr, nullptr, &made);
    *swapchain = made;
    return hr;
}

HRESULT Factory::CreateSwapChainForHwnd(IUnknown* device, HWND window, const DXGI_SWAP_CHAIN_DESC1* desc, const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* fullscreen,
                                        IDXGIOutput* output, IDXGISwapChain1** swapchain) {
    if (!device || !window || !desc || !swapchain) return DXGI_ERROR_INVALID_CALL;
    *swapchain = nullptr;
    if (output) return NotImplemented("a swap chain for one display only");
    if (fullscreen && !fullscreen->Windowed) return NotImplemented("an exclusive full screen swap chain");
    // Direct3D 12 passes its queue here, not its device.
    ComPtr<ID3D12CommandQueue> queue;
    if (FAILED(device->QueryInterface(IID_PPV_ARGS(&queue)))) return DXGI_ERROR_INVALID_CALL;
    return Guard([&] {
        SwapChain* made = nullptr;
        if (const HRESULT hr = SwapChain::Create(*this, *static_cast<CommandQueue*>(queue.Get()), window, *desc, &made); FAILED(hr)) return hr;
        *swapchain = made;
        return S_OK;
    });
}

}  // namespace ironveil

// ---- What dxgi.dll exports ----

EXTERN_C HRESULT CreateDXGIFactory2(UINT flags, REFIID riid, void** factory) {
    if (!factory) return DXGI_ERROR_INVALID_CALL;
    if (flags & ~UINT{DXGI_CREATE_FACTORY_DEBUG}) return DXGI_ERROR_INVALID_CALL;
    return ironveil::Guard([&] { return ironveil::Hand(new ironveil::Factory(flags), riid, factory); });
}
EXTERN_C HRESULT CreateDXGIFactory1(REFIID riid, void** factory) { return CreateDXGIFactory2(0, riid, factory); }
