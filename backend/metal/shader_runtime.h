// Draws with a geometry shader. Apple's converter splits such a draw into groups of an object and a mesh shader.
#pragma once
#include <cstdint>

#include <Metal/Metal.hpp>

namespace ironveil {

struct GeometryDraw {
    uint32_t topology;                 // a D3D_PRIMITIVE_TOPOLOGY number: 1 points, 4 triangles, 5 a strip of triangles
    uint32_t vertex_size, primitives, repeats;  // see MetalShader
    uint32_t count, instances, first, first_instance;
    int32_t base_vertex;               // the last three are only for draws with indices
    const MTL::Buffer* indices;
    MTL::IndexType index_type;
    bool mesh_reads_numbers, mesh_reads_info;  // which of the two bindings below the mesh shader uses
};
void DrawWithGeometry(MTL::RenderCommandEncoder* encoder, const GeometryDraw& draw);

// The places where the shaders read them.
extern const uint32_t kNumbersBinding, kInfoBinding;

}  // namespace ironveil
