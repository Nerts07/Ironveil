#include "backend.h"

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <utility>

#include <metal_irconverter_runtime/metal_irconverter_runtime.h>

#include "shader_converter.h"

namespace ironveil::metal {

void Watch(Device& device, MTL::CommandBuffer* commands) {
    commands->addCompletedHandler([status = device.status](MTL::CommandBuffer* done) {
        if (done->status() != MTL::CommandBufferStatusError) return;
        status->store(IV_ERROR_DEVICE_LOST);
        const NS::Error* error = done->error();
        fprintf(stderr, "ironveil: error: the GPU failed: %s\n", error ? error->localizedDescription()->utf8String() : "?");
    });
}

namespace {
// Bytes that are not kept ready for the GPU. Metal counts all memory of the program in one number, for all devices.
std::atomic<uint64_t> moved_away = 0;
}  // namespace

void Memory::Keep(MTL::Allocation* own) {
    const std::lock_guard lock(device.resident_mutex);
    allocation = NS::RetainPtr(own);
    requests = 1;
    device.resident->addAllocation(own);
    device.resident_changed = true;
}
void Memory::Request(bool resident) {
    const std::lock_guard lock(device.resident_mutex);
    if (!allocation || (!resident && !requests)) return;
    const bool before = requests > 0;
    requests += resident ? 1 : -1;
    const bool after = requests > 0;
    if (before == after) return;
    if (after) device.resident->addAllocation(allocation.get());
    else device.resident->removeAllocation(allocation.get());
    device.resident_changed = true;
    if (after) moved_away -= allocation->allocatedSize();
    else moved_away += allocation->allocatedSize();
}
Memory::~Memory() {
    if (!allocation) return;
    const std::lock_guard lock(device.resident_mutex);
    if (requests) {
        device.resident->removeAllocation(allocation.get());
        device.resident_changed = true;
    } else {
        moved_away -= allocation->allocatedSize();
    }
}
void Device::Commit(MTL::CommandBuffer* commands) {
    const std::lock_guard lock(resident_mutex);
    if (std::exchange(resident_changed, false)) resident->commit();
    commands->commit();
}

MTL::Texture* Buffer::MakeValues(MTL::PixelFormat format, uint64_t offset, uint32_t count, bool writable, bool is_counter) {
    const std::lock_guard lock(values_mutex);
    Values& known = values[{static_cast<uint64_t>(format), offset, count, writable, is_counter}];
    if (!known.texture) {
        MTL::TextureUsage usage = MTL::TextureUsageShaderRead;
        if (writable) usage |= MTL::TextureUsageShaderWrite;
        if (writable && HasAtomics(format)) usage |= MTL::TextureUsageShaderAtomic;
        auto* descriptor = MTL::TextureDescriptor::textureBufferDescriptor(format, count, metal->resourceOptions(), usage);
        known = {Own(metal->newTexture(descriptor, offset, uint64_t{count} * BytesPerBlock(format))), is_counter};
    }
    return known.texture.get();
}
MTL::Texture* Buffer::FindValues(uint64_t texture_id) {
    const std::lock_guard lock(values_mutex);
    for (const auto& [key, view] : values)
        if (!view.is_counter && view.texture && view.texture->gpuResourceID()._impl == texture_id) return view.texture.get();
    return nullptr;
}
bool Texture::CanShow(MTL::PixelFormat format) const {
    const MTL::PixelFormat own = metal->pixelFormat();
    if (SameButCurve(format, own)) return true;
    if (format == MTL::PixelFormatInvalid) return false;
    if (HasStencil(own)) return format == MTL::PixelFormatX32_Stencil8;
    return free_format && !IsDepth(format) && BytesPerBlock(format) == BytesPerBlock(own) && BlockSize(format) == BlockSize(own);
}

MTL::Texture* Texture::View(MTL::TextureType type, MTL::PixelFormat format, NS::Range levels, NS::Range layers, uint32_t mapping) {
    MTL::Texture* all = metal.get();
    const bool every_layer = layers.length == all->arrayLength() || all->textureType() == MTL::TextureType3D;
    if (type == all->textureType() && format == all->pixelFormat() && levels.length == all->mipmapLevelCount() && every_layer && mapping == kUsualMapping && !IsDepth(format)) return all;
    const std::lock_guard lock(views_mutex);
    auto& known = views[{type, format, levels.location, levels.length, layers.location, layers.length, mapping}];
    if (!known) {
        // Each colour that the shader sees is one of the four that the texture has, or always 0 or 1.
        constexpr MTL::TextureSwizzle kSources[] = {MTL::TextureSwizzleRed, MTL::TextureSwizzleGreen, MTL::TextureSwizzleBlue, MTL::TextureSwizzleAlpha, MTL::TextureSwizzleZero, MTL::TextureSwizzleOne};
        const auto source = [&](uint32_t place) {
            const uint32_t from = std::min(mapping >> place * 3 & 7, 5u);
            // Metal gives shaders the depth in red, green and blue. Direct3D gives it only in red, and 0, 0 and 1 for the
            // rest. Metal gives stencil values in red, and Direct3D in green.
            if (IsDepth(format)) return from == 0 ? MTL::TextureSwizzleRed : from == 3 || from == 5 ? MTL::TextureSwizzleOne : MTL::TextureSwizzleZero;
            if (format == MTL::PixelFormatX32_Stencil8) return from == 1 ? MTL::TextureSwizzleRed : from == 3 || from == 5 ? MTL::TextureSwizzleOne : MTL::TextureSwizzleZero;
            return kSources[from];
        };
        if (mapping == kUsualMapping && !IsDepth(format) && format != MTL::PixelFormatX32_Stencil8) known = Own(all->newTextureView(format, type, levels, layers));
        else known = Own(all->newTextureView(format, type, levels, layers, MTL::TextureSwizzleChannels(source(0), source(1), source(2), source(3))));
    }
    return known.get();
}

MTL::Texture* Texture::FindView(uint64_t texture_id) {
    if (metal->gpuResourceID()._impl == texture_id) return metal.get();
    const std::lock_guard lock(views_mutex);
    for (const auto& [key, view] : views)
        if (view && view->gpuResourceID()._impl == texture_id) return view.get();
    return nullptr;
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
    // Twice as much as a vertex can have, wherever in it a value starts. Metal fills new shared memory with zeros.
    device->zeros = Own(device->metal->newBuffer(4096, MTL::ResourceStorageModeShared));
    if (!device->resident || !device->zeros) return IV_ERROR_FAILED;
    device->resident->addAllocation(device->zeros.get());
    device->resident_changed = true;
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
    // How much unfinished work a queue can hold. The next submission waits for the GPU, which never ends when the GPU in
    // turn waits for the program. Metal's own number of 64 is too small for a game with many lists. Direct3D has no limit.
    constexpr NS::UInteger kMostUnfinished = 2048;
    queue->metal = Own(device->metal->newCommandQueue(kMostUnfinished));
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
    // Metal wants a command buffer to be finished properly, even when a list was wrong halfway.
    const iv_status status = EncodeLists(params, *queue->device, commands, queue->order.get());
    queue->device->Commit(commands);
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
    queue->device->Commit(commands);
    return IV_OK;
}

iv_status CreateHeap(iv_heap_create_params& params) {
    auto* device = Get<Device>(params.device);
    if (!device || !params.size) return IV_ERROR_INVALID;
    const auto descriptor = Own(MTL::HeapDescriptor::alloc()->init());
    descriptor->setType(MTL::HeapTypePlacement);  // the program decides where everything goes
    descriptor->setSize(params.size);
    descriptor->setStorageMode(params.memory == IV_MEMORY_SHARED ? MTL::StorageModeShared : MTL::StorageModePrivate);
    auto heap = std::make_unique<Heap>(*device);
    heap->metal = Own(device->metal->newHeap(descriptor.get()));
    if (!heap->metal) return IV_ERROR_OUT_OF_MEMORY;
    heap->Keep(heap->metal.get());
    params.heap = ToHandle(heap.release());
    return IV_OK;
}

// Metal ends the program when a place in a heap is wrong, so look first.
bool FitsHeap(const Heap& heap, uint64_t offset, MTL::SizeAndAlign needed) {
    return !(offset % needed.align) && offset <= heap.metal->size() && needed.size <= heap.metal->size() - offset;
}

iv_status CreateBuffer(iv_buffer_create_params& params) {
    auto* device = Get<Device>(params.device);
    const auto* heap = Get<Heap>(params.heap);
    if (!device || !params.size || (params.heap && !heap)) return IV_ERROR_INVALID;
    auto buffer = std::make_unique<Buffer>(*device);
    const bool shared = params.memory == IV_MEMORY_SHARED;
    const MTL::ResourceOptions options = shared ? MTL::ResourceStorageModeShared : MTL::ResourceStorageModePrivate;
    if (heap) {
        if ((heap->metal->storageMode() == MTL::StorageModeShared) != shared || !FitsHeap(*heap, params.heap_offset, device->metal->heapBufferSizeAndAlign(params.size, options))) return IV_ERROR_INVALID;
        buffer->metal = Own(heap->metal->newBuffer(params.size, options, params.heap_offset));
    } else {
        buffer->metal = Own(device->metal->newBuffer(params.size, options));
    }
    if (!buffer->metal) return IV_ERROR_OUT_OF_MEMORY;
    // Direct3D promises 64 KB, but only constant buffers depend on it, and they need 256 bytes. Metal gives that today
    // without promising it, so make sure.
    if (buffer->metal->gpuAddress() % 256) return IV_ERROR_FAILED;
    if (!heap) buffer->Keep(buffer->metal.get());
    params.cpu_address = shared ? reinterpret_cast<iv_address>(buffer->metal->contents()) : 0;
    params.gpu_address = buffer->metal->gpuAddress();
    params.buffer = ToHandle(buffer.release());
    return IV_OK;
}

// Checks a wish for a texture and turns it into Metal's words. The result belongs to the pool of this call.
iv_status Describe(const iv_texture_create_params& params, MTL::TextureDescriptor*& descriptor) {
    auto* device = Get<Device>(params.device);
    const bool line = params.kind == IV_TEXTURE_1D, volume = params.kind == IV_TEXTURE_3D;
    const uint32_t most = volume ? 2048 : 16384;
    if (!device || (!line && !volume && params.kind != IV_TEXTURE_2D)) return IV_ERROR_INVALID;
    if (!params.width || !params.height || !params.depth || !params.layers || !params.samples) return IV_ERROR_INVALID;
    if (params.width > most || params.height > most || params.depth > most || params.layers > 2048) return IV_ERROR_INVALID;
    if ((params.depth > 1 && !volume) || (params.layers > 1 && volume) || (params.height > 1 && line)) return IV_ERROR_INVALID;
    const MTL::PixelFormat format = ToMetalFormat(params.format);
    if (format == MTL::PixelFormatInvalid) return IV_ERROR_UNSUPPORTED;
    const uint32_t largest = std::max({params.width, params.height, params.depth});
    if (!params.levels || params.levels > static_cast<uint32_t>(std::bit_width(largest)) || IsDepth(format) != !!(params.usage & IV_TEXTURE_DEPTH)) return IV_ERROR_INVALID;
    if (BlockSize(format) != 1 && (params.usage != IV_TEXTURE_SHADER || line || !device->metal->supportsBCTextureCompression())) return IV_ERROR_UNSUPPORTED;
    if (IsDepth(format) && (line || volume)) return IV_ERROR_UNSUPPORTED;
    if (params.samples > 1) {
        if (params.kind != IV_TEXTURE_2D || params.levels > 1 || params.usage & IV_TEXTURE_WRITE || !(params.usage & (IV_TEXTURE_TARGET | IV_TEXTURE_DEPTH))) return IV_ERROR_INVALID;
        if (!device->metal->supportsTextureSampleCount(params.samples)) return IV_ERROR_UNSUPPORTED;
    }
    descriptor = MTL::TextureDescriptor::texture2DDescriptor(format, params.width, params.height, false);
    const bool several = params.layers > 1;
    descriptor->setTextureType(volume ? MTL::TextureType3D :
                               params.samples > 1 ? (several ? MTL::TextureType2DMultisampleArray : MTL::TextureType2DMultisample) : several ? MTL::TextureType2DArray : MTL::TextureType2D);
    descriptor->setDepth(params.depth);
    descriptor->setArrayLength(params.layers);
    descriptor->setSampleCount(params.samples);
    descriptor->setMipmapLevelCount(params.levels);
    descriptor->setStorageMode(MTL::StorageModePrivate);
    MTL::TextureUsage usage = MTL::TextureUsageUnknown;
    if (params.usage & (IV_TEXTURE_TARGET | IV_TEXTURE_DEPTH)) usage |= MTL::TextureUsageRenderTarget;
    if (params.usage & (IV_TEXTURE_SHADER | IV_TEXTURE_WRITE)) usage |= MTL::TextureUsageShaderRead;
    if (params.usage & IV_TEXTURE_WRITE) usage |= MTL::TextureUsageShaderWrite;
    if (params.usage & IV_TEXTURE_WRITE && HasAtomics(format)) usage |= MTL::TextureUsageShaderAtomic;
    if (HasNoType(params.format) || HasStencil(format)) usage |= MTL::TextureUsagePixelFormatView;
    descriptor->setUsage(usage);
    return IV_OK;
}

iv_status CreateTexture(iv_texture_create_params& params) {
    MTL::TextureDescriptor* descriptor = nullptr;
    if (const iv_status status = Describe(params, descriptor); status != IV_OK) return status;
    auto& device = *Get<Device>(params.device);
    const auto* heap = Get<Heap>(params.heap);
    if (params.heap && !heap) return IV_ERROR_INVALID;
    auto texture = std::make_unique<Texture>(device);
    if (heap) {
        if (heap->metal->storageMode() != MTL::StorageModePrivate || !FitsHeap(*heap, params.heap_offset, device.metal->heapTextureSizeAndAlign(descriptor))) return IV_ERROR_INVALID;
        texture->metal = Own(heap->metal->newTexture(descriptor, params.heap_offset));
    } else {
        texture->metal = Own(device.metal->newTexture(descriptor));
    }
    if (!texture->metal) return IV_ERROR_OUT_OF_MEMORY;
    if (!heap) texture->Keep(texture->metal.get());
    texture->free_format = HasNoType(params.format);
    params.texture = ToHandle(texture.release());
    return IV_OK;
}

iv_status TextureSize(iv_texture_size_params& params) {
    MTL::TextureDescriptor* descriptor = nullptr;
    if (const iv_status status = Describe(params.texture, descriptor); status != IV_OK) return status;
    const MTL::SizeAndAlign needed = Get<Device>(params.texture.device)->metal->heapTextureSizeAndAlign(descriptor);
    params.size = needed.size;
    params.alignment = needed.align;
    return IV_OK;
}

iv_status SetResident(const iv_set_resident_params& params) {
    const auto* objects = reinterpret_cast<const iv_object*>(params.objects);
    for (uint32_t i = 0; i < params.count; ++i) {
        Memory* memory = Get<Heap>(objects[i]);
        if (!memory) memory = Get<Buffer>(objects[i]);
        if (!memory) memory = Get<Texture>(objects[i]);
        if (!memory) memory = Get<QueryHeap>(objects[i]);
        if (!memory) return IV_ERROR_INVALID;
        memory->Request(params.resident != 0);
    }
    return IV_OK;
}

iv_status DeviceMemory(iv_device_memory_params& params) {
    auto* device = Get<Device>(params.device);
    if (!device) return IV_ERROR_INVALID;
    // A smaller budget makes programs move memory away earlier, which is how to test that without filling the computer.
    static const uint64_t wish = [] {
        const char* megabytes = getenv("IRONVEIL_BUDGET");
        return megabytes ? strtoull(megabytes, nullptr, 10) << 20 : 0;
    }();
    params.budget = device->metal->recommendedMaxWorkingSetSize();
    if (wish) params.budget = std::min(params.budget, wish);
    const uint64_t all = device->metal->currentAllocatedSize(), away = moved_away;
    params.usage = all - std::min(all, away);
    return IV_OK;
}

bool ToMetalType(uint32_t kind, MTL::TextureType& type) {
    switch (kind) {
    // Apple's converter makes textures with one dimension into some with two and a height of 1.
    case IV_TEXTURE_1D:
    case IV_TEXTURE_2D: type = MTL::TextureType2D; return true;
    case IV_TEXTURE_1D_ARRAY:
    case IV_TEXTURE_2D_ARRAY: type = MTL::TextureType2DArray; return true;
    case IV_TEXTURE_2D_SAMPLES: type = MTL::TextureType2DMultisample; return true;
    case IV_TEXTURE_2D_SAMPLES_ARRAY: type = MTL::TextureType2DMultisampleArray; return true;
    case IV_TEXTURE_3D: type = MTL::TextureType3D; return true;
    case IV_TEXTURE_CUBE: type = MTL::TextureTypeCube; return true;
    case IV_TEXTURE_CUBE_ARRAY: type = MTL::TextureTypeCubeArray; return true;
    default: return false;
    }
}

iv_status CreateTextureView(iv_texture_view_create_params& params) {
    auto* texture = Get<Texture>(params.texture);
    MTL::TextureType type;
    if (!texture || !ToMetalType(params.kind, type)) return IV_ERROR_INVALID;
    const MTL::Texture* all = texture->metal.get();
    const uint64_t levels = all->mipmapLevelCount(), layers = all->arrayLength();
    if (params.first_level >= levels || !params.levels || params.levels > levels - params.first_level) return IV_ERROR_INVALID;
    if (params.first_layer >= layers || !params.layers || params.layers > layers - params.first_layer) return IV_ERROR_INVALID;
    // The kind of the view must be able to show this texture, or Metal ends the program.
    const bool single = params.kind == IV_TEXTURE_1D || params.kind == IV_TEXTURE_2D || params.kind == IV_TEXTURE_2D_SAMPLES || params.kind == IV_TEXTURE_3D;
    if (single && params.layers != 1) return IV_ERROR_INVALID;
    if ((params.kind == IV_TEXTURE_CUBE && params.layers != 6) || (params.kind == IV_TEXTURE_CUBE_ARRAY && params.layers % 6)) return IV_ERROR_INVALID;
    const auto family = [](MTL::TextureType t) {
        switch (t) {
        case MTL::TextureType2DMultisample:
        case MTL::TextureType2DMultisampleArray: return 2;
        case MTL::TextureType3D: return 3;
        default: return 0;
        }
    };
    if (family(type) != family(all->textureType())) return IV_ERROR_INVALID;
    if ((params.kind == IV_TEXTURE_CUBE || params.kind == IV_TEXTURE_CUBE_ARRAY) && all->width() != all->height()) return IV_ERROR_INVALID;
    const MTL::PixelFormat format = ToMetalFormat(params.format);
    if (!texture->CanShow(format)) return IV_ERROR_UNSUPPORTED;
    if (params.writable && (params.levels != 1 || params.mapping != Texture::kUsualMapping || !(all->usage() & MTL::TextureUsageShaderWrite))) return IV_ERROR_INVALID;
    const MTL::Texture* view = texture->View(type, format, NS::Range(params.first_level, params.levels), NS::Range(params.first_layer, params.layers), params.mapping);
    if (!view) return IV_ERROR_OUT_OF_MEMORY;
    IRDescriptorTableSetTexture(reinterpret_cast<IRDescriptorTableEntry*>(&params.descriptor), const_cast<MTL::Texture*>(view), params.smallest_level, 0);
    return IV_OK;
}

iv_status CreateBufferView(iv_buffer_view_create_params& params) {
    auto *buffer = Get<Buffer>(params.buffer), *counter = Get<Buffer>(params.counter);
    if (!buffer || !params.size || !Fits(*buffer, params.offset, params.size) || (params.counter && !counter)) return IV_ERROR_INVALID;
    IRBufferView view = {};
    view.buffer = buffer->metal.get();
    view.bufferOffset = params.offset;
    view.bufferSize = params.size;
    if (params.format) {
        const MTL::PixelFormat format = ToMetalFormat(params.format);
        if (format == MTL::PixelFormatInvalid || IsDepth(format) || BlockSize(format) != 1) return IV_ERROR_UNSUPPORTED;
        if (counter || params.size % BytesPerBlock(format)) return IV_ERROR_INVALID;
        // The converter's manual describes an offset in the descriptor for this case. Its shaders do not read that.
        if (params.offset % buffer->device.metal->minimumTextureBufferAlignmentForPixelFormat(format)) return IV_ERROR_UNSUPPORTED;
        view.textureBufferView = buffer->MakeValues(format, params.offset, static_cast<uint32_t>(params.size / BytesPerBlock(format)), params.writable, false);
        if (!view.textureBufferView) return IV_ERROR_FAILED;
        view.typedBuffer = true;
    } else if (counter) {
        // The converter counts with atomic operations on a texture, so the counter is a view of its own with one number.
        if (!Fits(*counter, params.counter_offset, 4) || params.counter_offset % counter->device.metal->minimumTextureBufferAlignmentForPixelFormat(MTL::PixelFormatR32Uint)) return IV_ERROR_INVALID;
        view.textureBufferView = counter->MakeValues(MTL::PixelFormatR32Uint, params.counter_offset, 1, true, true);
        if (!view.textureBufferView) return IV_ERROR_FAILED;
    }
    IRDescriptorTableSetBufferView(reinterpret_cast<IRDescriptorTableEntry*>(&params.descriptor), &view);
    return IV_OK;
}

iv_status DeviceClock(iv_device_clock_params& params) {
    auto* device = Get<Device>(params.device);
    if (!device) return IV_ERROR_INVALID;
    MTL::Timestamp cpu = 0, gpu = 0;
    device->metal->sampleTimestamps(&cpu, &gpu);
    params.time = gpu;
    params.frequency = 1'000'000'000;  // Apple's GPUs count nanoseconds. A test compares them with the clock of the CPU
    return IV_OK;
}

MTL::SamplerAddressMode ToMetalAddress(uint32_t mode) {
    switch (mode) {
    case IV_ADDRESS_WRAP: return MTL::SamplerAddressModeRepeat;
    case IV_ADDRESS_MIRROR: return MTL::SamplerAddressModeMirrorRepeat;
    case IV_ADDRESS_MIRROR_ONCE: return MTL::SamplerAddressModeMirrorClampToEdge;
    case IV_ADDRESS_BORDER: return MTL::SamplerAddressModeClampToBorderColor;
    default: return MTL::SamplerAddressModeClampToEdge;
    }
}

iv_status CreateSampler(iv_sampler_create_params& params) {
    auto* device = Get<Device>(params.device);
    if (!device) return IV_ERROR_INVALID;
    if (params.comparison > 8) return IV_ERROR_INVALID;
    const auto bits = [](float value) { return std::bit_cast<uint32_t>(value); };
    const std::vector<uint32_t> key = {params.linear_min, params.linear_mag, params.linear_mip, params.anisotropy, params.address_u,
                                       params.address_v, params.address_w, bits(params.min_lod), bits(params.max_lod), params.border, params.comparison};
    const std::lock_guard lock(device->samplers_mutex);
    // Metal ends the program when it makes more different samplers than this, which is 1024 on an M2.
    if (!device->samplers.contains(key) && device->samplers.size() >= device->metal->maxArgumentBufferSamplerCount()) {
        static std::once_flag once;
        std::call_once(once, [] { fprintf(stderr, "ironveil: error: the program uses more different samplers than this GPU allows\n"); });
        return IV_ERROR_UNSUPPORTED;
    }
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
        descriptor->setBorderColor(params.border == IV_BORDER_WHITE ? MTL::SamplerBorderColorOpaqueWhite : params.border == IV_BORDER_BLACK ? MTL::SamplerBorderColorOpaqueBlack : MTL::SamplerBorderColorTransparentBlack);
        descriptor->setLodMinClamp(std::max(params.min_lod, 0.0f));
        descriptor->setLodMaxClamp(std::max(params.max_lod, std::max(params.min_lod, 0.0f)));
        if (params.comparison) descriptor->setCompareFunction(ToMetalCompare(params.comparison));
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
    case IV_FENCE_WATCH: return With<iv_fence_watch_params>(params, WatchFence);
    case IV_FENCE_NEXT: return With<iv_fence_next_params>(params, NextFence);
    case IV_SWAPCHAIN_CREATE: return With<iv_swapchain_create_params>(params, CreateSwapChain);
    case IV_SWAPCHAIN_PRESENT: return With<iv_swapchain_present_params>(params, Present);
    case IV_ROOT_SIGNATURE_LAYOUT: return With<iv_root_signature_layout_params>(params, RootSignatureLayout);
    case IV_TEXTURE_VIEW_CREATE: return With<iv_texture_view_create_params>(params, CreateTextureView);
    case IV_SAMPLER_CREATE: return With<iv_sampler_create_params>(params, CreateSampler);
    case IV_COMPUTE_PIPELINE_CREATE: return With<iv_compute_pipeline_create_params>(params, CreateComputePipeline);
    case IV_BUFFER_VIEW_CREATE: return With<iv_buffer_view_create_params>(params, CreateBufferView);
    case IV_QUERY_HEAP_CREATE: return With<iv_query_heap_create_params>(params, CreateQueryHeap);
    case IV_DEVICE_CLOCK: return With<iv_device_clock_params>(params, DeviceClock);
    case IV_DEVICE_MEMORY: return With<iv_device_memory_params>(params, DeviceMemory);
    case IV_HEAP_CREATE: return With<iv_heap_create_params>(params, CreateHeap);
    case IV_TEXTURE_SIZE: return With<iv_texture_size_params>(params, TextureSize);
    case IV_SET_RESIDENT: return With<iv_set_resident_params>(params, SetResident);
    case IV_PIPELINE_SAVE: return With<iv_pipeline_save_params>(params, SavePipeline);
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
