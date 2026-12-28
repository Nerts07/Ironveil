#include "device.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <span>

#include "command_list.h"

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

bool Device::Exists() {
    const std::lock_guard lock(current_mutex);
    return current != nullptr;
}

Device::~Device() {
    const std::lock_guard lock(current_mutex);
    if (current == this) current = nullptr;
}

HRESULT Device::SetName(LPCWSTR name) { return DeviceChild<ID3D12Pageable>::SetDebugName(private_, name); }

namespace {
bool DrawsOrComputes(D3D12_COMMAND_LIST_TYPE type) { return type == D3D12_COMMAND_LIST_TYPE_DIRECT || type == D3D12_COMMAND_LIST_TYPE_COMPUTE; }
bool IsKnown(D3D12_COMMAND_LIST_TYPE type) { return DrawsOrComputes(type) || type == D3D12_COMMAND_LIST_TYPE_BUNDLE; }
}  // namespace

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
    case D3D12_FEATURE_ROOT_SIGNATURE: {
        auto* root = static_cast<D3D12_FEATURE_DATA_ROOT_SIGNATURE*>(data);
        if (size != sizeof *root || root->HighestVersion < D3D_ROOT_SIGNATURE_VERSION_1_0) return E_INVALIDARG;
        root->HighestVersion = std::min(root->HighestVersion, D3D_ROOT_SIGNATURE_VERSION_1_1);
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
    if (!DrawsOrComputes(desc->Type)) return NotImplemented("a command queue for copies or video");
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
    if (!IsKnown(type)) return NotImplemented("a command allocator for copies or video");
    return Guard([&] { return Hand(new CommandAllocator(*this, type), riid, result); });
}

HRESULT Device::CreateCommandList(UINT, D3D12_COMMAND_LIST_TYPE type, ID3D12CommandAllocator* allocator, ID3D12PipelineState* pipeline, REFIID riid, void** result) {
    if (!IsKnown(type)) return NotImplemented("a command list for copies or video");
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

HRESULT Device::CreateComputePipelineState(const D3D12_COMPUTE_PIPELINE_STATE_DESC* desc, REFIID riid, void** result) {
    if (!desc) return E_INVALIDARG;
    return Guard([&] {
        PipelineState* pipeline = nullptr;
        if (const HRESULT hr = PipelineState::CreateCompute(*this, *desc, &pipeline); FAILED(hr)) return hr;
        return Hand(pipeline, riid, result);
    });
}

HRESULT Device::CreateCommandSignature(const D3D12_COMMAND_SIGNATURE_DESC* desc, ID3D12RootSignature* root, REFIID riid, void** result) {
    if (!desc) return E_INVALIDARG;
    return Guard([&] {
        CommandSignature* signature = nullptr;
        if (const HRESULT hr = CommandSignature::Create(*this, *desc, static_cast<RootSignature*>(root), &signature); FAILED(hr)) return hr;
        return Hand(signature, riid, result);
    });
}

HRESULT Device::CreateQueryHeap(const D3D12_QUERY_HEAP_DESC* desc, REFIID riid, void** result) {
    if (!desc || !desc->Count) return E_INVALIDARG;
    if (desc->Type != D3D12_QUERY_HEAP_TYPE_OCCLUSION && desc->Type != D3D12_QUERY_HEAP_TYPE_TIMESTAMP) return NotImplemented("a query heap for statistics, copy queues or video");
    return Guard([&] {
        iv_query_heap_create_params params = {Handle(), desc->Type == D3D12_QUERY_HEAP_TYPE_TIMESTAMP ? uint32_t{IV_QUERY_TIME} : uint32_t{IV_QUERY_PIXELS}, desc->Count, 0};
        if (const iv_status status = iv_call(IV_QUERY_HEAP_CREATE, &params); status != IV_OK) return ToHresult(status);
        BridgeObject handle(params.heap);
        return Hand(new QueryHeap(*this, *desc, std::move(handle)), riid, result);
    });
}

HRESULT Device::CreateRootSignature(UINT, const void* blob, SIZE_T size, REFIID riid, void** result) {
    if (!blob || !size) return E_INVALIDARG;
    return Guard([&] {
        const std::span bytes(static_cast<const uint8_t*>(blob), size);
        RootSignature* root = nullptr;
        if (const HRESULT hr = RootSignature::Create(*this, {bytes.begin(), bytes.end()}, &root); FAILED(hr)) return hr;
        return Hand(root, riid, result);
    });
}

HRESULT Device::CreateCommittedResource(const D3D12_HEAP_PROPERTIES* heap, D3D12_HEAP_FLAGS flags, const D3D12_RESOURCE_DESC* desc,
                                        D3D12_RESOURCE_STATES state, const D3D12_CLEAR_VALUE* clear, REFIID riid, void** result) {
    if (!heap || !desc || !desc->Width || !desc->Height || !desc->DepthOrArraySize || !desc->SampleDesc.Count) return E_INVALIDARG;
    if (flags != D3D12_HEAP_FLAG_NONE) return NotImplemented("CreateCommittedResource with heap flags");
    if (heap->Type != D3D12_HEAP_TYPE_DEFAULT && heap->Type != D3D12_HEAP_TYPE_UPLOAD && heap->Type != D3D12_HEAP_TYPE_READBACK) return NotImplemented("a resource in a custom heap");
    return Guard([&] {
        Resource* resource = nullptr;
        HRESULT hr = S_OK;
        if (desc->Dimension == D3D12_RESOURCE_DIMENSION_BUFFER) hr = Resource::CreateBuffer(*this, *desc, heap->Type, state, clear != nullptr, &resource);
        else if (heap->Type != D3D12_HEAP_TYPE_DEFAULT) hr = E_INVALIDARG;  // textures cannot be in memory that the CPU maps
        else hr = Resource::CreateTexture(*this, *desc, &resource);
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

void Device::GetCopyableFootprints(const D3D12_RESOURCE_DESC* desc, UINT first, UINT count, UINT64 offset, D3D12_PLACED_SUBRESOURCE_FOOTPRINT* layouts, UINT* rows,
                                   UINT64* row_sizes, UINT64* total) {
    const UINT64 size = desc ? GetFootprints(*desc, first, count, offset, layouts, rows, row_sizes) : UINT64_MAX;
    if (total) *total = size;
    if (size != UINT64_MAX) return;
    // Direct3D's own sign for a failure: every bit is set.
    if (layouts) memset(layouts, 0xff, count * sizeof *layouts);
    if (rows) memset(rows, 0xff, count * sizeof *rows);
    if (row_sizes) memset(row_sizes, 0xff, count * sizeof *row_sizes);
}

HRESULT Device::GetDeviceRemovedReason() {
    iv_device_status_params params = {Handle()};
    return ToHresult(iv_call(IV_DEVICE_STATUS, &params));
}

// ---- What does not work yet ----

D3D12_RESOURCE_ALLOCATION_INFO Device::AllocationInfo() {
    NotImplemented("ID3D12Device::GetResourceAllocationInfo");
    return {UINT64_MAX, 0};  // Direct3D's own sign for a failure
}
D3D12_HEAP_PROPERTIES Device::CustomHeap() { NotImplemented("ID3D12Device::GetCustomHeapProperties"); return {}; }
HRESULT Device::CreateHeap(const D3D12_HEAP_DESC*, REFIID, void**) { return NotImplemented("ID3D12Device::CreateHeap"); }
HRESULT Device::CreatePlacedResource(ID3D12Heap*, UINT64, const D3D12_RESOURCE_DESC*, D3D12_RESOURCE_STATES, const D3D12_CLEAR_VALUE*, REFIID, void**) { return NotImplemented("ID3D12Device::CreatePlacedResource"); }
HRESULT Device::CreateReservedResource(const D3D12_RESOURCE_DESC*, D3D12_RESOURCE_STATES, const D3D12_CLEAR_VALUE*, REFIID, void**) { return NotImplemented("ID3D12Device::CreateReservedResource"); }
HRESULT Device::CreateSharedHandle(ID3D12DeviceChild*, const SECURITY_ATTRIBUTES*, DWORD, LPCWSTR, HANDLE*) { return NotImplemented("ID3D12Device::CreateSharedHandle"); }
HRESULT Device::OpenSharedHandle(HANDLE, REFIID, void**) { return NotImplemented("ID3D12Device::OpenSharedHandle"); }
HRESULT Device::OpenSharedHandleByName(LPCWSTR, DWORD, HANDLE*) { return NotImplemented("ID3D12Device::OpenSharedHandleByName"); }
HRESULT Device::MakeResident(UINT, ID3D12Pageable* const*) { return NotImplemented("ID3D12Device::MakeResident"); }
HRESULT Device::Evict(UINT, ID3D12Pageable* const*) { return NotImplemented("ID3D12Device::Evict"); }
HRESULT Device::SetStablePowerState(BOOL) { return NotImplemented("ID3D12Device::SetStablePowerState"); }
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
