// A lit, textured object. Between them, the two shaders use every way to pass data that milestone 5 adds.
cbuffer Object : register(b0) {  // a constant buffer, given by its address
    row_major float4x4 to_screen;
    row_major float4x4 to_world;
    float4 uv_scale;
};
cbuffer Light : register(b1) {  // numbers inside the root signature
    float4 to_light;
};
Texture2D<float4> pattern : register(t0);  // both textures in one descriptor table
Texture2D<float4> badge : register(t1);
SamplerState smooth_sampler : register(s0);  // in a descriptor table for samplers
SamplerState sharp_sampler : register(s1);   // a static sampler, part of the root signature

// The same root signature as in d3d12_cube.cpp, only used to compare its bytes with ours.
#define ROOT_SIGNATURE \
    "RootFlags(ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT)," \
    "RootConstants(num32BitConstants = 4, b1, visibility = SHADER_VISIBILITY_PIXEL)," \
    "DescriptorTable(SRV(t0, numDescriptors = 2), visibility = SHADER_VISIBILITY_PIXEL)," \
    "CBV(b0, visibility = SHADER_VISIBILITY_VERTEX)," \
    "DescriptorTable(Sampler(s0), visibility = SHADER_VISIBILITY_PIXEL)," \
    "StaticSampler(s1, filter = FILTER_MIN_MAG_MIP_POINT, addressU = TEXTURE_ADDRESS_CLAMP, addressV = TEXTURE_ADDRESS_CLAMP," \
    "addressW = TEXTURE_ADDRESS_CLAMP, visibility = SHADER_VISIBILITY_PIXEL)"

struct Vertex {
    float3 position : POSITION;
    float3 normal : NORMAL;
    float2 uv : TEXCOORD0;
};
struct Pixel {
    float4 position : SV_Position;
    float3 normal : NORMAL;
    float2 uv : TEXCOORD0;
    float2 face : TEXCOORD1;
};

Pixel vertex_main(Vertex input) {
    Pixel output;
    output.position = mul(float4(input.position, 1), to_screen);
    output.normal = mul(float4(input.normal, 0), to_world).xyz;
    output.uv = input.uv * uv_scale.xy;
    output.face = input.uv;
    return output;
}

float4 pixel_main(Pixel input) : SV_Target {
    float4 color = pattern.Sample(smooth_sampler, input.uv);
    // The badge covers the middle of each face.
    const float2 place = (input.face - 0.25) * 2;
    if (all(place >= 0) && all(place < 1)) {
        const float4 mark = badge.SampleLevel(sharp_sampler, place, 0);
        color = lerp(color, mark, mark.a);
    }
    const float light = 0.35 + 0.65 * saturate(dot(normalize(input.normal), to_light.xyz));
    return float4(color.rgb * light, 1);
}
