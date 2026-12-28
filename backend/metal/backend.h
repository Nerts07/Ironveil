// The Metal side of the bridge. Everything here is private to the backend, except Dispatch.
#pragma once
#include <array>
#include <atomic>
#include <chrono>
#include <map>
#include <memory>
#include <mutex>
#include <vector>

#include <Foundation/Foundation.hpp>
#include <Metal/Metal.hpp>
#include <QuartzCore/QuartzCore.hpp>

#include "bridge.h"
#include "shader_cache.h"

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

enum class Kind : uint32_t { kDevice = 0x49560001, kQueue, kHeap, kBuffer, kTexture, kPipeline, kComputePipeline, kQueryHeap, kFence, kSwapChain };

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

// The engine's own small GPU programs, see kernels.metal. The last two have one version each for floats, unsigned and
// signed integers.
struct Kernels {
    using Kernel = NS::SharedPtr<MTL::ComputePipelineState>;
    Kernel prepare_indirect, read_predicate, add_pixels, answer_yes_or_no, clear_words, copy_bytes, clear_texture[3], clear_volume[3], clear_values[3];
    NS::SharedPtr<MTL::Library> library;  // also has what Device::GetClear draws with
};

// The GPU writes times only into buffers of a special kind. Metal allows 32 of them for each program, so all queries of a
// device share a few. One is free again when no running command buffer holds it.
struct TimeBlock {
    static constexpr uint32_t kSize = 4096;  // the most that Metal allows
    NS::SharedPtr<MTL::CounterSampleBuffer> metal;
    uint32_t used = 0;
};

// The frontend releases a device only after everything made from it, so the others may point to it.
struct Device final : Object {
    static constexpr Kind kKind = Kind::kDevice;
    Device() : Object(kKind) {}
    NS::SharedPtr<MTL::Device> metal;
    SharedStatus status = std::make_shared<std::atomic<iv_status>>(IV_OK);

    // Shaders find textures and buffers through descriptors, where Metal cannot see them. So everything that is made goes
    // into this set, which keeps it ready for the GPU.
    void Commit(MTL::CommandBuffer* commands);  // hands finished work to the GPU. Nothing else may do that
    NS::SharedPtr<MTL::ResidencySet> resident;
    // Protects the set and the flag. Metal also reads the set whenever work is handed over, on any queue, and crashes
    // when it changes meanwhile. So that needs the lock, too. The set keeps what was removed alive until it is updated.
    std::mutex resident_mutex;
    bool resident_changed = false;

    ShaderCache shaders;
    NS::SharedPtr<MTL::Buffer> zeros;  // what a shader reads from a vertex buffer that is not there. Made with the device

    std::mutex samplers_mutex;  // protects the samplers
    std::map<std::vector<uint32_t>, NS::SharedPtr<MTL::SamplerState>> samplers;

    // Made when first needed. The flags make that safe when two threads need them at once.
    std::once_flag present_once;
    NS::SharedPtr<MTL::RenderPipelineState> present_pipelines[2];  // for layers with 8 and with 10 bits for each colour
    const Kernels* GetKernels();  // nullptr when they cannot be made
    std::once_flag kernels_once;
    std::unique_ptr<Kernels> kernels;

    // Draws that clear only a part of a target. What they write is given with the draw. nullptr when it cannot be made.
    struct PartClear {
        NS::SharedPtr<MTL::RenderPipelineState> pipeline;
        NS::SharedPtr<MTL::DepthStencilState> states[4];  // for a depth buffer, by IV_CLEAR_
    };
    const PartClear* GetClear(MTL::PixelFormat format, uint32_t samples);
    std::mutex clears_mutex;  // protects the map. What is in it never changes
    std::map<std::pair<uint64_t, uint32_t>, PartClear> clears;

    // Finds a place for one time. Whoever uses it must hold the block until the GPU is done.
    bool TakeTime(std::shared_ptr<TimeBlock>& block, uint32_t& index);
    std::mutex times_mutex;  // protects the blocks: lists for several queues are encoded at once
    std::vector<std::shared_ptr<TimeBlock>> time_blocks;
    std::shared_ptr<TimeBlock> time_block;  // the one that is being filled
};

struct Queue final : Object {
    static constexpr Kind kKind = Kind::kQueue;
    Queue() : Object(kKind) {}
    Device* device = nullptr;
    NS::SharedPtr<MTL::CommandQueue> metal;
    NS::SharedPtr<MTL::Fence> order;  // see command_encoder.cpp
};

// Something that takes memory. Unless it lies in a heap, the device keeps it ready for the GPU as long as there are
// requests for that. A new object has one.
struct Memory : Object {
    Memory(Kind k, Device& d) : Object(k), device(d) {}
    ~Memory() override;
    void Keep(MTL::Allocation* own);  // begins with it. Never called for something in a heap
    void Request(bool resident);      // adds a request or takes one back
    Device& device;

private:
    NS::SharedPtr<MTL::Allocation> allocation;
    int64_t requests = 0;  // protected by the device's lock for its set
};

struct Heap final : Memory {
    static constexpr Kind kKind = Kind::kHeap;
    explicit Heap(Device& d) : Memory(kKind, d) {}
    NS::SharedPtr<MTL::Heap> metal;
};

struct Buffer final : Memory {
    static constexpr Kind kKind = Kind::kBuffer;
    explicit Buffer(Device& d) : Memory(kKind, d) {}
    NS::SharedPtr<MTL::Buffer> metal;

    // Metal converts values only in textures. So a view with a format is a texture that lies on a part of the buffer.
    MTL::Texture* MakeValues(MTL::PixelFormat format, uint64_t offset, uint32_t count, bool writable, bool is_counter);
    MTL::Texture* FindValues(uint64_t texture_id);  // nullptr when no view, apart from counters, has this number
    std::mutex values_mutex;  // protects the views. They stay until the buffer goes, because descriptors point to them
    struct Values { NS::SharedPtr<MTL::Texture> texture; bool is_counter = false; };
    std::map<std::array<uint64_t, 5>, Values> values;
};

struct Texture final : Memory {
    static constexpr Kind kKind = Kind::kTexture;
    explicit Texture(Device& d) : Memory(kKind, d) {}
    NS::SharedPtr<MTL::Texture> metal;
    bool free_format = false;  // made without a type, so views may have any format of the same family

    // Whether a view may have this format: its own, or one of the same size when the texture has no type.
    bool CanShow(MTL::PixelFormat format) const;
    // A part of the texture, seen in another way. Metal checks nothing here without its validation, so the caller must.
    MTL::Texture* View(MTL::TextureType type, MTL::PixelFormat format, NS::Range levels, NS::Range layers, uint32_t mapping = kUsualMapping);
    static constexpr uint32_t kUsualMapping = 0x1688;  // D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING
    std::mutex views_mutex;  // protects the views, by everything that makes them different
    std::map<std::array<uint64_t, 7>, NS::SharedPtr<MTL::Texture>> views;
    MTL::Texture* FindView(uint64_t texture_id);  // the texture or the view with this number, or nullptr
};

// Direct3D keeps the cull mode and similar settings in the pipeline. Metal sets them while drawing.
constexpr uint32_t kIgnoredDepth = 40;  // DXGI_FORMAT_D32_FLOAT

struct Pipeline final : Object {
    static constexpr Kind kKind = Kind::kPipeline;
    Pipeline() : Object(kKind) {}
    NS::SharedPtr<MTL::RenderPipelineState> metal;
    std::array<MTL::PixelFormat, IV_MAX_TARGETS> targets = {};  // invalid: nothing is drawn into this one
    uint32_t samples = 1;
    MTL::TriangleFillMode fill = MTL::TriangleFillModeFill;
    float depth_bias = 0, depth_bias_slope = 0, depth_bias_clamp = 0;
    MTL::CullMode cull_mode = MTL::CullModeNone;
    MTL::Winding front = MTL::WindingClockwise;
    MTL::DepthClipMode depth_clip = MTL::DepthClipModeClip;
    bool needs_draw_params = false;
    MTL::PixelFormat depth_format = MTL::PixelFormatInvalid;  // invalid: draws without a depth buffer
    NS::SharedPtr<MTL::DepthStencilState> depth;
    bool ignored_depth = false;                               // the shader gives a depth that goes nowhere, see Encoder::Prepare
    bool vertex_arguments = false, pixel_arguments = false;   // whether each shader reads root arguments
    uint32_t vertex_slots = 0;                                // one bit for each vertex buffer it reads
    uint32_t topology = 3;                                    // a D3D12_PRIMITIVE_TOPOLOGY_TYPE number
    // With a geometry shader, Metal runs an object shader, which has the vertex shader inside, and a mesh shader. The
    // arguments above are then those of the object shader.
    bool geometry = false, mesh_arguments = false, mesh_numbers = false, mesh_info = false;  // what the mesh shader reads
    uint32_t vertex_size = 0, primitives = 0, repeats = 0;    // see MetalShader
    std::vector<std::weak_ptr<const ShaderCache::Entry>> shaders;  // as long as the device remembers them
};

struct ComputePipeline final : Object {
    static constexpr Kind kKind = Kind::kComputePipeline;
    ComputePipeline() : Object(kKind) {}
    NS::SharedPtr<MTL::ComputePipelineState> metal;
    MTL::Size group;         // threads
    bool arguments = false;  // whether the shader reads root arguments
    std::weak_ptr<const ShaderCache::Entry> shader;
};

// The answers lie in a buffer, 8 bytes for each. See queries.cpp.
struct QueryHeap final : Memory {
    static constexpr Kind kKind = Kind::kQueryHeap;
    explicit QueryHeap(Device& d) : Memory(kKind, d) {}
    uint32_t type = 0, count = 0;
    NS::SharedPtr<MTL::Buffer> answers;
};

struct Fence final : Object {
    static constexpr Kind kKind = Kind::kFence;
    Fence() : Object(kKind) {}
    SharedStatus status;
    NS::SharedPtr<MTL::SharedEvent> metal;
};

// Holds back a program that is faster than its display.
//
// With vsync, macOS makes a program wait for the display before it gets the next image. But when nobody can see the window,
// because it is covered, minimized or on another Space, macOS gives 120 images a second, whatever the display does. Before a
// window is on the screen for the first time, it does not wait at all. That wastes power. So the engine has a clock of its own. It runs 1% faster than the display and allows three pictures in a row, so
// it never holds back a window that macOS already holds back.
class Pace {
public:
    void Wait(double interval);  // in seconds, before each picture. 0: unknown, so do not wait

private:
    std::chrono::steady_clock::time_point next_ = {};  // protected by the lock of the program's swap chain, which is held in Present
};

struct SwapChain final : Object {
    static constexpr Kind kKind = Kind::kSwapChain;
    SwapChain() : Object(kKind) {}
    Queue* queue = nullptr;
    std::unique_ptr<WindowSurface> surface;
    bool stretch = true;
    // The time between two refreshes of the display that has the window. The main thread fills it in, see LookUpDisplay.
    std::shared_ptr<std::atomic<double>> interval = std::make_shared<std::atomic<double>>(0);
    uint32_t presents = 0;
    Pace pace;
};

// ---- Helpers ----

template <typename T>
NS::SharedPtr<T> Own(T* object) { return NS::TransferPtr(object); }
inline NS::String* Text(const char* text) { return NS::String::string(text, NS::UTF8StringEncoding); }

// PixelFormatInvalid for a DXGI_FORMAT that has no test yet.
MTL::PixelFormat ToMetalFormat(uint32_t dxgi_format);
bool HasNoType(uint32_t dxgi_format);  // the bytes are fixed, and each view says what they mean
inline bool HasStencil(MTL::PixelFormat format) { return format == MTL::PixelFormatDepth32Float_Stencil8; }
inline bool IsDepth(MTL::PixelFormat format) { return format == MTL::PixelFormatDepth32Float || format == MTL::PixelFormatDepth16Unorm || HasStencil(format); }
inline bool HasAtomics(MTL::PixelFormat format) { return format == MTL::PixelFormatR32Uint || format == MTL::PixelFormatR32Sint; }
std::array<uint32_t, 4> FromBits(MTL::PixelFormat format, const uint32_t (&bits)[4]);  // the four numbers that a pixel with these bits has for a shader
inline MTL::CompareFunction ToMetalCompare(uint32_t d3d12) { return static_cast<MTL::CompareFunction>(d3d12 - 1); }  // same order, from 1

// Compressed formats store squares of 4 by 4 pixels, called blocks. In all others, a block is one pixel.
bool SameButCurve(MTL::PixelFormat a, MTL::PixelFormat b);  // the same, apart from the curve of sRGB. Metal always lets one be seen as the other
uint32_t BlockSize(MTL::PixelFormat format);
uint32_t BytesPerBlock(MTL::PixelFormat format);
inline uint64_t Blocks(uint64_t pixels, MTL::PixelFormat format) { return (pixels + BlockSize(format) - 1) / BlockSize(format); }
enum class ValueKind { kFloat, kUint, kInt };  // the order in Kernels
ValueKind KindOf(MTL::PixelFormat format);     // what a shader sees
inline bool Fits(const Buffer& buffer, uint64_t offset, uint64_t size) { return offset <= buffer.metal->length() && size <= buffer.metal->length() - offset; }

// Watches a command buffer for GPU errors, which make the device lost.
void Watch(Device& device, MTL::CommandBuffer* commands);

iv_status CreatePipeline(iv_pipeline_create_params& params);
iv_status CreateComputePipeline(iv_compute_pipeline_create_params& params);
iv_status SavePipeline(iv_pipeline_save_params& params);
iv_status WatchFence(const iv_fence_watch_params& params);
iv_status NextFence(iv_fence_next_params& params);
iv_status CreateQueryHeap(iv_query_heap_create_params& params);
iv_status EncodeLists(const iv_queue_submit_params& params, Device& device, MTL::CommandBuffer* commands, MTL::Fence* order);
iv_status CreateSwapChain(iv_swapchain_create_params& params);
iv_status Present(const iv_swapchain_present_params& params);

// layer.mm: the only place that may change a layer.
void PrepareLayer(CA::MetalLayer* layer, MTL::Device* device);
void UpdateLayer(CA::MetalLayer* layer, MTL::PixelFormat format, size_t width, size_t height, bool wait_for_display, bool stretch);
// Asks the main thread for the time between two refreshes of the display that shows this layer. The answer comes later.
void LookUpDisplay(CA::MetalLayer* layer, std::shared_ptr<std::atomic<double>> interval);

}  // namespace ironveil::metal
