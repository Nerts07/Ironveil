#include "backend.h"

#include <cstring>
#include <string>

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

MTL::ColorWriteMask ToWriteMask(uint32_t mask) {
    MTL::ColorWriteMask result = MTL::ColorWriteMaskNone;
    if (mask & 1) result |= MTL::ColorWriteMaskRed;
    if (mask & 2) result |= MTL::ColorWriteMaskGreen;
    if (mask & 4) result |= MTL::ColorWriteMaskBlue;
    if (mask & 8) result |= MTL::ColorWriteMaskAlpha;
    return result;
}

}  // namespace

iv_status CreatePipeline(iv_pipeline_create_params& params) {
    auto* device = Get<Device>(params.device);
    if (!device) return IV_ERROR_INVALID;
    const auto fail = [&](iv_status status, const std::string& why) {
        strlcpy(params.message, why.c_str(), sizeof params.message);
        return status;
    };

    auto pipeline = std::make_unique<Pipeline>();
    pipeline->target_format = ToMetalFormat(params.target_format);
    if (pipeline->target_format == MTL::PixelFormatInvalid) return fail(IV_ERROR_UNSUPPORTED, "the render target format");
    switch (params.cull_mode) {
    case IV_CULL_NONE: pipeline->cull_mode = MTL::CullModeNone; break;
    case IV_CULL_FRONT: pipeline->cull_mode = MTL::CullModeFront; break;
    case IV_CULL_BACK: pipeline->cull_mode = MTL::CullModeBack; break;
    default: return fail(IV_ERROR_INVALID, "the cull mode");
    }
    pipeline->front = params.front_counter_clockwise ? MTL::WindingCounterClockwise : MTL::WindingClockwise;
    pipeline->depth_clip = params.depth_clip ? MTL::DepthClipModeClip : MTL::DepthClipModeClamp;

    const auto root_signature = Bytes(params.root_signature, params.root_signature_size);
    const MetalShader vertex = ConvertShader(Bytes(params.vertex_shader, params.vertex_shader_size), ShaderStage::kVertex, root_signature);
    if (!vertex) return fail(IV_ERROR_UNSUPPORTED, "vertex shader: " + vertex.error);
    const MetalShader pixel = ConvertShader(Bytes(params.pixel_shader, params.pixel_shader_size), ShaderStage::kPixel, root_signature);
    if (!pixel) return fail(IV_ERROR_UNSUPPORTED, "pixel shader: " + pixel.error);
    pipeline->needs_draw_params = vertex.needs_draw_params;

    std::string problem = "a converted shader has no function";
    const auto vertex_function = LoadFunction(device->metal.get(), vertex, problem);
    const auto pixel_function = LoadFunction(device->metal.get(), pixel, problem);
    if (!vertex_function || !pixel_function) return fail(IV_ERROR_FAILED, problem);

    const auto descriptor = Own(MTL::RenderPipelineDescriptor::alloc()->init());
    descriptor->setVertexFunction(vertex_function.get());
    descriptor->setFragmentFunction(pixel_function.get());
    descriptor->setInputPrimitiveTopology(MTL::PrimitiveTopologyClassTriangle);
    auto* target = descriptor->colorAttachments()->object(0);
    target->setPixelFormat(pipeline->target_format);
    target->setWriteMask(ToWriteMask(params.write_mask));
    NS::Error* error = nullptr;
    pipeline->metal = Own(device->metal->newRenderPipelineState(descriptor.get(), &error));
    if (!pipeline->metal)
        return fail(IV_ERROR_FAILED, std::string("Metal: ") + (error ? error->localizedDescription()->utf8String() : "?"));
    params.pipeline = ToHandle(pipeline.release());
    return IV_OK;
}

}  // namespace ironveil::metal
