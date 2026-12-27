// The same triangle and colours as tests/windows, so that every way of drawing it can be compared.
#include <metal_stdlib>
using namespace metal;

vertex float4 triangle_vertex(uint id [[vertex_id]]) {
    // Clip space: x and y go from -1 to 1, with y up. Direct3D uses the same, so nothing has to be flipped.
    const float2 corners[3] = {{0.0, 0.75}, {0.75, -0.75}, {-0.75, -0.75}};
    return float4(corners[id], 0.0, 1.0);
}

fragment float4 triangle_fragment() {
    return float4(1.0, 128.0 / 255.0, 0.0, 1.0);
}
