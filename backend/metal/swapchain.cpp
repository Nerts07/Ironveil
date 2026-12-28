// Shows finished pictures in a window.
//
// A Direct3D program owns a fixed set of back buffers and expects them to stay the same. A Metal layer hands out a new
// image for every frame instead. So the back buffers are our own textures, and Present copies one into the layer.
#include "backend.h"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstdio>
#include <thread>

namespace ironveil::metal {
namespace {

// A back buffer with more than 8 bits for each colour gets a layer with 10. Displays do not show more than that.
constexpr MTL::PixelFormat kLayerFormats[2] = {MTL::PixelFormatBGRA8Unorm, MTL::PixelFormatBGR10A2Unorm};
size_t LayerFor(MTL::PixelFormat picture) { return picture == MTL::PixelFormatRGBA8Unorm || picture == MTL::PixelFormatBGRA8Unorm ? 0 : 1; }
constexpr uint8_t kPresentLibrary[] = {
#include "present_metallib.inc"
};

void MakePresentPipeline(Device& device) {
    NS::Error* error = nullptr;
    dispatch_data_t data = dispatch_data_create(kPresentLibrary, sizeof kPresentLibrary, nullptr, DISPATCH_DATA_DESTRUCTOR_DEFAULT);
    const auto library = Own(device.metal->newLibrary(data, &error));
    dispatch_release(data);
    if (library) {
        const auto vertex = Own(library->newFunction(Text("present_vertex")));
        const auto fragment = Own(library->newFunction(Text("present_fragment")));
        const auto descriptor = Own(MTL::RenderPipelineDescriptor::alloc()->init());
        descriptor->setLabel(Text("present"));
        descriptor->setVertexFunction(vertex.get());
        descriptor->setFragmentFunction(fragment.get());
        for (size_t i = 0; i < 2; ++i) {
            descriptor->colorAttachments()->object(0)->setPixelFormat(kLayerFormats[i]);
            device.present_pipelines[i] = Own(device.metal->newRenderPipelineState(descriptor.get(), &error));
        }
    }
    if (!device.present_pipelines[0] || !device.present_pipelines[1])
        fprintf(stderr, "ironveil: error: no pipeline to present with: %s\n", error ? error->localizedDescription()->utf8String() : "?");
}

}  // namespace

void Pace::Wait(double interval) {
    if (interval <= 0) return;
    const auto step = std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(interval * 0.99));
    // The plan goes on from the last picture and not from now, so small delays do not add up. After a long pause it starts anew.
    next_ = std::max(next_ + step, std::chrono::steady_clock::now() - 3 * step);
    std::this_thread::sleep_until(next_);
}

iv_status CreateSwapChain(iv_swapchain_create_params& params) {
    auto* queue = Get<Queue>(params.queue);
    if (!queue) return IV_ERROR_INVALID;
    if (ToMetalFormat(params.format) == MTL::PixelFormatInvalid) return IV_ERROR_UNSUPPORTED;
    std::call_once(queue->device->present_once, MakePresentPipeline, std::ref(*queue->device));
    if (!queue->device->present_pipelines[0] || !queue->device->present_pipelines[1]) return IV_ERROR_FAILED;

    auto swapchain = std::make_unique<SwapChain>();
    swapchain->queue = queue;
    if (params.scaling > IV_SCALING_NONE) return IV_ERROR_UNSUPPORTED;
    swapchain->stretch = params.scaling == IV_SCALING_STRETCH;
    swapchain->surface = OpenWindowSurface(params.window);
    if (!swapchain->surface) return IV_ERROR_INVALID;
    CA::MetalLayer* layer = swapchain->surface->Layer();
    PrepareLayer(layer, queue->device->metal.get());
    params.swapchain = ToHandle(swapchain.release());
    return IV_OK;
}

namespace {
// For tests: IRONVEIL_PICTURE=/path/file.raw saves the picture that the program shows as number IRONVEIL_PICTURE_FRAME
// (or 60), before macOS scales it. tests/samples/compare_pictures.cpp reads the format.
void SavePicture(Queue& queue, const Texture& texture) {
    static const char* const path = getenv("IRONVEIL_PICTURE");
    static std::atomic<int> count = 0;
    if (!path) return;
    static const int wanted = [] { const char* frame = getenv("IRONVEIL_PICTURE_FRAME"); return frame ? atoi(frame) : 60; }();
    if (++count != wanted) return;
    const MTL::PixelFormat format = texture.metal->pixelFormat();
    const uint32_t dxgi = format == MTL::PixelFormatRGBA8Unorm ? 28 : format == MTL::PixelFormatBGRA8Unorm ? 87 : format == MTL::PixelFormatRGB10A2Unorm ? 24 : 10;
    const size_t width = texture.metal->width(), height = texture.metal->height(), row = width * BytesPerBlock(format);
    const auto buffer = Own(queue.device->metal->newBuffer(row * height, MTL::ResourceStorageModeShared));
    auto* commands = queue.metal->commandBuffer();
    if (!buffer || !commands) return;
    auto* encoder = commands->blitCommandEncoder();
    encoder->waitForFence(queue.order.get());
    encoder->copyFromTexture(texture.metal.get(), 0, 0, MTL::Origin(0, 0, 0), MTL::Size(width, height, 1), buffer.get(), 0, row, 0);
    encoder->endEncoding();
    queue.device->Commit(commands);
    commands->waitUntilCompleted();
    if (FILE* file = fopen(path, "wb")) {
        fprintf(file, "PICTURE %zu %zu %u %zu\n", width, height, dxgi, row);
        const bool good = fwrite(buffer->contents(), 1, row * height, file) == row * height;
        if (!fclose(file) && good) fprintf(stderr, "ironveil: info: saved the picture\n");
    }
}
}  // namespace

iv_status Present(const iv_swapchain_present_params& params) {
    auto* swapchain = Get<SwapChain>(params.swapchain);
    const auto* texture = Get<Texture>(params.texture);
    if (!swapchain || !texture) return IV_ERROR_INVALID;
    Device& device = *swapchain->queue->device;
    if (const iv_status status = device.status->load(); status != IV_OK) return status;

    SavePicture(*swapchain->queue, *texture);

    // The layer fits its image into the window, or puts it at the top left. So give it the size the program draws at.
    swapchain->surface->BeforePresent();
    CA::MetalLayer* layer = swapchain->surface->Layer();
    const MTL::PixelFormat format = texture->metal->pixelFormat();
    UpdateLayer(layer, kLayerFormats[LayerFor(format)], texture->metal->width(), texture->metal->height(), params.wait_for_display != 0, swapchain->stretch);

    // The window can move to another display, so ask again twice a second.
    if (swapchain->presents++ % 30 == 0) LookUpDisplay(layer, swapchain->interval);
    if (params.wait_for_display) swapchain->pace.Wait(*swapchain->interval);
    CA::MetalDrawable* drawable = layer->nextDrawable();
    if (!drawable) return IV_ERROR_NOT_VISIBLE;

    auto* commands = swapchain->queue->metal->commandBuffer();
    if (!commands) return IV_ERROR_OUT_OF_MEMORY;
    Watch(device, commands);
    auto* pass = MTL::RenderPassDescriptor::renderPassDescriptor();
    auto* target = pass->colorAttachments()->object(0);
    target->setTexture(drawable->texture());
    target->setLoadAction(MTL::LoadActionDontCare);  // every pixel is drawn over
    target->setStoreAction(MTL::StoreActionStore);
    auto* encoder = commands->renderCommandEncoder(pass);
    encoder->setLabel(Text("present"));
    encoder->setRenderPipelineState(device.present_pipelines[LayerFor(format)].get());
    encoder->setFragmentTexture(texture->metal.get(), 0);
    // In a swap chain, Direct3D takes numbers of this format as amounts of light, and all others as sRGB colours.
    const uint32_t is_light = format == MTL::PixelFormatRGBA16Float;
    encoder->setFragmentBytes(&is_light, sizeof is_light, 0);
    encoder->drawPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(0), NS::UInteger(3));
    encoder->endEncoding();
    commands->presentDrawable(drawable);
    device.Commit(commands);
    return IV_OK;
}

}  // namespace ironveil::metal
