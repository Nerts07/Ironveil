// Small calculations that the engine itself needs, where Metal has no command for something in Direct3D.
#include <metal_stdlib>
using namespace metal;

// ---- Commands that lie in a buffer ----

struct ArgumentChange { uint from, to, count; };
struct IndirectInfo {
    uint stride;           // from one command to the next. All of these count 32-bit numbers
    uint numbers;          // where the numbers of the draw or dispatch are in a command
    uint numbers_count;
    uint max_count;
    uint has_count;        // whether `count` says how many commands there are
    uint arguments_count;  // the size of the root arguments
    uint arguments_stride;
    uint change_count;
    uint has_go;           // whether `go` may forbid all of them
};

// One thread for each command. It copies the numbers of the draw, or writes zeros when there are fewer commands, and
// makes the root arguments: those of the program, with the changes of this command.
kernel void prepare_indirect(constant IndirectInfo& info [[buffer(0)]], constant ArgumentChange* changes [[buffer(1)]], constant uint* arguments [[buffer(2)]],
                             device const uint* commands [[buffer(3)]], device const uint* count [[buffer(4)]], device uint* all_numbers [[buffer(5)]],
                             device uint* all_arguments [[buffer(6)]], device const uint* go [[buffer(7)]], uint id [[thread_position_in_grid]]) {
    const bool used = id < (info.has_count ? min(*count, info.max_count) : info.max_count) && (!info.has_go || *go);
    device const uint* command = commands + ulong(id) * info.stride;
    device uint* numbers = all_numbers + ulong(id) * info.numbers_count;
    for (uint i = 0; i < info.numbers_count; ++i) numbers[i] = used ? command[info.numbers + i] : 0;
    if (!used) return;
    device uint* mine = all_arguments + ulong(id) * info.arguments_stride;
    for (uint i = 0; i < info.arguments_count; ++i) mine[i] = arguments[i];
    for (uint c = 0; c < info.change_count; ++c)
        for (uint i = 0; i < changes[c].count; ++i) mine[changes[c].to + i] = command[changes[c].from + i];
}

// Whether to go on with the commands that depend on a 64-bit number. Metal has no such numbers here, so it reads two halves.
kernel void read_predicate(device const uint2& number [[buffer(0)]], constant uint& skip_when_zero [[buffer(1)]], device uint& go [[buffer(2)]]) {
    go = any(number != 0) == (skip_when_zero != 0);
}

// ---- Queries ----

// The pixels of one question may be counted in several parts, and one part may belong to several questions. A single
// thread goes through the steps in order.
struct QueryStep {
    device ulong* answer;
    uint part;
    uint add;  // 0: the question begins, so its answer becomes 0
};
kernel void add_pixels(constant QueryStep* steps [[buffer(0)]], constant uint& count [[buffer(1)]], device const ulong* parts [[buffer(2)]]) {
    for (uint i = 0; i < count; ++i) *steps[i].answer = steps[i].add ? *steps[i].answer + parts[steps[i].part] : 0;
}
kernel void answer_yes_or_no(device const ulong* answers [[buffer(0)]], device ulong* target [[buffer(1)]], uint id [[thread_position_in_grid]]) {
    target[id] = answers[id] != 0;
}

// ---- Copies of buffers that Metal cannot do, because a place or the size is no multiple of 4 ----

struct ByteCopy { ulong to, from; };
kernel void copy_bytes(device uchar* target [[buffer(0)]], device const uchar* source [[buffer(1)]], constant ByteCopy& copy [[buffer(2)]], uint id [[thread_position_in_grid]]) {
    target[copy.to + id] = source[copy.from + id];
}

// ---- Clears ----

kernel void clear_words(device uint* words [[buffer(0)]], constant uint& value [[buffer(1)]], uint id [[thread_position_in_grid]]) { words[id] = value; }

template <typename T>
kernel void clear_texture(texture2d<T, access::write> target [[texture(0)]], constant vec<T, 4>& value [[buffer(0)]], uint2 at [[thread_position_in_grid]]) { target.write(value, at); }
template [[host_name("clear_texture_float")]] kernel void clear_texture<float>(texture2d<float, access::write>, constant float4&, uint2);
template [[host_name("clear_texture_uint")]] kernel void clear_texture<uint>(texture2d<uint, access::write>, constant uint4&, uint2);
template [[host_name("clear_texture_int")]] kernel void clear_texture<int>(texture2d<int, access::write>, constant int4&, uint2);

template <typename T>
kernel void clear_volume(texture3d<T, access::write> target [[texture(0)]], constant vec<T, 4>& value [[buffer(0)]], uint3 at [[thread_position_in_grid]]) { target.write(value, at); }
template [[host_name("clear_volume_float")]] kernel void clear_volume<float>(texture3d<float, access::write>, constant float4&, uint3);
template [[host_name("clear_volume_uint")]] kernel void clear_volume<uint>(texture3d<uint, access::write>, constant uint4&, uint3);
template [[host_name("clear_volume_int")]] kernel void clear_volume<int>(texture3d<int, access::write>, constant int4&, uint3);

// Clears a part of a target: one triangle that covers all of it for each layer, and the scissor cuts out the part.
struct PartCorner {
    float4 position [[position]];
    uint layer [[render_target_array_index]];
};
vertex PartCorner clear_vertex(uint id [[vertex_id]], uint layer [[instance_id]], constant float& depth [[buffer(0)]]) {
    return {float4(float2((id << 1) & 2, id & 2) * 2 - 1, depth, 1), layer};
}
fragment float4 clear_fragment_float(constant float4& color [[buffer(0)]]) { return color; }
fragment uint4 clear_fragment_uint(constant float4& color [[buffer(0)]]) { return uint4(color); }
fragment int4 clear_fragment_int(constant float4& color [[buffer(0)]]) { return int4(color); }

template <typename T>
kernel void clear_values(texture_buffer<T, access::write> target [[texture(0)]], constant vec<T, 4>& value [[buffer(0)]], uint at [[thread_position_in_grid]]) { target.write(value, at); }
template [[host_name("clear_values_float")]] kernel void clear_values<float>(texture_buffer<float, access::write>, constant float4&, uint);
template [[host_name("clear_values_uint")]] kernel void clear_values<uint>(texture_buffer<uint, access::write>, constant uint4&, uint);
template [[host_name("clear_values_int")]] kernel void clear_values<int>(texture_buffer<int, access::write>, constant int4&, uint);
