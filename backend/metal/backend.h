// The Metal side of the bridge. Everything here is private to the backend, except Dispatch.
#pragma once
#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <vector>

#include <Foundation/Foundation.hpp>
#include <Metal/Metal.hpp>
#include <QuartzCore/QuartzCore.hpp>

#include "bridge.h"

namespace ironveil::metal {

// Carries out one iv_call.
iv_status Dispatch(uint32_t function, void* params);

// The place on the screen that a swap chain draws into. Each kind of bridge finds the window in its own way, so
// OpenWindowSurface is defined there. It returns nothing for a window that does not exist.
class WindowSurface {
public:
    virtual ~WindowSurface() = default;
    virtual CA::MetalLayer* Layer() = 0;
    virtual void BeforePresent() {}
};
std::unique_ptr<WindowSurface> OpenWindowSurface(uint64_t window);

// ---- Objects behind the handles. A handle is the object's address, and the kind catches most wrong ones. ----

enum class Kind : uint32_t { kDevice = 0x49560001, kQueue, kBuffer, kTexture, kPipeline, kFence, kSwapChain };

struct Object {
    explicit Object(Kind k) : kind(k) {}
    virtual ~Object() = default;
    Object(const Object&) = delete;
    Object& operator=(const Object&) = delete;
    const Kind kind;
};

template <typename T>
T* Get(iv_object handle) {
    auto* object = reinterpret_cast<Object*>(handle);
    return object && object->kind == T::kKind ? static_cast<T*>(object) : nullptr;
}
inline iv_object ToHandle(Object* object) { return reinterpret_cast<iv_object>(object); }

// Set by Metal's completion handlers, which run on their own thread and may outlive the device object.
using SharedStatus = std::shared_ptr<std::atomic<iv_status>>;

// The frontend releases a device only after everything made from it, so the others may point to it.
struct Device final : Object {
    static constexpr Kind kKind = Kind::kDevice;
    Device() : Object(kKind) {}
    NS::SharedPtr<MTL::Device> metal;
    SharedStatus status = std::make_shared<std::atomic<iv_status>>(IV_OK);

    // Shaders find textures and buffers through descriptors, where Metal cannot see them. So everything that is made goes
    // into this set, which keeps it ready for the GPU.
    void AddToGpu(const MTL::Allocation* allocation);
    void RemoveFromGpu(const MTL::Allocation* allocation);
    void CommitToGpu();  // before every submission
    NS::SharedPtr<MTL::ResidencySet> resident;
    std::mutex resident_mutex;  // protects the set and the flag: resources are made on many threads
    bool resident_changed = false;

    std::mutex samplers_mutex;  // protects the samplers
    std::map<std::vector<uint32_t>, NS::SharedPtr<MTL::SamplerState>> samplers;

    // Made when first needed. The flag makes that safe when two threads need it at once.
    std::once_flag present_once;
    NS::SharedPtr<MTL::RenderPipelineState> present_pipeline;
};

struct Queue final : Object {
    static constexpr Kind kKind = Kind::kQueue;
    Queue() : Object(kKind) {}
    Device* device = nullptr;
    NS::SharedPtr<MTL::CommandQueue> metal;
    NS::SharedPtr<MTL::Fence> order;  // see command_encoder.cpp
};

struct Buffer final : Object {
    static constexpr Kind kKind = Kind::kBuffer;
    explicit Buffer(Device& d) : Object(kKind), device(d) {}
    ~Buffer() override { if (metal) device.RemoveFromGpu(metal.get()); }
    Device& device;
    NS::SharedPtr<MTL::Buffer> metal;
};

struct Texture final : Object {
    static constexpr Kind kKind = Kind::kTexture;
    explicit Texture(Device& d) : Object(kKind), device(d) {}
    ~Texture() override { if (metal) device.RemoveFromGpu(metal.get()); }
    Device& device;
    NS::SharedPtr<MTL::Texture> metal;
    std::mutex views_mutex;  // protects the views, by first level and number of levels
    std::map<std::pair<uint32_t, uint32_t>, NS::SharedPtr<MTL::Texture>> views;
};

// Direct3D keeps the cull mode and similar settings in the pipeline. Metal sets them while drawing.
struct Pipeline final : Object {
    static constexpr Kind kKind = Kind::kPipeline;
    Pipeline() : Object(kKind) {}
    NS::SharedPtr<MTL::RenderPipelineState> metal;
    MTL::PixelFormat target_format = MTL::PixelFormatInvalid;
    MTL::CullMode cull_mode = MTL::CullModeNone;
    MTL::Winding front = MTL::WindingClockwise;
    MTL::DepthClipMode depth_clip = MTL::DepthClipModeClip;
    bool needs_draw_params = false;
    MTL::PixelFormat depth_format = MTL::PixelFormatInvalid;  // invalid: draws without a depth buffer
    NS::SharedPtr<MTL::DepthStencilState> depth;
    bool vertex_arguments = false, pixel_arguments = false;   // whether each shader reads root arguments
    uint32_t vertex_slots = 0;                                // one bit for each vertex buffer it reads
};

struct Fence final : Object {
    static constexpr Kind kKind = Kind::kFence;
    Fence() : Object(kKind) {}
    SharedStatus status;
    NS::SharedPtr<MTL::SharedEvent> metal;
};

struct SwapChain final : Object {
    static constexpr Kind kKind = Kind::kSwapChain;
    SwapChain() : Object(kKind) {}
    Queue* queue = nullptr;
    std::unique_ptr<WindowSurface> surface;
};

// ---- Helpers ----

template <typename T>
NS::SharedPtr<T> Own(T* object) { return NS::TransferPtr(object); }
inline NS::String* Text(const char* text) { return NS::String::string(text, NS::UTF8StringEncoding); }

// PixelFormatInvalid for a DXGI_FORMAT that has no test yet.
MTL::PixelFormat ToMetalFormat(uint32_t dxgi_format);
inline bool IsDepth(MTL::PixelFormat format) { return format == MTL::PixelFormatDepth32Float; }
inline MTL::CompareFunction ToMetalCompare(uint32_t d3d12) { return static_cast<MTL::CompareFunction>(d3d12 - 1); }  // same order, from 1

// Watches a command buffer for GPU errors, which make the device lost.
void Watch(Device& device, MTL::CommandBuffer* commands);

iv_status CreatePipeline(iv_pipeline_create_params& params);
iv_status EncodeLists(const iv_queue_submit_params& params, MTL::CommandBuffer* commands, MTL::Fence* order);
iv_status CreateSwapChain(iv_swapchain_create_params& params);
iv_status Present(const iv_swapchain_present_params& params);

// layer.mm: the only place that may change a layer.
void PrepareLayer(CA::MetalLayer* layer, MTL::Device* device, MTL::PixelFormat format);
void UpdateLayer(CA::MetalLayer* layer, size_t width, size_t height, bool wait_for_display);

}  // namespace ironveil::metal
