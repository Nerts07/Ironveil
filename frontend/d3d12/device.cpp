#include "device.h"

#include "formats.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <span>

#include "command_list.h"
#include "pipeline_library.h"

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
bool HasQueue(D3D12_COMMAND_LIST_TYPE type) { return type == D3D12_COMMAND_LIST_TYPE_DIRECT || type == D3D12_COMMAND_LIST_TYPE_COMPUTE || type == D3D12_COMMAND_LIST_TYPE_COPY; }
bool IsKnown(D3D12_COMMAND_LIST_TYPE type) { return HasQueue(type) || type == D3D12_COMMAND_LIST_TYPE_BUNDLE; }

// Newer features come as structs of answers. In each of these, zeros mean that nothing of it is supported. The size is 0
// for a question that we do not know.
UINT SizeOfAnswers(D3D12_FEATURE feature) {
    switch (feature) {
    case D3D12_FEATURE_D3D12_OPTIONS2: return sizeof(D3D12_FEATURE_DATA_D3D12_OPTIONS2);
    case D3D12_FEATURE_D3D12_OPTIONS3: return sizeof(D3D12_FEATURE_DATA_D3D12_OPTIONS3);
    case D3D12_FEATURE_D3D12_OPTIONS4: return sizeof(D3D12_FEATURE_DATA_D3D12_OPTIONS4);
    case D3D12_FEATURE_D3D12_OPTIONS5: return sizeof(D3D12_FEATURE_DATA_D3D12_OPTIONS5);
    case D3D12_FEATURE_D3D12_OPTIONS6: return sizeof(D3D12_FEATURE_DATA_D3D12_OPTIONS6);
    case D3D12_FEATURE_D3D12_OPTIONS7: return sizeof(D3D12_FEATURE_DATA_D3D12_OPTIONS7);
    case D3D12_FEATURE_D3D12_OPTIONS8: return sizeof(D3D12_FEATURE_DATA_D3D12_OPTIONS8);
    case D3D12_FEATURE_D3D12_OPTIONS9: return sizeof(D3D12_FEATURE_DATA_D3D12_OPTIONS9);
    case D3D12_FEATURE_D3D12_OPTIONS10: return sizeof(D3D12_FEATURE_DATA_D3D12_OPTIONS10);
    case D3D12_FEATURE_D3D12_OPTIONS11: return sizeof(D3D12_FEATURE_DATA_D3D12_OPTIONS11);
    case D3D12_FEATURE_D3D12_OPTIONS12: return sizeof(D3D12_FEATURE_DATA_D3D12_OPTIONS12);
    case D3D12_FEATURE_D3D12_OPTIONS13: return sizeof(D3D12_FEATURE_DATA_D3D12_OPTIONS13);
    case D3D12_FEATURE_D3D12_OPTIONS14: return sizeof(D3D12_FEATURE_DATA_D3D12_OPTIONS14);
    case D3D12_FEATURE_D3D12_OPTIONS15: return sizeof(D3D12_FEATURE_DATA_D3D12_OPTIONS15);
    case D3D12_FEATURE_D3D12_OPTIONS16: return sizeof(D3D12_FEATURE_DATA_D3D12_OPTIONS16);
    case D3D12_FEATURE_D3D12_OPTIONS17: return sizeof(D3D12_FEATURE_DATA_D3D12_OPTIONS17);
    case D3D12_FEATURE_D3D12_OPTIONS18: return sizeof(D3D12_FEATURE_DATA_D3D12_OPTIONS18);
    case D3D12_FEATURE_D3D12_TIGHT_ALIGNMENT: return sizeof(D3D12_FEATURE_DATA_TIGHT_ALIGNMENT);
    // Not 19 and 21: these also have limits and versions, where a zero would be wrong.
    default: return 0;
    }
}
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
    case D3D12_FEATURE_SHADER_MODEL: {
        auto* model = static_cast<D3D12_FEATURE_DATA_SHADER_MODEL*>(data);
        if (size != sizeof *model || model->HighestShaderModel < D3D_SHADER_MODEL_5_1) return E_INVALIDARG;
        model->HighestShaderModel = std::min(model->HighestShaderModel, D3D_SHADER_MODEL_6_0);
        return S_OK;
    }
    case D3D12_FEATURE_FORMAT_SUPPORT: {
        auto* support = static_cast<D3D12_FEATURE_DATA_FORMAT_SUPPORT*>(data);
        if (size != sizeof *support) return E_INVALIDARG;
        const Format format = FormatOf(support->Format);
        const bool typed = !format.Can(kNoType), whole = format.Can(kTexture) && typed && !format.Can(kSmooth), depth = DepthOf(support->Format).draw == support->Format && format.size;
        UINT first = 0, second = 0;
        const auto can = [&](FormatUse use, UINT what) { if (format.Can(use)) first |= what; };
        can(kTexture, D3D12_FORMAT_SUPPORT1_TEXTURE2D | D3D12_FORMAT_SUPPORT1_TEXTURE3D | D3D12_FORMAT_SUPPORT1_TEXTURECUBE | D3D12_FORMAT_SUPPORT1_MIP | (format.block == 1 ? D3D12_FORMAT_SUPPORT1_TEXTURE1D : 0));
        if (typed) can(kTexture, D3D12_FORMAT_SUPPORT1_SHADER_LOAD | (whole ? 0 : D3D12_FORMAT_SUPPORT1_SHADER_SAMPLE));
        if (typed) can(kTarget, D3D12_FORMAT_SUPPORT1_RENDER_TARGET | D3D12_FORMAT_SUPPORT1_MULTISAMPLE_RENDERTARGET | D3D12_FORMAT_SUPPORT1_MULTISAMPLE_LOAD);
        can(kBlend, D3D12_FORMAT_SUPPORT1_BLENDABLE | D3D12_FORMAT_SUPPORT1_MULTISAMPLE_RESOLVE);
        can(kDepth, D3D12_FORMAT_SUPPORT1_TEXTURE2D | D3D12_FORMAT_SUPPORT1_TEXTURECUBE | D3D12_FORMAT_SUPPORT1_MIP);
        if (depth) first |= D3D12_FORMAT_SUPPORT1_DEPTH_STENCIL | D3D12_FORMAT_SUPPORT1_MULTISAMPLE_RENDERTARGET;
        // The formats that shaders see a depth buffer in.
        for (const DXGI_FORMAT made : {DXGI_FORMAT_R32_TYPELESS, DXGI_FORMAT_R16_TYPELESS, DXGI_FORMAT_R24G8_TYPELESS, DXGI_FORMAT_R32G8X24_TYPELESS})
            if (DepthOf(made).read == support->Format) first |= D3D12_FORMAT_SUPPORT1_TEXTURE2D | D3D12_FORMAT_SUPPORT1_TEXTURECUBE | D3D12_FORMAT_SUPPORT1_MIP | D3D12_FORMAT_SUPPORT1_SHADER_LOAD | D3D12_FORMAT_SUPPORT1_SHADER_SAMPLE | D3D12_FORMAT_SUPPORT1_SHADER_SAMPLE_COMPARISON | D3D12_FORMAT_SUPPORT1_MULTISAMPLE_LOAD;
        for (const DXGI_FORMAT shown : {DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_FORMAT_R10G10B10A2_UNORM, DXGI_FORMAT_R16G16B16A16_FLOAT})
            if (support->Format == shown) first |= D3D12_FORMAT_SUPPORT1_DISPLAY;
        can(kValues, D3D12_FORMAT_SUPPORT1_BUFFER);
        can(kVertex, D3D12_FORMAT_SUPPORT1_IA_VERTEX_BUFFER);
        if (typed) can(kWrite, D3D12_FORMAT_SUPPORT1_TYPED_UNORDERED_ACCESS_VIEW);
        if (typed && format.Can(kWrite)) second |= D3D12_FORMAT_SUPPORT2_UAV_TYPED_STORE;
        support->Support1 = static_cast<D3D12_FORMAT_SUPPORT1>(first);
        support->Support2 = static_cast<D3D12_FORMAT_SUPPORT2>(second);
        return S_OK;
    }
    case D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS: {
        auto* levels = static_cast<D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS*>(data);
        if (size != sizeof *levels || !levels->SampleCount) return E_INVALIDARG;
        const Format format = FormatOf(levels->Format);
        // Programs also ask about a format without a type, when they make a texture that way. Its views then draw.
        const bool drawn = format.Can(kTarget) || (format.Can(kDepth) && DepthOf(levels->Format).draw != DXGI_FORMAT_UNKNOWN);
        levels->NumQualityLevels = drawn && (levels->SampleCount == 1 || levels->SampleCount == 2 || levels->SampleCount == 4) ? 1 : 0;  // what Apple's GPUs have
        return S_OK;
    }
    case D3D12_FEATURE_SHADER_CACHE: {
        auto* cache = static_cast<D3D12_FEATURE_DATA_SHADER_CACHE*>(data);
        if (size != sizeof *cache) return E_INVALIDARG;
        cache->SupportFlags = D3D12_SHADER_CACHE_SUPPORT_SINGLE_PSO | D3D12_SHADER_CACHE_SUPPORT_LIBRARY;  // GetCachedBlob and pipeline libraries
        return S_OK;
    }
    case D3D12_FEATURE_D3D12_OPTIONS: {
        auto* options = static_cast<D3D12_FEATURE_DATA_D3D12_OPTIONS*>(data);
        if (size != sizeof *options) return E_INVALIDARG;
        *options = {};  // not supported, apart from:
        options->ResourceBindingTier = D3D12_RESOURCE_BINDING_TIER_2;  // all views of a heap. An M2 takes 1024 different samplers, and not 2048
        options->ResourceHeapTier = D3D12_RESOURCE_HEAP_TIER_2;        // buffers, textures and targets can share a heap
        options->MaxGPUVirtualAddressBitsPerResource = 31;             // 2 GB for one resource
        return S_OK;
    }
    case D3D12_FEATURE_D3D12_OPTIONS1: {
        auto* options = static_cast<D3D12_FEATURE_DATA_D3D12_OPTIONS1*>(data);
        if (size != sizeof *options) return E_INVALIDARG;
        *options = {};
        options->WaveOps = TRUE;
        // Apple's GPUs always run 32 threads together. Metal does not say how many in all, so this is the least.
        options->WaveLaneCountMin = options->WaveLaneCountMax = options->TotalLaneCount = 32;
        return S_OK;
    }
    default: {
        if (const UINT known = SizeOfAnswers(feature)) {
            if (size != known) return E_INVALIDARG;
            memset(data, 0, size);
            return S_OK;
        }
        char what[64];
        snprintf(what, sizeof what, "CheckFeatureSupport for feature %d", static_cast<int>(feature));
        return NotImplemented(what);
    }
    }
}

HRESULT Device::CreateCommandQueue(const D3D12_COMMAND_QUEUE_DESC* desc, REFIID riid, void** result) {
    if (!desc) return E_INVALIDARG;
    if (!HasQueue(desc->Type)) return NotImplemented("a command queue for video");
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
    if (!IsKnown(type)) return NotImplemented("a command allocator for video");
    return Guard([&] { return Hand(new CommandAllocator(*this, type), riid, result); });
}

HRESULT Device::CreateCommandList(UINT, D3D12_COMMAND_LIST_TYPE type, ID3D12CommandAllocator* allocator, ID3D12PipelineState* pipeline, REFIID riid, void** result) {
    if (!IsKnown(type)) return NotImplemented("a command list for video");
    return Guard([&] {
        ComPtr<CommandList> list;
        list.Attach(new CommandList(*this, type));
        if (const HRESULT hr = list->Reset(allocator, pipeline); FAILED(hr)) return hr;  // a new list is recording
        return Hand(list.Detach(), riid, result);
    });
}

HRESULT Device::CreateCommandList1(UINT, D3D12_COMMAND_LIST_TYPE type, D3D12_COMMAND_LIST_FLAGS flags, REFIID riid, void** result) {
    if (flags != D3D12_COMMAND_LIST_FLAG_NONE) return E_INVALIDARG;  // there are none
    if (!IsKnown(type)) return NotImplemented("a command list for video");
    return Guard([&] { return Hand(new CommandList(*this, type), riid, result); });  // closed, until Reset gives it an allocator
}

namespace {
// The program can give what GetCachedBlob has given it for the same pipeline. Then this is faster.
template <typename Desc>
HRESULT MakePipeline(Device& device, const Desc& desc, REFIID riid, void** result) {
    return Guard([&] {
        PipelineState::Plan plan;
        if (const HRESULT hr = PipelineState::Check(desc, plan); FAILED(hr)) return hr;
        const std::span saved(static_cast<const uint8_t*>(plan.cached.pCachedBlob), plan.cached.pCachedBlob ? plan.cached.CachedBlobSizeInBytes : 0);
        PipelineState* pipeline = nullptr;
        if (const HRESULT hr = PipelineState::Make(device, plan, saved, &pipeline); FAILED(hr)) return hr;
        return Hand(pipeline, riid, result);
    });
}
}  // namespace

HRESULT Device::CreateGraphicsPipelineState(const D3D12_GRAPHICS_PIPELINE_STATE_DESC* desc, REFIID riid, void** result) {
    if (!desc) return E_INVALIDARG;
    return MakePipeline(*this, *desc, riid, result);
}

HRESULT Device::CreateComputePipelineState(const D3D12_COMPUTE_PIPELINE_STATE_DESC* desc, REFIID riid, void** result) {
    if (!desc) return E_INVALIDARG;
    return MakePipeline(*this, *desc, riid, result);
}

HRESULT Device::CreatePipelineState(const D3D12_PIPELINE_STATE_STREAM_DESC* desc, REFIID riid, void** result) {
    if (!desc) return E_INVALIDARG;
    return MakePipeline(*this, *desc, riid, result);
}

HRESULT Device::CreatePipelineLibrary(const void* blob, SIZE_T size, REFIID riid, void** result) {
    return Guard([&] {
        PipelineLibrary* library = nullptr;
        if (const HRESULT hr = PipelineLibrary::Create(*this, blob, size, &library); FAILED(hr)) return hr;
        return Hand(library, riid, result);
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
    if (!heap || !desc) return E_INVALIDARG;
    if (flags != D3D12_HEAP_FLAG_NONE) return NotImplemented("CreateCommittedResource with heap flags");
    if (const HRESULT hr = CheckMemory(*heap); FAILED(hr)) return hr;
    return Guard([&] {
        Resource* resource = nullptr;
        const HRESULT hr = Resource::Create(*this, *desc, {*heap}, state, clear != nullptr, &resource);
        return FAILED(hr) ? hr : Hand(resource, riid, result);
    });
}

HRESULT Device::CreateHeap(const D3D12_HEAP_DESC* desc, REFIID riid, void** result) {
    if (!desc) return E_INVALIDARG;
    return Guard([&] {
        Heap* heap = nullptr;
        if (const HRESULT hr = Heap::Create(*this, *desc, &heap); FAILED(hr)) return hr;
        return Hand(heap, riid, result);
    });
}

HRESULT Device::CreatePlacedResource(ID3D12Heap* heap, UINT64 offset, const D3D12_RESOURCE_DESC* desc, D3D12_RESOURCE_STATES state, const D3D12_CLEAR_VALUE* clear, REFIID riid, void** result) {
    auto* place = static_cast<Heap*>(heap);
    if (!place || !desc) return E_INVALIDARG;
    return Guard([&] {
        Resource* resource = nullptr;
        const HRESULT hr = Resource::Create(*this, *desc, {place->Desc().Properties, place, offset}, state, clear != nullptr, &resource);
        return FAILED(hr) ? hr : Hand(resource, riid, result);
    });
}

// For several resources: the size of a heap in which they lie one after another.
D3D12_RESOURCE_ALLOCATION_INFO Device::AllocationInfo(UINT count, const D3D12_RESOURCE_DESC* descs) {
    constexpr D3D12_RESOURCE_ALLOCATION_INFO kFailed = {UINT64_MAX, D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT};  // Direct3D's own sign for it
    if (!count || !descs) return kFailed;
    D3D12_RESOURCE_ALLOCATION_INFO all = {0, 1};
    const HRESULT hr = Guard([&] {
        for (UINT i = 0; i < count; ++i) {
            UINT64 size = 0, alignment = 0;
            if (const HRESULT measured = Resource::Measure(*this, descs[i], size, alignment); FAILED(measured)) return measured;
            all.SizeInBytes = (all.SizeInBytes + alignment - 1) / alignment * alignment + size;
            all.Alignment = std::max(all.Alignment, alignment);
        }
        return S_OK;
    });
    return SUCCEEDED(hr) ? all : kFailed;
}

// ---- Residency: whether objects are kept ready for the GPU, or may be moved away when memory is short ----

HRESULT Device::SetResident(UINT count, ID3D12Pageable* const* objects, bool resident) {
    if (!count || !objects) return E_INVALIDARG;
    return Guard([&] {
        std::vector<iv_object> handles;
        for (UINT i = 0; i < count; ++i) {
            if (!objects[i]) return E_INVALIDARG;
            ComPtr<ID3D12Resource> resource;
            ComPtr<ID3D12Heap> heap;
            ComPtr<ID3D12DescriptorHeap> descriptors;
            ComPtr<ID3D12QueryHeap> queries;
            iv_object handle = 0;
            if (SUCCEEDED(objects[i]->QueryInterface(IID_PPV_ARGS(&resource)))) handle = static_cast<Resource*>(resource.Get())->Handle();
            else if (SUCCEEDED(objects[i]->QueryInterface(IID_PPV_ARGS(&heap)))) handle = static_cast<Heap*>(heap.Get())->Handle();
            else if (SUCCEEDED(objects[i]->QueryInterface(IID_PPV_ARGS(&descriptors)))) handle = static_cast<DescriptorHeap*>(descriptors.Get())->Handle();
            else if (SUCCEEDED(objects[i]->QueryInterface(IID_PPV_ARGS(&queries)))) handle = static_cast<QueryHeap*>(queries.Get())->Handle();
            if (handle) handles.push_back(handle);  // all others are always there
        }
        if (handles.empty()) return S_OK;
        iv_set_resident_params params = {Handle(), ToAddress(handles.data()), static_cast<uint32_t>(handles.size()), resident};
        return ToHresult(iv_call(IV_SET_RESIDENT, &params));
    });
}
HRESULT Device::MakeResident(UINT count, ID3D12Pageable* const* objects) { return SetResident(count, objects, true); }
HRESULT Device::Evict(UINT count, ID3D12Pageable* const* objects) { return SetResident(count, objects, false); }

HRESULT Device::EnqueueMakeResident(D3D12_RESIDENCY_FLAGS flags, UINT count, ID3D12Pageable* const* objects, ID3D12Fence* fence, UINT64 value) {
    // The flag asks to fail rather than to go over the budget. We never go beyond what Metal gives.
    if ((flags & ~D3D12_RESIDENCY_FLAG_DENY_OVERBUDGET) || !fence) return E_INVALIDARG;
    const HRESULT hr = SetResident(count, objects, true);
    return FAILED(hr) ? hr : fence->Signal(value);
}

HRESULT Device::CreateFence(UINT64 value, D3D12_FENCE_FLAGS flags, REFIID riid, void** result) {
    // SHARED only allows to share it with other programs later. CreateSharedHandle then says that this is missing.
    if (flags & ~D3D12_FENCE_FLAG_SHARED) return NotImplemented("a fence for several GPUs");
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

// The three kinds of memory, described as a custom one. These are Direct3D's answers for a computer whose CPU and GPU share
// their memory and see each other's changes, which CheckFeatureSupport says of us.
D3D12_HEAP_PROPERTIES Device::CustomHeap(D3D12_HEAP_TYPE type) {
    if (type != D3D12_HEAP_TYPE_DEFAULT && type != D3D12_HEAP_TYPE_UPLOAD && type != D3D12_HEAP_TYPE_READBACK) {
        Log(LogLevel::kError, "GetCustomHeapProperties for something that is not one of the three normal types");
        return {};
    }
    return {D3D12_HEAP_TYPE_CUSTOM, type == D3D12_HEAP_TYPE_DEFAULT ? D3D12_CPU_PAGE_PROPERTY_NOT_AVAILABLE : D3D12_CPU_PAGE_PROPERTY_WRITE_BACK, D3D12_MEMORY_POOL_L0, 1, 1};
}

// ---- What does not work yet ----

HRESULT Device::CreateReservedResource(const D3D12_RESOURCE_DESC*, D3D12_RESOURCE_STATES, const D3D12_CLEAR_VALUE*, REFIID, void**) { return NotImplemented("ID3D12Device::CreateReservedResource"); }
HRESULT Device::CreateSharedHandle(ID3D12DeviceChild*, const SECURITY_ATTRIBUTES*, DWORD, LPCWSTR, HANDLE*) { return NotImplemented("ID3D12Device::CreateSharedHandle"); }
HRESULT Device::OpenSharedHandle(HANDLE, REFIID, void**) { return NotImplemented("ID3D12Device::OpenSharedHandle"); }
HRESULT Device::OpenSharedHandleByName(LPCWSTR, DWORD, HANDLE*) { return NotImplemented("ID3D12Device::OpenSharedHandleByName"); }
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
