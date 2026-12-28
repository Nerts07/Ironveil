// Loads the programs of kernels.metal, which are built into the library.
#include "backend.h"

#include <cstdio>

namespace ironveil::metal {
namespace {

constexpr uint8_t kLibrary[] = {
#include "kernels_metallib.inc"
};

}  // namespace

const Kernels* Device::GetKernels() {
    std::call_once(kernels_once, [this] {
        NS::Error* error = nullptr;
        dispatch_data_t data = dispatch_data_create(kLibrary, sizeof kLibrary, nullptr, DISPATCH_DATA_DESTRUCTOR_DEFAULT);
        const auto library = Own(metal->newLibrary(data, &error));
        dispatch_release(data);
        bool good = static_cast<bool>(library);
        const auto load = [&](const char* name) {
            const auto function = good ? Own(library->newFunction(Text(name))) : NS::SharedPtr<MTL::Function>();
            auto kernel = function ? Own(metal->newComputePipelineState(function.get(), &error)) : Kernels::Kernel();
            good = good && kernel;
            return kernel;
        };
        auto all = std::make_unique<Kernels>();
        all->prepare_indirect = load("prepare_indirect");
        all->read_predicate = load("read_predicate");
        all->add_pixels = load("add_pixels");
        all->answer_yes_or_no = load("answer_yes_or_no");
        all->clear_words = load("clear_words");
        all->copy_bytes = load("copy_bytes");
        const char* const textures[] = {"clear_texture_float", "clear_texture_uint", "clear_texture_int"};
        const char* const volumes[] = {"clear_volume_float", "clear_volume_uint", "clear_volume_int"};
        const char* const values[] = {"clear_values_float", "clear_values_uint", "clear_values_int"};
        for (size_t i = 0; i < 3; ++i) {
            all->clear_texture[i] = load(textures[i]);
            all->clear_volume[i] = load(volumes[i]);
            all->clear_values[i] = load(values[i]);
        }
        all->library = library;
        if (good) kernels = std::move(all);
        else fprintf(stderr, "ironveil: error: the engine's own GPU programs do not work: %s\n", error ? error->localizedDescription()->utf8String() : "?");
    });
    return kernels.get();
}

const Device::PartClear* Device::GetClear(MTL::PixelFormat format, uint32_t samples) {
    const Kernels* own = GetKernels();
    if (!own) return nullptr;
    const std::lock_guard lock(clears_mutex);
    PartClear& clear = clears[{format, samples}];
    if (clear.pipeline) return &clear;
    const bool depth = IsDepth(format);
    const char* const names[] = {"clear_fragment_float", "clear_fragment_uint", "clear_fragment_int"};
    const auto vertex = Own(own->library->newFunction(Text("clear_vertex")));
    const auto fragment = depth ? NS::SharedPtr<MTL::Function>() : Own(own->library->newFunction(Text(names[static_cast<size_t>(KindOf(format))])));
    const auto descriptor = Own(MTL::RenderPipelineDescriptor::alloc()->init());
    descriptor->setLabel(Text("clear a part"));
    descriptor->setVertexFunction(vertex.get());
    descriptor->setFragmentFunction(fragment.get());
    descriptor->setRasterSampleCount(samples);
    descriptor->setInputPrimitiveTopology(MTL::PrimitiveTopologyClassTriangle);  // needed to choose a layer
    if (!depth) descriptor->colorAttachments()->object(0)->setPixelFormat(format);
    if (depth) descriptor->setDepthAttachmentPixelFormat(format);
    if (HasStencil(format)) descriptor->setStencilAttachmentPixelFormat(format);
    NS::Error* error = nullptr;
    auto pipeline = Own(metal->newRenderPipelineState(descriptor.get(), &error));
    if (!pipeline) {
        fprintf(stderr, "ironveil: error: no pipeline to clear a part with: %s\n", error ? error->localizedDescription()->utf8String() : "?");
        return nullptr;
    }
    for (uint32_t what = 1; depth && what < 4; ++what) {
        const auto state = Own(MTL::DepthStencilDescriptor::alloc()->init());
        state->setDepthCompareFunction(MTL::CompareFunctionAlways);
        state->setDepthWriteEnabled(what & IV_CLEAR_DEPTH);
        if (what & IV_CLEAR_STENCIL && HasStencil(format)) {
            const auto face = Own(MTL::StencilDescriptor::alloc()->init());
            face->setDepthStencilPassOperation(MTL::StencilOperationReplace);
            state->setFrontFaceStencil(face.get());
            state->setBackFaceStencil(face.get());
        }
        clear.states[what] = Own(metal->newDepthStencilState(state.get()));
    }
    clear.pipeline = pipeline;
    return &clear;
}

}  // namespace ironveil::metal
