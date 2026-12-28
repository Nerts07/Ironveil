// The one file that contains the functions of Apple's runtime header, metal_irconverter_runtime.h.
#include <Metal/Metal.hpp>

#define IR_PRIVATE_IMPLEMENTATION
#include <metal_irconverter_runtime/metal_irconverter_runtime.h>

#include "shader_runtime.h"

namespace ironveil {

const uint32_t kNumbersBinding = static_cast<uint32_t>(kIRArgumentBufferDrawArgumentsBindPoint), kInfoBinding = static_cast<uint32_t>(kIRArgumentBufferUniformsBindPoint);

// Does what IRRuntimeDrawPrimitivesGeometryEmulation and its indexed sibling do, with their calculations. But in version
// 4.0 beta 4, those draw everything n * n times for n instances, because they mix up the instances of the draw with the
// [instance(n)] of the geometry shader. They also give numbers to a mesh shader that does not read them, which Metal's
// validation reports.
void DrawWithGeometry(MTL::RenderCommandEncoder* encoder, const GeometryDraw& draw) {
    const IRRuntimePrimitiveType type = draw.topology == 1 ? IRRuntimePrimitiveTypePoint : draw.topology == 4 ? IRRuntimePrimitiveTypeTriangle : IRRuntimePrimitiveTypeTriangleStrip;
    IRRuntimeDrawInfo info = IRRuntimeCalculateDrawInfoForGSEmulation(type, draw.index_type, draw.vertex_size, draw.primitives, draw.repeats);
    IRRuntimeDrawParams numbers = {};
    if (draw.indices) {
        info.indexBuffer = draw.indices->gpuAddress();
        numbers.drawIndexed = {draw.count, draw.instances, draw.first, draw.base_vertex, draw.first_instance};
    } else {
        info.indexType = kIRNonIndexedDraw;
        numbers.draw = {draw.count, draw.instances, draw.first, draw.first_instance};
    }
    uint32_t object_threads = 0, mesh_threads = 0;
    const MTL::Size groups = IRRuntimeCalculateObjectTgCountForTessellationAndGeometryEmulation(draw.count, info.objectThreadgroupVertexStride, type, draw.instances);
    IRRuntimeCalculateThreadgroupSizeForGeometry(type, draw.primitives, info.objectThreadgroupVertexStride, &object_threads, &mesh_threads);
    encoder->setObjectBytes(&info, sizeof info, kInfoBinding);
    encoder->setObjectBytes(&numbers, sizeof numbers, kNumbersBinding);
    if (draw.mesh_reads_info) encoder->setMeshBytes(&info, sizeof info, kInfoBinding);
    if (draw.mesh_reads_numbers) encoder->setMeshBytes(&numbers, sizeof numbers, kNumbersBinding);
    encoder->drawMeshThreadgroups(groups, MTL::Size(object_threads, 1, 1), MTL::Size(mesh_threads, 1, 1));
}

}  // namespace ironveil
