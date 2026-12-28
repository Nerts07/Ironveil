// Descriptor heaps, and the views and samplers that go into them.
#include <algorithm>
#include <cstring>

#include "command_list.h"
#include "formats.h"

namespace ironveil {

HRESULT DescriptorHeap::Create(Device& device, const D3D12_DESCRIPTOR_HEAP_DESC& desc, DescriptorHeap** result) {
    const bool visible = desc.Flags & D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    const UINT increment = device.GetDescriptorHandleIncrementSize(desc.Type);
    if (!desc.NumDescriptors || !increment || desc.Flags & ~D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE) return E_INVALIDARG;
    // Direct3D's rules: shaders cannot see targets, and see at most this many of the others.
    if (visible && (desc.Type == D3D12_DESCRIPTOR_HEAP_TYPE_RTV || desc.Type == D3D12_DESCRIPTOR_HEAP_TYPE_DSV)) return E_INVALIDARG;
    if (visible && desc.NumDescriptors > (desc.Type == D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER ? D3D12_MAX_SHADER_VISIBLE_SAMPLER_HEAP_SIZE
                                                                                         : D3D12_MAX_SHADER_VISIBLE_DESCRIPTOR_HEAP_SIZE_TIER_2))
        return E_INVALIDARG;

    ComPtr<DescriptorHeap> heap;
    heap.Attach(new DescriptorHeap(device, desc));
    const uint64_t size = uint64_t{desc.NumDescriptors} * increment;
    if (visible) {
        // Memory that the CPU writes and shaders read directly, so a new descriptor needs no call into the backend.
        iv_buffer_create_params params = {};
        params.device = device.Handle();
        params.size = size;
        params.memory = IV_MEMORY_SHARED;
        if (const iv_status status = iv_call(IV_BUFFER_CREATE, &params); status != IV_OK) return ToHresult(status);
        heap->buffer_ = BridgeObject(params.buffer);
        heap->cpu_start_ = static_cast<SIZE_T>(params.cpu_address);
        heap->gpu_start_ = params.gpu_address;
    } else {
        heap->memory_.resize((size + 7) / 8);
        heap->cpu_start_ = reinterpret_cast<SIZE_T>(heap->memory_.data());
    }
    *result = heap.Detach();
    return S_OK;
}

UINT Device::GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE type) {
    switch (type) {
    case D3D12_DESCRIPTOR_HEAP_TYPE_RTV:
    case D3D12_DESCRIPTOR_HEAP_TYPE_DSV: return sizeof(TargetDescriptor);
    case D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV:
    case D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER: return sizeof(iv_descriptor);
    default: return 0;
    }
}

HRESULT Device::CreateDescriptorHeap(const D3D12_DESCRIPTOR_HEAP_DESC* desc, REFIID riid, void** result) {
    if (!desc) return E_INVALIDARG;
    return Guard([&] {
        DescriptorHeap* heap = nullptr;
        if (const HRESULT hr = DescriptorHeap::Create(*this, *desc, &heap); FAILED(hr)) return hr;
        return Hand(heap, riid, result);
    });
}

// These functions have no result. When a view does not work, its descriptor stays empty and the log says why.

namespace {

// The part of a texture that a target view shows. A count of UINT_MAX means all layers from the first one on.
struct TargetPart { UINT level = 0, layer = 0, layers = UINT_MAX; };

const char* FillTarget(const Resource& texture, DXGI_FORMAT format, TargetPart part, TargetDescriptor& descriptor) {
    const D3D12_RESOURCE_DESC& made = texture.Desc();
    if (part.level >= made.MipLevels) return "a mip level that does not exist";
    const UINT layers = made.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE3D ? std::max(UINT{made.DepthOrArraySize} >> part.level, 1u) : made.DepthOrArraySize;
    if (part.layer >= layers) return "a layer that does not exist";
    if (part.layers == UINT_MAX) part.layers = layers - part.layer;
    if (!part.layers || part.layers > layers - part.layer) return "layers that do not exist";
    descriptor.target = {texture.Handle(), static_cast<uint32_t>(format), part.level, part.layer, part.layers};
    descriptor.samples = made.SampleDesc.Count;
    return nullptr;
}

}  // namespace

void Device::CreateRenderTargetView(ID3D12Resource* resource, const D3D12_RENDER_TARGET_VIEW_DESC* desc, D3D12_CPU_DESCRIPTOR_HANDLE target) {
    if (!target.ptr) return;
    auto& descriptor = *reinterpret_cast<TargetDescriptor*>(target.ptr);
    descriptor = {};
    const auto* texture = static_cast<Resource*>(resource);
    if (!texture) return;
    const D3D12_RESOURCE_DESC& made = texture->Desc();
    if (!(made.Flags & D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET)) return Log(LogLevel::kError, "CreateRenderTargetView for a resource that is not a render target");
    const DXGI_FORMAT format = desc && desc->Format != DXGI_FORMAT_UNKNOWN ? desc->Format : made.Format;
    if (!CanView(made.Format, format) || !FormatOf(format).Can(kTarget)) return Log(LogLevel::kError, "CreateRenderTargetView in a format that does not fit the texture, or without one");
    const bool volume = made.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE3D, samples = made.SampleDesc.Count > 1;
    TargetPart part;
    bool fits = true;
    if (desc) switch (desc->ViewDimension) {
    case D3D12_RTV_DIMENSION_TEXTURE2D: part = {desc->Texture2D.MipSlice, 0, 1}; fits = !volume && !samples && !desc->Texture2D.PlaneSlice; break;
    case D3D12_RTV_DIMENSION_TEXTURE2DARRAY:
        part = {desc->Texture2DArray.MipSlice, desc->Texture2DArray.FirstArraySlice, desc->Texture2DArray.ArraySize};
        fits = !volume && !samples && !desc->Texture2DArray.PlaneSlice;
        break;
    case D3D12_RTV_DIMENSION_TEXTURE2DMS: part = {0, 0, 1}; fits = samples; break;
    case D3D12_RTV_DIMENSION_TEXTURE2DMSARRAY: part = {0, desc->Texture2DMSArray.FirstArraySlice, desc->Texture2DMSArray.ArraySize}; fits = samples; break;
    case D3D12_RTV_DIMENSION_TEXTURE3D: part = {desc->Texture3D.MipSlice, desc->Texture3D.FirstWSlice, desc->Texture3D.WSize}; fits = volume; break;
    default: fits = false;
    }
    const char* problem = fits ? FillTarget(*texture, format, part, descriptor) : "another kind of texture than this one";
    if (problem) Log(LogLevel::kError, "CreateRenderTargetView with %s", problem);
}

void Device::CreateDepthStencilView(ID3D12Resource* resource, const D3D12_DEPTH_STENCIL_VIEW_DESC* desc, D3D12_CPU_DESCRIPTOR_HANDLE target) {
    if (!target.ptr) return;
    auto& descriptor = *reinterpret_cast<TargetDescriptor*>(target.ptr);
    descriptor = {};
    const auto* texture = static_cast<Resource*>(resource);
    if (!texture) return;
    const D3D12_RESOURCE_DESC& made = texture->Desc();
    if (!(made.Flags & D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL)) return Log(LogLevel::kError, "CreateDepthStencilView for a resource that is not a depth buffer");
    const DXGI_FORMAT wish = desc ? desc->Format : DXGI_FORMAT_UNKNOWN;
    const DepthFormat depth = DepthOf(made.Format);
    if (depth.read != DXGI_FORMAT_UNKNOWN && wish == DXGI_FORMAT_UNKNOWN) return Log(LogLevel::kError, "CreateDepthStencilView without a format for a texture that has none");
    if (wish != DXGI_FORMAT_UNKNOWN && wish != depth.draw) return Log(LogLevel::kError, "CreateDepthStencilView in a format that does not fit the texture");
    const bool samples = made.SampleDesc.Count > 1;
    TargetPart part;
    bool fits = true;
    if (desc) {
        if (desc->Flags != D3D12_DSV_FLAG_NONE) {  // shaders may read it at the same time, which Metal does not promise
            NotImplemented("CreateDepthStencilView that is read-only");
            return;
        }
        switch (desc->ViewDimension) {
        case D3D12_DSV_DIMENSION_TEXTURE2D: part = {desc->Texture2D.MipSlice, 0, 1}; fits = !samples; break;
        case D3D12_DSV_DIMENSION_TEXTURE2DARRAY: part = {desc->Texture2DArray.MipSlice, desc->Texture2DArray.FirstArraySlice, desc->Texture2DArray.ArraySize}; fits = !samples; break;
        case D3D12_DSV_DIMENSION_TEXTURE2DMS: part = {0, 0, 1}; fits = samples; break;
        case D3D12_DSV_DIMENSION_TEXTURE2DMSARRAY: part = {0, desc->Texture2DMSArray.FirstArraySlice, desc->Texture2DMSArray.ArraySize}; fits = samples; break;
        default: fits = false;
        }
    }
    const char* problem = fits ? FillTarget(*texture, depth.draw, part, descriptor) : "another kind of texture than this one";
    if (problem) Log(LogLevel::kError, "CreateDepthStencilView with %s", problem);
}

void Device::CreateConstantBufferView(const D3D12_CONSTANT_BUFFER_VIEW_DESC* desc, D3D12_CPU_DESCRIPTOR_HANDLE target) {
    if (!target.ptr) return;
    auto& descriptor = *reinterpret_cast<iv_descriptor*>(target.ptr);
    descriptor = {};
    if (!desc || !desc->BufferLocation) return;
    constexpr UINT kAlignment = D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT;
    if (desc->BufferLocation % kAlignment || desc->SizeInBytes % kAlignment || desc->SizeInBytes > D3D12_REQ_CONSTANT_BUFFER_ELEMENT_COUNT * 16 ||
        !Buffers().Find(desc->BufferLocation, desc->SizeInBytes).handle)
        return Log(LogLevel::kError, "CreateConstantBufferView with a wrong address or size");
    descriptor = {desc->BufferLocation, 0, desc->SizeInBytes};
}

namespace {

// There are three kinds of views of a buffer: values with a format, which the GPU converts; plain bytes ("raw"); and
// items of a fixed size ("structured"), which may have a counter for appending.
struct BufferPart {
    DXGI_FORMAT format;
    UINT64 first;  // the first value, 32-bit number or item
    UINT count;
    UINT item_size;
    bool raw, write;
    const Resource* counter;
    UINT64 counter_offset;
};

// Returns why the view cannot be made, or nullptr.
const char* MakeBufferView(Resource& buffer, const BufferPart& part, iv_descriptor& descriptor) {
    const D3D12_RESOURCE_DESC& made = buffer.Desc();
    const bool typed = !part.raw && part.format != DXGI_FORMAT_UNKNOWN;
    UINT size = part.item_size;
    if (part.raw) {
        if (part.format != DXGI_FORMAT_R32_TYPELESS || part.item_size) return "plain bytes need the format R32_TYPELESS and no item size";
        size = 4;
        if (part.first * size % D3D12_RAW_UAV_SRV_BYTE_ALIGNMENT) return "plain bytes must start at a multiple of 16";
    } else if (typed) {
        const Format format = FormatOf(part.format);
        if (!format.Can(kValues)) {
            NotImplemented("a view of a buffer in a format that has no test");
            return "the format is missing";
        }
        if (part.item_size) return "values with a format have no item size";
        size = format.size;
    } else if (!size || size % 4 || size > D3D12_REQ_MULTI_ELEMENT_STRUCTURE_SIZE_IN_BYTES) {
        return "the size of an item must be a multiple of 4 and at most 2048";
    }
    if (part.write && !(made.Flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS)) return "the buffer was not made for unordered access";
    if (!part.count || part.first > made.Width / size || part.count > made.Width / size - part.first) return "the view is empty or goes beyond the end of the buffer";

    const UINT64 offset = part.first * size, bytes = UINT64{part.count} * size;
    descriptor = {buffer.GetGPUVirtualAddress() + offset, 0, bytes};
    if (!typed && !part.counter) return nullptr;

    iv_buffer_view_create_params params = {};
    params.buffer = buffer.Handle();
    params.offset = offset;
    params.size = bytes;
    params.format = typed ? static_cast<uint32_t>(part.format) : 0;
    params.writable = part.write;
    if (part.counter) {
        const D3D12_RESOURCE_DESC& counter = part.counter->Desc();
        if (typed || part.raw || !part.write) return "only items of a fixed size can have a counter";
        if (counter.Dimension != D3D12_RESOURCE_DIMENSION_BUFFER || !(counter.Flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS) ||
            part.counter_offset % D3D12_UAV_COUNTER_PLACEMENT_ALIGNMENT || part.counter_offset >= counter.Width || counter.Width - part.counter_offset < 4)
            return "the counter is at a wrong place";
        params.counter = part.counter->Handle();
        params.counter_offset = part.counter_offset;
    }
    descriptor = {};
    if (const iv_status status = iv_call(IV_BUFFER_VIEW_CREATE, &params); status != IV_OK) {
        if (status == IV_ERROR_UNSUPPORTED) NotImplemented("a view of a buffer with a format that starts between two multiples of 16 bytes");
        return "Metal refused it";
    }
    descriptor = params.descriptor;
    return nullptr;
}

}  // namespace

void Device::CreateShaderResourceView(ID3D12Resource* resource, const D3D12_SHADER_RESOURCE_VIEW_DESC* desc, D3D12_CPU_DESCRIPTOR_HANDLE target) {
    if (!target.ptr) return;
    auto& descriptor = *reinterpret_cast<iv_descriptor*>(target.ptr);
    descriptor = {};
    auto* made_from = static_cast<Resource*>(resource);
    if (!made_from) {  // Direct3D allows an empty view, which reads zeros. That is what an empty descriptor does
        if (!desc) Log(LogLevel::kError, "CreateShaderResourceView without a resource and a description");
        return;
    }
    const D3D12_RESOURCE_DESC& made = made_from->Desc();
    if (made.Dimension == D3D12_RESOURCE_DIMENSION_BUFFER) {
        if (!desc || desc->ViewDimension != D3D12_SRV_DIMENSION_BUFFER) return Log(LogLevel::kError, "CreateShaderResourceView for a buffer without its description");
        const auto& part = desc->Buffer;
        if (desc->Shader4ComponentMapping != D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING) {
            NotImplemented("CreateShaderResourceView for a buffer with another order of colours");
            return;
        }
        const char* problem = MakeBufferView(*made_from, {desc->Format, part.FirstElement, part.NumElements, part.StructureByteStride, (part.Flags & D3D12_BUFFER_SRV_FLAG_RAW) != 0, false, nullptr, 0}, descriptor);
        if (problem) Log(LogLevel::kError, "CreateShaderResourceView: %s", problem);
        return;
    }
    // Shaders read a depth buffer as ordinary numbers. Direct3D allows that only when it was made without a type.
    const bool is_depth = made.Flags & D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL, volume = made.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE3D, line = made.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE1D;
    const bool samples = made.SampleDesc.Count > 1, flat = !line && !volume && !samples;
    const DepthFormat depth = DepthOf(made.Format);
    if (made.Flags & D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE || (is_depth && depth.read == DXGI_FORMAT_UNKNOWN)) return Log(LogLevel::kError, "CreateShaderResourceView for a depth buffer that shaders cannot read");
    const DXGI_FORMAT format = desc && desc->Format != DXGI_FORMAT_UNKNOWN ? desc->Format : made.Format;
    const bool stencil = is_depth && depth.has_stencil && format == depth.stencil;
    if (is_depth ? format != depth.read && !stencil : !CanView(made.Format, format)) return Log(LogLevel::kError, "CreateShaderResourceView in a format that does not fit the texture, or without one");
    iv_texture_view_create_params params = {};
    params.texture = made_from->Handle();
    params.format = static_cast<uint32_t>(is_depth && !stencil ? depth.draw : format);  // the backend knows a depth by the format that draws it
    params.mapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    params.levels = made.MipLevels;
    params.layers = volume ? 1 : made.DepthOrArraySize;
    const bool several = params.layers > 1;
    params.kind = line ? (several ? IV_TEXTURE_1D_ARRAY : IV_TEXTURE_1D) : volume ? IV_TEXTURE_3D : samples ? (several ? IV_TEXTURE_2D_SAMPLES_ARRAY : IV_TEXTURE_2D_SAMPLES) : several ? IV_TEXTURE_2D_ARRAY : IV_TEXTURE_2D;
    if (desc) {
        params.mapping = desc->Shader4ComponentMapping & 0xfff;
        for (UINT i = 0; i < 4; ++i)
            if ((desc->Shader4ComponentMapping >> i * 3 & 7) > D3D12_SHADER_COMPONENT_MAPPING_FORCE_VALUE_1) return Log(LogLevel::kError, "CreateShaderResourceView with an unknown order of colours");
        params.mapping |= 0x1000;  // the bit that Direct3D sets in every mapping
        bool fits = false;
        UINT plane = stencil ? 1 : 0;
        const auto take = [&](bool possible, uint32_t kind, UINT first_level, UINT levels, UINT first_layer, UINT layers, float smallest) {
            fits = possible && first_level < made.MipLevels;
            params.kind = kind;
            params.first_level = first_level;
            params.levels = levels == UINT_MAX && fits ? made.MipLevels - first_level : levels;
            params.first_layer = first_layer;
            const UINT all = volume ? 1 : made.DepthOrArraySize;
            params.layers = layers == UINT_MAX && first_layer < all ? all - first_layer : layers;
            params.smallest_level = smallest;
        };
        switch (desc->ViewDimension) {
        case D3D12_SRV_DIMENSION_TEXTURE1D: { const auto& p = desc->Texture1D; take(line, IV_TEXTURE_1D, p.MostDetailedMip, p.MipLevels, 0, 1, p.ResourceMinLODClamp); break; }
        case D3D12_SRV_DIMENSION_TEXTURE1DARRAY: { const auto& p = desc->Texture1DArray; take(line, IV_TEXTURE_1D_ARRAY, p.MostDetailedMip, p.MipLevels, p.FirstArraySlice, p.ArraySize, p.ResourceMinLODClamp); break; }
        case D3D12_SRV_DIMENSION_TEXTURE2D: { const auto& p = desc->Texture2D; plane = p.PlaneSlice; take(flat, IV_TEXTURE_2D, p.MostDetailedMip, p.MipLevels, 0, 1, p.ResourceMinLODClamp); break; }
        case D3D12_SRV_DIMENSION_TEXTURE2DARRAY: { const auto& p = desc->Texture2DArray; plane = p.PlaneSlice; take(flat, IV_TEXTURE_2D_ARRAY, p.MostDetailedMip, p.MipLevels, p.FirstArraySlice, p.ArraySize, p.ResourceMinLODClamp); break; }
        case D3D12_SRV_DIMENSION_TEXTURE2DMS: take(samples, IV_TEXTURE_2D_SAMPLES, 0, 1, 0, 1, 0); break;
        case D3D12_SRV_DIMENSION_TEXTURE2DMSARRAY: { const auto& p = desc->Texture2DMSArray; take(samples, IV_TEXTURE_2D_SAMPLES_ARRAY, 0, 1, p.FirstArraySlice, p.ArraySize, 0); break; }
        case D3D12_SRV_DIMENSION_TEXTURE3D: { const auto& p = desc->Texture3D; take(volume, IV_TEXTURE_3D, p.MostDetailedMip, p.MipLevels, 0, 1, p.ResourceMinLODClamp); break; }
        case D3D12_SRV_DIMENSION_TEXTURECUBE: { const auto& p = desc->TextureCube; take(flat, IV_TEXTURE_CUBE, p.MostDetailedMip, p.MipLevels, 0, 6, p.ResourceMinLODClamp); break; }
        case D3D12_SRV_DIMENSION_TEXTURECUBEARRAY: { const auto& p = desc->TextureCubeArray; take(flat, IV_TEXTURE_CUBE_ARRAY, p.MostDetailedMip, p.MipLevels, p.First2DArrayFace, p.NumCubes * 6, p.ResourceMinLODClamp); break; }
        default: break;
        }
        if (!fits) return Log(LogLevel::kError, "CreateShaderResourceView for another kind of texture than this one, or a mip level that does not exist");
        if (plane != (stencil ? 1u : 0u)) return Log(LogLevel::kError, "CreateShaderResourceView with a plane that does not fit its format");
        // Direct3D counts this from the largest level of the texture, and Metal from that of the view.
        params.smallest_level = std::max(params.smallest_level - static_cast<float>(params.first_level), 0.0f);
    }
    if (iv_call(IV_TEXTURE_VIEW_CREATE, &params) != IV_OK) return Log(LogLevel::kError, "CreateShaderResourceView with wrong mip levels or layers");
    descriptor = params.descriptor;
}

void Device::CreateUnorderedAccessView(ID3D12Resource* resource, ID3D12Resource* counter, const D3D12_UNORDERED_ACCESS_VIEW_DESC* desc, D3D12_CPU_DESCRIPTOR_HANDLE target) {
    if (!target.ptr) return;
    auto& descriptor = *reinterpret_cast<iv_descriptor*>(target.ptr);
    descriptor = {};
    auto* made_from = static_cast<Resource*>(resource);
    if (!made_from) {
        if (!desc) Log(LogLevel::kError, "CreateUnorderedAccessView without a resource and a description");
        return;
    }
    const D3D12_RESOURCE_DESC& made = made_from->Desc();
    if (made.Dimension == D3D12_RESOURCE_DIMENSION_BUFFER) {
        if (!desc || desc->ViewDimension != D3D12_UAV_DIMENSION_BUFFER) return Log(LogLevel::kError, "CreateUnorderedAccessView for a buffer without its description");
        const auto& part = desc->Buffer;
        const char* problem = MakeBufferView(*made_from, {desc->Format, part.FirstElement, part.NumElements, part.StructureByteStride, (part.Flags & D3D12_BUFFER_UAV_FLAG_RAW) != 0, true,
                                                          static_cast<Resource*>(counter), part.CounterOffsetInBytes}, descriptor);
        if (problem) Log(LogLevel::kError, "CreateUnorderedAccessView: %s", problem);
        return;
    }
    if (!(made.Flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS) || counter) return Log(LogLevel::kError, "CreateUnorderedAccessView for a texture that was not made for it, or with a counter");
    iv_texture_view_create_params params = {};
    params.texture = made_from->Handle();
    const DXGI_FORMAT format = desc && desc->Format != DXGI_FORMAT_UNKNOWN ? desc->Format : made.Format;
    if (!CanView(made.Format, format) || !FormatOf(format).Can(kWrite)) return Log(LogLevel::kError, "CreateUnorderedAccessView in a format that does not fit the texture, or without one");
    const bool volume = made.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE3D, line = made.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE1D;
    params.format = static_cast<uint32_t>(format);
    params.mapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    params.writable = 1;
    params.levels = 1;  // shaders write one level at a time
    params.layers = volume ? 1 : made.DepthOrArraySize;
    params.kind = line ? (params.layers > 1 ? IV_TEXTURE_1D_ARRAY : IV_TEXTURE_1D) : volume ? IV_TEXTURE_3D : params.layers > 1 ? IV_TEXTURE_2D_ARRAY : IV_TEXTURE_2D;
    if (desc) {
        bool fits = false;
        const auto take = [&](bool possible, uint32_t kind, UINT level, UINT first, UINT layers) {
            fits = possible;
            params.kind = kind;
            params.first_level = level;
            params.first_layer = first;
            params.layers = layers == UINT_MAX && first < made.DepthOrArraySize ? made.DepthOrArraySize - first : layers;
        };
        switch (desc->ViewDimension) {
        case D3D12_UAV_DIMENSION_TEXTURE1D: take(line, IV_TEXTURE_1D, desc->Texture1D.MipSlice, 0, 1); break;
        case D3D12_UAV_DIMENSION_TEXTURE1DARRAY: take(line, IV_TEXTURE_1D_ARRAY, desc->Texture1DArray.MipSlice, desc->Texture1DArray.FirstArraySlice, desc->Texture1DArray.ArraySize); break;
        case D3D12_UAV_DIMENSION_TEXTURE2D: take(!line && !volume && !desc->Texture2D.PlaneSlice, IV_TEXTURE_2D, desc->Texture2D.MipSlice, 0, 1); break;
        case D3D12_UAV_DIMENSION_TEXTURE2DARRAY:
            take(!line && !volume && !desc->Texture2DArray.PlaneSlice, IV_TEXTURE_2D_ARRAY, desc->Texture2DArray.MipSlice, desc->Texture2DArray.FirstArraySlice, desc->Texture2DArray.ArraySize);
            break;
        case D3D12_UAV_DIMENSION_TEXTURE3D: {
            take(volume, IV_TEXTURE_3D, desc->Texture3D.MipSlice, 0, 1);
            const UINT all = std::max(UINT{made.DepthOrArraySize} >> std::min(desc->Texture3D.MipSlice, 31u), 1u);
            if (desc->Texture3D.FirstWSlice || (desc->Texture3D.WSize != UINT_MAX && desc->Texture3D.WSize != all)) {
                NotImplemented("CreateUnorderedAccessView for a part of the depth of a texture");
                return;
            }
            break;
        }
        default: break;
        }
        if (!fits) return Log(LogLevel::kError, "CreateUnorderedAccessView for another kind of texture than this one");
    }
    if (iv_call(IV_TEXTURE_VIEW_CREATE, &params) != IV_OK) return Log(LogLevel::kError, "CreateUnorderedAccessView for a mip level or layers that do not exist");
    descriptor = params.descriptor;
}

HRESULT Device::MakeSampler(const D3D12_SAMPLER_DESC& desc, iv_descriptor& descriptor) {
    const auto reduction = D3D12_DECODE_FILTER_REDUCTION(desc.Filter);
    const bool compares = reduction == D3D12_FILTER_REDUCTION_TYPE_COMPARISON;
    if (reduction != D3D12_FILTER_REDUCTION_TYPE_STANDARD && !compares) return NotImplemented("a sampler for the minimum or maximum");
    if (compares && (desc.ComparisonFunc < D3D12_COMPARISON_FUNC_NEVER || desc.ComparisonFunc > D3D12_COMPARISON_FUNC_ALWAYS)) return E_INVALIDARG;
    bool border = false;
    for (const D3D12_TEXTURE_ADDRESS_MODE mode : {desc.AddressU, desc.AddressV, desc.AddressW}) {
        if (mode < D3D12_TEXTURE_ADDRESS_MODE_WRAP || mode > D3D12_TEXTURE_ADDRESS_MODE_MIRROR_ONCE) return E_INVALIDARG;
        border |= mode == D3D12_TEXTURE_ADDRESS_MODE_BORDER;
    }
    // Metal has the same three colours as a static sampler, and no others.
    const float (&color)[4] = desc.BorderColor;
    const bool black = color[0] == 0 && color[1] == 0 && color[2] == 0, white = color[0] == 1 && color[1] == 1 && color[2] == 1;
    if (border && !(black && color[3] == 0) && !((black || white) && color[3] == 1)) return NotImplemented("a sampler with a border in another colour than black, white or nothing");
    iv_sampler_create_params params = {};
    params.device = Handle();
    params.linear_min = D3D12_DECODE_MIN_FILTER(desc.Filter) == D3D12_FILTER_TYPE_LINEAR;
    params.linear_mag = D3D12_DECODE_MAG_FILTER(desc.Filter) == D3D12_FILTER_TYPE_LINEAR;
    params.linear_mip = D3D12_DECODE_MIP_FILTER(desc.Filter) == D3D12_FILTER_TYPE_LINEAR;
    params.anisotropy = D3D12_DECODE_IS_ANISOTROPIC_FILTER(desc.Filter) ? std::clamp(desc.MaxAnisotropy, 1u, 16u) : 1;
    params.comparison = compares ? static_cast<uint32_t>(desc.ComparisonFunc) : 0;
    params.address_u = static_cast<uint32_t>(desc.AddressU);
    params.address_v = static_cast<uint32_t>(desc.AddressV);
    params.address_w = static_cast<uint32_t>(desc.AddressW);
    params.min_lod = desc.MinLOD;
    params.max_lod = desc.MaxLOD;
    params.lod_bias = desc.MipLODBias;
    if (border) params.border = white ? IV_BORDER_WHITE : color[3] == 1 ? IV_BORDER_BLACK : IV_BORDER_TRANSPARENT;
    const HRESULT hr = ToHresult(iv_call(IV_SAMPLER_CREATE, &params));
    if (SUCCEEDED(hr)) descriptor = params.descriptor;
    return hr;
}

void Device::CreateSampler(const D3D12_SAMPLER_DESC* desc, D3D12_CPU_DESCRIPTOR_HANDLE target) {
    if (!target.ptr) return;
    auto& descriptor = *reinterpret_cast<iv_descriptor*>(target.ptr);
    descriptor = {};
    if (!desc) return;
    const HRESULT hr = Guard([&] { return MakeSampler(*desc, descriptor); });
    if (FAILED(hr) && hr != E_NOTIMPL) Log(LogLevel::kError, "a sampler could not be made");
}

void Device::CopyDescriptors(UINT to_count, const D3D12_CPU_DESCRIPTOR_HANDLE* to, const UINT* to_sizes, UINT from_count, const D3D12_CPU_DESCRIPTOR_HANDLE* from,
                             const UINT* from_sizes, D3D12_DESCRIPTOR_HEAP_TYPE type) {
    const size_t increment = GetDescriptorHandleIncrementSize(type);
    if (!increment || (to_count && !to) || (from_count && !from)) return Log(LogLevel::kError, "CopyDescriptors with wrong parameters");
    // Both sides are lists of ranges, which may be cut differently. Without sizes, every range has one descriptor.
    UINT to_range = 0, from_range = 0, to_done = 0, from_done = 0;
    while (to_range < to_count && from_range < from_count) {
        const UINT to_left = (to_sizes ? to_sizes[to_range] : 1) - to_done, from_left = (from_sizes ? from_sizes[from_range] : 1) - from_done;
        const UINT count = std::min(to_left, from_left);
        if (count)
            memmove(reinterpret_cast<void*>(to[to_range].ptr + to_done * increment), reinterpret_cast<const void*>(from[from_range].ptr + from_done * increment), count * increment);
        to_done += count;
        from_done += count;
        if (count == to_left) { ++to_range; to_done = 0; }
        if (count == from_left) { ++from_range; from_done = 0; }
    }
}

void Device::CopyDescriptorsSimple(UINT count, D3D12_CPU_DESCRIPTOR_HANDLE to, D3D12_CPU_DESCRIPTOR_HANDLE from, D3D12_DESCRIPTOR_HEAP_TYPE type) {
    CopyDescriptors(1, &to, &count, 1, &from, &count, type);
}

}  // namespace ironveil
