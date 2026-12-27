#include "backend.h"

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <new>
#include <utility>

#include <metal_irconverter_runtime/metal_irconverter_runtime.h>

#include "shader_converter.h"

namespace ironveil::metal {

MTL::PixelFormat ToMetalFormat(uint32_t dxgi_format) {
    switch (dxgi_format) {
    case 28: return MTL::PixelFormatRGBA8Unorm;  // DXGI_FORMAT_R8G8B8A8_UNORM
    case 40: return MTL::PixelFormatDepth32Float;  // DXGI_FORMAT_D32_FLOAT
    default: return MTL::PixelFormatInvalid;
    }
}

void Watch(Device& device, MTL::CommandBuffer* commands) {
    commands->addCompletedHandler([status = device.status](MTL::CommandBuffer* done) {
        if (done->status() != MTL::CommandBufferStatusError) return;
        status->store(IV_ERROR_DEVICE_LOST);
        const NS::Error* error = done->error();
        fprintf(stderr, "ironveil: error: the GPU failed: %s\n", error ? error->localizedDescription()->utf8String() : "?");
    });
}

void Device::AddToGpu(const MTL::Allocation* allocation) {
    const std::lock_guard lock(resident_mutex);
    resident->addAllocation(allocation);
    resident_changed = true;
}
void Device::RemoveFromGpu(const MTL::Allocation* allocation) {
    const std::lock_guard lock(resident_mutex);
    resident->removeAllocation(allocation);
    resident_changed = true;
}
void Device::CommitToGpu() {
    const std::lock_guard lock(resident_mutex);
    if (std::exchange(resident_changed, false)) resident->commit();
}

namespace {

static_assert(sizeof(iv_descriptor) == sizeof(IRDescriptorTableEntry) && offsetof(iv_descriptor, address) == offsetof(IRDescriptorTableEntry, gpuVA) &&
              offsetof(iv_descriptor, texture) == offsetof(IRDescriptorTableEntry, textureViewID) &&
              offsetof(iv_descriptor, metadata) == offsetof(IRDescriptorTableEntry, metadata));

iv_status CreateDevice(iv_device_create_params& params) {
    auto device = std::make_unique<Device>();
    device->metal = Own(MTL::CreateSystemDefaultDevice());
    if (!device->metal) return IV_ERROR_UNSUPPORTED;
    // The shader converter's code needs argument buffers of the second tier. Every Apple silicon Mac has them.
    if (device->metal->argumentBuffersSupport() != MTL::ArgumentBuffersTier2) return IV_ERROR_UNSUPPORTED;
    const auto set = Own(MTL::ResidencySetDescriptor::alloc()->init());
    NS::Error* error = nullptr;
    device->resident = Own(device->metal->newResidencySet(set.get(), &error));
    if (!device->resident) return IV_ERROR_FAILED;
    params.adapter_id = device->metal->registryID();
    params.memory_size = device->metal->recommendedMaxWorkingSetSize();
    strlcpy(params.name, device->metal->name()->utf8String(), sizeof params.name);
    params.device = ToHandle(device.release());
    return IV_OK;
}

iv_status DeviceStatus(const iv_device_status_params& params) {
    const auto* device = Get<Device>(params.device);
    return device ? device->status->load() : IV_ERROR_INVALID;
}

iv_status Release(const iv_object_release_params& params) {
    delete reinterpret_cast<Object*>(params.object);
    return IV_OK;
}

iv_status CreateQueue(iv_queue_create_params& params) {
    auto* device = Get<Device>(params.device);
    if (!device) return IV_ERROR_INVALID;
    auto queue = std::make_unique<Queue>();
    queue->device = device;
    queue->metal = Own(device->metal->newCommandQueue());
    queue->order = Own(device->metal->newFence());
    if (!queue->metal || !queue->order) return IV_ERROR_OUT_OF_MEMORY;
    queue->metal->addResidencySet(device->resident.get());
    params.queue = ToHandle(queue.release());
    return IV_OK;
}

iv_status Submit(const iv_queue_submit_params& params) {
    auto* queue = Get<Queue>(params.queue);
    if (!queue) return IV_ERROR_INVALID;
    auto* commands = queue->metal->commandBuffer();
    if (!commands) return IV_ERROR_OUT_OF_MEMORY;
    Watch(*queue->device, commands);
    queue->device->CommitToGpu();
    // Metal wants a command buffer to be finished properly, even when a list was wrong halfway.
    const iv_status status = EncodeLists(params, commands, queue->order.get());
    commands->commit();
    if (status != IV_OK) queue->device->status->store(IV_ERROR_DEVICE_LOST);
    return status;
}

// A command buffer that only sets or waits for a fence. The queue keeps it in order with the drawing around it.
template <typename Params, typename Encode>
iv_status WithFence(const Params& params, Encode encode) {
    auto* queue = Get<Queue>(params.queue);
    auto* fence = Get<Fence>(params.fence);
    if (!queue || !fence) return IV_ERROR_INVALID;
    auto* commands = queue->metal->commandBuffer();
    if (!commands) return IV_ERROR_OUT_OF_MEMORY;
    Watch(*queue->device, commands);
    encode(commands, fence->metal.get());
    commands->commit();
    return IV_OK;
}

iv_status CreateBuffer(iv_buffer_create_params& params) {
    auto* device = Get<Device>(params.device);
    if (!device || !params.size) return IV_ERROR_INVALID;
    auto buffer = std::make_unique<Buffer>(*device);
    const bool shared = params.memory == IV_MEMORY_SHARED;
    buffer->metal = Own(device->metal->newBuffer(params.size, shared ? MTL::ResourceStorageModeShared : MTL::ResourceStorageModePrivate));
    if (!buffer->metal) return IV_ERROR_OUT_OF_MEMORY;
    // Direct3D promises 64 KB, but only constant buffers depend on it, and they need 256 bytes. Metal gives that today
    // without promising it, so make sure.
    if (buffer->metal->gpuAddress() % 256) return IV_ERROR_FAILED;
    device->AddToGpu(buffer->metal.get());
    params.cpu_address = shared ? reinterpret_cast<iv_address>(buffer->metal->contents()) : 0;
    params.gpu_address = buffer->metal->gpuAddress();
    params.buffer = ToHandle(buffer.release());
    return IV_OK;
}

iv_status CreateTexture(iv_texture_create_params& params) {
    auto* device = Get<Device>(params.device);
    if (!device || !params.width || !params.height || params.width > 16384 || params.height > 16384) return IV_ERROR_INVALID;
    const MTL::PixelFormat format = ToMetalFormat(params.format);
    if (format == MTL::PixelFormatInvalid) return IV_ERROR_UNSUPPORTED;
    const uint32_t largest = std::max(params.width, params.height);
    if (!params.levels || params.levels > static_cast<uint32_t>(std::bit_width(largest)) || IsDepth(format) != !!(params.usage & IV_TEXTURE_DEPTH)) return IV_ERROR_INVALID;
    auto* descriptor = MTL::TextureDescriptor::texture2DDescriptor(format, params.width, params.height, false);
    descriptor->setMipmapLevelCount(params.levels);
    descriptor->setStorageMode(MTL::StorageModePrivate);
    MTL::TextureUsage usage = MTL::TextureUsageUnknown;
    if (params.usage & (IV_TEXTURE_TARGET | IV_TEXTURE_DEPTH)) usage |= MTL::TextureUsageRenderTarget;
    if (params.usage & IV_TEXTURE_SHADER) usage |= MTL::TextureUsageShaderRead;
    descriptor->setUsage(usage);
    auto texture = std::make_unique<Texture>(*device);
    texture->metal = Own(device->metal->newTexture(descriptor));
    if (!texture->metal) return IV_ERROR_OUT_OF_MEMORY;
    device->AddToGpu(texture->metal.get());
    params.texture = ToHandle(texture.release());
    return IV_OK;
}

iv_status CreateTextureView(iv_texture_view_create_params& params) {
    auto* texture = Get<Texture>(params.texture);
    if (!texture) return IV_ERROR_INVALID;
    const auto levels = static_cast<uint32_t>(texture->metal->mipmapLevelCount());
    if (params.first_level >= levels || !params.levels || params.levels > levels - params.first_level) return IV_ERROR_INVALID;
    MTL::Texture* view = texture->metal.get();
    if (params.levels != levels) {
        const std::lock_guard lock(texture->views_mutex);
        auto& known = texture->views[{params.first_level, params.levels}];
        if (!known) known = Own(view->newTextureView(view->pixelFormat(), MTL::TextureType2D, NS::Range(params.first_level, params.levels), NS::Range(0, 1)));
        if (!known) return IV_ERROR_OUT_OF_MEMORY;
        view = known.get();
    }
    IRDescriptorTableSetTexture(reinterpret_cast<IRDescriptorTableEntry*>(&params.descriptor), view, 0, 0);
    return IV_OK;
}

MTL::SamplerAddressMode ToMetalAddress(uint32_t mode) {
    return mode == IV_ADDRESS_WRAP ? MTL::SamplerAddressModeRepeat : mode == IV_ADDRESS_MIRROR ? MTL::SamplerAddressModeMirrorRepeat : MTL::SamplerAddressModeClampToEdge;
}

iv_status CreateSampler(iv_sampler_create_params& params) {
    auto* device = Get<Device>(params.device);
    if (!device) return IV_ERROR_INVALID;
    const auto bits = [](float value) { return std::bit_cast<uint32_t>(value); };
    const std::vector<uint32_t> key = {params.linear_min, params.linear_mag, params.linear_mip, params.anisotropy, params.address_u,
                                       params.address_v, params.address_w, bits(params.min_lod), bits(params.max_lod)};
    const std::lock_guard lock(device->samplers_mutex);
    auto& sampler = device->samplers[key];
    if (!sampler) {
        const auto descriptor = Own(MTL::SamplerDescriptor::alloc()->init());
        descriptor->setMinFilter(params.linear_min ? MTL::SamplerMinMagFilterLinear : MTL::SamplerMinMagFilterNearest);
        descriptor->setMagFilter(params.linear_mag ? MTL::SamplerMinMagFilterLinear : MTL::SamplerMinMagFilterNearest);
        descriptor->setMipFilter(params.linear_mip ? MTL::SamplerMipFilterLinear : MTL::SamplerMipFilterNearest);
        descriptor->setMaxAnisotropy(std::clamp(params.anisotropy, 1u, 16u));
        descriptor->setSAddressMode(ToMetalAddress(params.address_u));
        descriptor->setTAddressMode(ToMetalAddress(params.address_v));
        descriptor->setRAddressMode(ToMetalAddress(params.address_w));
        descriptor->setLodMinClamp(std::max(params.min_lod, 0.0f));
        descriptor->setLodMaxClamp(std::max(params.max_lod, std::max(params.min_lod, 0.0f)));
        descriptor->setSupportArgumentBuffers(true);
        sampler = Own(device->metal->newSamplerState(descriptor.get()));
    }
    if (!sampler) return IV_ERROR_OUT_OF_MEMORY;
    IRDescriptorTableSetSampler(reinterpret_cast<IRDescriptorTableEntry*>(&params.descriptor), sampler.get(), params.lod_bias);
    return IV_OK;
}

iv_status RootSignatureLayout(iv_root_signature_layout_params& params) {
    const RootLayout layout = LayoutRootSignature({reinterpret_cast<const uint8_t*>(params.blob), static_cast<size_t>(params.blob_size)});
    if (!layout.error.empty()) {
        fprintf(stderr, "ironveil: error: %s\n", layout.error.c_str());
        return IV_ERROR_UNSUPPORTED;
    }
    if (layout.parameters.size() > IV_MAX_ROOT_PARAMETERS || layout.size > IV_MAX_ROOT_SIZE) return IV_ERROR_INVALID;
    params.count = static_cast<uint32_t>(layout.parameters.size());
    params.size = layout.size;
    for (size_t i = 0; i < layout.parameters.size(); ++i) params.parameters[i] = {layout.parameters[i].offset, layout.parameters[i].size};
    return IV_OK;
}

iv_status CreateFence(iv_fence_create_params& params) {
    auto* device = Get<Device>(params.device);
    if (!device) return IV_ERROR_INVALID;
    auto fence = std::make_unique<Fence>();
    fence->status = device->status;
    fence->metal = Own(device->metal->newSharedEvent());
    if (!fence->metal) return IV_ERROR_OUT_OF_MEMORY;
    fence->metal->setSignaledValue(params.value);
    params.fence = ToHandle(fence.release());
    return IV_OK;
}

iv_status FenceValue(iv_fence_value_params& params) {
    const auto* fence = Get<Fence>(params.fence);
    if (!fence) return IV_ERROR_INVALID;
    params.value = fence->metal->signaledValue();
    return fence->status->load();
}

iv_status SignalFence(const iv_fence_signal_params& params) {
    auto* fence = Get<Fence>(params.fence);
    if (!fence) return IV_ERROR_INVALID;
    fence->metal->setSignaledValue(params.value);
    return IV_OK;
}

iv_status WaitForFence(const iv_fence_wait_params& params) {
    auto* fence = Get<Fence>(params.fence);
    if (!fence) return IV_ERROR_INVALID;
    // Looks up now and then, because a lost GPU never reaches the value.
    while (!fence->metal->waitUntilSignaledValue(params.value, 250))
        if (const iv_status status = fence->status->load(); status != IV_OK) return status;
    return IV_OK;
}

template <typename Params, typename Function>
iv_status With(void* params, Function function) { return function(*static_cast<Params*>(params)); }

iv_status Choose(uint32_t function, void* params) {
    switch (function) {
    case IV_DEVICE_CREATE: return With<iv_device_create_params>(params, CreateDevice);
    case IV_DEVICE_STATUS: return With<iv_device_status_params>(params, DeviceStatus);
    case IV_OBJECT_RELEASE: return With<iv_object_release_params>(params, Release);
    case IV_QUEUE_CREATE: return With<iv_queue_create_params>(params, CreateQueue);
    case IV_QUEUE_SUBMIT: return With<iv_queue_submit_params>(params, Submit);
    case IV_QUEUE_SIGNAL:
        return With<iv_queue_signal_params>(params, [](const auto& p) {
            return WithFence(p, [&](auto* commands, auto* event) { commands->encodeSignalEvent(event, p.value); });
        });
    case IV_QUEUE_WAIT:
        return With<iv_queue_wait_params>(params, [](const auto& p) {
            return WithFence(p, [&](auto* commands, auto* event) { commands->encodeWait(event, p.value); });
        });
    case IV_BUFFER_CREATE: return With<iv_buffer_create_params>(params, CreateBuffer);
    case IV_TEXTURE_CREATE: return With<iv_texture_create_params>(params, CreateTexture);
    case IV_PIPELINE_CREATE: return With<iv_pipeline_create_params>(params, CreatePipeline);
    case IV_FENCE_CREATE: return With<iv_fence_create_params>(params, CreateFence);
    case IV_FENCE_VALUE: return With<iv_fence_value_params>(params, FenceValue);
    case IV_FENCE_SIGNAL: return With<iv_fence_signal_params>(params, SignalFence);
    case IV_FENCE_WAIT: return With<iv_fence_wait_params>(params, WaitForFence);
    case IV_SWAPCHAIN_CREATE: return With<iv_swapchain_create_params>(params, CreateSwapChain);
    case IV_SWAPCHAIN_PRESENT: return With<iv_swapchain_present_params>(params, Present);
    case IV_ROOT_SIGNATURE_LAYOUT: return With<iv_root_signature_layout_params>(params, RootSignatureLayout);
    case IV_TEXTURE_VIEW_CREATE: return With<iv_texture_view_create_params>(params, CreateTextureView);
    case IV_SAMPLER_CREATE: return With<iv_sampler_create_params>(params, CreateSampler);
    default: return IV_ERROR_INVALID;
    }
}

}  // namespace

iv_status Dispatch(uint32_t function, void* params) {
    // Metal puts temporary objects in the current pool. A Windows program's threads have none, so make one per call.
    const auto pool = Own(NS::AutoreleasePool::alloc()->init());
    try {
        return Choose(function, params);
    } catch (const std::bad_alloc&) {
        return IV_ERROR_OUT_OF_MEMORY;
    } catch (...) {  // nothing may leave a C function this way
        return IV_ERROR_FAILED;
    }
}

}  // namespace ironveil::metal
