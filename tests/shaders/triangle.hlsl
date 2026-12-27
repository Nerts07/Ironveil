// The milestone 1 triangle, written as a Windows game would. Same corners and colours as tests/native/triangle.metal.
struct Corner {
    float4 position : SV_Position;
};

Corner vertex_main(uint id : SV_VertexID) {
    const float2 corners[3] = { float2(0.0, 0.75), float2(0.75, -0.75), float2(-0.75, -0.75) };
    Corner corner;
    corner.position = float4(corners[id], 0.0, 1.0);
    return corner;
}

float4 pixel_main(Corner corner) : SV_Target {
    return float4(1.0, 128.0 / 255.0, 0.0, 1.0);
}
