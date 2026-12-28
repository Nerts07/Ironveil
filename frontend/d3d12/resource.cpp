// Buffers and textures: how they are made, and how their data is laid out for copies.
#include <algorithm>
#include <bit>
#include <mutex>

#include "formats.h"
#include "objects.h"

namespace ironveil {
namespace {

UINT64 AlignUp(UINT64 value, UINT64 alignment) { return (value + alignment - 1) / alignment * alignment; }

// All levels down to a single pixel.
UINT16 FullChain(const D3D12_RESOURCE_DESC& desc) { return static_cast<UINT16>(std::bit_width(std::max({desc.Width, UINT64{desc.Height}, UINT64{desc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE3D ? desc.DepthOrArraySize : UINT16{1}}}))); }

}  // namespace

// ---- Heaps ----

HRESULT CheckMemory(const D3D12_HEAP_PROPERTIES& memory) {
    switch (memory.Type) {
    case D3D12_HEAP_TYPE_DEFAULT:
    case D3D12_HEAP_TYPE_UPLOAD:
    case D3D12_HEAP_TYPE_READBACK: return S_OK;
    case D3D12_HEAP_TYPE_CUSTOM: {
        const D3D12_CPU_PAGE_PROPERTY cpu = memory.CPUPageProperty;
        const bool known = cpu == D3D12_CPU_PAGE_PROPERTY_NOT_AVAILABLE || cpu == D3D12_CPU_PAGE_PROPERTY_WRITE_COMBINE || cpu == D3D12_CPU_PAGE_PROPERTY_WRITE_BACK;
        return known && memory.MemoryPoolPreference == D3D12_MEMORY_POOL_L0 ? S_OK : E_INVALIDARG;  // L1 is only for graphics cards
    }
    default: return NotImplemented("a heap of another type");
    }
}

bool CpuCanUse(const D3D12_HEAP_PROPERTIES& memory) {
    return memory.Type == D3D12_HEAP_TYPE_CUSTOM ? memory.CPUPageProperty != D3D12_CPU_PAGE_PROPERTY_NOT_AVAILABLE : memory.Type != D3D12_HEAP_TYPE_DEFAULT;
}

HRESULT Heap::Create(Device& device, const D3D12_HEAP_DESC& wish, Heap** result) {
    D3D12_HEAP_DESC desc = wish;
    if (const HRESULT hr = CheckMemory(desc.Properties); FAILED(hr)) return hr;
    if (!desc.Alignment) desc.Alignment = D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT;
    if (!desc.SizeInBytes || (desc.Alignment != D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT && desc.Alignment != D3D12_DEFAULT_MSAA_RESOURCE_PLACEMENT_ALIGNMENT)) return E_INVALIDARG;
    // These say what will not be in the heap. The last one only says that the program does not need zeros.
    constexpr auto kKnown = D3D12_HEAP_FLAG_DENY_BUFFERS | D3D12_HEAP_FLAG_DENY_RT_DS_TEXTURES | D3D12_HEAP_FLAG_DENY_NON_RT_DS_TEXTURES | D3D12_HEAP_FLAG_CREATE_NOT_ZEROED;
    if (desc.Flags & ~kKnown) return NotImplemented("a heap for shared or special use");
    iv_heap_create_params params = {device.Handle(), desc.SizeInBytes, CpuCanUse(desc.Properties) ? uint32_t{IV_MEMORY_SHARED} : uint32_t{IV_MEMORY_GPU}, 0, 0};
    if (const iv_status status = iv_call(IV_HEAP_CREATE, &params); status != IV_OK) return ToHresult(status);
    BridgeObject handle(params.heap);
    *result = new Heap(device, desc, std::move(handle));
    return S_OK;
}

// ---- Buffers and textures ----

HRESULT Resource::Create(Device& device, const D3D12_RESOURCE_DESC& desc, const Place& place, D3D12_RESOURCE_STATES state, bool has_clear, Resource** result) {
    const bool buffer = desc.Dimension == D3D12_RESOURCE_DIMENSION_BUFFER;
    if (!desc.Width || !desc.Height || !desc.DepthOrArraySize || !desc.SampleDesc.Count) return E_INVALIDARG;
    if (!buffer && CpuCanUse(place.memory))  // textures cannot be in memory for uploads. Direct3D allows it in a custom heap
        return place.memory.Type == D3D12_HEAP_TYPE_CUSTOM ? NotImplemented("a texture in memory that the CPU can use") : E_INVALIDARG;
    if (place.heap) {
        const D3D12_HEAP_FLAGS flags = place.heap->Desc().Flags;
        const bool target = desc.Flags & (D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET | D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL);
        if (flags & (buffer ? D3D12_HEAP_FLAG_DENY_BUFFERS : target ? D3D12_HEAP_FLAG_DENY_RT_DS_TEXTURES : D3D12_HEAP_FLAG_DENY_NON_RT_DS_TEXTURES)) return E_INVALIDARG;
    }
    if (place.heap || desc.Alignment) {
        UINT64 size = 0, alignment = 0;
        if (const HRESULT hr = Measure(device, desc, size, alignment); FAILED(hr)) return hr;
        if (desc.Alignment && desc.Alignment != alignment) return E_INVALIDARG;  // the program asked for less than it needs
        const UINT64 room = place.heap ? place.heap->Desc().SizeInBytes : UINT64_MAX;
        if (place.offset % alignment || place.offset > room || size > room - place.offset) return E_INVALIDARG;
    }
    return buffer ? CreateBuffer(device, desc, place, state, has_clear, result) : CreateTexture(device, desc, place, result);
}

HRESULT Resource::CreateBuffer(Device& device, const D3D12_RESOURCE_DESC& desc, const Place& place, D3D12_RESOURCE_STATES state, bool has_clear, Resource** result) {
    if (desc.Height != 1 || desc.DepthOrArraySize != 1 || desc.MipLevels != 1 || desc.SampleDesc.Count != 1 || desc.Format != DXGI_FORMAT_UNKNOWN ||
        desc.Layout != D3D12_TEXTURE_LAYOUT_ROW_MAJOR || has_clear)
        return E_INVALIDARG;
    const D3D12_HEAP_TYPE type = place.memory.Type;
    if ((type == D3D12_HEAP_TYPE_UPLOAD && state != D3D12_RESOURCE_STATE_GENERIC_READ) || (type == D3D12_HEAP_TYPE_READBACK && state != D3D12_RESOURCE_STATE_COPY_DEST))
        return E_INVALIDARG;  // the state of such memory is fixed
    if (desc.Flags & ~D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS) return NotImplemented("a buffer for special uses");
    if (desc.Flags && (type == D3D12_HEAP_TYPE_UPLOAD || type == D3D12_HEAP_TYPE_READBACK)) return E_INVALIDARG;  // shaders cannot write there

    iv_buffer_create_params params = {};
    params.device = device.Handle();
    params.heap = place.heap ? place.heap->Handle() : 0;
    params.heap_offset = place.offset;
    params.size = desc.Width;
    params.memory = CpuCanUse(place.memory) ? IV_MEMORY_SHARED : IV_MEMORY_GPU;
    if (const iv_status status = iv_call(IV_BUFFER_CREATE, &params); status != IV_OK) return ToHresult(status);
    BridgeObject handle(params.buffer);
    ComPtr<Resource> resource;
    resource.Attach(new Resource(device, desc, place));
    resource->handle_ = std::move(handle);
    resource->cpu_address_ = reinterpret_cast<void*>(params.cpu_address);
    device.Buffers().Add(params.gpu_address, {resource->Handle(), desc.Width});
    resource->gpu_address_ = params.gpu_address;  // only now, because the destructor removes what was added
    *result = resource.Detach();
    return S_OK;
}

namespace {

// Checks a wish for a texture and translates it for the backend. Fills in the number of levels when the program leaves
// that to Direct3D.
HRESULT Translate(Device& device, D3D12_RESOURCE_DESC& desc, iv_texture_create_params& params) {
    const bool line = desc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE1D, volume = desc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE3D;
    const UINT most = volume ? D3D12_REQ_TEXTURE3D_U_V_OR_W_DIMENSION : D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION, samples = desc.SampleDesc.Count;
    if (desc.Width > most || desc.Height > most || desc.DepthOrArraySize > 2048 || (line && desc.Height != 1)) return E_INVALIDARG;
    if (desc.Layout != D3D12_TEXTURE_LAYOUT_UNKNOWN) return NotImplemented("a texture with a special layout");
    // Apple's GPUs have 2 and 4 samples, and CheckFeatureSupport says so.
    if (samples > 1 && (line || volume || (samples != 2 && samples != 4) || desc.SampleDesc.Quality)) return E_INVALIDARG;
    if (!desc.MipLevels) desc.MipLevels = samples > 1 ? UINT16{1} : FullChain(desc);
    if (desc.MipLevels > FullChain(desc) || (samples > 1 && desc.MipLevels != 1)) return E_INVALIDARG;

    const Format format = FormatOf(desc.Format);
    const bool target = desc.Flags & D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, depth = desc.Flags & D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
    const bool hidden = desc.Flags & D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE, readable = DepthOf(desc.Format).read != DXGI_FORMAT_UNKNOWN, write = desc.Flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    if (!format.Can(kTexture) && !format.Can(kDepth)) return NotImplemented("a texture in a format that has no test");
    if (desc.Flags & ~(D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET | D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL | D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE | D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS))
        return NotImplemented("a texture for shared use");
    if ((depth && (target || write || !format.Can(kDepth) || line || volume)) || (hidden && !depth) || (write && samples > 1)) return E_INVALIDARG;
    if (!depth && !format.Can(kTexture)) return NotImplemented("a texture for depth that nothing can draw into");
    if (samples > 1 && !target && !depth) return E_INVALIDARG;
    if (desc.Width % format.block || desc.Height % format.block || (write && !format.Can(kWrite)) || (target && format.block > 1)) return E_INVALIDARG;
    if (target && !format.Can(kTarget)) return NotImplemented("a render target in a format that has no test");
    if (target && line) return NotImplemented("a render target with one dimension");
    if (line && format.block > 1) return E_INVALIDARG;

    params.device = device.Handle();
    params.kind = line ? IV_TEXTURE_1D : volume ? IV_TEXTURE_3D : IV_TEXTURE_2D;
    params.width = static_cast<uint32_t>(desc.Width);
    params.height = desc.Height;
    params.depth = volume ? desc.DepthOrArraySize : 1;
    params.layers = volume ? 1 : desc.DepthOrArraySize;
    params.samples = samples;
    params.format = static_cast<uint32_t>(depth ? DepthOf(desc.Format).draw : desc.Format);
    params.levels = desc.MipLevels;
    params.usage = depth ? IV_TEXTURE_DEPTH : IV_TEXTURE_SHADER;
    if (depth && readable && !hidden) params.usage |= IV_TEXTURE_SHADER;
    if (target) params.usage |= IV_TEXTURE_TARGET;
    if (write) params.usage |= IV_TEXTURE_WRITE;
    return S_OK;
}

}  // namespace

HRESULT Resource::CreateTexture(Device& device, D3D12_RESOURCE_DESC desc, const Place& place, Resource** result) {
    iv_texture_create_params params = {};
    if (const HRESULT hr = Translate(device, desc, params); FAILED(hr)) return hr;
    params.heap = place.heap ? place.heap->Handle() : 0;
    params.heap_offset = place.offset;
    if (const iv_status status = iv_call(IV_TEXTURE_CREATE, &params); status != IV_OK) return ToHresult(status);
    BridgeObject handle(params.texture);
    ComPtr<Resource> resource;
    resource.Attach(new Resource(device, desc, place));
    resource->handle_ = std::move(handle);
    *result = resource.Detach();
    return S_OK;
}

HRESULT Resource::Measure(Device& device, const D3D12_RESOURCE_DESC& wish, UINT64& size, UINT64& alignment) {
    constexpr UINT64 kNormal = D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT, kSmall = D3D12_SMALL_RESOURCE_PLACEMENT_ALIGNMENT;
    if (!wish.Width || !wish.Height || !wish.DepthOrArraySize || !wish.SampleDesc.Count) return E_INVALIDARG;
    if (wish.Dimension == D3D12_RESOURCE_DIMENSION_BUFFER) {
        if ((wish.Alignment && wish.Alignment != kNormal) || wish.Width > (UINT64{1} << 40)) return E_INVALIDARG;
        alignment = kNormal;
        size = AlignUp(wish.Width, kNormal);
        return S_OK;
    }
    constexpr UINT64 kSamples = D3D12_DEFAULT_MSAA_RESOURCE_PLACEMENT_ALIGNMENT;
    const bool samples = wish.SampleDesc.Count > 1;
    if (wish.Alignment && wish.Alignment != kNormal && wish.Alignment != (samples ? kSamples : kSmall)) return E_INVALIDARG;
    iv_texture_size_params params = {};
    D3D12_RESOURCE_DESC desc = wish;
    if (const HRESULT hr = Translate(device, desc, params.texture); FAILED(hr)) return hr;
    if (const iv_status status = iv_call(IV_TEXTURE_SIZE, &params); status != IV_OK) return ToHresult(status);
    if (params.alignment > kNormal) return E_FAIL;  // Direct3D has nothing between 64 KB and 4 MB
    if (samples) {  // Direct3D wants 4 MB, or 64 KB for a small one when the program asks for that
        alignment = wish.Alignment == kNormal && params.size <= kSamples ? kNormal : kSamples;
        size = AlignUp(params.size, alignment);
        return S_OK;
    }
    // Direct3D's rule for small textures: up to 64 KB, and nothing may draw into them. Metal has a say in it, too.
    const bool target = desc.Flags & (D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET | D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL);
    const bool small = wish.Alignment == kSmall && params.alignment <= kSmall && params.size <= kNormal && !target;
    alignment = small ? kSmall : kNormal;
    size = AlignUp(params.size, alignment);
    return S_OK;
}

Resource::~Resource() {
    if (gpu_address_) Parent().Buffers().Remove(gpu_address_, Handle());
}

HRESULT Resource::Map(UINT subresource, const D3D12_RANGE*, void** data) {
    if (subresource != 0 || !cpu_address_) return E_INVALIDARG;  // only memory that the CPU can use
    if (data) *data = cpu_address_;
    return S_OK;
}

HRESULT Resource::GetHeapProperties(D3D12_HEAP_PROPERTIES* properties, D3D12_HEAP_FLAGS* flags) {
    if (properties) *properties = {memory_.Type, memory_.CPUPageProperty, memory_.MemoryPoolPreference, 1, 1};
    if (flags) *flags = heap_ ? heap_->Desc().Flags : D3D12_HEAP_FLAG_NONE;
    return S_OK;
}

// ---- Addresses ----

void BufferMap::Add(uint64_t address, Buffer buffer) {
    const std::unique_lock lock(mutex_);
    buffers_.emplace(address, buffer);
    largest_ = std::max(largest_, buffer.size);
}
void BufferMap::Remove(uint64_t address, iv_object handle) {
    const std::unique_lock lock(mutex_);
    for (auto [it, end] = buffers_.equal_range(address); it != end; ++it) {
        if (it->second.handle != handle) continue;
        buffers_.erase(it);
        return;
    }
}
BufferMap::Place BufferMap::Find(uint64_t address, uint64_t size) const {
    const std::shared_lock lock(mutex_);
    // Go back from the first buffer that starts after the address. Mostly the one before is right.
    for (auto it = buffers_.upper_bound(address); it != buffers_.begin();) {
        const auto& [start, buffer] = *--it;
        const uint64_t offset = address - start;
        if (offset >= largest_) break;
        if (offset < buffer.size && size <= buffer.size - offset) return {buffer.handle, offset};
    }
    return {};
}

// ---- Copies ----

UINT64 GetFootprints(const D3D12_RESOURCE_DESC& wish, UINT first, UINT count, UINT64 base, D3D12_PLACED_SUBRESOURCE_FOOTPRINT* places, UINT* rows, UINT64* row_sizes) {
    D3D12_RESOURCE_DESC desc = wish;
    const bool buffer = desc.Dimension == D3D12_RESOURCE_DIMENSION_BUFFER, volume = desc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE3D;
    const bool is_depth = !buffer && (desc.Flags & D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL || !FormatOf(desc.Format).Can(kTexture));
    if (!buffer && ((!FormatOf(desc.Format).Can(kTexture) && !FormatOf(desc.Format).Can(kDepth)) || desc.SampleDesc.Count != 1)) {
        NotImplemented("ID3D12Device::GetCopyableFootprints for this kind of texture");
        return UINT64_MAX;
    }
    if (!desc.Width || !desc.Height || !desc.DepthOrArraySize) return UINT64_MAX;
    if (!desc.MipLevels) desc.MipLevels = FullChain(desc);
    if (is_depth) desc.Flags |= D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
    const Subresources parts = buffer ? Subresources{1, 1, 1} : PartsOf(desc);
    if (first >= parts.Count() || count > parts.Count() - first) return UINT64_MAX;
    UINT64 end = 0;
    for (UINT i = 0; i < count; ++i) {
        const UINT level = parts.Level(first + i);
        const DXGI_FORMAT stored = is_depth ? PlaneFormat(desc.Format, parts.Plane(first + i)) : desc.Format;
        const Format format = FormatOf(stored);
        // A small level of a compressed texture still has whole blocks. A buffer is one long row of bytes.
        const UINT64 width = buffer ? desc.Width : format.Whole(std::max(static_cast<UINT>(desc.Width) >> level, 1u)), row = buffer ? width : width / format.block * format.size;
        const UINT height = format.Whole(std::max(desc.Height >> level, 1u)), row_count = height / format.block, slices = volume ? std::max(UINT{desc.DepthOrArraySize} >> level, 1u) : 1;
        const UINT64 pitch = AlignUp(row, D3D12_TEXTURE_DATA_PITCH_ALIGNMENT);
        const UINT64 offset = AlignUp(end, D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT);
        if (places) places[i] = {base + offset, {stored, static_cast<UINT>(width), height, slices, static_cast<UINT>(pitch)}};
        if (rows) rows[i] = row_count;
        if (row_sizes) row_sizes[i] = row;
        end = offset + pitch * row_count * (slices - 1) + pitch * (row_count - 1) + row;
    }
    return end;
}

}  // namespace ironveil
