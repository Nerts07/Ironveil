// Small shaders whose results are exact numbers, so that tests/native/d3d12_compute_test.cpp can check every one.
// The test makes one root signature that all of them share, and each shader uses a part of it.
// scripts/compile-dxil.sh finds the shaders by their names: _cs is a compute shader, _vs and _ps are for drawing.
cbuffer Numbers : register(b0) { uint4 a, b; };      // numbers inside the root signature
cbuffer Factors : register(b1) { uint4 factors; };   // a constant buffer, given by its address
StructuredBuffer<uint> source : register(t8);        // the next two are given by their address, too
RWStructuredBuffer<uint> target : register(u8);

// ---- Who am I? ----
struct Place { uint3 group, local, thread; uint index; };
RWStructuredBuffer<Place> places : register(u0);

[numthreads(4, 3, 2)]
void places_cs(uint3 group : SV_GroupID, uint3 local : SV_GroupThreadID, uint3 thread : SV_DispatchThreadID, uint index : SV_GroupIndex) {
    const Place place = {group, local, thread, index};
    places[thread.x + a.x * (thread.y + a.y * thread.z)] = place;
}

// ---- The threads of a group work together: each number becomes the sum of all before it ----
StructuredBuffer<uint> numbers : register(t0);
RWByteAddressBuffer bytes : register(u0);
groupshared uint sums[64];

[numthreads(64, 1, 1)]
void sums_cs(uint3 thread : SV_DispatchThreadID, uint index : SV_GroupIndex) {
    sums[index] = numbers[thread.x];
    for (uint step = 1; step < 64; step *= 2) {
        GroupMemoryBarrierWithGroupSync();
        const uint before = index >= step ? sums[index - step] : 0;
        GroupMemoryBarrierWithGroupSync();
        sums[index] += before;
    }
    bytes.Store(thread.x * 4, sums[index]);
}

// The largest group that Direct3D allows: 1024 threads, which share 32 KB.
groupshared uint most[8192];

[numthreads(32, 32, 1)]
void largest_cs(uint3 group : SV_GroupID, uint index : SV_GroupIndex) {
    uint i;
    for (i = 0; i < 8; ++i) most[index * 8 + i] = (index * 8 + i) * 2654435761u + group.x;
    GroupMemoryBarrierWithGroupSync();
    uint sum = 0;  // of eight numbers that eight other threads have written
    for (i = 0; i < 8; ++i) sum += most[(index * 5 + i * 1031) % 8192];
    bytes.Store((group.x * 1024 + index) * 4, sum);
}

// ---- Plain bytes, and operations that no other thread can disturb ----
ByteAddressBuffer raw : register(t0);

[numthreads(16, 1, 1)]
void raw_cs(uint3 thread : SV_DispatchThreadID) {
    const uint i = thread.x, at = 64 + i * 40;
    bytes.Store(at, raw.Load(i * 4));
    bytes.Store2(at + 4, raw.Load2(i * 4 + 4));
    bytes.Store3(at + 12, raw.Load3(i * 4 + 8));
    bytes.Store4(at + 24, raw.Load4(i * 4 + 12));
    uint old;
    bytes.InterlockedAdd(0, i + 1);
    bytes.InterlockedMin(4, i * 7 + 3);
    bytes.InterlockedMax(8, i * 7 + 3);
    bytes.InterlockedAnd(12, ~(1u << (i % 32)));
    bytes.InterlockedOr(16, 1u << (i % 31));
    bytes.InterlockedXor(20, i * 2654435761u);
    bytes.InterlockedExchange(24, i + 100, old);  // the last one stays, and all others are added up below
    bytes.InterlockedAdd(28, old);
    uint seen = 0;
    for (;;) {  // an addition that tries until no other thread was faster
        bytes.InterlockedCompareExchange(32, seen, seen + i, old);
        if (old == seen) break;
        seen = old;
    }
}

// ---- Buffers whose values the GPU converts ----
Buffer<float4> read_floats : register(t0);
RWBuffer<float4> floats : register(u0);
Buffer<uint> read_uints : register(t0);
RWBuffer<uint> uints : register(u0);
Buffer<int> read_ints : register(t0);
RWBuffer<int> ints : register(u0);

[numthreads(8, 1, 1)]
void typed_float_cs(uint3 thread : SV_DispatchThreadID) {
    if (thread.x < a.x) floats[a.x - 1 - thread.x] = read_floats[thread.x];
}
[numthreads(8, 1, 1)]
void typed_reload_cs(uint3 thread : SV_DispatchThreadID) {
    if (thread.x < a.x) floats[thread.x] = floats[thread.x].wzyx;
}
[numthreads(8, 1, 1)]
void typed_uint_cs(uint3 thread : SV_DispatchThreadID) {
    if (thread.x < a.x) uints[a.x - 1 - thread.x] = read_uints[thread.x] + a.y;
    InterlockedAdd(uints[a.x], thread.x + 1);
}
[numthreads(8, 1, 1)]
void typed_int_cs(uint3 thread : SV_DispatchThreadID) {
    if (thread.x < a.x) ints[a.x - 1 - thread.x] = read_ints[thread.x] - (int)a.y;
    InterlockedMin(ints[a.x], -(int)thread.x);
}

// ---- Textures ----
Texture2D<float4> picture : register(t0);
RWTexture2D<float4> drawing : register(u0);
Texture2D<uint> weights : register(t0);
RWTexture2D<uint> votes : register(u0);
Texture2D<int> signed_weights : register(t0);
RWTexture2D<int> lowest : register(u0);
SamplerState smooth_sampler : register(s0);
SamplerState sharp_sampler : register(s1);
RWStructuredBuffer<float4> colors : register(u0);

[numthreads(8, 8, 1)]
void shrink_cs(uint3 thread : SV_DispatchThreadID) {  // makes a mip level from the one above
    const int3 at = int3(thread.xy * 2, 0);
    drawing[thread.xy] = (picture.Load(at) + picture.Load(at + int3(1, 0, 0)) + picture.Load(at + int3(0, 1, 0)) + picture.Load(at + int3(1, 1, 0))) * 0.25;
}
[numthreads(8, 8, 1)]
void swap_cs(uint3 thread : SV_DispatchThreadID) {
    drawing[thread.xy] = drawing[thread.xy].bgra;
}
[numthreads(8, 8, 1)]
void votes_cs(uint3 thread : SV_DispatchThreadID) {
    const uint2 at = thread.xy % a.xy;
    InterlockedAdd(votes[at], thread.x * 1000 + thread.y + weights.Load(int3(at, 0)));
}
[numthreads(8, 8, 1)]
void lowest_cs(uint3 thread : SV_DispatchThreadID) {
    const uint2 at = thread.xy % a.xy;
    InterlockedMin(lowest[at], signed_weights.Load(int3(at, 0)) - (int)(thread.x * 1000 + thread.y));
}
[numthreads(4, 1, 1)]
void sample_cs(uint3 thread : SV_DispatchThreadID) {  // in the middle of a pixel, and between two of them
    colors[thread.x * 2] = picture.SampleLevel(sharp_sampler, float2((thread.x + 0.5) / a.x, 0.5), a.y);
    colors[thread.x * 2 + 1] = picture.SampleLevel(smooth_sampler, float2((thread.x + 1.0) / a.x, 0.5), a.y);
}

// ---- Lists that grow and shrink ----
ConsumeStructuredBuffer<uint2> waiting : register(u0);
AppendStructuredBuffer<uint2> kept : register(u1);
RWStructuredBuffer<uint> tickets : register(u2);

[numthreads(16, 1, 1)]
void sort_cs(uint3 thread : SV_DispatchThreadID) {
    if (thread.x >= a.x) return;
    const uint2 item = waiting.Consume();
    if (item.x % 3 == 0) kept.Append(uint2(item.x, item.y * 2));
    tickets[tickets.IncrementCounter()] = item.x;
}

// ---- How large is it? ----
struct Wide { float3 x; uint y[4]; };
StructuredBuffer<Wide> sized_0 : register(t0);
ByteAddressBuffer sized_1 : register(t1);
Buffer<float4> sized_2 : register(t2);
Texture2D<float4> sized_3 : register(t3);
RWStructuredBuffer<uint> answers : register(u0);
RWByteAddressBuffer sized_u1 : register(u1);
RWBuffer<uint> sized_u2 : register(u2);
RWTexture2D<float4> sized_u3 : register(u3);

[numthreads(1, 1, 1)]
void sizes_cs() {
    uint x, y, z;
    sized_0.GetDimensions(x, y);
    answers[0] = x;
    answers[1] = y;
    sized_1.GetDimensions(x);
    answers[2] = x;
    sized_2.GetDimensions(x);
    answers[3] = x;
    sized_3.GetDimensions(0, x, y, z);
    answers[4] = x;
    answers[5] = y;
    answers[6] = z;
    sized_u1.GetDimensions(x);
    answers[7] = x;
    sized_u2.GetDimensions(x);
    answers[8] = x;
    sized_u3.GetDimensions(x, y);
    answers[9] = x;
    answers[10] = y;
    answers.GetDimensions(x, y);
    answers[11] = x;
    answers[12] = y;
}

// ---- Beyond the end: reads give 0, and writes do nothing ----
Buffer<uint> small_t2 : register(t2);
RWStructuredBuffer<uint> small_u1 : register(u1);
RWByteAddressBuffer small_u2 : register(u2);
RWBuffer<uint> small_u3 : register(u3);

[numthreads(4, 1, 1)]
void bounds_cs(uint3 thread : SV_DispatchThreadID) {  // a.x: how many numbers each of them has
    const uint i = thread.x, beyond = a.x + i * a.y;
    answers[i * 8] = numbers[beyond];
    answers[i * 8 + 1] = sized_1.Load(beyond * 4);
    answers[i * 8 + 2] = small_t2[beyond];
    answers[i * 8 + 3] = asuint(sized_3.Load(int3(beyond, 0, 0)).x);
    answers[i * 8 + 4] = small_u1[beyond];
    answers[i * 8 + 5] = small_u2.Load(beyond * 4);
    answers[i * 8 + 6] = small_u3[beyond];
    answers[i * 8 + 7] = numbers[i % a.x] + sized_1.Load(i % a.x * 4) + small_t2[i % a.x];  // and these are inside
    small_u1[beyond] = 0xdead;
    small_u2.Store(beyond * 4, 0xdead);
    small_u3[beyond] = 0xdead;
}

// ---- Work in the right order ----
// Each step reads what the step before has written. Threads need different times, so a step that starts too early
// reads a wrong number.
[numthreads(64, 1, 1)]
void chain_cs(uint3 thread : SV_DispatchThreadID) {
    const uint from = a.x * 64, to = (1 - a.x) * 64;  // two halves take turns
    uint value = target[from + (thread.x + 1) % 64];
    for (uint i = 0; i < thread.x * a.z; ++i) value = value * 1664525 + 1013904223;
    target[to + thread.x] = value ^ a.y;
}
// The same for the pixels of a row, where each draw needs the one before.
float4 chain_ps(float4 position : SV_Position, nointerpolation uint id : ID) : SV_Target {
    const uint x = (uint)position.x, from = b.z * 64, to = (1 - b.z) * 64;
    uint value = target[from + (x + 1) % 64];
    for (uint i = 0; i < x * a.y; ++i) value = value * 1664525 + 1013904223;
    target[to + x] = value ^ b.w;
    return 1;
}
// Copies numbers after some work, so that whoever does not wait reads old ones.
[numthreads(16, 1, 1)]
void copy_cs(uint3 thread : SV_DispatchThreadID) {
    if (thread.x >= a.x) return;
    uint waste = thread.x;
    for (uint i = 0; i < a.y; ++i) waste = waste * 1664525 + 1013904223;
    target[thread.x] = source[thread.x] + (waste == 0x12345678 && a.y == 1 ? 1 : 0);
}

// ---- What a command of ExecuteIndirect has brought along ----
[numthreads(2, 1, 1)]
void tally_cs(uint3 thread : SV_DispatchThreadID, uint3 group : SV_GroupID) {
    const uint at = a.x * 4;
    InterlockedAdd(target[at], 1);
    InterlockedAdd(target[at + 1], (group.x + 1) * (group.y + 1) * (group.z + 1) * a.y);
    InterlockedAdd(target[at + 2], factors.x);
    InterlockedAdd(target[at + 3], source[b.x]);
}
// Decides which objects are drawn, and writes a command for each of them.
struct DrawCommand { uint id; uint4 draw; };
AppendStructuredBuffer<DrawCommand> commands : register(u1);

[numthreads(16, 1, 1)]
void cull_cs(uint3 thread : SV_DispatchThreadID) {
    if (thread.x >= a.x || thread.x % 3 == 1) return;
    const DrawCommand command = {thread.x, uint4(6, 1, 0, 0)};
    commands.Append(command);
}

// ---- Drawing: rectangles that count their pixels ----
struct Rectangle { float left, top, right, bottom; };  // in pixels
StructuredBuffer<Rectangle> rectangles : register(t8);
struct Corner {
    float4 position : SV_Position;
    nointerpolation uint id : ID;
};
static const uint kCorners[6] = {0, 1, 2, 2, 1, 3};

Corner MakeCorner(uint corner, uint id) {  // b.xy: size of the target in pixels, a.z: depth
    const Rectangle r = rectangles[id];
    const float2 at = float2(corner % 2 ? r.right : r.left, corner / 2 ? r.bottom : r.top);
    Corner result;
    result.position = float4(at / float2(b.xy) * float2(2, -2) + float2(-1, 1), asfloat(a.z), 1);
    result.id = id;
    return result;
}
Corner rect_vs(uint vertex : SV_VertexID, uint instance : SV_InstanceID) {
    return MakeCorner(kCorners[vertex % 6], a.x + instance);
}
Corner indexed_vs(uint vertex : SV_VertexID, uint instance : SV_InstanceID) {  // the index says which corner
    return MakeCorner(vertex % 4, a.x + instance + vertex / 4);
}
Corner noting_vs(uint vertex : SV_VertexID, uint instance : SV_InstanceID) {  // writes numbers, too
    target[b.z + vertex] = vertex * 3 + 1;
    return MakeCorner(kCorners[vertex % 6], a.x + instance);
}
float4 plain_ps(Corner corner) : SV_Target { return float4(1, 0.5, 0, 1); }
float4 count_ps(Corner corner) : SV_Target {
    InterlockedAdd(target[corner.id], 1);
    return float4(1, 1, 0, 1);
}
[earlydepthstencil]
float4 early_ps(Corner corner) : SV_Target {  // the depth test comes first, so hidden pixels do not count
    InterlockedAdd(target[corner.id], 1);
    return float4(0, 1, 1, 1);
}
float4 packed_ps(Corner corner) : SV_Target {  // a colour that comes as one number
    return float4(b.z & 255, b.z >> 8 & 255, b.z >> 16 & 255, b.z >> 24) / 255.0;
}
float4 show_ps(Corner corner) : SV_Target { return picture.Load(int3(corner.position.xy, 0)); }

// ---- What a shader sees of a texture ----
[numthreads(8, 8, 1)]
void load_cs(uint3 thread : SV_DispatchThreadID) {  // every pixel of a level. a.xy: its size, a.z: the level
    if (all(thread.xy < a.xy)) colors[thread.y * a.x + thread.x] = picture.Load(int3(thread.xy, a.z));
}
[numthreads(16, 16, 1)]
void around_cs(uint3 thread : SV_DispatchThreadID) {  // 256 places in the texture and around it, with both samplers
    const float2 place = (thread.xy + 0.5) / 8 - 0.5;
    colors[(thread.y * 16 + thread.x) * 2] = picture.SampleLevel(sharp_sampler, place, 0);
    colors[(thread.y * 16 + thread.x) * 2 + 1] = picture.SampleLevel(smooth_sampler, place, 0);
}

// ---- Waves: threads that run together and can exchange values ----
struct Wave { uint first, lane, lanes, sum, before, largest, all_odd, any_odd, votes, count, mixed, last; };
RWStructuredBuffer<Wave> waves : register(u0);
[numthreads(64, 1, 1)]
void waves_cs(uint3 thread : SV_DispatchThreadID) {
    const uint value = numbers[thread.x];
    const bool odd = value & 1;
    Wave wave;
    wave.first = WaveReadLaneFirst(thread.x);
    wave.lane = WaveGetLaneIndex();
    wave.lanes = WaveGetLaneCount();
    wave.sum = WaveActiveSum(value);
    wave.before = WavePrefixSum(value);
    wave.largest = WaveActiveMax(value);
    wave.all_odd = WaveActiveAllTrue(odd);
    wave.any_odd = WaveActiveAnyTrue(odd);
    wave.votes = WaveActiveBallot(odd).x;
    wave.count = WaveActiveCountBits(odd);
    wave.mixed = WaveActiveBitXor(value);
    wave.last = WaveReadLaneAt(value, WaveActiveMax(WaveGetLaneIndex()));
    waves[thread.x] = wave;
}
float4 wave_ps(Corner corner) : SV_Target {  // each wave adds up its pixels, and one of them reports the number
    const uint together = WaveActiveCountBits(true);
    if (WaveIsFirstLane()) InterlockedAdd(target[corner.id], together);
    return float4(1, 1, 0, 1);
}

// ---- Geometry shaders: they get whole points or triangles and make new ones ----
struct Seed { uint id : ID; };
Seed point_vs(uint vertex : SV_VertexID, uint instance : SV_InstanceID) {
    Seed seed;
    seed.id = (a.x + vertex + instance * 100) % 160;
    return seed;
}
[maxvertexcount(4)]
void square_gs(point Seed seeds[1], inout TriangleStream<Corner> stream) {  // a rectangle for each point, but none for some
    if (seeds[0].id % 7 == 3) return;
    for (uint i = 0; i < 4; ++i) stream.Append(MakeCorner(i, seeds[0].id));
}
[instance(3)]
[maxvertexcount(4)]
void thrice_gs(point Seed seeds[1], uint copy : SV_GSInstanceID, inout TriangleStream<Corner> stream) {  // three in a column
    for (uint i = 0; i < 4; ++i) stream.Append(MakeCorner(i, seeds[0].id + copy * 16));
}
[maxvertexcount(6)]
void twice_gs(triangle Corner corners[3], inout TriangleStream<Corner> stream) {  // each triangle again, a tenth of the picture lower
    for (uint copy = 0; copy < 2; ++copy) {
        for (uint i = 0; i < 3; ++i) {
            Corner corner = corners[i];
            corner.position.y -= copy * 0.2;
            corner.id += copy * 16;
            stream.Append(corner);
        }
        stream.RestartStrip();
    }
}
struct Tint {
    float4 color : COLOR1;
    float2 shift : SHIFT;
    uint vertex : SV_VertexID;
};
struct Tinted {
    float4 color : COLOR1;
    float2 shift : SHIFT;
    uint id : ID;
};
struct TintedCorner {
    float4 position : SV_Position;
    nointerpolation float4 color : COLOR;
};
Tinted tint_vs(Tint input) {  // with values from two vertex buffers
    Tinted tinted;
    tinted.color = input.color;
    tinted.shift = input.shift;
    tinted.id = a.x + input.vertex;
    return tinted;
}
[maxvertexcount(4)]
void tint_gs(point Tinted seeds[1], inout TriangleStream<TintedCorner> stream) {
    for (uint i = 0; i < 4; ++i) {
        TintedCorner corner;
        corner.position = MakeCorner(i, seeds[0].id).position + float4(seeds[0].shift, 0, 0);
        corner.color = seeds[0].color;
        stream.Append(corner);
    }
}
float4 tint_ps(TintedCorner corner) : SV_Target { return corner.color; }

// ---- A depth from the shader ----
struct Deep { float4 color : SV_Target; float depth : SV_Depth; };
Deep deep_ps(Corner corner) {  // a.w: the depth it gives, a.z: the colour, as in packed_ps
    Deep deep;
    deep.color = packed_ps(corner);
    deep.depth = asfloat(b.w);
    return deep;
}
// The same with a promise: the depth is never nearer, or never farther, than that of the triangle. Direct3D asks these for a
// position that is really inside the triangle.
struct Inside { noperspective centroid float4 position : SV_Position; };
struct Farther { float4 color : SV_Target; float depth : SV_DepthGreaterEqual; };
Farther farther_ps(Inside corner) {
    Farther far;
    far.color = packed_ps((Corner)0);
    far.depth = asfloat(b.w);
    return far;
}
struct Nearer { float4 color : SV_Target; float depth : SV_DepthLessEqual; };
Nearer nearer_ps(Inside corner) {
    Nearer near;
    near.color = packed_ps((Corner)0);
    near.depth = asfloat(b.w);
    return near;
}

// ---- As many descriptors as "resource binding tier 2" promises ----
struct Constant { uint4 value; };
ByteAddressBuffer many_reads[] : register(t0, space1);
Texture2D<float4> many_picture : register(t0, space2);
RWByteAddressBuffer many_writes[64] : register(u0, space1);
ConstantBuffer<Constant> many_constants[14] : register(b0, space1);
SamplerState many_samplers[2048] : register(s0, space1);
[numthreads(64, 1, 1)]
void many_cs(uint3 thread : SV_DispatchThreadID) {
    const uint i = thread.x;
    const uint number = many_reads[NonUniformResourceIndex(i * 15873 - i)].Load(0) + many_constants[NonUniformResourceIndex(i % 14)].value.x;
    const float outside = many_picture.SampleLevel(many_samplers[NonUniformResourceIndex(i * 32 + i % 31)], float2(5, 5), 0).x;
    many_writes[NonUniformResourceIndex(i)].Store2(0, uint2(number, outside * 2));
}

// ---- For d3d12_basics_test: textures of every kind and format, several targets, and data for each instance ----
Texture2D<float4> any_float : register(t0);
Texture2D<uint4> any_uint : register(t0);
Texture2D<int4> any_int : register(t0);
RWStructuredBuffer<uint4> any_bits : register(u0);  // the bits of what a shader sees
RWTexture2D<float4> out_float : register(u1);
RWTexture2D<uint4> out_uint : register(u1);
RWTexture2D<int4> out_int : register(u1);
// Every pixel of a level. a.xy: its size, a.z: the level. Notes what it sees, and writes the same into another texture.
[numthreads(8, 8, 1)]
void see_float_cs(uint3 thread : SV_DispatchThreadID) { if (all(thread.xy < a.xy)) any_bits[thread.y * a.x + thread.x] = asuint(any_float.Load(int3(thread.xy, a.z))); }
[numthreads(8, 8, 1)]
void see_uint_cs(uint3 thread : SV_DispatchThreadID) { if (all(thread.xy < a.xy)) any_bits[thread.y * a.x + thread.x] = any_uint.Load(int3(thread.xy, a.z)); }
[numthreads(8, 8, 1)]
void see_int_cs(uint3 thread : SV_DispatchThreadID) { if (all(thread.xy < a.xy)) any_bits[thread.y * a.x + thread.x] = asuint(any_int.Load(int3(thread.xy, a.z))); }
[numthreads(8, 8, 1)]
void keep_float_cs(uint3 thread : SV_DispatchThreadID) { out_float[thread.xy] = any_float.Load(int3(thread.xy, 0)); }
[numthreads(8, 8, 1)]
void keep_uint_cs(uint3 thread : SV_DispatchThreadID) { out_uint[thread.xy] = any_uint.Load(int3(thread.xy, 0)); }
[numthreads(8, 8, 1)]
void keep_int_cs(uint3 thread : SV_DispatchThreadID) { out_int[thread.xy] = any_int.Load(int3(thread.xy, 0)); }
float4 keep_float_ps(Corner corner) : SV_Target { return any_float.Load(int3(corner.position.xy, 0)); }
uint4 keep_uint_ps(Corner corner) : SV_Target { return any_uint.Load(int3(corner.position.xy, 0)); }
int4 keep_int_ps(Corner corner) : SV_Target { return any_int.Load(int3(corner.position.xy, 0)); }

Buffer<float4> values_float : register(t0);
Buffer<uint4> values_uint : register(t0);
Buffer<int4> values_int : register(t0);
[numthreads(8, 1, 1)]
void see_values_float_cs(uint3 thread : SV_DispatchThreadID) { any_bits[thread.x] = asuint(values_float[thread.x]); }
[numthreads(8, 1, 1)]
void see_values_uint_cs(uint3 thread : SV_DispatchThreadID) { any_bits[thread.x] = values_uint[thread.x]; }
[numthreads(8, 1, 1)]
void see_values_int_cs(uint3 thread : SV_DispatchThreadID) { any_bits[thread.x] = asuint(values_int[thread.x]); }

Texture2DArray<float4> layered : register(t0);
Texture3D<float4> volume : register(t0);
Texture1D<float4> row : register(t0);
Texture1DArray<float4> rows : register(t0);
TextureCube<float4> cube : register(t0);
TextureCubeArray<float4> cubes : register(t0);
Texture2DMS<float4> dotted : register(t0);
Texture2DMSArray<float4> dotted_layers : register(t0);
Texture2D<float> shadow_map : register(t0);
SamplerComparisonState compares : register(s0);
SamplerState nearest : register(s1);
SamplerState chosen : register(s0);
// a.xy: the size, a.z: the level, a.w: how many layers, steps or samples to go through.
#define EACH(expression) if (all(thread.xyz < a.xyw)) any_bits[(thread.z * a.y + thread.y) * a.x + thread.x] = asuint(expression)
[numthreads(8, 8, 1)]
void see_layers_cs(uint3 thread : SV_DispatchThreadID) { EACH(layered.Load(int4(thread, a.z))); }
[numthreads(8, 8, 1)]
void see_volume_cs(uint3 thread : SV_DispatchThreadID) { EACH(volume.Load(int4(thread, a.z))); }
[numthreads(8, 8, 1)]
void see_row_cs(uint3 thread : SV_DispatchThreadID) { EACH(row.Load(int2(thread.x, 0))); }
[numthreads(8, 8, 1)]
void see_rows_cs(uint3 thread : SV_DispatchThreadID) { EACH(rows.Load(int3(thread.x, thread.z, 0))); }
[numthreads(8, 8, 1)]
void see_samples_cs(uint3 thread : SV_DispatchThreadID) { EACH(dotted.Load(int2(thread.xy), thread.z)); }
[numthreads(8, 8, 1)]
void see_sample_layers_cs(uint3 thread : SV_DispatchThreadID) { EACH(dotted_layers.Load(int3(thread.xy, thread.z), b.x)); }
static const float3 kSides[6] = {float3(1, 0, 0), float3(-1, 0, 0), float3(0, 1, 0), float3(0, -1, 0), float3(0, 0, 1), float3(0, 0, -1)};
[numthreads(6, 1, 1)]
void see_cube_cs(uint3 thread : SV_DispatchThreadID) { any_bits[thread.x] = asuint(cube.SampleLevel(nearest, kSides[thread.x] + float3(0.1, 0.1, 0.1), a.z)); }
[numthreads(6, 1, 1)]
void see_cubes_cs(uint3 thread : SV_DispatchThreadID) { any_bits[thread.y * 6 + thread.x] = asuint(cubes.SampleLevel(nearest, float4(kSides[thread.x] + float3(0.1, 0.1, 0.1), thread.y), a.z)); }
[numthreads(8, 8, 1)]
void see_volume_smooth_cs(uint3 thread : SV_DispatchThreadID) { EACH(volume.SampleLevel(chosen, float3(thread) / float3(a.xyw), a.z)); }
[numthreads(16, 1, 1)]
void see_shadow_cs(uint3 thread : SV_DispatchThreadID) {  // 16 depths to compare with, for a row of pixels each
    any_bits[thread.y * 16 + thread.x] = asuint(float4(shadow_map.SampleCmpLevelZero(compares, (float2(thread.y * 20, 0) + 10.5) / float2(b.xy), thread.x / 16.0), 0, 0, 0));
}
[numthreads(16, 1, 1)]
void see_smooth_cs(uint3 thread : SV_DispatchThreadID) { any_bits[thread.x] = asuint(any_float.SampleLevel(chosen, float2((thread.x - 4.0) / 8.0, 0.5), a.z)); }

RWTexture2DArray<float4> out_layers : register(u1);
RWTexture3D<float4> out_volume : register(u1);
RWTexture1D<float4> out_row : register(u1);
float4 Mark(uint3 at) { return float4(at.x * 16 + at.y, at.z * 40, 7, 255) / 255.0; }
[numthreads(4, 4, 1)]
void write_layers_cs(uint3 thread : SV_DispatchThreadID) { out_layers[thread] = Mark(thread); }
[numthreads(4, 4, 1)]
void write_volume_cs(uint3 thread : SV_DispatchThreadID) { out_volume[thread] = Mark(thread); }
[numthreads(4, 1, 1)]
void write_row_cs(uint3 thread : SV_DispatchThreadID) { out_row[thread.x] = Mark(uint3(thread.x, 0, 0)); }

struct Eight {
    float4 first : SV_Target0;
    uint4 whole : SV_Target1;
    int4 negative : SV_Target2;
    float4 more[5] : SV_Target3;
};
Eight eight_ps(Corner corner) {  // eight pictures at once, with other colours in each
    Eight eight;
    eight.first = packed_ps(corner);
    eight.whole = uint4(corner.id + 1000, 2, 3, 4);
    eight.negative = -int4(corner.id + 5, 6, 7, 8);
    for (uint i = 0; i < 5; ++i) eight.more[i] = float4((i + 1) * 0.125, corner.id / 256.0, 0.5, 1);
    return eight;
}

struct Flat { float4 position : SV_Position; };
struct AnyFloat { float4 value : VALUE; uint vertex : SV_VertexID; uint instance : SV_InstanceID; };
struct AnyUint { uint4 value : VALUE; uint vertex : SV_VertexID; uint instance : SV_InstanceID; };
struct AnyInt { int4 value : VALUE; uint vertex : SV_VertexID; uint instance : SV_InstanceID; };
Flat Note(uint4 bits, uint place) {  // a.x: vertices of each instance
    for (uint i = 0; i < 4; ++i) target[place * 4 + i] = bits[i];
    Flat flat;
    flat.position = float4(9, 9, 0, 1);  // outside of the picture
    return flat;
}
Flat value_float_vs(AnyFloat input) { return Note(asuint(input.value), input.instance * a.x + input.vertex); }
Flat value_uint_vs(AnyUint input) { return Note(input.value, input.instance * a.x + input.vertex); }
Flat value_int_vs(AnyInt input) { return Note(asuint(input.value), input.instance * a.x + input.vertex); }

struct Spread { float4 position : SV_Position; nointerpolation uint id : ID; uint layer : SV_RenderTargetArrayIndex; };
[maxvertexcount(18)]
void spread_gs(triangle Corner corners[3], inout TriangleStream<Spread> stream) {  // the same triangle into six layers
    for (uint layer = 0; layer < 6; ++layer) {
        for (uint i = 0; i < 3; ++i) {
            Spread spread;
            spread.position = corners[i].position;
            spread.id = corners[i].id;
            spread.layer = layer;
            stream.Append(spread);
        }
        stream.RestartStrip();
    }
}
float4 spread_ps(Spread spread) : SV_Target { return float4((spread.layer + 1) * 40, spread.id, 7, 255) / 255.0; }
float4 stretch_ps(Corner corner) : SV_Target { return any_float.Sample(smooth_sampler, corner.position.xy / float2(b.xy)); }  // a small texture over the whole picture
