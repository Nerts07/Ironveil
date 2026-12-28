#include "backend.h"

#include <pthread.h>

#include <algorithm>
#include <cstring>
#include <functional>
#include <optional>
#include <string>
#include <utility>

#include <metal_irconverter_runtime/metal_irconverter_runtime.h>

#include "shader_converter.h"
#include "shader_runtime.h"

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

// The type and size of a vertex value.
MTL::VertexFormat ToVertexFormat(uint32_t dxgi_format) {
    switch (dxgi_format) {
    case 2: return MTL::VertexFormatFloat4;
    case 3: return MTL::VertexFormatUInt4;
    case 4: return MTL::VertexFormatInt4;
    case 6: return MTL::VertexFormatFloat3;
    case 7: return MTL::VertexFormatUInt3;
    case 8: return MTL::VertexFormatInt3;
    case 10: return MTL::VertexFormatHalf4;
    case 11: return MTL::VertexFormatUShort4Normalized;
    case 12: return MTL::VertexFormatUShort4;
    case 13: return MTL::VertexFormatShort4Normalized;
    case 14: return MTL::VertexFormatShort4;
    case 16: return MTL::VertexFormatFloat2;
    case 17: return MTL::VertexFormatUInt2;
    case 18: return MTL::VertexFormatInt2;
    case 24: return MTL::VertexFormatUInt1010102Normalized;
    case 28: return MTL::VertexFormatUChar4Normalized;
    case 30: return MTL::VertexFormatUChar4;
    case 31: return MTL::VertexFormatChar4Normalized;
    case 32: return MTL::VertexFormatChar4;
    case 34: return MTL::VertexFormatHalf2;
    case 35: return MTL::VertexFormatUShort2Normalized;
    case 36: return MTL::VertexFormatUShort2;
    case 37: return MTL::VertexFormatShort2Normalized;
    case 38: return MTL::VertexFormatShort2;
    case 41: return MTL::VertexFormatFloat;
    case 42: return MTL::VertexFormatUInt;
    case 43: return MTL::VertexFormatInt;
    case 49: return MTL::VertexFormatUChar2Normalized;
    case 50: return MTL::VertexFormatUChar2;
    case 51: return MTL::VertexFormatChar2Normalized;
    case 52: return MTL::VertexFormatChar2;
    case 54: return MTL::VertexFormatHalf;
    case 56: return MTL::VertexFormatUShortNormalized;
    case 57: return MTL::VertexFormatUShort;
    case 58: return MTL::VertexFormatShortNormalized;
    case 59: return MTL::VertexFormatShort;
    case 61: return MTL::VertexFormatUCharNormalized;
    case 62: return MTL::VertexFormatUChar;
    case 63: return MTL::VertexFormatCharNormalized;
    case 64: return MTL::VertexFormatChar;
    case 87: return MTL::VertexFormatUChar4Normalized_BGRA;
    default: return MTL::VertexFormatInvalid;
    }
}

NS::SharedPtr<MTL::StencilDescriptor> ToStencil(const iv_stencil_face& face, uint32_t read_mask, uint32_t write_mask) {
    for (const uint32_t operation : {face.fail, face.depth_fail, face.pass})
        if (operation < 1 || operation > 8) return {};
    if (face.compare < 1 || face.compare > 8) return {};
    const auto operation = [](uint32_t d3d12) { return static_cast<MTL::StencilOperation>(d3d12 - 1); };  // the same order, from 1
    auto result = Own(MTL::StencilDescriptor::alloc()->init());
    result->setStencilCompareFunction(ToMetalCompare(face.compare));
    result->setStencilFailureOperation(operation(face.fail));
    result->setDepthFailureOperation(operation(face.depth_fail));
    result->setDepthStencilPassOperation(operation(face.pass));
    result->setReadMask(read_mask);
    result->setWriteMask(write_mask);
    return result;
}

// Whether a shader reads a buffer. Metal's validation complains about giving one to a shader that does not.
bool Reads(const NS::Array* bindings, uint64_t place) {
    for (NS::UInteger i = 0; bindings && i < bindings->count(); ++i) {
        const auto* binding = bindings->object<MTL::Binding>(i);
        if (binding->type() == MTL::BindingTypeBuffer && binding->index() == place && binding->used()) return true;
    }
    return false;
}
bool ReadsArguments(const NS::Array* bindings) { return Reads(bindings, kIRArgumentBufferBindPoint); }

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
    ShaderCache::Shared Get(std::span<const uint8_t> bytecode, ShaderStage stage, std::string& problem, const BeforeGeometry* geometry = nullptr) {
        const auto key = ShaderCache::KeyOf(bytecode, stage, root_, geometry);
        // The program gave something that was saved for other shaders. Direct3D calls that a mistake.
        if (!saved_.empty() && std::none_of(saved_.begin(), saved_.end(), [&](const auto& entry) { return key && entry->key == *key; })) {
            problem = "the saved pipeline has other shaders";
            return nullptr;
        }
        if (key)
            if (auto known = device_.shaders.Find(*key)) return known;
        MetalShader shader = ConvertShader(bytecode, stage, root_, geometry);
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

namespace {

// A pipeline with a geometry shader. What the pictures and depth buffers are is already in the descriptor. The shaders of
// the converter have switches, which are set when their functions are loaded.
NS::SharedPtr<MTL::RenderPipelineState> MakeMeshPipeline(MTL::Device* device, MTL::MeshRenderPipelineDescriptor* descriptor, const MetalShader& vertex, const MetalShader& geometry, MTL::Function* pixel,
                                                         Pipeline& pipeline, std::string& problem) {
    const auto load = [&](std::span<const uint8_t> metallib) {
        NS::Error* error = nullptr;
        dispatch_data_t data = dispatch_data_create(metallib.data(), metallib.size(), nullptr, DISPATCH_DATA_DESTRUCTOR_DEFAULT);
        auto library = Own(device->newLibrary(data, &error));
        dispatch_release(data);
        if (!library) problem = Describe(error);
        return library;
    };
    const auto vertices = load(vertex.metallib), meshes = load(geometry.metallib), fetches = load(vertex.fetch);
    if (!vertices || !meshes || !fetches || !fetches->functionNames()->count()) return {};
    NS::Error* error = nullptr;
    const auto switches = Own(MTL::FunctionConstantValues::alloc()->init());
    const bool tessellation = false;
    const auto vertex_size = static_cast<int32_t>(vertex.vertex_size);
    switches->setConstantValue(&tessellation, MTL::DataTypeBool, Text("tessellationEnabled"));
    switches->setConstantValue(&vertex_size, MTL::DataTypeInt, Text("vertex_shader_output_size_fc"));
    const auto object = Own(vertices->newFunction(Text((vertex.entry_point + ".dxil_irconverter_object_shader").c_str()), switches.get(), &error));
    const auto mesh = Own(meshes->newFunction(Text(geometry.entry_point.c_str()), switches.get(), &error));
    const auto fetch = Own(fetches->newFunction(fetches->functionNames()->object<NS::String>(0)));
    if (!object || !mesh || !fetch) {
        problem = Describe(error);
        return {};
    }
    const auto linked = Own(MTL::LinkedFunctions::alloc()->init());
    linked->setFunctions(NS::Array::array(fetch.get()));
    descriptor->setObjectFunction(object.get());
    descriptor->setObjectLinkedFunctions(linked.get());
    descriptor->setMeshFunction(mesh.get());
    descriptor->setFragmentFunction(pixel);
    MTL::RenderPipelineReflection* reflection = nullptr;
    auto state = Own(device->newRenderPipelineState(descriptor, MTL::PipelineOptionBindingInfo, &reflection, &error));
    if (!state) {
        problem = Describe(error);
        return {};
    }
    pipeline.geometry = true;
    pipeline.vertex_size = vertex.vertex_size;
    pipeline.primitives = geometry.primitives;
    pipeline.repeats = geometry.repeats;
    pipeline.vertex_arguments = ReadsArguments(reflection->objectBindings());
    pipeline.mesh_arguments = ReadsArguments(reflection->meshBindings());
    pipeline.mesh_numbers = Reads(reflection->meshBindings(), kNumbersBinding);
    pipeline.mesh_info = Reads(reflection->meshBindings(), kInfoBinding);
    pipeline.pixel_arguments = ReadsArguments(reflection->fragmentBindings());
    return state;
}

}  // namespace

iv_status CreatePipeline(iv_pipeline_create_params& params) {
    auto* device = Get<Device>(params.device);
    if (!device) return IV_ERROR_INVALID;
    const auto fail = [&](iv_status status, const std::string& why) { return Fail(params, status, why); };

    auto pipeline = std::make_unique<Pipeline>();
    for (size_t i = 0; i < pipeline->targets.size(); ++i) {
        if (!params.targets[i].format) continue;
        const MTL::PixelFormat format = pipeline->targets[i] = ToMetalFormat(params.targets[i].format);
        if (format == MTL::PixelFormatInvalid || IsDepth(format) || BlockSize(format) != 1) return fail(IV_ERROR_UNSUPPORTED, "the render target format");
    }
    if (!params.samples || !device->metal->supportsTextureSampleCount(params.samples)) return fail(IV_ERROR_UNSUPPORTED, "the number of samples");
    pipeline->samples = params.samples;
    pipeline->fill = params.wireframe ? MTL::TriangleFillModeLines : MTL::TriangleFillModeFill;
    pipeline->depth_bias = static_cast<float>(params.depth_bias);
    pipeline->depth_bias_slope = params.depth_bias_slope;
    pipeline->depth_bias_clamp = params.depth_bias_clamp;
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
    const std::span elements(reinterpret_cast<const iv_input_element*>(params.inputs), params.input_count);
    std::optional<BeforeGeometry> before;
    if (params.geometry_shader) {
        before = BeforeGeometry{params.topology, {}};
        for (const auto& e : elements) {
            const std::string name(e.name, strnlen(e.name, sizeof e.name));
            if (e.name_length >= name.size()) return fail(IV_ERROR_INVALID, "the name of an input");
            before->inputs.push_back({name.substr(0, e.name_length), static_cast<uint32_t>(std::stoul(name.substr(e.name_length))), e.format, e.slot, e.offset, e.per_instance != 0, e.step});
        }
    }
    ShaderCache::Shared converted, converted_pixel, converted_geometry;
    Convert([&] {
        converted = shaders.Get(Bytes(params.vertex_shader, params.vertex_shader_size), ShaderStage::kVertex, problem, before ? &*before : nullptr);
        if (converted && params.pixel_shader) converted_pixel = shaders.Get(Bytes(params.pixel_shader, params.pixel_shader_size), ShaderStage::kPixel, problem);
        if (converted && before) converted_geometry = shaders.Get(Bytes(params.geometry_shader, params.geometry_shader_size), ShaderStage::kGeometry, problem);
    });
    const iv_status refused = params.saved_size ? IV_ERROR_INVALID : IV_ERROR_UNSUPPORTED;
    if (!converted) return fail(refused, "vertex shader: " + problem);
    if (!converted_pixel && params.pixel_shader) return fail(refused, "pixel shader: " + problem);
    if (!converted_geometry && before) return fail(refused, "geometry shader: " + problem);
    const MetalShader& vertex = converted->shader;
    pipeline->needs_draw_params = vertex.needs_draw_params;
    for (const auto& shader : {converted, converted_pixel, converted_geometry})
        if (shader) pipeline->shaders.push_back(shader);
    pipeline->topology = params.topology;

    problem = "a converted shader has no function";
    const auto vertex_function = before ? NS::SharedPtr<MTL::Function>() : LoadFunction(device->metal.get(), vertex, problem);
    const auto pixel_function = params.pixel_shader ? LoadFunction(device->metal.get(), converted_pixel->shader, problem) : NS::SharedPtr<MTL::Function>();
    if ((!vertex_function && !before) || (params.pixel_shader && !pixel_function)) return fail(IV_ERROR_FAILED, problem);

    // Metal has another description for each kind of pipeline. Only one of them is used.
    const auto descriptor = Own(MTL::RenderPipelineDescriptor::alloc()->init());
    const auto mesh_descriptor = Own(MTL::MeshRenderPipelineDescriptor::alloc()->init());
    descriptor->setVertexFunction(vertex_function.get());
    descriptor->setFragmentFunction(pixel_function.get());
    descriptor->setInputPrimitiveTopology(params.topology == 2 ? MTL::PrimitiveTopologyClassLine : MTL::PrimitiveTopologyClassTriangle);
    if (before) {
        mesh_descriptor->setRasterSampleCount(params.samples);
        mesh_descriptor->setAlphaToCoverageEnabled(params.alpha_to_coverage != 0);
    } else {
        descriptor->setRasterSampleCount(params.samples);
        descriptor->setAlphaToCoverageEnabled(params.alpha_to_coverage != 0);
    }
    for (size_t i = 0; i < pipeline->targets.size(); ++i) {
        if (pipeline->targets[i] == MTL::PixelFormatInvalid) continue;
        auto* target = (before ? mesh_descriptor->colorAttachments() : descriptor->colorAttachments())->object(i);
        target->setPixelFormat(pipeline->targets[i]);
        target->setWriteMask(ToWriteMask(params.targets[i].write_mask));
        if (!SetBlending(target, params.targets[i].blend)) return fail(IV_ERROR_INVALID, "the way of blending");
    }

    // Direct3D ignores the depth of a shader when there is no depth test. Metal demands a depth buffer for it, so there is
    // one that changes nothing.
    pipeline->ignored_depth = !params.depth_format && params.pixel_shader && WritesDepth(Bytes(params.pixel_shader, params.pixel_shader_size));
    const uint32_t depth_format = pipeline->ignored_depth ? kIgnoredDepth : params.depth_format;
    const uint32_t depth_compare = pipeline->ignored_depth ? 8 : params.depth_compare;  // 8: always
    if (depth_format) {
        pipeline->depth_format = ToMetalFormat(depth_format);
        if (!IsDepth(pipeline->depth_format)) return fail(IV_ERROR_UNSUPPORTED, "the depth format");
        if (depth_compare < 1 || depth_compare > 8) return fail(IV_ERROR_INVALID, "the depth comparison");
        if (before) mesh_descriptor->setDepthAttachmentPixelFormat(pipeline->depth_format);
        else descriptor->setDepthAttachmentPixelFormat(pipeline->depth_format);
        if (HasStencil(pipeline->depth_format)) {
            if (before) mesh_descriptor->setStencilAttachmentPixelFormat(pipeline->depth_format);
            else descriptor->setStencilAttachmentPixelFormat(pipeline->depth_format);
        }
        const auto depth = Own(MTL::DepthStencilDescriptor::alloc()->init());
        depth->setDepthCompareFunction(ToMetalCompare(depth_compare));
        depth->setDepthWriteEnabled(!pipeline->ignored_depth && params.depth_write != 0);
        if (params.stencil && !pipeline->ignored_depth) {
            const auto front = ToStencil(params.front, params.stencil_read_mask, params.stencil_write_mask), back = ToStencil(params.back, params.stencil_read_mask, params.stencil_write_mask);
            if (!front || !back || !HasStencil(pipeline->depth_format)) return fail(IV_ERROR_INVALID, "the stencil test");
            depth->setFrontFaceStencil(front.get());
            depth->setBackFaceStencil(back.get());
        }
        pipeline->depth = Own(device->metal->newDepthStencilState(depth.get()));
        if (!pipeline->depth) return fail(IV_ERROR_OUT_OF_MEMORY, "the depth state");
    }

    // Direct3D joins vertex buffers and shader by name, Metal by number. The converter knows the numbers.
    const auto layout = Own(MTL::VertexDescriptor::alloc()->init());
    for (const auto& input : vertex.inputs) {
        const auto element = std::find_if(elements.begin(), elements.end(), [&](const iv_input_element& e) { return input.name == e.name; });
        if (element == elements.end()) return fail(IV_ERROR_INVALID, "the vertex shader reads " + input.name + ", which is not in the input layout");
        const MTL::VertexFormat format = ToVertexFormat(element->format);
        if (format == MTL::VertexFormatInvalid) return fail(IV_ERROR_UNSUPPORTED, "the vertex format of " + input.name);
        if (element->slot >= 16) return fail(IV_ERROR_INVALID, "the vertex buffer slot of " + input.name);
        const NS::UInteger buffer = kIRVertexBufferBindPoint + element->slot;
        auto* attribute = layout->attributes()->object(kIRStageInAttributeStartIndex + input.attribute);
        attribute->setFormat(format);
        attribute->setOffset(element->offset);
        attribute->setBufferIndex(buffer);
        // Direct3D gives the distance between vertices with the buffer, not with the pipeline.
        auto* steps = layout->layouts()->object(buffer);
        steps->setStride(MTL::BufferLayoutStrideDynamic);
        steps->setStepFunction(element->per_instance ? MTL::VertexStepFunctionPerInstance : MTL::VertexStepFunctionPerVertex);
        // When all instances share a value, it is that of the first one. Metal's way for this ignores which one is first, so
        // let the next value come after more instances than there can be.
        steps->setStepRate(!element->per_instance ? 1 : element->step ? element->step : INT32_MAX);
        pipeline->vertex_slots |= 1u << element->slot;
    }
    if (before) {
        pipeline->metal = MakeMeshPipeline(device->metal.get(), mesh_descriptor.get(), vertex, converted_geometry->shader, pixel_function.get(), *pipeline, problem);
        if (!pipeline->metal) return fail(IV_ERROR_FAILED, problem);
        params.pipeline = ToHandle(pipeline.release());
        return IV_OK;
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
    if (compute) shaders.push_back(compute->shader.lock());
    else for (const auto& shader : pipeline->shaders) shaders.push_back(shader.lock());
    if (std::find(shaders.begin(), shaders.end(), nullptr) != shaders.end()) return IV_ERROR_UNSUPPORTED;  // forgotten
    const std::vector<uint8_t> saved = ShaderCache::Save(shaders);
    const uint64_t room = std::exchange(params.size, saved.size());
    if (!params.memory) return IV_OK;
    if (room < saved.size()) return IV_ERROR_INVALID;
    memcpy(reinterpret_cast<void*>(params.memory), saved.data(), saved.size());
    return IV_OK;
}

}  // namespace ironveil::metal
