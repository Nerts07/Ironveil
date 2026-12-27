// Milestones 1 and 2: draws a triangle in a window with Metal alone, through metal-cpp.
//
// Usage: metal_triangle [--dxil] [--frames N] [--check] [--save FILE.png] [--wrong-format]
//   --dxil           use the shaders of a Windows program, converted when this starts, instead of the Metal ones
//   --frames N       stop after N frames. Without it, the window stays open until it is closed.
//   --check          read the last frame back from the GPU and compare every pixel with the expected triangle
//   --save           write the checked frame to a PNG file
//   --wrong-format   make a mistake on purpose, to prove that Metal's validation would notice one
#include <CoreGraphics/CoreGraphics.h>
#include <ImageIO/ImageIO.h>

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include <Foundation/Foundation.hpp>
#include <Metal/Metal.hpp>
#include <QuartzCore/QuartzCore.hpp>
#include <metal_irconverter_runtime/metal_irconverter_runtime.h>

#include "shader_converter.h"
#include "window.h"

namespace {

constexpr MTL::PixelFormat kFormat = MTL::PixelFormatBGRA8Unorm;
constexpr int kClear[3] = {51, 102, 153};
constexpr int kTriangle[3] = {255, 128, 0};

// Metal calls completion handlers on a thread of its own, so this is atomic. It is global because a handler may still
// be running while main ends.
std::atomic<int> gpu_errors{0};

struct Options {
    int frames = 0;
    bool check = false;
    bool wrong_format = false;
    bool dxil = false;
    const char* save = nullptr;
};

[[noreturn]] void Fail(const char* what, const NS::Error* error = nullptr) {
    fprintf(stderr, "FAIL %s%s%s\n", what, error ? ": " : "", error ? error->localizedDescription()->utf8String() : "");
    exit(1);
}

Options ParseOptions(int argc, char** argv) {
    Options options;
    for (int i = 1; i < argc; ++i) {
        const bool more = i + 1 < argc;
        if (!strcmp(argv[i], "--frames") && more) options.frames = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--check")) options.check = true;
        else if (!strcmp(argv[i], "--save") && more) options.save = argv[++i];
        else if (!strcmp(argv[i], "--dxil")) options.dxil = true;
        else if (!strcmp(argv[i], "--wrong-format")) options.wrong_format = true;
        else Fail((std::string("unknown option ") + argv[i]).c_str());
    }
    if (options.save) options.check = true;
    if (options.check && options.frames < 1) options.frames = 1;
    return options;
}

// Metal objects are counted: one from a function named new, alloc or copy is ours to release, and SharedPtr does that.
// Anything else belongs to the autorelease pool, which releases it when the pool ends.
template <typename T>
NS::SharedPtr<T> Own(T* object) { return NS::TransferPtr(object); }

NS::String* Text(const char* text) { return NS::String::string(text, NS::UTF8StringEncoding); }

// The shaders of milestone 1, written in Metal's own language and compiled by Xcode.
NS::SharedPtr<MTL::Function> LoadMetalFunction(MTL::Device* device, const char* name) {
    NS::Error* error = nullptr;
    auto library = Own(device->newLibrary(NS::URL::fileURLWithPath(Text(TRIANGLE_METALLIB)), &error));
    if (!library) Fail("could not load the shaders", error);
    return Own(library->newFunction(Text(name)));
}

// The shaders of milestone 2, compiled for Windows. This is what the engine does with a game's shaders.
NS::SharedPtr<MTL::Function> ConvertDxilFunction(MTL::Device* device, const char* file, ironveil::ShaderStage stage,
                                                 bool& needs_draw_params) {
    const std::string path = std::string(TRIANGLE_DXIL_FOLDER) + "/" + file;
    std::ifstream stream(path, std::ios::binary);
    const std::vector<uint8_t> dxil{std::istreambuf_iterator<char>(stream), {}};
    if (dxil.empty()) Fail(("could not read " + path).c_str());
    const ironveil::MetalShader shader = ironveil::ConvertShader(dxil, stage);
    if (!shader) Fail((std::string(file) + ": " + shader.error).c_str());

    NS::Error* error = nullptr;
    dispatch_data_t data = dispatch_data_create(shader.metallib.data(), shader.metallib.size(), nullptr,
                                                DISPATCH_DATA_DESTRUCTOR_DEFAULT);  // makes a copy
    auto library = Own(device->newLibrary(data, &error));
    dispatch_release(data);
    if (!library) Fail("Metal refused the converted shader", error);
    printf("converted %s: %zu bytes of DXIL to %zu bytes of metallib, function %s\n", file, dxil.size(),
           shader.metallib.size(), shader.entry_point.c_str());
    needs_draw_params |= shader.needs_draw_params;
    return Own(library->newFunction(Text(shader.entry_point.c_str())));
}

struct Pipeline {
    NS::SharedPtr<MTL::RenderPipelineState> state;
    bool needs_draw_params = false;
};

Pipeline MakePipeline(MTL::Device* device, MTL::PixelFormat format, bool dxil) {
    NS::Error* error = nullptr;
    Pipeline pipeline;
    auto vertex = dxil ? ConvertDxilFunction(device, "triangle.vertex.dxil", ironveil::ShaderStage::kVertex, pipeline.needs_draw_params)
                       : LoadMetalFunction(device, "triangle_vertex");
    auto fragment = dxil ? ConvertDxilFunction(device, "triangle.pixel.dxil", ironveil::ShaderStage::kPixel, pipeline.needs_draw_params)
                         : LoadMetalFunction(device, "triangle_fragment");
    if (!vertex || !fragment) Fail("a shader function is missing");

    auto descriptor = Own(MTL::RenderPipelineDescriptor::alloc()->init());
    descriptor->setLabel(Text("triangle"));
    descriptor->setVertexFunction(vertex.get());
    descriptor->setFragmentFunction(fragment.get());
    descriptor->colorAttachments()->object(0)->setPixelFormat(format);
    pipeline.state = Own(device->newRenderPipelineState(descriptor.get(), &error));
    if (!pipeline.state) Fail("could not make the pipeline", error);
    return pipeline;
}

void Draw(MTL::CommandBuffer* commands, const Pipeline& pipeline, MTL::Texture* target) {
    auto* pass = MTL::RenderPassDescriptor::renderPassDescriptor();
    auto* color = pass->colorAttachments()->object(0);
    color->setTexture(target);
    color->setLoadAction(MTL::LoadActionClear);
    color->setClearColor(MTL::ClearColor(kClear[0] / 255.0, kClear[1] / 255.0, kClear[2] / 255.0, 1.0));
    color->setStoreAction(MTL::StoreActionStore);

    auto* encoder = commands->renderCommandEncoder(pass);
    encoder->setLabel(Text("triangle"));
    encoder->setRenderPipelineState(pipeline.state.get());
    if (pipeline.needs_draw_params) {
        IRRuntimeDrawPrimitives(encoder, MTL::PrimitiveTypeTriangle, uint64_t{0}, uint64_t{3});
    } else {
        encoder->drawPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(0), NS::UInteger(3));
    }
    encoder->endEncoding();
}

struct Image {
    size_t width = 0, height = 0, pitch = 0;
    std::vector<uint8_t> bgra;
};

// Adds a copy of the picture to memory that the CPU can read.
NS::SharedPtr<MTL::Buffer> CopyToCpu(MTL::Device* device, MTL::CommandBuffer* commands, MTL::Texture* picture, Image& image) {
    image.width = picture->width();
    image.height = picture->height();
    image.pitch = (image.width * 4 + 255) & ~size_t(255);
    auto buffer = Own(device->newBuffer(image.pitch * image.height, MTL::ResourceStorageModeShared));
    auto* encoder = commands->blitCommandEncoder();
    encoder->copyFromTexture(picture, 0, 0, MTL::Origin(0, 0, 0), MTL::Size(image.width, image.height, 1), buffer.get(), 0,
                             image.pitch, image.pitch * image.height);
    encoder->endEncoding();
    return buffer;
}

// Works out from the corners alone which pixels must be triangle. Pixels closer than one pixel to an edge may be either.
bool CheckPicture(const Image& image) {
    const double w = static_cast<double>(image.width), h = static_cast<double>(image.height);
    const double x[3] = {0.5 * w, 0.875 * w, 0.125 * w}, y[3] = {0.125 * h, 0.875 * h, 0.875 * h};
    size_t wrong = 0, inside_count = 0, skipped = 0;
    for (size_t row = 0; row < image.height; ++row) {
        for (size_t column = 0; column < image.width; ++column) {
            const double px = static_cast<double>(column) + 0.5, py = static_cast<double>(row) + 0.5;
            double nearest = 1e9;  // distance to the closest edge line, positive inside
            for (int i = 0; i < 3; ++i) {
                const int j = (i + 1) % 3;
                const double ex = x[j] - x[i], ey = y[j] - y[i];
                nearest = std::min(nearest, (ex * (py - y[i]) - ey * (px - x[i])) / std::hypot(ex, ey));
            }
            if (std::abs(nearest) < 1) { ++skipped; continue; }
            const int* expected = nearest > 0 ? kTriangle : kClear;
            inside_count += nearest > 0;
            const uint8_t* pixel = &image.bgra[row * image.pitch + column * 4];
            for (int channel = 0; channel < 3; ++channel) {
                if (std::abs(pixel[2 - channel] - expected[channel]) <= 1) continue;
                if (!wrong++)
                    fprintf(stderr, "first wrong pixel at %zu,%zu: got %d,%d,%d expected %d,%d,%d\n", column, row, pixel[2],
                            pixel[1], pixel[0], expected[0], expected[1], expected[2]);
                break;
            }
        }
    }
    printf("%s picture %zux%zu: %zu wrong pixels, %zu in the triangle, %zu on its edge\n", wrong ? "FAIL" : "PASS",
           image.width, image.height, wrong, inside_count, skipped);
    return wrong == 0 && inside_count > 0;
}

void SavePng(const Image& image, const char* path) {
    CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGDataProviderRef data = CGDataProviderCreateWithData(nullptr, image.bgra.data(), image.bgra.size(), nullptr);
    const CGBitmapInfo layout = static_cast<CGBitmapInfo>(kCGImageAlphaNoneSkipFirst) | kCGBitmapByteOrder32Little;
    CGImageRef picture = CGImageCreate(image.width, image.height, 8, 32, image.pitch, space, layout, data, nullptr, false,
                                       kCGRenderingIntentDefault);
    CFURLRef url = CFURLCreateFromFileSystemRepresentation(nullptr, reinterpret_cast<const UInt8*>(path),
                                                           static_cast<CFIndex>(strlen(path)), false);
    CGImageDestinationRef file = CGImageDestinationCreateWithURL(url, CFSTR("public.png"), 1, nullptr);
    bool saved = false;
    if (file) {
        CGImageDestinationAddImage(file, picture, nullptr);
        saved = CGImageDestinationFinalize(file);
        CFRelease(file);
    }
    CFRelease(url);
    CGImageRelease(picture);
    CGDataProviderRelease(data);
    CGColorSpaceRelease(space);
    if (!saved) Fail("could not save the picture");
}

}  // namespace

int main(int argc, char** argv) {
    const Options options = ParseOptions(argc, argv);
    auto pool = Own(NS::AutoreleasePool::alloc()->init());

    auto device = Own(MTL::CreateSystemDefaultDevice());
    if (!device) Fail("this Mac has no Metal device");
    auto queue = Own(device->newCommandQueue());
    const Pipeline pipeline = MakePipeline(device.get(), options.wrong_format ? MTL::PixelFormatRGBA16Float : kFormat,
                                 options.dxil);

    Window window("Ironveil: Metal triangle", 640, 480, options.frames ? Window::Start::kInBackground : Window::Start::kInFront);
    CA::MetalLayer* layer = window.Layer();
    layer->setDevice(device.get());
    layer->setPixelFormat(kFormat);
    layer->setFramebufferOnly(!options.check);  // allows faster drawing when nobody reads the picture back
    printf("drawing on %s\n", device->name()->utf8String());

    int frame = 0;
    bool ok = true;
    CGSize drawn = {0, 0};
    while (true) {
        auto frame_pool = Own(NS::AutoreleasePool::alloc()->init());
        // A hidden window sleeps instead of wasting power, once it has a picture of the right size to show.
        const CGSize size = layer->drawableSize();
        const bool stale = size.width != drawn.width || size.height != drawn.height;
        const bool draw = options.frames || stale || window.Visible();
        if (!window.PumpEvents(draw ? 0 : 0.25)) break;
        if (!draw) continue;

        // Waits for the display when three pictures are already on their way, which holds the loop at its refresh rate.
        CA::MetalDrawable* drawable = layer->nextDrawable();
        if (!drawable) continue;
        drawn = size;
        const bool last = options.frames && frame + 1 == options.frames;

        auto* commands = queue->commandBuffer();
        Draw(commands, pipeline, drawable->texture());
        Image image;
        NS::SharedPtr<MTL::Buffer> copy;
        if (last && options.check) copy = CopyToCpu(device.get(), commands, drawable->texture(), image);
        commands->presentDrawable(drawable);
        commands->addCompletedHandler([](MTL::CommandBuffer* done) {
            if (done->status() != MTL::CommandBufferStatusError) return;
            ++gpu_errors;
            fprintf(stderr, "GPU error: %s\n", done->error()->localizedDescription()->utf8String());
        });
        commands->commit();
        ++frame;
        if (!last) continue;

        commands->waitUntilCompleted();
        if (copy) {
            const auto* bytes = static_cast<const uint8_t*>(copy->contents());
            image.bgra.assign(bytes, bytes + copy->length());
            ok = CheckPicture(image);
            if (options.save) SavePng(image, options.save);
        }
        break;
    }
    // The queue works in order, so when this empty command buffer is done, every frame before it is too.
    auto* final = queue->commandBuffer();
    final->commit();
    final->waitUntilCompleted();

    if (options.frames && frame < options.frames) Fail("the window was closed before the test ended");
    if (gpu_errors) Fail("the GPU reported errors");
    printf("DONE %d frames\n", frame);
    return ok ? 0 : 1;
}
