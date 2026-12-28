// A Direct3D 11 device on top of our Direct3D 12 device, which D3D11On12CreateDevice in d3d11.dll makes.
//
// Programs use it to draw with older code, such as Direct2D, into the pictures of Direct3D 12. Ours can make and draw nothing.
// It is there because Unity's renderer for Direct3D 12 asks for one when it starts, and stops without it, but never uses it. What
// the device says about itself is right, and everything else says that it is missing. See docs/DECISIONS.md, 44.
#include <algorithm>
#include <atomic>
#include <vector>

#include "../common/windows_api.h"
// After Direct3D 12, whose headers have the shared definitions.
#include <d3d11.h>
#include <d3d11on12.h>

#include "../common/com.h"
#include "gaps.h"

namespace ironveil {
namespace {

// A part of an object that has several interfaces which are not built on each other. The object counts the users for all of them.
template <typename Main>
class Face : public Main {
public:
    explicit Face(IUnknown& owner) : owner_(owner) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** object) override { return owner_.QueryInterface(riid, object); }
    ULONG STDMETHODCALLTYPE AddRef() override { return owner_.AddRef(); }
    ULONG STDMETHODCALLTYPE Release() override { return owner_.Release(); }

protected:
    IUnknown& owner_;
};

// What a program draws with. It lives inside its device, but counts its own users, and keeps the device alive as long as it has
// any. A program expects that the last Release of a context gives 0.
class On12Context final : public On12ContextGaps<ID3D11DeviceContext> {
public:
    explicit On12Context(ID3D11Device& device) : device_(device) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** object) override {
        if (!object) return E_POINTER;
        *object = nullptr;
        if (riid != __uuidof(IUnknown) && riid != __uuidof(ID3D11DeviceChild) && riid != __uuidof(ID3D11DeviceContext)) {
            Log(LogLevel::kInfo, "a Direct3D 11 context was asked for the unknown interface %08x-%04x-%04x-...", static_cast<unsigned>(riid.Data1), riid.Data2, riid.Data3);
            return E_NOINTERFACE;
        }
        AddRef();
        *object = this;
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override {
        const ULONG before = references_.fetch_add(1);
        if (!before) device_.AddRef();
        return before + 1;
    }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG left = references_.fetch_sub(1) - 1;
        if (!left) device_.Release();  // may delete the device, and this with it
        return left;
    }
    void STDMETHODCALLTYPE GetDevice(ID3D11Device** device) override {
        if (!device) return;
        device_.AddRef();
        *device = &device_;
    }
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID name, UINT* size, void* data) override { return private_.Get(name, size, data); }
    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID name, UINT size, const void* data) override { return private_.Set(name, size, data); }
    HRESULT STDMETHODCALLTYPE SetPrivateDataInterface(REFGUID name, const IUnknown* data) override { return private_.SetInterface(name, data); }

    // These two have nothing to do: nothing was set, and nothing waits to be sent.
    void STDMETHODCALLTYPE ClearState() override {}
    void STDMETHODCALLTYPE Flush() override {}
    D3D11_DEVICE_CONTEXT_TYPE STDMETHODCALLTYPE GetType() override { return D3D11_DEVICE_CONTEXT_IMMEDIATE; }
    UINT STDMETHODCALLTYPE GetContextFlags() override { return 0; }

private:
    ID3D11Device& device_;
    std::atomic<ULONG> references_{0};
    PrivateData private_;
};

// Gives pictures of Direct3D 12 to Direct3D 11 and back.
class On12Part final : public Face<ID3D11On12Device> {
public:
    using Face::Face;
    HRESULT STDMETHODCALLTYPE CreateWrappedResource(IUnknown*, const D3D11_RESOURCE_FLAGS*, D3D12_RESOURCE_STATES, D3D12_RESOURCE_STATES, REFIID, void** result) override {
        return Nothing("ID3D11On12Device::CreateWrappedResource", result);
    }
    // Without resources these mean all of them, and there are none.
    void STDMETHODCALLTYPE ReleaseWrappedResources(ID3D11Resource* const*, UINT count) override {
        if (count) NotImplemented("ID3D11On12Device::ReleaseWrappedResources");
    }
    void STDMETHODCALLTYPE AcquireWrappedResources(ID3D11Resource* const*, UINT count) override {
        if (count) NotImplemented("ID3D11On12Device::AcquireWrappedResources");
    }
};

// Leads to the graphics card.
class DxgiPart final : public Face<IDXGIDevice> {
public:
    DxgiPart(IUnknown& owner, PrivateData& data, ComPtr<IDXGIAdapter> adapter) : Face(owner), private_(data), adapter_(std::move(adapter)) {}
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID name, UINT* size, void* data) override { return private_.Get(name, size, data); }
    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID name, UINT size, const void* data) override { return private_.Set(name, size, data); }
    HRESULT STDMETHODCALLTYPE SetPrivateDataInterface(REFGUID name, const IUnknown* data) override { return private_.SetInterface(name, data); }
    HRESULT STDMETHODCALLTYPE GetParent(REFIID riid, void** parent) override { return adapter_->QueryInterface(riid, parent); }
    HRESULT STDMETHODCALLTYPE GetAdapter(IDXGIAdapter** adapter) override { return adapter ? adapter_->QueryInterface(IID_PPV_ARGS(adapter)) : E_INVALIDARG; }
    HRESULT STDMETHODCALLTYPE CreateSurface(const DXGI_SURFACE_DESC*, UINT, DXGI_USAGE, const DXGI_SHARED_RESOURCE*, IDXGISurface** result) override {
        return Nothing("IDXGIDevice::CreateSurface", result);
    }
    HRESULT STDMETHODCALLTYPE QueryResourceResidency(IUnknown* const*, DXGI_RESIDENCY*, UINT) override { return NotImplemented("IDXGIDevice::QueryResourceResidency"); }
    // From -7 to 7. Metal has no such number, so everything stays at 0.
    HRESULT STDMETHODCALLTYPE SetGPUThreadPriority(INT priority) override {
        return priority < -7 || priority > 7 ? E_INVALIDARG : priority ? NotImplemented("IDXGIDevice::SetGPUThreadPriority") : S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetGPUThreadPriority(INT* priority) override {
        if (!priority) return E_POINTER;
        *priority = 0;
        return S_OK;
    }

private:
    PrivateData& private_;  // the device and this part are one object, so they have the same
    const ComPtr<IDXGIAdapter> adapter_;
};

// Nothing in it changes, apart from the private data, which has a lock. So any thread may call it.
class On12Device final : public On12DeviceGaps<ComObject<ID3D11Device>> {
public:
    On12Device(ComPtr<ID3D12Device> device, std::vector<ComPtr<ID3D12CommandQueue>> queues, ComPtr<IDXGIAdapter> adapter, D3D_FEATURE_LEVEL level, UINT flags)
        : device_(std::move(device)), queues_(std::move(queues)), level_(level), flags_(flags), context_(*this), on12_(*this), dxgi_(*this, private_, std::move(adapter)) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** object) override {
        if (!object) return E_POINTER;
        if (riid == __uuidof(ID3D11On12Device)) *object = static_cast<ID3D11On12Device*>(&on12_);
        else if (riid == __uuidof(IDXGIDevice) || riid == __uuidof(IDXGIObject)) *object = static_cast<IDXGIDevice*>(&dxgi_);
        else return ComObject::QueryInterface(riid, object);
        AddRef();
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID name, UINT* size, void* data) override { return private_.Get(name, size, data); }
    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID name, UINT size, const void* data) override { return private_.Set(name, size, data); }
    HRESULT STDMETHODCALLTYPE SetPrivateDataInterface(REFGUID name, const IUnknown* data) override { return private_.SetInterface(name, data); }
    D3D_FEATURE_LEVEL STDMETHODCALLTYPE GetFeatureLevel() override { return level_; }
    UINT STDMETHODCALLTYPE GetCreationFlags() override { return flags_; }
    HRESULT STDMETHODCALLTYPE GetDeviceRemovedReason() override { return device_->GetDeviceRemovedReason(); }
    void STDMETHODCALLTYPE GetImmediateContext(ID3D11DeviceContext** context) override {
        if (!context) return;
        context_.AddRef();
        *context = &context_;
    }
    // Whether to raise an exception when the driver fails, instead of returning an error.
    HRESULT STDMETHODCALLTYPE SetExceptionMode(UINT flags) override { return flags ? NotImplemented("ID3D11Device::SetExceptionMode") : S_OK; }
    UINT STDMETHODCALLTYPE GetExceptionMode() override { return 0; }
    HRESULT STDMETHODCALLTYPE CheckFeatureSupport(D3D11_FEATURE feature, void* data, UINT size) override {
        if (feature != D3D11_FEATURE_THREADING) return NotImplemented("ID3D11Device::CheckFeatureSupport for anything but threads");
        if (!data || size != sizeof(D3D11_FEATURE_DATA_THREADING)) return E_INVALIDARG;
        *static_cast<D3D11_FEATURE_DATA_THREADING*>(data) = {FALSE, FALSE};
        return S_OK;
    }

private:
    const ComPtr<ID3D12Device> device_;  // both live as long as this, as Direct3D promises
    const std::vector<ComPtr<ID3D12CommandQueue>> queues_;
    const D3D_FEATURE_LEVEL level_;
    const UINT flags_;
    PrivateData private_;
    On12Context context_;
    On12Part on12_;
    DxgiPart dxgi_;
};

HRESULT ReadQueues(IUnknown* const* queues, UINT count, std::vector<ComPtr<ID3D12CommandQueue>>& result) {
    if (count && !queues) return E_INVALIDARG;
    for (UINT i = 0; i < count; ++i) {
        ComPtr<ID3D12CommandQueue> queue;
        if (!queues[i] || FAILED(queues[i]->QueryInterface(IID_PPV_ARGS(&queue)))) return E_INVALIDARG;
        D3D12_COMMAND_QUEUE_DESC desc = {};
        if (queue->GetDesc(&desc); desc.Type != D3D12_COMMAND_LIST_TYPE_DIRECT) return E_INVALIDARG;  // a rule: only queues that can draw
        result.push_back(std::move(queue));
    }
    return S_OK;
}

HRESULT Create(IUnknown* below, UINT flags, const D3D_FEATURE_LEVEL* levels, UINT level_count, IUnknown* const* queues, UINT queue_count, UINT node,
               ID3D11Device** result, ID3D11DeviceContext** context, D3D_FEATURE_LEVEL* chosen) {
    ComPtr<ID3D12Device> device;
    if (!below || FAILED(below->QueryInterface(IID_PPV_ARGS(&device))) || node > 1) return E_INVALIDARG;
    if (flags & D3D11_CREATE_DEVICE_DEBUG) return DXGI_ERROR_SDK_COMPONENT_MISSING;  // Direct3D's answer when its debug layer is not installed
    // Promises of the program, and wishes that do not matter here.
    constexpr UINT kKnown = D3D11_CREATE_DEVICE_SINGLETHREADED | D3D11_CREATE_DEVICE_PREVENT_INTERNAL_THREADING_OPTIMIZATIONS | D3D11_CREATE_DEVICE_BGRA_SUPPORT |
                            D3D11_CREATE_DEVICE_PREVENT_ALTERING_LAYER_SETTINGS_FROM_REGISTRY | D3D11_CREATE_DEVICE_DISABLE_GPU_TIMEOUT;
    if (flags & ~kKnown) return NotImplemented("D3D11On12CreateDevice with flags for video or tools");
    // The first level of the list that the Direct3D 12 device has, too. Without a list, it is that of the device.
    D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
    if (levels && level_count) {
        const auto* found = std::find_if(levels, levels + level_count, [](D3D_FEATURE_LEVEL l) { return l <= D3D_FEATURE_LEVEL_11_0; });
        if (found == levels + level_count) return DXGI_ERROR_UNSUPPORTED;
        level = *found;
    }
    std::vector<ComPtr<ID3D12CommandQueue>> kept;
    if (const HRESULT hr = ReadQueues(queues, queue_count, kept); FAILED(hr)) return hr;
    if (chosen) *chosen = level;
    if (!result && !context) return S_FALSE;  // the program only asks whether it would work

    LUID luid = {};
    device->GetAdapterLuid(&luid);
    ComPtr<IDXGIFactory4> factory;
    ComPtr<IDXGIAdapter> adapter;
    if (const HRESULT hr = CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)); FAILED(hr)) return hr;
    if (const HRESULT hr = factory->EnumAdapterByLuid(luid, IID_PPV_ARGS(&adapter)); FAILED(hr)) return hr;
    ComPtr<ID3D11Device> made;
    made.Attach(new On12Device(std::move(device), std::move(kept), std::move(adapter), level, flags));
    Log(LogLevel::kWarn, "the program made a Direct3D 11 device on Direct3D 12. It can start with that, but not draw with it");
    if (context) made->GetImmediateContext(context);
    if (result) *result = made.Detach();
    return S_OK;
}

}  // namespace
}  // namespace ironveil

// ---- What d3d11.dll exports, apart from what mullion.cpp has ----

extern "C" HRESULT WINAPI D3D11On12CreateDevice(IUnknown* below, UINT flags, const D3D_FEATURE_LEVEL* levels, UINT level_count, IUnknown* const* queues, UINT queue_count,
                                                UINT node, ID3D11Device** device, ID3D11DeviceContext** context, D3D_FEATURE_LEVEL* chosen) {
    if (device) *device = nullptr;
    if (context) *context = nullptr;
    return ironveil::Guard([&] { return ironveil::Create(below, flags, levels, level_count, queues, queue_count, node, device, context, chosen); });
}
