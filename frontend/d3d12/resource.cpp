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
UINT16 FullChain(const D3D12_RESOURCE_DESC& desc) { return static_cast<UINT16>(std::bit_width(std::max(desc.Width, UINT64{desc.Height}))); }

}  // namespace

HRESULT Resource::CreateBuffer(Device& device, const D3D12_RESOURCE_DESC& desc, D3D12_HEAP_TYPE heap, D3D12_RESOURCE_STATES state, bool has_clear, Resource** result) {
    if (desc.Height != 1 || desc.DepthOrArraySize != 1 || desc.MipLevels != 1 || desc.SampleDesc.Count != 1 || desc.Format != DXGI_FORMAT_UNKNOWN ||
        desc.Layout != D3D12_TEXTURE_LAYOUT_ROW_MAJOR || has_clear)
        return E_INVALIDARG;
    if ((heap == D3D12_HEAP_TYPE_UPLOAD && state != D3D12_RESOURCE_STATE_GENERIC_READ) || (heap == D3D12_HEAP_TYPE_READBACK && state != D3D12_RESOURCE_STATE_COPY_DEST))
        return E_INVALIDARG;  // the state of such memory is fixed
    if (desc.Flags & ~D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS) return NotImplemented("a buffer for special uses");
    if (desc.Flags && heap != D3D12_HEAP_TYPE_DEFAULT) return E_INVALIDARG;  // shaders cannot write to memory that the CPU maps

    iv_buffer_create_params params = {};
    params.device = device.Handle();
    params.size = desc.Width;
    params.memory = heap == D3D12_HEAP_TYPE_DEFAULT ? IV_MEMORY_GPU : IV_MEMORY_SHARED;
    if (const iv_status status = iv_call(IV_BUFFER_CREATE, &params); status != IV_OK) return ToHresult(status);
    BridgeObject handle(params.buffer);
    ComPtr<Resource> resource;
    resource.Attach(new Resource(device, desc, heap));
    resource->handle_ = std::move(handle);
    resource->cpu_address_ = reinterpret_cast<void*>(params.cpu_address);
    device.Buffers().Add(params.gpu_address, {resource->Handle(), desc.Width});
    resource->gpu_address_ = params.gpu_address;  // only now, because the destructor removes what was added
    *result = resource.Detach();
    return S_OK;
}

HRESULT Resource::CreateTexture(Device& device, D3D12_RESOURCE_DESC desc, Resource** result) {
    if (desc.Width > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION || desc.Height > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION) return E_INVALIDARG;
    if (!desc.MipLevels) desc.MipLevels = FullChain(desc);
    if (desc.MipLevels > FullChain(desc)) return E_INVALIDARG;
    if (desc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D || desc.DepthOrArraySize != 1 || desc.SampleDesc.Count != 1 || desc.Layout != D3D12_TEXTURE_LAYOUT_UNKNOWN)
        return NotImplemented("a texture with one or three dimensions, several layers or samples, or a special layout");

    const Format format = FormatOf(desc.Format);
    const bool depth = format.Can(kDepth);
    if (!format.Can(kTexture) && !depth) return NotImplemented("a texture in a format that has no test");
    const bool target = desc.Flags & D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, depth_target = desc.Flags & D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
    const bool hidden = desc.Flags & D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE, readable = depth && desc.Format == DXGI_FORMAT_R32_TYPELESS, write = desc.Flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    if (desc.Flags & ~(D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET | D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL | D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE | D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS))
        return NotImplemented("a texture for shared use");
    if ((target && depth) || (depth_target && !depth) || (hidden && !depth_target) || (write && depth)) return E_INVALIDARG;
    if (desc.Width % format.block || desc.Height % format.block || (write && !format.Can(kWrite)) || (target && format.block > 1)) return E_INVALIDARG;
    if (target && !format.Can(kTarget)) return NotImplemented("a render target that is not RGBA with 8 bits");
    if (depth && !depth_target) return NotImplemented("a texture without a type, or one for depth, that nothing can draw into");

    iv_texture_create_params params = {};
    params.device = device.Handle();
    params.width = static_cast<uint32_t>(desc.Width);
    params.height = desc.Height;
    params.format = static_cast<uint32_t>(readable ? DXGI_FORMAT_D32_FLOAT : desc.Format);
    params.levels = desc.MipLevels;
    params.usage = depth ? IV_TEXTURE_DEPTH : IV_TEXTURE_SHADER;
    if (readable && !hidden) params.usage |= IV_TEXTURE_SHADER;
    if (target) params.usage |= IV_TEXTURE_TARGET;
    if (write) params.usage |= IV_TEXTURE_WRITE;
    if (const iv_status status = iv_call(IV_TEXTURE_CREATE, &params); status != IV_OK) return ToHresult(status);
    BridgeObject handle(params.texture);
    ComPtr<Resource> resource;
    resource.Attach(new Resource(device, desc, D3D12_HEAP_TYPE_DEFAULT));
    resource->handle_ = std::move(handle);
    *result = resource.Detach();
    return S_OK;
}

Resource::~Resource() {
    if (gpu_address_) Parent().Buffers().Remove(gpu_address_);
}

HRESULT Resource::Map(UINT subresource, const D3D12_RANGE*, void** data) {
    if (subresource != 0 || !cpu_address_) return E_INVALIDARG;  // only memory in an upload or readback heap can be mapped
    if (data) *data = cpu_address_;
    return S_OK;
}

HRESULT Resource::GetHeapProperties(D3D12_HEAP_PROPERTIES* properties, D3D12_HEAP_FLAGS* flags) {
    if (properties) *properties = {heap_, D3D12_CPU_PAGE_PROPERTY_UNKNOWN, D3D12_MEMORY_POOL_UNKNOWN, 1, 1};
    if (flags) *flags = D3D12_HEAP_FLAG_NONE;
    return S_OK;
}

// ---- Addresses ----

void BufferMap::Add(uint64_t address, Buffer buffer) {
    const std::unique_lock lock(mutex_);
    buffers_[address] = buffer;
}
void BufferMap::Remove(uint64_t address) {
    const std::unique_lock lock(mutex_);
    buffers_.erase(address);
}
BufferMap::Place BufferMap::Find(uint64_t address) const {
    const std::shared_lock lock(mutex_);
    auto next = buffers_.upper_bound(address);  // the first buffer that starts after the address
    if (next == buffers_.begin()) return {};
    const auto& [start, buffer] = *--next;
    if (address - start >= buffer.size) return {};
    return {buffer.handle, address - start, buffer.size - (address - start)};
}

// ---- Copies ----

UINT64 GetFootprints(const D3D12_RESOURCE_DESC& desc, UINT first, UINT count, UINT64 base, D3D12_PLACED_SUBRESOURCE_FOOTPRINT* places, UINT* rows, UINT64* row_sizes) {
    const bool buffer = desc.Dimension == D3D12_RESOURCE_DIMENSION_BUFFER;
    const Format format = FormatOf(desc.Format);
    if ((!buffer && !format.Can(kTexture) && !format.Can(kDepth)) || (!buffer && (desc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D || desc.DepthOrArraySize != 1 || desc.SampleDesc.Count != 1))) {
        NotImplemented("ID3D12Device::GetCopyableFootprints for this kind of texture");
        return UINT64_MAX;
    }
    const UINT levels = buffer ? 1 : desc.MipLevels ? desc.MipLevels : FullChain(desc);
    if (!desc.Width || !desc.Height || first >= levels || count > levels - first) return UINT64_MAX;
    UINT64 end = 0;
    for (UINT i = 0; i < count; ++i) {
        const UINT level = first + i;
        // A small level of a compressed texture still has whole blocks. A buffer is one long row of bytes.
        const UINT64 width = buffer ? desc.Width : format.Whole(std::max(static_cast<UINT>(desc.Width) >> level, 1u)), row = buffer ? width : width / format.block * format.size;
        const UINT height = format.Whole(std::max(desc.Height >> level, 1u)), row_count = height / format.block;
        const UINT64 pitch = AlignUp(row, D3D12_TEXTURE_DATA_PITCH_ALIGNMENT);
        const UINT64 offset = AlignUp(end, D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT);
        if (places) places[i] = {base + offset, {desc.Format, static_cast<UINT>(width), height, 1, static_cast<UINT>(pitch)}};
        if (rows) rows[i] = row_count;
        if (row_sizes) row_sizes[i] = row;
        end = offset + pitch * (row_count - 1) + row;
    }
    return end;
}

}  // namespace ironveil
