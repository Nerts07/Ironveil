#include "backend.h"

#include <cstdio>
#include <cstring>
#include <new>

namespace ironveil::metal {

MTL::PixelFormat ToMetalFormat(uint32_t dxgi_format) {
    switch (dxgi_format) {
    case 28: return MTL::PixelFormatRGBA8Unorm;  // DXGI_FORMAT_R8G8B8A8_UNORM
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

namespace {

iv_status CreateDevice(iv_device_create_params& params) {
    auto device = std::make_unique<Device>();
    device->metal = Own(MTL::CreateSystemDefaultDevice());
    if (!device->metal) return IV_ERROR_UNSUPPORTED;
    // The shader converter's code needs argument buffers of the second tier. Every Apple silicon Mac has them.
    if (device->metal->argumentBuffersSupport() != MTL::ArgumentBuffersTier2) return IV_ERROR_UNSUPPORTED;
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
    if (!queue->metal) return IV_ERROR_OUT_OF_MEMORY;
    params.queue = ToHandle(queue.release());
    return IV_OK;
}

iv_status Submit(const iv_queue_submit_params& params) {
    auto* queue = Get<Queue>(params.queue);
    if (!queue) return IV_ERROR_INVALID;
    auto* commands = queue->metal->commandBuffer();
    if (!commands) return IV_ERROR_OUT_OF_MEMORY;
    Watch(*queue->device, commands);
    // Metal wants a command buffer to be finished properly, even when a list was wrong halfway.
    const iv_status status = EncodeLists(params, commands);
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
    auto buffer = std::make_unique<Buffer>();
    buffer->metal = Own(device->metal->newBuffer(params.size, MTL::ResourceStorageModeShared));
    if (!buffer->metal) return IV_ERROR_OUT_OF_MEMORY;
    params.cpu_address = reinterpret_cast<iv_address>(buffer->metal->contents());
    params.gpu_address = buffer->metal->gpuAddress();
    params.buffer = ToHandle(buffer.release());
    return IV_OK;
}

iv_status CreateTexture(iv_texture_create_params& params) {
    auto* device = Get<Device>(params.device);
    if (!device || !params.width || !params.height || params.width > 16384 || params.height > 16384) return IV_ERROR_INVALID;
    const MTL::PixelFormat format = ToMetalFormat(params.format);
    if (format == MTL::PixelFormatInvalid) return IV_ERROR_UNSUPPORTED;
    auto* descriptor = MTL::TextureDescriptor::texture2DDescriptor(format, params.width, params.height, false);
    descriptor->setStorageMode(MTL::StorageModePrivate);
    descriptor->setUsage(MTL::TextureUsageRenderTarget | MTL::TextureUsageShaderRead);
    auto texture = std::make_unique<Texture>();
    texture->metal = Own(device->metal->newTexture(descriptor));
    if (!texture->metal) return IV_ERROR_OUT_OF_MEMORY;
    params.texture = ToHandle(texture.release());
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
