#include "device.h"

#include "command_list.h"
#include "root_signature.h"

namespace ironveil {
namespace {
std::mutex current_mutex;  // protects `current`, because devices can be made and released on any thread
Device* current = nullptr;
}  // namespace

HRESULT Device::Create(REFIID riid, void** result) {
    if (!result) return S_FALSE;  // the program only asks whether it would work, and it would
    *result = nullptr;
    return Guard([&] {
        ComPtr<Device> device;
        {
            // Nothing may be released in here, because the destructor needs this lock too.
            const std::lock_guard lock(current_mutex);
            if (current && current->AddRefUnlessGone()) {
                device.Attach(current);
            } else {
                iv_device_create_params params = {};
                if (const iv_status status = iv_call(IV_DEVICE_CREATE, &params); status != IV_OK) return ToHresult(status);
                BridgeObject handle(params.device);
                Log(LogLevel::kInfo, "Direct3D 12 device on %s", params.name);
                const LUID luid = {static_cast<DWORD>(params.adapter_id), static_cast<LONG>(params.adapter_id >> 32)};
                current = new Device(std::move(handle), luid);
                device.Attach(current);
            }
        }
        if (const HRESULT reason = device->GetDeviceRemovedReason(); FAILED(reason)) return reason;
        return device->QueryInterface(riid, result);
    });
}

Device::~Device() {
    const std::lock_guard lock(current_mutex);
    if (current == this) current = nullptr;
}

HRESULT Device::SetName(LPCWSTR name) { return DeviceChild<ID3D12Pageable>::SetDebugName(private_, name); }

// ---- What works ----

HRESULT Device::CheckFeatureSupport(D3D12_FEATURE feature, void* data, UINT size) {
    if (!data) return E_INVALIDARG;
    switch (feature) {
    case D3D12_FEATURE_FEATURE_LEVELS: {
        auto* levels = static_cast<D3D12_FEATURE_DATA_FEATURE_LEVELS*>(data);
        if (size != sizeof *levels || !levels->NumFeatureLevels || !levels->pFeatureLevelsRequested) return E_INVALIDARG;
        // 11_0 is the lowest level there is, so it is the only one to claim until more of it works.
        for (UINT i = 0; i < levels->NumFeatureLevels; ++i) {
            if (levels->pFeatureLevelsRequested[i] != D3D_FEATURE_LEVEL_11_0) continue;
            levels->MaxSupportedFeatureLevel = D3D_FEATURE_LEVEL_11_0;
            return S_OK;
        }
        return E_INVALIDARG;
    }
    case D3D12_FEATURE_ARCHITECTURE: {
        auto* architecture = static_cast<D3D12_FEATURE_DATA_ARCHITECTURE*>(data);
        if (size != sizeof *architecture || architecture->NodeIndex) return E_INVALIDARG;
        // Apple silicon: the GPU draws in tiles and shares its memory with the CPU.
        architecture->TileBasedRenderer = architecture->UMA = architecture->CacheCoherentUMA = TRUE;
        return S_OK;
    }
    default: {
        char what[64];
        snprintf(what, sizeof what, "CheckFeatureSupport for feature %d", static_cast<int>(feature));
        return NotImplemented(what);
    }
    }
}

HRESULT Device::CreateCommandQueue(const D3D12_COMMAND_QUEUE_DESC* desc, REFIID riid, void** result) {
    if (!desc) return E_INVALIDARG;
    if (desc->Type != D3D12_COMMAND_LIST_TYPE_DIRECT) return NotImplemented("a command queue for compute, copy or video");
    return Guard([&] {
        iv_queue_create_params params = {Handle(), 0};
        if (const iv_status status = iv_call(IV_QUEUE_CREATE, &params); status != IV_OK) return ToHresult(status);
        BridgeObject handle(params.queue);
        D3D12_COMMAND_QUEUE_DESC stored = *desc;
        if (!stored.NodeMask) stored.NodeMask = 1;
        return Hand(new CommandQueue(*this, stored, std::move(handle)), riid, result);
    });
}

HRESULT Device::CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE type, REFIID riid, void** result) {
    if (type != D3D12_COMMAND_LIST_TYPE_DIRECT) return NotImplemented("a command allocator for bundles, compute, copy or video");
    return Guard([&] { return Hand(new CommandAllocator(*this, type), riid, result); });
}

HRESULT Device::CreateCommandList(UINT, D3D12_COMMAND_LIST_TYPE type, ID3D12CommandAllocator* allocator, ID3D12PipelineState* pipeline, REFIID riid, void** result) {
    if (type != D3D12_COMMAND_LIST_TYPE_DIRECT) return NotImplemented("a command list for bundles, compute, copy or video");
    return Guard([&] {
        ComPtr<CommandList> list;
        list.Attach(new CommandList(*this, type));
        if (const HRESULT hr = list->Reset(allocator, pipeline); FAILED(hr)) return hr;  // a new list is recording
        return Hand(list.Detach(), riid, result);
    });
}

HRESULT Device::CreateGraphicsPipelineState(const D3D12_GRAPHICS_PIPELINE_STATE_DESC* desc, REFIID riid, void** result) {
    if (!desc) return E_INVALIDARG;
    return Guard([&] {
        PipelineState* pipeline = nullptr;
        if (const HRESULT hr = PipelineState::Create(*this, *desc, &pipeline); FAILED(hr)) return hr;
        return Hand(pipeline, riid, result);
    });
}

HRESULT Device::CreateRootSignature(UINT, const void* blob, SIZE_T size, REFIID riid, void** result) {
    if (!blob || !size) return E_INVALIDARG;
    return Guard([&] {
        const std::span bytes(static_cast<const uint8_t*>(blob), size);
        if (const HRESULT hr = CheckRootSignature(bytes); FAILED(hr)) return hr;
        return Hand(new RootSignature(*this, {bytes.begin(), bytes.end()}), riid, result);
    });
}

HRESULT Device::CreateDescriptorHeap(const D3D12_DESCRIPTOR_HEAP_DESC* desc, REFIID riid, void** result) {
    if (!desc || !desc->NumDescriptors) return E_INVALIDARG;
    if (desc->Type != D3D12_DESCRIPTOR_HEAP_TYPE_RTV) return NotImplemented("a descriptor heap for anything but render targets");
    if (desc->Flags & D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE) return E_INVALIDARG;  // not allowed for render targets
    return Guard([&] { return Hand(new DescriptorHeap(*this, *desc), riid, result); });
}

UINT Device::GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE type) {
    if (type == D3D12_DESCRIPTOR_HEAP_TYPE_RTV) return sizeof(RenderTargetDescriptor);
    NotImplemented("GetDescriptorHandleIncrementSize for anything but render targets");
    return 0;
}

void Device::CreateRenderTargetView(ID3D12Resource* resource, const D3D12_RENDER_TARGET_VIEW_DESC* desc, D3D12_CPU_DESCRIPTOR_HANDLE target) {
    if (!target.ptr) return;
    auto& descriptor = *reinterpret_cast<RenderTargetDescriptor*>(target.ptr);
    descriptor = {};  // stays empty when the view does not work, and using it is then an error
    const auto* texture = static_cast<Resource*>(resource);
    if (!texture) return;
    const D3D12_RESOURCE_DESC& made = texture->Desc();
    if (!(made.Flags & D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET)) {
        Log(LogLevel::kError, "CreateRenderTargetView for a resource that is not a render target");
        return;
    }
    if (desc && ((desc->Format != DXGI_FORMAT_UNKNOWN && desc->Format != made.Format) || desc->ViewDimension != D3D12_RTV_DIMENSION_TEXTURE2D ||
                 desc->Texture2D.MipSlice || desc->Texture2D.PlaneSlice)) {
        NotImplemented("CreateRenderTargetView with another format or only a part of the texture");
        return;
    }
    descriptor = {texture->Handle(), made.Format, 0};
}

HRESULT Device::CreateCommittedResource(const D3D12_HEAP_PROPERTIES* heap, D3D12_HEAP_FLAGS flags, const D3D12_RESOURCE_DESC* desc,
                                        D3D12_RESOURCE_STATES state, const D3D12_CLEAR_VALUE*, REFIID riid, void** result) {
    if (!heap || !desc || !desc->Width || !desc->Height || !desc->DepthOrArraySize || !desc->SampleDesc.Count) return E_INVALIDARG;
    if (flags != D3D12_HEAP_FLAG_NONE) return NotImplemented("CreateCommittedResource with heap flags");
    return Guard([&] {
        Resource* resource = nullptr;
        HRESULT hr = S_OK;
        if (heap->Type == D3D12_HEAP_TYPE_READBACK) {
            if (desc->Dimension != D3D12_RESOURCE_DIMENSION_BUFFER || desc->Height != 1 || desc->DepthOrArraySize != 1 || desc->MipLevels != 1 ||
                desc->Format != DXGI_FORMAT_UNKNOWN || desc->Layout != D3D12_TEXTURE_LAYOUT_ROW_MAJOR || desc->Flags != D3D12_RESOURCE_FLAG_NONE ||
                state != D3D12_RESOURCE_STATE_COPY_DEST)
                return E_INVALIDARG;
            hr = Resource::CreateReadbackBuffer(*this, *desc, &resource);
        } else if (heap->Type == D3D12_HEAP_TYPE_DEFAULT) {
            if (desc->Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D || desc->DepthOrArraySize != 1 || desc->MipLevels != 1 ||
                desc->SampleDesc.Count != 1 || desc->Flags != D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET || desc->Format != DXGI_FORMAT_R8G8B8A8_UNORM)
                return NotImplemented("a default resource that is not a simple RGBA render target");
            hr = Resource::CreateRenderTarget(*this, *desc, &resource);
        } else {
            return NotImplemented("a resource in an upload or custom heap");
        }
        return FAILED(hr) ? hr : Hand(resource, riid, result);
    });
}

HRESULT Device::CreateFence(UINT64 value, D3D12_FENCE_FLAGS flags, REFIID riid, void** result) {
    if (flags != D3D12_FENCE_FLAG_NONE) return NotImplemented("a shared fence");
    return Guard([&] {
        iv_fence_create_params params = {Handle(), value, 0};
        if (const iv_status status = iv_call(IV_FENCE_CREATE, &params); status != IV_OK) return ToHresult(status);
        BridgeObject handle(params.fence);
        return Hand(new Fence(*this, std::move(handle)), riid, result);
    });
}

HRESULT Device::GetDeviceRemovedReason() {
    iv_device_status_params params = {Handle()};
    return ToHresult(iv_call(IV_DEVICE_STATUS, &params));
}

// ---- What does not work yet ----

HRESULT Device::CreateComputePipelineState(const D3D12_COMPUTE_PIPELINE_STATE_DESC*, REFIID, void**) { return NotImplemented("ID3D12Device::CreateComputePipelineState"); }
void Device::CreateConstantBufferView(const D3D12_CONSTANT_BUFFER_VIEW_DESC*, D3D12_CPU_DESCRIPTOR_HANDLE) { NotImplemented("ID3D12Device::CreateConstantBufferView"); }
void Device::CreateShaderResourceView(ID3D12Resource*, const D3D12_SHADER_RESOURCE_VIEW_DESC*, D3D12_CPU_DESCRIPTOR_HANDLE) { NotImplemented("ID3D12Device::CreateShaderResourceView"); }
void Device::CreateUnorderedAccessView(ID3D12Resource*, ID3D12Resource*, const D3D12_UNORDERED_ACCESS_VIEW_DESC*, D3D12_CPU_DESCRIPTOR_HANDLE) { NotImplemented("ID3D12Device::CreateUnorderedAccessView"); }
void Device::CreateDepthStencilView(ID3D12Resource*, const D3D12_DEPTH_STENCIL_VIEW_DESC*, D3D12_CPU_DESCRIPTOR_HANDLE) { NotImplemented("ID3D12Device::CreateDepthStencilView"); }
void Device::CreateSampler(const D3D12_SAMPLER_DESC*, D3D12_CPU_DESCRIPTOR_HANDLE) { NotImplemented("ID3D12Device::CreateSampler"); }
void Device::CopyDescriptors(UINT, const D3D12_CPU_DESCRIPTOR_HANDLE*, const UINT*, UINT, const D3D12_CPU_DESCRIPTOR_HANDLE*, const UINT*, D3D12_DESCRIPTOR_HEAP_TYPE) { NotImplemented("ID3D12Device::CopyDescriptors"); }
void Device::CopyDescriptorsSimple(UINT, D3D12_CPU_DESCRIPTOR_HANDLE, D3D12_CPU_DESCRIPTOR_HANDLE, D3D12_DESCRIPTOR_HEAP_TYPE) { NotImplemented("ID3D12Device::CopyDescriptorsSimple"); }
D3D12_RESOURCE_ALLOCATION_INFO Device::GetResourceAllocationInfo(UINT, UINT, const D3D12_RESOURCE_DESC*) {
    NotImplemented("ID3D12Device::GetResourceAllocationInfo");
    return {UINT64_MAX, 0};  // Direct3D's own sign for a failure
}
D3D12_HEAP_PROPERTIES Device::GetCustomHeapProperties(UINT, D3D12_HEAP_TYPE) { NotImplemented("ID3D12Device::GetCustomHeapProperties"); return {}; }
HRESULT Device::CreateHeap(const D3D12_HEAP_DESC*, REFIID, void**) { return NotImplemented("ID3D12Device::CreateHeap"); }
HRESULT Device::CreatePlacedResource(ID3D12Heap*, UINT64, const D3D12_RESOURCE_DESC*, D3D12_RESOURCE_STATES, const D3D12_CLEAR_VALUE*, REFIID, void**) { return NotImplemented("ID3D12Device::CreatePlacedResource"); }
HRESULT Device::CreateReservedResource(const D3D12_RESOURCE_DESC*, D3D12_RESOURCE_STATES, const D3D12_CLEAR_VALUE*, REFIID, void**) { return NotImplemented("ID3D12Device::CreateReservedResource"); }
HRESULT Device::CreateSharedHandle(ID3D12DeviceChild*, const SECURITY_ATTRIBUTES*, DWORD, LPCWSTR, HANDLE*) { return NotImplemented("ID3D12Device::CreateSharedHandle"); }
HRESULT Device::OpenSharedHandle(HANDLE, REFIID, void**) { return NotImplemented("ID3D12Device::OpenSharedHandle"); }
HRESULT Device::OpenSharedHandleByName(LPCWSTR, DWORD, HANDLE*) { return NotImplemented("ID3D12Device::OpenSharedHandleByName"); }
HRESULT Device::MakeResident(UINT, ID3D12Pageable* const*) { return NotImplemented("ID3D12Device::MakeResident"); }
HRESULT Device::Evict(UINT, ID3D12Pageable* const*) { return NotImplemented("ID3D12Device::Evict"); }
void Device::GetCopyableFootprints(const D3D12_RESOURCE_DESC*, UINT, UINT, UINT64, D3D12_PLACED_SUBRESOURCE_FOOTPRINT*, UINT*, UINT64*, UINT64* total) {
    NotImplemented("ID3D12Device::GetCopyableFootprints");
    if (total) *total = UINT64_MAX;  // Direct3D's own sign for a failure
}
HRESULT Device::CreateQueryHeap(const D3D12_QUERY_HEAP_DESC*, REFIID, void**) { return NotImplemented("ID3D12Device::CreateQueryHeap"); }
HRESULT Device::SetStablePowerState(BOOL) { return NotImplemented("ID3D12Device::SetStablePowerState"); }
HRESULT Device::CreateCommandSignature(const D3D12_COMMAND_SIGNATURE_DESC*, ID3D12RootSignature*, REFIID, void**) { return NotImplemented("ID3D12Device::CreateCommandSignature"); }
void Device::GetResourceTiling(ID3D12Resource*, UINT*, D3D12_PACKED_MIP_INFO*, D3D12_TILE_SHAPE*, UINT*, UINT, D3D12_SUBRESOURCE_TILING*) { NotImplemented("ID3D12Device::GetResourceTiling"); }

}  // namespace ironveil

// ---- What d3d12.dll exports ----

EXTERN_C HRESULT D3D12CreateDevice(IUnknown* adapter, D3D_FEATURE_LEVEL minimum, REFIID riid, void** device) {
    if (adapter) {
        Microsoft::WRL::ComPtr<IDXGIAdapter> known;
        if (FAILED(adapter->QueryInterface(IID_PPV_ARGS(&known)))) return E_INVALIDARG;
    }
    if (minimum > D3D_FEATURE_LEVEL_11_0) {
        ironveil::Log(ironveil::LogLevel::kWarn, "the program wants feature level 0x%x, but only 11_0 is supported", static_cast<unsigned>(minimum));
        return DXGI_ERROR_UNSUPPORTED;
    }
    return ironveil::Device::Create(riid, device);
}
