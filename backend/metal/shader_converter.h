// Turns the shaders of a Windows game into shaders that Metal can load.
//
// A D3D12 game brings compiled shaders in a container, which holds either DXIL (shader model 6, supported) or the older
// DXBC (shader model 5 and below, not supported yet). Apple's Metal shader converter does the translation.
#pragma once
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace ironveil {

enum class ShaderStage { kVertex, kPixel, kCompute };

struct MetalShader {
    std::vector<uint8_t> metallib;  // a complete Metal library with one function
    std::string entry_point;        // the name of that function
    std::string error;              // why it failed, or empty
    // A vertex shader that reads the draw's own numbers. Draw it with IRRuntimeDrawPrimitives, which supplies them.
    bool needs_draw_params = false;
    // What a vertex shader reads from vertex buffers: a name such as texcoord0, and the number Metal gives it.
    struct Input { std::string name; uint32_t attribute; };
    std::vector<Input> inputs;
    uint32_t group[3] = {};  // how many threads work together in a group of a compute shader

    explicit operator bool() const { return error.empty(); }
};

// Safe to call from many threads at once, because each call uses a converter of its own.
// A damaged shader gives an error. Its checksum is verified first, because Apple's converter can crash on damaged input.
//
// `root_signature` is the game's list of what its shaders use, as D3D12SerializeRootSignature writes it. Without one,
// the shader may not use any resources.
MetalShader ConvertShader(std::span<const uint8_t> bytecode, ShaderStage stage,
                          std::span<const uint8_t> root_signature = {});

// Where each root parameter lies in the memory that shaders read their arguments from.
struct RootLayout {
    struct Parameter { uint32_t offset, size; };
    std::vector<Parameter> parameters;
    uint32_t size = 0;
    std::string error;
};
RootLayout LayoutRootSignature(std::span<const uint8_t> root_signature);

}  // namespace ironveil
