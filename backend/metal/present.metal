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

fragment float4 present_fragment(Corner corner [[stage_in]], texture2d<float> picture [[texture(0)]], constant uint& is_light [[buffer(0)]]) {
    constexpr sampler smooth(filter::linear, address::clamp_to_edge);
    float3 color = picture.sample(smooth, corner.place).rgb;
    if (is_light) {  // 1 is the brightest white. The layer expects sRGB, whose steps are finer in the dark
        color = saturate(color);
        color = select(1.055 * pow(color, 1 / 2.4) - 0.055, color * 12.92, color <= 0.0031308);
    }
    return float4(color, 1);
}
