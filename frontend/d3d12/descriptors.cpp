// Descriptor heaps, and the views and samplers that go into them.
#include <algorithm>
#include <cstring>

#include "command_list.h"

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

void Device::CreateRenderTargetView(ID3D12Resource* resource, const D3D12_RENDER_TARGET_VIEW_DESC* desc, D3D12_CPU_DESCRIPTOR_HANDLE target) {
    if (!target.ptr) return;
    auto& descriptor = *reinterpret_cast<TargetDescriptor*>(target.ptr);
    descriptor = {};
    const auto* texture = static_cast<Resource*>(resource);
    if (!texture) return;
    const D3D12_RESOURCE_DESC& made = texture->Desc();
    if (!(made.Flags & D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET)) return Log(LogLevel::kError, "CreateRenderTargetView for a resource that is not a render target");
    if (desc && ((desc->Format != DXGI_FORMAT_UNKNOWN && desc->Format != made.Format) || desc->ViewDimension != D3D12_RTV_DIMENSION_TEXTURE2D ||
                 desc->Texture2D.MipSlice || desc->Texture2D.PlaneSlice)) {
        NotImplemented("CreateRenderTargetView with another format or only a part of the texture");
        return;
    }
    descriptor = {texture->Handle(), made.Format, 0};
}

void Device::CreateDepthStencilView(ID3D12Resource* resource, const D3D12_DEPTH_STENCIL_VIEW_DESC* desc, D3D12_CPU_DESCRIPTOR_HANDLE target) {
    if (!target.ptr) return;
    auto& descriptor = *reinterpret_cast<TargetDescriptor*>(target.ptr);
    descriptor = {};
    const auto* texture = static_cast<Resource*>(resource);
    if (!texture) return;
    const D3D12_RESOURCE_DESC& made = texture->Desc();
    if (!(made.Flags & D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL)) return Log(LogLevel::kError, "CreateDepthStencilView for a resource that is not a depth buffer");
    if (desc && ((desc->Format != DXGI_FORMAT_UNKNOWN && desc->Format != made.Format) || desc->ViewDimension != D3D12_DSV_DIMENSION_TEXTURE2D ||
                 desc->Texture2D.MipSlice || desc->Flags != D3D12_DSV_FLAG_NONE)) {
        NotImplemented("CreateDepthStencilView with another format, read-only or for only a part of the texture");
        return;
    }
    descriptor = {texture->Handle(), made.Format, 0};
}

void Device::CreateConstantBufferView(const D3D12_CONSTANT_BUFFER_VIEW_DESC* desc, D3D12_CPU_DESCRIPTOR_HANDLE target) {
    if (!target.ptr) return;
    auto& descriptor = *reinterpret_cast<iv_descriptor*>(target.ptr);
    descriptor = {};
    if (!desc || !desc->BufferLocation) return;
    constexpr UINT kAlignment = D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT;
    if (desc->BufferLocation % kAlignment || desc->SizeInBytes % kAlignment || desc->SizeInBytes > D3D12_REQ_CONSTANT_BUFFER_ELEMENT_COUNT * 16 ||
        Buffers().Find(desc->BufferLocation).left < desc->SizeInBytes)
        return Log(LogLevel::kError, "CreateConstantBufferView with a wrong address or size");
    descriptor = {desc->BufferLocation, 0, desc->SizeInBytes};
}

void Device::CreateShaderResourceView(ID3D12Resource* resource, const D3D12_SHADER_RESOURCE_VIEW_DESC* desc, D3D12_CPU_DESCRIPTOR_HANDLE target) {
    if (!target.ptr) return;
    auto& descriptor = *reinterpret_cast<iv_descriptor*>(target.ptr);
    descriptor = {};
    const auto* texture = static_cast<Resource*>(resource);
    if (!texture) {
        NotImplemented("CreateShaderResourceView without a resource");
        return;
    }
    const D3D12_RESOURCE_DESC& made = texture->Desc();
    if (made.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D || made.Format != DXGI_FORMAT_R8G8B8A8_UNORM) {
        NotImplemented("CreateShaderResourceView for a buffer or a depth texture");
        return;
    }
    iv_texture_view_create_params params = {};
    params.texture = texture->Handle();
    params.levels = made.MipLevels;
    if (desc) {
        const auto& part = desc->Texture2D;
        if (desc->ViewDimension != D3D12_SRV_DIMENSION_TEXTURE2D || (desc->Format != DXGI_FORMAT_UNKNOWN && desc->Format != made.Format) ||
            desc->Shader4ComponentMapping != D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING || part.PlaneSlice || part.ResourceMinLODClamp != 0) {
            NotImplemented("CreateShaderResourceView with another format, dimension, order of colours or smallest level");
            return;
        }
        if (part.MostDetailedMip >= made.MipLevels) return Log(LogLevel::kError, "CreateShaderResourceView for a mip level that does not exist");
        params.first_level = part.MostDetailedMip;
        params.levels = part.MipLevels == UINT_MAX ? made.MipLevels - part.MostDetailedMip : part.MipLevels;
    }
    if (iv_call(IV_TEXTURE_VIEW_CREATE, &params) != IV_OK) return Log(LogLevel::kError, "CreateShaderResourceView with wrong mip levels");
    descriptor = params.descriptor;
}

HRESULT Device::MakeSampler(const D3D12_SAMPLER_DESC& desc, iv_descriptor& descriptor) {
    if (D3D12_DECODE_FILTER_REDUCTION(desc.Filter) != D3D12_FILTER_REDUCTION_TYPE_STANDARD) return NotImplemented("a sampler for comparisons, minimum or maximum");
    const auto known = [](D3D12_TEXTURE_ADDRESS_MODE mode) { return mode == D3D12_TEXTURE_ADDRESS_MODE_WRAP || mode == D3D12_TEXTURE_ADDRESS_MODE_MIRROR || mode == D3D12_TEXTURE_ADDRESS_MODE_CLAMP; };
    if (!known(desc.AddressU) || !known(desc.AddressV) || !known(desc.AddressW)) return NotImplemented("a sampler with a border or a single mirror");
    iv_sampler_create_params params = {};
    params.device = Handle();
    params.linear_min = D3D12_DECODE_MIN_FILTER(desc.Filter) == D3D12_FILTER_TYPE_LINEAR;
    params.linear_mag = D3D12_DECODE_MAG_FILTER(desc.Filter) == D3D12_FILTER_TYPE_LINEAR;
    params.linear_mip = D3D12_DECODE_MIP_FILTER(desc.Filter) == D3D12_FILTER_TYPE_LINEAR;
    params.anisotropy = D3D12_DECODE_IS_ANISOTROPIC_FILTER(desc.Filter) ? std::clamp(desc.MaxAnisotropy, 1u, 16u) : 1;
    params.address_u = static_cast<uint32_t>(desc.AddressU);
    params.address_v = static_cast<uint32_t>(desc.AddressV);
    params.address_w = static_cast<uint32_t>(desc.AddressW);
    params.min_lod = desc.MinLOD;
    params.max_lod = desc.MaxLOD;
    params.lod_bias = desc.MipLODBias;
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
