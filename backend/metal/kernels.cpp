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
        const char* const values[] = {"clear_values_float", "clear_values_uint", "clear_values_int"};
        for (size_t i = 0; i < 3; ++i) {
            all->clear_texture[i] = load(textures[i]);
            all->clear_values[i] = load(values[i]);
        }
        if (good) kernels = std::move(all);
        else fprintf(stderr, "ironveil: error: the engine's own GPU programs do not work: %s\n", error ? error->localizedDescription()->utf8String() : "?");
    });
    return kernels.get();
}

}  // namespace ironveil::metal
