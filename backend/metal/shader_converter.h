// Turns the shaders of a Windows game into shaders that Metal can load.
//
// A D3D12 game brings compiled shaders in a container, which holds either DXIL (shader model 6) or the older DXBC (shader
// model 5 and below). Apple's Metal shader converter translates DXIL. DXBC goes through Microsoft's converter to DXIL first.
#pragma once
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace ironveil {

enum class ShaderStage { kVertex, kPixel, kCompute, kGeometry };

// Metal has no geometry shaders, which get whole points or triangles and make new ones. The converter turns them into mesh
// shaders. The vertex shader before one is then converted in another way: it fetches its vertices by itself, with a small
// extra function that is made for the layout of the vertex buffers.
struct BeforeGeometry {
    uint32_t topology;  // a D3D12_PRIMITIVE_TOPOLOGY_TYPE number
    struct Element { std::string name; uint32_t index, format, slot, offset; bool per_instance; uint32_t step; };
    std::vector<Element> inputs;
};

// Whether a pixel shader gives a depth of its own (SV_Depth) instead of that of the triangle.
bool WritesDepth(std::span<const uint8_t> pixel_shader);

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
    // Of a vertex shader before a geometry shader: the library with the extra function, and how large a vertex becomes.
    std::vector<uint8_t> fetch;
    uint32_t vertex_size = 0;
    uint32_t primitives = 0;  // how many points or triangles a geometry shader can take at once
    uint32_t repeats = 0;     // how often it runs for each of them, its [instance(n)]

    explicit operator bool() const { return error.empty(); }
};

// Safe to call from many threads at once, because each call uses a converter of its own.
// A damaged shader gives an error. Its checksum is verified first, because Apple's converter can crash on damaged input.
//
// `root_signature` is the game's list of what its shaders use, as D3D12SerializeRootSignature writes it. Without one,
// the shader may not use any resources.
MetalShader ConvertShader(std::span<const uint8_t> bytecode, ShaderStage stage,
                          std::span<const uint8_t> root_signature = {}, const BeforeGeometry* geometry = nullptr);

// Where each root parameter lies in the memory that shaders read their arguments from.
struct RootLayout {
    struct Parameter { uint32_t offset, size; };
    std::vector<Parameter> parameters;
    uint32_t size = 0;
    std::string error;
};
RootLayout LayoutRootSignature(std::span<const uint8_t> root_signature);

}  // namespace ironveil
