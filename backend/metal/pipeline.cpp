#include "backend.h"

#include <pthread.h>

#include <algorithm>
#include <cstring>
#include <functional>
#include <string>
#include <utility>

#include <metal_irconverter_runtime/metal_irconverter_runtime.h>

#include "shader_converter.h"

namespace ironveil::metal {
namespace {

std::span<const uint8_t> Bytes(iv_address address, uint64_t size) {
    return {reinterpret_cast<const uint8_t*>(address), static_cast<size_t>(size)};
}

NS::SharedPtr<MTL::Function> LoadFunction(MTL::Device* device, const MetalShader& shader, std::string& problem) {
    NS::Error* error = nullptr;
    dispatch_data_t data = dispatch_data_create(shader.metallib.data(), shader.metallib.size(), nullptr,
                                                DISPATCH_DATA_DESTRUCTOR_DEFAULT);  // makes a copy
    auto library = Own(device->newLibrary(data, &error));
    dispatch_release(data);
    if (!library) {
        problem = std::string("Metal refused a converted shader: ") + (error ? error->localizedDescription()->utf8String() : "?");
        return {};
    }
    return Own(library->newFunction(Text(shader.entry_point.c_str())));
}

// Shader compilers call themselves deeply for large shaders. Wine gives a call from Windows only 1 MB of stack, so this
// runs `work` on a thread with much more, and waits for it.
void WithLargeStack(const std::function<void()>& work) {
    pthread_attr_t attributes;
    pthread_attr_init(&attributes);
    pthread_attr_setstacksize(&attributes, size_t{16} << 20);
    pthread_t thread;
    const auto run = [](void* argument) -> void* {
        (*static_cast<const std::function<void()>*>(argument))();
        return nullptr;
    };
    if (pthread_create(&thread, &attributes, run, const_cast<std::function<void()>*>(&work)) == 0) pthread_join(thread, nullptr);
    else work();
    pthread_attr_destroy(&attributes);
}

// The type and size of a vertex value, for the formats that have a test.
MTL::VertexFormat ToVertexFormat(uint32_t dxgi_format) {
    switch (dxgi_format) {
    case 2: return MTL::VertexFormatFloat4;   // DXGI_FORMAT_R32G32B32A32_FLOAT
    case 6: return MTL::VertexFormatFloat3;   // DXGI_FORMAT_R32G32B32_FLOAT
    case 16: return MTL::VertexFormatFloat2;  // DXGI_FORMAT_R32G32_FLOAT
    case 28: return MTL::VertexFormatUChar4Normalized;  // DXGI_FORMAT_R8G8B8A8_UNORM
    default: return MTL::VertexFormatInvalid;
    }
}

// Whether a shader reads the block of root arguments. Metal's validation complains about giving it to one that does not.
bool ReadsArguments(const NS::Array* bindings) {
    for (NS::UInteger i = 0; bindings && i < bindings->count(); ++i) {
        const auto* binding = bindings->object<MTL::Binding>(i);
        if (binding->type() == MTL::BindingTypeBuffer && binding->index() == kIRArgumentBufferBindPoint && binding->used()) return true;
    }
    return false;
}

MTL::ColorWriteMask ToWriteMask(uint32_t mask) {
    MTL::ColorWriteMask result = MTL::ColorWriteMaskNone;
    if (mask & 1) result |= MTL::ColorWriteMaskRed;
    if (mask & 2) result |= MTL::ColorWriteMaskGreen;
    if (mask & 4) result |= MTL::ColorWriteMaskBlue;
    if (mask & 8) result |= MTL::ColorWriteMaskAlpha;
    return result;
}

bool ToBlendFactor(uint32_t d3d12, MTL::BlendFactor& result) {
    switch (d3d12) {
    case 1: result = MTL::BlendFactorZero; return true;                       // D3D12_BLEND_ZERO
    case 2: result = MTL::BlendFactorOne; return true;                        // D3D12_BLEND_ONE
    case 3: result = MTL::BlendFactorSourceColor; return true;                // D3D12_BLEND_SRC_COLOR
    case 4: result = MTL::BlendFactorOneMinusSourceColor; return true;        // D3D12_BLEND_INV_SRC_COLOR
    case 5: result = MTL::BlendFactorSourceAlpha; return true;                // D3D12_BLEND_SRC_ALPHA
    case 6: result = MTL::BlendFactorOneMinusSourceAlpha; return true;        // D3D12_BLEND_INV_SRC_ALPHA
    case 7: result = MTL::BlendFactorDestinationAlpha; return true;           // D3D12_BLEND_DEST_ALPHA
    case 8: result = MTL::BlendFactorOneMinusDestinationAlpha; return true;   // D3D12_BLEND_INV_DEST_ALPHA
    case 9: result = MTL::BlendFactorDestinationColor; return true;           // D3D12_BLEND_DEST_COLOR
    case 10: result = MTL::BlendFactorOneMinusDestinationColor; return true;  // D3D12_BLEND_INV_DEST_COLOR
    case 11: result = MTL::BlendFactorSourceAlphaSaturated; return true;      // D3D12_BLEND_SRC_ALPHA_SAT
    case 14: result = MTL::BlendFactorBlendColor; return true;                // D3D12_BLEND_BLEND_FACTOR
    case 15: result = MTL::BlendFactorOneMinusBlendColor; return true;        // D3D12_BLEND_INV_BLEND_FACTOR
    default: return false;
    }
}

bool SetBlending(MTL::RenderPipelineColorAttachmentDescriptor* target, const iv_blend& blend) {
    if (!blend.enabled) return true;
    MTL::BlendFactor factors[4];
    if (!ToBlendFactor(blend.source, factors[0]) || !ToBlendFactor(blend.target, factors[1]) || !ToBlendFactor(blend.source_alpha, factors[2]) || !ToBlendFactor(blend.target_alpha, factors[3])) return false;
    if (blend.operation < 1 || blend.operation > 5 || blend.alpha_operation < 1 || blend.alpha_operation > 5) return false;
    target->setBlendingEnabled(true);
    target->setSourceRGBBlendFactor(factors[0]);
    target->setDestinationRGBBlendFactor(factors[1]);
    target->setSourceAlphaBlendFactor(factors[2]);
    target->setDestinationAlphaBlendFactor(factors[3]);
    target->setRgbBlendOperation(static_cast<MTL::BlendOperation>(blend.operation - 1));  // the same order, from 1
    target->setAlphaBlendOperation(static_cast<MTL::BlendOperation>(blend.alpha_operation - 1));
    return true;
}

// Converts on a thread with a large stack. An exception must not leave that thread, so this carries it over.
void Convert(const std::function<void()>& work) {
    std::exception_ptr thrown;
    WithLargeStack([&] {
        try {
            work();
        } catch (...) {
            thrown = std::current_exception();
        }
    });
    if (thrown) std::rethrow_exception(thrown);
}

template <typename Params>
iv_status Fail(Params& params, iv_status status, const std::string& why) {
    strlcpy(params.message, why.c_str(), sizeof params.message);
    return status;
}

// Converts the shaders of one pipeline, or finds them: in what the program has saved, or in the device's memory.
class Shaders {
public:
    Shaders(Device& device, std::span<const uint8_t> root_signature) : device_(device), root_(root_signature) {}

    iv_status Load(std::span<const uint8_t> saved, std::string& problem) {
        if (saved.empty()) return IV_OK;
        std::vector<ShaderCache::Entry> loaded;
        switch (ShaderCache::Load(saved, loaded)) {
        case ShaderCache::Loaded::kGood: break;
        case ShaderCache::Loaded::kDamaged: problem = "the saved pipeline is damaged"; return IV_ERROR_INVALID;
        case ShaderCache::Loaded::kOutdated: problem = "the saved pipeline comes from another version"; return IV_ERROR_OUTDATED;
        }
        for (auto& entry : loaded) saved_.push_back(device_.shaders.Add(entry.key, std::move(entry.shader)));
        return IV_OK;
    }
    // Returns nullptr when it fails.
    ShaderCache::Shared Get(std::span<const uint8_t> bytecode, ShaderStage stage, std::string& problem) {
        const auto key = ShaderCache::KeyOf(bytecode, stage, root_);
        // The program gave something that was saved for other shaders. Direct3D calls that a mistake.
        if (!saved_.empty() && std::none_of(saved_.begin(), saved_.end(), [&](const auto& entry) { return key && entry->key == *key; })) {
            problem = "the saved pipeline has other shaders";
            return nullptr;
        }
        if (key)
            if (auto known = device_.shaders.Find(*key)) return known;
        MetalShader shader = ConvertShader(bytecode, stage, root_);
        if (!shader || !key) {  // without a key, something is damaged, and the converter said so
            problem = shader.error;
            return nullptr;
        }
        return device_.shaders.Add(*key, std::move(shader));
    }

private:
    Device& device_;
    std::span<const uint8_t> root_;
    std::vector<ShaderCache::Shared> saved_;
};
std::string Describe(const NS::Error* error) { return std::string("Metal: ") + (error ? error->localizedDescription()->utf8String() : "?"); }

}  // namespace

iv_status CreateComputePipeline(iv_compute_pipeline_create_params& params) {
    auto* device = Get<Device>(params.device);
    if (!device) return IV_ERROR_INVALID;
    Shaders shaders(*device, Bytes(params.root_signature, params.root_signature_size));
    std::string problem;
    if (const iv_status status = shaders.Load(Bytes(params.saved, params.saved_size), problem); status != IV_OK) return Fail(params, status, problem);
    ShaderCache::Shared converted;
    Convert([&] { converted = shaders.Get(Bytes(params.shader, params.shader_size), ShaderStage::kCompute, problem); });
    if (!converted) return Fail(params, params.saved_size ? IV_ERROR_INVALID : IV_ERROR_UNSUPPORTED, "compute shader: " + problem);
    const MetalShader& shader = converted->shader;
    problem = "a converted shader has no function";
    const auto function = LoadFunction(device->metal.get(), shader, problem);
    if (!function) return Fail(params, IV_ERROR_FAILED, problem);

    auto pipeline = std::make_unique<ComputePipeline>();
    pipeline->shader = converted;
    pipeline->group = MTL::Size(shader.group[0], shader.group[1], shader.group[2]);
    const auto descriptor = Own(MTL::ComputePipelineDescriptor::alloc()->init());
    descriptor->setComputeFunction(function.get());
    // Metal may allow fewer threads in a group for a large shader. Direct3D does not know that, so ask for enough.
    descriptor->setMaxTotalThreadsPerThreadgroup(NS::UInteger{shader.group[0]} * shader.group[1] * shader.group[2]);
    NS::Error* error = nullptr;
    MTL::ComputePipelineReflection* reflection = nullptr;
    pipeline->metal = Own(device->metal->newComputePipelineState(descriptor.get(), MTL::PipelineOptionBindingInfo, &reflection, &error));
    if (!pipeline->metal) return Fail(params, IV_ERROR_FAILED, Describe(error));
    pipeline->arguments = ReadsArguments(reflection->bindings());
    params.pipeline = ToHandle(pipeline.release());
    return IV_OK;
}

iv_status CreatePipeline(iv_pipeline_create_params& params) {
    auto* device = Get<Device>(params.device);
    if (!device) return IV_ERROR_INVALID;
    const auto fail = [&](iv_status status, const std::string& why) { return Fail(params, status, why); };

    auto pipeline = std::make_unique<Pipeline>();
    if (params.target_format) {
        pipeline->target_format = ToMetalFormat(params.target_format);
        if (pipeline->target_format == MTL::PixelFormatInvalid || IsDepth(pipeline->target_format) || BlockSize(pipeline->target_format) != 1) return fail(IV_ERROR_UNSUPPORTED, "the render target format");
    }
    switch (params.cull_mode) {
    case IV_CULL_NONE: pipeline->cull_mode = MTL::CullModeNone; break;
    case IV_CULL_FRONT: pipeline->cull_mode = MTL::CullModeFront; break;
    case IV_CULL_BACK: pipeline->cull_mode = MTL::CullModeBack; break;
    default: return fail(IV_ERROR_INVALID, "the cull mode");
    }
    pipeline->front = params.front_counter_clockwise ? MTL::WindingCounterClockwise : MTL::WindingClockwise;
    pipeline->depth_clip = params.depth_clip ? MTL::DepthClipModeClip : MTL::DepthClipModeClamp;

    Shaders shaders(*device, Bytes(params.root_signature, params.root_signature_size));
    std::string problem;
    if (const iv_status status = shaders.Load(Bytes(params.saved, params.saved_size), problem); status != IV_OK) return fail(status, problem);
    ShaderCache::Shared converted, converted_pixel;
    Convert([&] {
        converted = shaders.Get(Bytes(params.vertex_shader, params.vertex_shader_size), ShaderStage::kVertex, problem);
        if (converted && params.pixel_shader) converted_pixel = shaders.Get(Bytes(params.pixel_shader, params.pixel_shader_size), ShaderStage::kPixel, problem);
    });
    const iv_status refused = params.saved_size ? IV_ERROR_INVALID : IV_ERROR_UNSUPPORTED;
    if (!converted) return fail(refused, "vertex shader: " + problem);
    if (!converted_pixel && params.pixel_shader) return fail(refused, "pixel shader: " + problem);
    const MetalShader& vertex = converted->shader;
    pipeline->needs_draw_params = vertex.needs_draw_params;
    pipeline->shaders[0] = converted;
    pipeline->shaders[1] = converted_pixel;
    pipeline->has_pixel_shader = params.pixel_shader != 0;

    problem = "a converted shader has no function";
    const auto vertex_function = LoadFunction(device->metal.get(), vertex, problem);
    const auto pixel_function = params.pixel_shader ? LoadFunction(device->metal.get(), converted_pixel->shader, problem) : NS::SharedPtr<MTL::Function>();
    if (!vertex_function || (params.pixel_shader && !pixel_function)) return fail(IV_ERROR_FAILED, problem);

    const auto descriptor = Own(MTL::RenderPipelineDescriptor::alloc()->init());
    descriptor->setVertexFunction(vertex_function.get());
    descriptor->setFragmentFunction(pixel_function.get());
    descriptor->setInputPrimitiveTopology(MTL::PrimitiveTopologyClassTriangle);
    if (params.target_format) {
        auto* target = descriptor->colorAttachments()->object(0);
        target->setPixelFormat(pipeline->target_format);
        target->setWriteMask(ToWriteMask(params.write_mask));
        if (!SetBlending(target, params.blend)) return fail(IV_ERROR_INVALID, "the way of blending");
    }

    if (params.depth_format) {
        pipeline->depth_format = ToMetalFormat(params.depth_format);
        if (!IsDepth(pipeline->depth_format)) return fail(IV_ERROR_UNSUPPORTED, "the depth format");
        if (params.depth_test && (params.depth_compare < 1 || params.depth_compare > 8)) return fail(IV_ERROR_INVALID, "the depth comparison");
        descriptor->setDepthAttachmentPixelFormat(pipeline->depth_format);
        const auto depth = Own(MTL::DepthStencilDescriptor::alloc()->init());
        depth->setDepthCompareFunction(params.depth_test ? ToMetalCompare(params.depth_compare) : MTL::CompareFunctionAlways);
        depth->setDepthWriteEnabled(params.depth_test && params.depth_write);
        pipeline->depth = Own(device->metal->newDepthStencilState(depth.get()));
        if (!pipeline->depth) return fail(IV_ERROR_OUT_OF_MEMORY, "the depth state");
    }

    // Direct3D joins vertex buffers and shader by name, Metal by number. The converter knows the numbers.
    const auto* elements = reinterpret_cast<const iv_input_element*>(params.inputs);
    const auto layout = Own(MTL::VertexDescriptor::alloc()->init());
    for (const auto& input : vertex.inputs) {
        const auto* end = elements + params.input_count;
        const auto* element = std::find_if(elements, end, [&](const iv_input_element& e) { return input.name == e.name; });
        if (element == end) return fail(IV_ERROR_INVALID, "the vertex shader reads " + input.name + ", which is not in the input layout");
        const MTL::VertexFormat format = ToVertexFormat(element->format);
        if (format == MTL::VertexFormatInvalid) return fail(IV_ERROR_UNSUPPORTED, "the vertex format of " + input.name);
        if (element->slot >= 16) return fail(IV_ERROR_INVALID, "the vertex buffer slot of " + input.name);
        const NS::UInteger buffer = kIRVertexBufferBindPoint + element->slot;
        auto* attribute = layout->attributes()->object(kIRStageInAttributeStartIndex + input.attribute);
        attribute->setFormat(format);
        attribute->setOffset(element->offset);
        attribute->setBufferIndex(buffer);
        // Direct3D gives the distance between vertices with the buffer, not with the pipeline.
        layout->layouts()->object(buffer)->setStride(MTL::BufferLayoutStrideDynamic);
        pipeline->vertex_slots |= 1u << element->slot;
    }
    if (!vertex.inputs.empty()) descriptor->setVertexDescriptor(layout.get());

    NS::Error* error = nullptr;
    MTL::RenderPipelineReflection* reflection = nullptr;
    pipeline->metal = Own(device->metal->newRenderPipelineState(descriptor.get(), MTL::PipelineOptionBindingInfo, &reflection, &error));
    if (!pipeline->metal)
        return fail(IV_ERROR_FAILED, Describe(error));
    pipeline->vertex_arguments = ReadsArguments(reflection->vertexBindings());
    pipeline->pixel_arguments = params.pixel_shader && ReadsArguments(reflection->fragmentBindings());
    params.pipeline = ToHandle(pipeline.release());
    return IV_OK;
}

iv_status SavePipeline(iv_pipeline_save_params& params) {
    const auto* pipeline = Get<Pipeline>(params.pipeline);
    const auto* compute = Get<ComputePipeline>(params.pipeline);
    if (!pipeline && !compute) return IV_ERROR_INVALID;
    std::vector<ShaderCache::Shared> shaders;
    if (compute) {
        shaders.push_back(compute->shader.lock());
    } else {
        shaders.push_back(pipeline->shaders[0].lock());
        if (pipeline->has_pixel_shader) shaders.push_back(pipeline->shaders[1].lock());
    }
    if (std::find(shaders.begin(), shaders.end(), nullptr) != shaders.end()) return IV_ERROR_UNSUPPORTED;  // forgotten
    const std::vector<uint8_t> saved = ShaderCache::Save(shaders);
    const uint64_t room = std::exchange(params.size, saved.size());
    if (!params.memory) return IV_OK;
    if (room < saved.size()) return IV_ERROR_INVALID;
    memcpy(reinterpret_cast<void*>(params.memory), saved.data(), saved.size());
    return IV_OK;
}

}  // namespace ironveil::metal
