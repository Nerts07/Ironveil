// Copies a back buffer to the window. A plain copy is not possible: the formats differ, and so may the sizes.
#include <metal_stdlib>
using namespace metal;

struct Corner {
    float4 position [[position]];
    float2 place;
};

// One triangle that covers the whole window.
vertex Corner present_vertex(uint id [[vertex_id]]) {
    const float2 place = float2((id << 1) & 2, id & 2);
    return {float4(place * float2(2, -2) + float2(-1, 1), 0, 1), place};
}

fragment float4 present_fragment(Corner corner [[stage_in]], texture2d<float> picture [[texture(0)]]) {
    constexpr sampler smooth(filter::linear, address::clamp_to_edge);
    return float4(picture.sample(smooth, corner.place).rgb, 1);
}
