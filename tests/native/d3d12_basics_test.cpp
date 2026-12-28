// Checks what larger games need on top of the samples: textures of every kind and format, several targets, stencil, depth
// bias, multisampling, shadows, copies between textures and data for each instance. The CPU calculates every number first.
#include <cmath>
#include <memory>

#include "d3d12_lab.h"

namespace {

using std::to_string;
constexpr auto kTargetState = D3D12_RESOURCE_STATE_RENDER_TARGET;
constexpr auto kDepthState = D3D12_RESOURCE_STATE_DEPTH_WRITE;

D3D12_RESOURCE_DESC Texture(DXGI_FORMAT format, UINT width, UINT height, UINT layers = 1, UINT levels = 1, D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_NONE) {
    auto desc = TargetDesc();
    desc.Format = format;
    desc.Width = width;
    desc.Height = height;
    desc.DepthOrArraySize = static_cast<UINT16>(layers);
    desc.MipLevels = static_cast<UINT16>(levels);
    desc.Flags = flags;
    return desc;
}

// ---- What the tests share ----

struct Basics {
    Lab& lab;
    ID3D12Device* device;
    ID3D12GraphicsCommandList* list;
    ComPtr<ID3D12DescriptorHeap> target_heap, depth_heap;
    ComPtr<ID3D12Resource> bits, rectangles, counts;
    std::vector<Rectangle> places;  // 16 by 10 squares of 20 pixels
    UINT views, bits_view;
    static constexpr UINT kMost = 40000;  // pixels that can be looked at

    explicit Basics(Lab& l) : lab(l), device(l.device), list(l.list.Get()), bits(l.Buffer(kMost * 16)), counts(l.Buffer(4096)), views(l.Take(4)), bits_view(l.Take(4)) {
        for (int i = 0; i < 160; ++i) {
            const float x = static_cast<float>(i % 16 * 20), y = static_cast<float>(i / 16 * 20);
            places.push_back({x, y, x + 20, y + 20});
        }
        rectangles = lab.Buffer(places);
        const D3D12_DESCRIPTOR_HEAP_DESC targets = {D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 16, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0}, depths = {D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 4, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
        Need(device->CreateDescriptorHeap(&targets, IID_PPV_ARGS(&target_heap)), "CreateDescriptorHeap");
        Need(device->CreateDescriptorHeap(&depths, IID_PPV_ARGS(&depth_heap)), "CreateDescriptorHeap");
        lab.WriteItems(bits_view, bits.Get(), 16, 0, kMost);
    }
    ComPtr<ID3D12Resource> Make(const D3D12_RESOURCE_DESC& desc, D3D12_RESOURCE_STATES state = kRead) { return ::Make(device, D3D12_HEAP_TYPE_DEFAULT, desc, state); }
    D3D12_CPU_DESCRIPTOR_HANDLE Target(UINT place) const { return {target_heap->GetCPUDescriptorHandleForHeapStart().ptr + SIZE_T{place} * device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV)}; }
    D3D12_CPU_DESCRIPTOR_HANDLE Depth(UINT place = 0) const { return {depth_heap->GetCPUDescriptorHandleForHeapStart().ptr + SIZE_T{place} * device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV)}; }

    // The bytes of one part of a texture, without gaps between rows and slices.
    struct Layout { D3D12_PLACED_SUBRESOURCE_FOOTPRINT place; UINT rows; UINT64 row; };
    Layout LayoutOf(ID3D12Resource* texture, UINT part) {
        const auto desc = texture->GetDesc();
        Layout layout = {};
        device->GetCopyableFootprints(&desc, part, 1, 0, &layout.place, &layout.rows, &layout.row, nullptr);
        return layout;
    }
    void Put(ID3D12Resource* texture, UINT part, const Bytes& bytes, D3D12_RESOURCE_STATES state = kRead) {
        Layout layout = LayoutOf(texture, part);
        const UINT64 pitch = layout.place.Footprint.RowPitch;
        const UINT slices = layout.place.Footprint.Depth;
        if (bytes.size() != layout.row * layout.rows * slices) Need(E_FAIL, "the right number of bytes for a texture");
        lab.arena.used = 0;
        layout.place.Offset = lab.arena.Put(nullptr, pitch * layout.rows * slices, 512);
        for (UINT y = 0; y < layout.rows * slices; ++y) memcpy(lab.arena.data + layout.place.Offset + y * pitch, bytes.data() + y * layout.row, layout.row);
        lab.Do([&] { Copy(texture, part, lab.arena.buffer.Get(), layout.place, true, state); });
    }
    Bytes Get(ID3D12Resource* texture, UINT part, D3D12_RESOURCE_STATES state = kRead) {
        const Layout layout = LayoutOf(texture, part);
        const UINT64 pitch = layout.place.Footprint.RowPitch;
        const UINT slices = layout.place.Footprint.Depth;
        lab.Do([&] { Copy(texture, part, lab.readback.Get(), layout.place, false, state); });
        Bytes bytes(layout.row * layout.rows * slices);
        for (UINT y = 0; y < layout.rows * slices; ++y) memcpy(bytes.data() + y * layout.row, lab.data + y * pitch, layout.row);
        return bytes;
    }
    void Copy(ID3D12Resource* texture, UINT part, ID3D12Resource* buffer, const D3D12_PLACED_SUBRESOURCE_FOOTPRINT& place, bool into, D3D12_RESOURCE_STATES state) {
        D3D12_TEXTURE_COPY_LOCATION picture = Part(texture, part), memory = {};
        memory.pResource = buffer;
        memory.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        memory.PlacedFootprint = place;
        const auto during = into ? kTo : kFrom;
        if (state != during) lab.Transition(texture, state, during);
        list->CopyTextureRegion(into ? &picture : &memory, 0, 0, 0, into ? &memory : &picture, nullptr);
        if (state != during) lab.Transition(texture, during, state);
    }
    static D3D12_TEXTURE_COPY_LOCATION Part(ID3D12Resource* texture, UINT part) {
        D3D12_TEXTURE_COPY_LOCATION location = {};
        location.pResource = texture;
        location.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        location.SubresourceIndex = part;
        return location;
    }

    // Lets a compute shader look at a texture, and returns the four numbers of each place.
    using Seen = std::vector<std::array<uint32_t, 4>>;
    D3D12_SHADER_RESOURCE_VIEW_DESC ViewDesc(DXGI_FORMAT format, D3D12_SRV_DIMENSION kind) {
        D3D12_SHADER_RESOURCE_VIEW_DESC desc = {};
        desc.Format = format;
        desc.ViewDimension = kind;
        desc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        return desc;
    }
    Seen Look(const char* shader, ID3D12Resource* texture, const D3D12_SHADER_RESOURCE_VIEW_DESC& desc, std::array<uint32_t, 8> numbers, UINT count, std::array<UINT, 3> groups, D3D12_RESOURCE_STATES state = kRead) {
        lab.Read(views, texture, desc);
        lab.Do([&] {
            if (state != kRead && texture) lab.Transition(texture, state, kRead);
            lab.Dispatch(shader, {.numbers = numbers, .reads = views, .writes = bits_view}, groups[0], groups[1], groups[2]);
            if (state != kRead && texture) lab.Transition(texture, kRead, state);
        });
        return lab.Get<std::array<uint32_t, 4>>(bits.Get(), count);
    }
    Seen LookFlat(ID3D12Resource* texture, DXGI_FORMAT format, UINT width, UINT height, UINT level = 0, D3D12_RESOURCE_STATES state = kRead, const char* shader = "see_float_cs") {
        auto desc = ViewDesc(format, D3D12_SRV_DIMENSION_TEXTURE2D);
        desc.Texture2D.MipLevels = UINT_MAX;
        return Look(shader, texture, desc, {width, height, level}, width * height, {(width + 7) / 8, (height + 7) / 8, 1}, state);
    }
    static std::array<float, 4> Floats(const std::array<uint32_t, 4>& seen) { return std::bit_cast<std::array<float, 4>>(seen); }

    // Drawing squares into any targets.
    using Change = std::function<void(D3D12_GRAPHICS_PIPELINE_STATE_DESC&)>;
    HRESULT TryPipeline(const char* vertex, const char* pixel, const Change& change, ComPtr<ID3D12PipelineState>& result) {
        const Bytes vs = Load((std::string("compute.") + vertex + ".dxil").c_str()), ps = *pixel ? Load((std::string("compute.") + pixel + ".dxil").c_str()) : Bytes();
        auto desc = lab.setup.PipelineDesc();
        desc.pRootSignature = lab.root.Get();
        desc.VS = {vs.data(), vs.size()};
        desc.PS = {ps.data(), ps.size()};
        desc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        if (change) change(desc);
        return device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(result.ReleaseAndGetAddressOf()));
    }
    ComPtr<ID3D12PipelineState> Pipeline(const char* vertex, const char* pixel, const Change& change, const std::string& what) {
        ComPtr<ID3D12PipelineState> result;
        Need(TryPipeline(vertex, pixel, change, result), ("a pipeline " + what).c_str());
        return result;
    }
    void Start(ID3D12PipelineState* pipeline, UINT targets, const D3D12_CPU_DESCRIPTOR_HANDLE* depth = nullptr, UINT width = kWidth, UINT height = kHeight, uint32_t color = 0, float z = 0.5f) {
        const D3D12_VIEWPORT viewport = {0, 0, static_cast<float>(width), static_cast<float>(height), 0, 1};
        const D3D12_RECT scissor = {0, 0, static_cast<LONG>(width), static_cast<LONG>(height)};
        const auto first = Target(0);
        list->OMSetRenderTargets(targets, targets ? &first : nullptr, TRUE, depth);
        list->RSSetViewports(1, &viewport);
        list->RSSetScissorRects(1, &scissor);
        list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        list->SetGraphicsRootSignature(lab.root.Get());
        list->SetPipelineState(pipeline);
        const uint32_t numbers[8] = {0, 0, std::bit_cast<uint32_t>(z), 0, width, height, color, 0};
        list->SetGraphicsRoot32BitConstants(0, 8, numbers, 0);
        list->SetGraphicsRootDescriptorTable(2, lab.GpuAt(views));
        list->SetGraphicsRootShaderResourceView(4, rectangles->GetGPUVirtualAddress());
        list->SetGraphicsRootUnorderedAccessView(5, counts->GetGPUVirtualAddress());
    }
    void Draw(uint32_t square, float z = 0.5f, uint32_t count = 1) {
        list->SetGraphicsRoot32BitConstant(0, square, 0);
        list->SetGraphicsRoot32BitConstant(0, std::bit_cast<uint32_t>(z), 2);
        list->DrawInstanced(6, count, 0, 0);
    }
};

constexpr uint32_t Rgba(uint32_t r, uint32_t g, uint32_t b, uint32_t a = 255) { return r | g << 8 | b << 16 | a << 24; }
uint32_t Pixel(const Bytes& bytes, UINT width, UINT x, UINT y) {
    uint32_t word;
    memcpy(&word, bytes.data() + (y * width + x) * 4, 4);
    return word;
}

// ---- Formats ----

// How the bytes of a format are laid out. n and s: fractions without and with a sign, f: float, u and i: whole numbers.
struct Plan {
    DXGI_FORMAT format, family;
    const char* name;
    char type;
    std::array<int, 4> bits;
    bool blue_first = false, curve = false, drawn = true, written = true, vertex = true;
};
#define FORMAT(name) DXGI_FORMAT_##name, #name
const std::vector<Plan>& Plans() {
#define PLAN(name, family) DXGI_FORMAT_##name, DXGI_FORMAT_##family, #name
    static const std::vector<Plan> plans = {
        {PLAN(R32G32B32A32_FLOAT, R32G32B32A32_TYPELESS), 'f', {32, 32, 32, 32}}, {PLAN(R32G32B32A32_UINT, R32G32B32A32_TYPELESS), 'u', {32, 32, 32, 32}}, {PLAN(R32G32B32A32_SINT, R32G32B32A32_TYPELESS), 'i', {32, 32, 32, 32}},
        {PLAN(R16G16B16A16_FLOAT, R16G16B16A16_TYPELESS), 'f', {16, 16, 16, 16}}, {PLAN(R16G16B16A16_UNORM, R16G16B16A16_TYPELESS), 'n', {16, 16, 16, 16}}, {PLAN(R16G16B16A16_SNORM, R16G16B16A16_TYPELESS), 's', {16, 16, 16, 16}},
        {PLAN(R16G16B16A16_UINT, R16G16B16A16_TYPELESS), 'u', {16, 16, 16, 16}}, {PLAN(R16G16B16A16_SINT, R16G16B16A16_TYPELESS), 'i', {16, 16, 16, 16}},
        {PLAN(R32G32_FLOAT, R32G32_TYPELESS), 'f', {32, 32}}, {PLAN(R32G32_UINT, R32G32_TYPELESS), 'u', {32, 32}}, {PLAN(R32G32_SINT, R32G32_TYPELESS), 'i', {32, 32}},
        {PLAN(R10G10B10A2_UNORM, R10G10B10A2_TYPELESS), 'n', {10, 10, 10, 2}}, {PLAN(R10G10B10A2_UINT, R10G10B10A2_TYPELESS), 'u', {10, 10, 10, 2}, false, false, true, true, false},
        {PLAN(R11G11B10_FLOAT, UNKNOWN), 'f', {11, 11, 10}, false, false, true, true, false},
        {PLAN(R8G8B8A8_UNORM, R8G8B8A8_TYPELESS), 'n', {8, 8, 8, 8}}, {PLAN(R8G8B8A8_UNORM_SRGB, R8G8B8A8_TYPELESS), 'n', {8, 8, 8, 8}, false, true, true, false, false}, {PLAN(R8G8B8A8_SNORM, R8G8B8A8_TYPELESS), 's', {8, 8, 8, 8}},
        {PLAN(R8G8B8A8_UINT, R8G8B8A8_TYPELESS), 'u', {8, 8, 8, 8}}, {PLAN(R8G8B8A8_SINT, R8G8B8A8_TYPELESS), 'i', {8, 8, 8, 8}},
        {PLAN(R16G16_FLOAT, R16G16_TYPELESS), 'f', {16, 16}}, {PLAN(R16G16_UNORM, R16G16_TYPELESS), 'n', {16, 16}}, {PLAN(R16G16_SNORM, R16G16_TYPELESS), 's', {16, 16}}, {PLAN(R16G16_UINT, R16G16_TYPELESS), 'u', {16, 16}}, {PLAN(R16G16_SINT, R16G16_TYPELESS), 'i', {16, 16}},
        {PLAN(R32_FLOAT, R32_TYPELESS), 'f', {32}}, {PLAN(R32_UINT, R32_TYPELESS), 'u', {32}}, {PLAN(R32_SINT, R32_TYPELESS), 'i', {32}},
        {PLAN(R8G8_UNORM, R8G8_TYPELESS), 'n', {8, 8}}, {PLAN(R8G8_SNORM, R8G8_TYPELESS), 's', {8, 8}}, {PLAN(R8G8_UINT, R8G8_TYPELESS), 'u', {8, 8}}, {PLAN(R8G8_SINT, R8G8_TYPELESS), 'i', {8, 8}},
        {PLAN(R16_FLOAT, R16_TYPELESS), 'f', {16}}, {PLAN(R16_UNORM, R16_TYPELESS), 'n', {16}}, {PLAN(R16_SNORM, R16_TYPELESS), 's', {16}},
        {PLAN(R16_UINT, R16_TYPELESS), 'u', {16}}, {PLAN(R16_SINT, R16_TYPELESS), 'i', {16}},
        {PLAN(R8_UNORM, R8_TYPELESS), 'n', {8}}, {PLAN(R8_SNORM, R8_TYPELESS), 's', {8}}, {PLAN(R8_UINT, R8_TYPELESS), 'u', {8}}, {PLAN(R8_SINT, R8_TYPELESS), 'i', {8}},
        {PLAN(B8G8R8A8_UNORM, B8G8R8A8_TYPELESS), 'n', {8, 8, 8, 8}, true, false, true, false}, {PLAN(B8G8R8A8_UNORM_SRGB, B8G8R8A8_TYPELESS), 'n', {8, 8, 8, 8}, true, true, true, false, false},
    };
#undef PLAN
    return plans;
}
UINT SizeOf(const Plan& plan) { return static_cast<UINT>(plan.bits[0] + plan.bits[1] + plan.bits[2] + plan.bits[3]) / 8; }

float SmallFloat(uint32_t bits, int fraction) {  // 5 bits for the exponent, which is never 0 or 31 here
    return std::ldexp(1 + static_cast<float>(bits & ((1u << fraction) - 1)) / static_cast<float>(1u << fraction), static_cast<int>(bits >> fraction & 31) - 15);
}

// Random pixels that every format can hold exactly, and what a shader must see of them.
struct Sample { Bytes bytes; Basics::Seen seen; };
Sample MakeSample(const Plan& plan, UINT count, uint32_t seed) {
    const Numbers noise = Noise(count * 4, seed);
    const UINT size = SizeOf(plan);
    Sample sample = {Bytes(count * size), Basics::Seen(count)};
    for (UINT i = 0; i < count; ++i) {
        UINT64 packed[2] = {};
        int at = 0;
        std::array<uint32_t, 4> seen = {0, 0, 0, plan.type == 'u' || plan.type == 'i' ? 1u : std::bit_cast<uint32_t>(1.0f)};
        for (size_t c = 0; c < 4; ++c) {
            const int bits = plan.bits[c];
            if (!bits) continue;
            uint32_t value = bits == 32 ? noise[i * 4 + c] : noise[i * 4 + c] & ((1u << bits) - 1);
            float number = 0;
            if (plan.type == 'f') {  // keep away from infinity, and from numbers that are so small that GPUs make them 0
                if (bits == 32) value = (value & 0x807fffff) | (100 + (value >> 23) % 50) << 23, number = std::bit_cast<float>(value);
                else if (bits == 16) value = (value & 0x83ff) | (5 + (value >> 10) % 20) << 10, number = SmallFloat(value, 10) * (value >> 15 ? -1.0f : 1.0f);
                else value = (value & ((1u << (bits - 5)) - 1)) | (5 + (value >> (bits - 5)) % 20) << (bits - 5), number = SmallFloat(value, bits - 5);
            } else if (plan.type == 'n') {
                number = static_cast<float>(value) / static_cast<float>((1u << bits) - 1);
                if (plan.curve && c < 3) number = number <= 0.04045f ? number / 12.92f : std::pow((number + 0.055f) / 1.055f, 2.4f);
            } else if (plan.type == 's') {
                const int32_t limit = (1 << (bits - 1)) - 1, whole = static_cast<int32_t>(value) % limit * (noise[i * 4 + c] >> 31 ? -1 : 1);
                value = static_cast<uint32_t>(whole) & ((1u << bits) - 1);
                number = static_cast<float>(whole) / static_cast<float>(limit);
            }
            if (plan.type == 'u') seen[c] = value;
            else if (plan.type == 'i') seen[c] = bits == 32 ? value : static_cast<uint32_t>(static_cast<int32_t>(value << (32 - bits)) >> (32 - bits));
            else seen[c] = std::bit_cast<uint32_t>(number);
            const int place = plan.blue_first && c < 3 ? 16 - static_cast<int>(c) * 8 : at;
            packed[place / 64] |= UINT64{value} << place % 64;
            at += bits;
        }
        memcpy(sample.bytes.data() + i * size, packed, size);
        sample.seen[i] = seen;
    }
    return sample;
}

// Fractions may be rounded a little, and everything else must be exact.
std::string Compare(const Plan& plan, const Basics::Seen& got, const Basics::Seen& want) {
    const bool exact = plan.type == 'u' || plan.type == 'i' || plan.type == 'f';
    const float allowed = plan.curve ? 0.002f : 1e-6f;
    for (size_t i = 0; i < want.size(); ++i)
        for (size_t c = 0; c < 4; ++c) {
            if (got[i][c] == want[i][c]) continue;
            const float a = std::bit_cast<float>(got[i][c]), b = std::bit_cast<float>(want[i][c]);
            if (!exact && std::abs(a - b) <= allowed) continue;
            char text[160];
            snprintf(text, sizeof text, " %s: number %zu.%zu is %08x (%g) and not %08x (%g)", plan.name, i, c, got[i][c], static_cast<double>(a), want[i][c], static_cast<double>(b));
            return text;
        }
    return "";
}
const char* Kind(const Plan& plan, const char* fraction, const char* whole, const char* with_sign) { return plan.type == 'u' ? whole : plan.type == 'i' ? with_sign : fraction; }

void TestFormats(Basics& t) {
    constexpr UINT kSide = 32, kCount = kSide * kSide;
    std::string seen, copied, drawn, written, mixed, values, claims, smooth, merged;
    int number = 0;
    for (const Plan& plan : Plans()) {
        const Sample sample = MakeSample(plan, kCount, static_cast<uint32_t>(700 + ++number));
        const auto source = t.Make(Texture(plan.format, kSide, kSide));
        t.Put(source.Get(), 0, sample.bytes);
        seen += Compare(plan, t.LookFlat(source.Get(), plan.format, kSide, kSide, 0, kRead, Kind(plan, "see_float_cs", "see_uint_cs", "see_int_cs")), sample.seen);
        if (t.Get(source.Get(), 0) != sample.bytes) copied += std::string(" ") + plan.name;
        D3D12_FEATURE_DATA_FORMAT_SUPPORT support = {plan.format, {}, {}};
        Need(t.device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &support, sizeof support), "CheckFeatureSupport");
        const bool whole = plan.type == 'u' || plan.type == 'i';
        if (!(support.Support1 & D3D12_FORMAT_SUPPORT1_TEXTURE2D) || !(support.Support1 & D3D12_FORMAT_SUPPORT1_RENDER_TARGET) || !(support.Support1 & D3D12_FORMAT_SUPPORT1_BLENDABLE) != whole ||
            (plan.written && !(support.Support1 & D3D12_FORMAT_SUPPORT1_TYPED_UNORDERED_ACCESS_VIEW)))
            claims += std::string(" ") + plan.name;

        // A sampler in the middle between two pixels gives their average, apart from whole numbers.
        if (!whole) {
            Sample pair = MakeSample(plan, 4, static_cast<uint32_t>(1700 + number));
            const auto small = t.Make(Texture(plan.format, 4, 1));
            t.Put(small.Get(), 0, pair.bytes);
            t.LookFlat(small.Get(), plan.format, 4, 1, 0, kRead, "see_smooth_cs");  // place 8 of 16 is in the middle
            for (size_t c = 0; c < 4; ++c) {
                const float a = std::bit_cast<float>(pair.seen[1][c]), b = std::bit_cast<float>(pair.seen[2][c]), got = std::bit_cast<float>(t.lab.Get<std::array<uint32_t, 4>>(t.bits.Get(), 16)[8][c]);
                if (std::abs(got - (a + b) / 2) > 0.006f * std::max({std::abs(a), std::abs(b), 1e-30f}) + (plan.type == 'f' ? 0 : 0.006f)) smooth += std::string(" ") + plan.name + ": " + to_string(got) + " between " + to_string(a) + " and " + to_string(b);
            }
        }
        // Four samples for each pixel, and one colour out of them.
        {
            auto many = Texture(plan.format, kSide, kSide, 1, 1, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
            many.SampleDesc.Count = 4;
            const auto dots = t.Make(many, kTargetState), one = t.Make(Texture(plan.format, kSide, kSide, 1, 1, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET), D3D12_RESOURCE_STATE_RESOLVE_DEST);
            t.device->CreateRenderTargetView(dots.Get(), nullptr, t.Target(0));
            const auto into = t.Pipeline("rect_vs", Kind(plan, "keep_float_ps", "keep_uint_ps", "keep_int_ps"), [&](auto& d) { d.RTVFormats[0] = plan.format; d.SampleDesc.Count = 4; }, plan.name);
            auto read = t.ViewDesc(plan.format, D3D12_SRV_DIMENSION_TEXTURE2D);
            read.Texture2D.MipLevels = 1;
            t.lab.Read(t.views, source.Get(), read);
            t.lab.Do([&] {
                t.lab.Transition(source.Get(), kRead, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
                t.Start(into.Get(), 1, nullptr, kSide, kSide);
                for (const uint32_t square : {0u, 1u, 16u, 17u}) t.Draw(square);
                t.lab.Transition(source.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, kRead);
                t.lab.Transition(dots.Get(), kTargetState, D3D12_RESOURCE_STATE_RESOLVE_SOURCE);
                if (!whole) t.list->ResolveSubresource(one.Get(), 0, dots.Get(), 0, plan.format);
            });
            if (!whole) merged += Compare(plan, t.LookFlat(one.Get(), plan.format, kSide, kSide, 0, D3D12_RESOURCE_STATE_RESOLVE_DEST), sample.seen);
        }

        // Draw the same pixels into another texture. When it has no type, only the view says which format it is.
        for (const DXGI_FORMAT made : {plan.format, plan.family}) {
            if (made == DXGI_FORMAT_UNKNOWN) continue;
            const auto target = t.Make(Texture(made, kSide, kSide, 1, 1, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET), kTargetState);
            D3D12_RENDER_TARGET_VIEW_DESC view = {};
            view.Format = plan.format;
            view.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
            t.device->CreateRenderTargetView(target.Get(), &view, t.Target(0));
            const char* pixel = Kind(plan, "keep_float_ps", "keep_uint_ps", "keep_int_ps");
            const auto pipeline = t.Pipeline("rect_vs", pixel, [&](auto& d) { d.RTVFormats[0] = plan.format; }, plan.name);
            ComPtr<ID3D12PipelineState> adding;
            if (!whole) adding = t.Pipeline("rect_vs", pixel, [&](auto& d) {  // mixes it with nothing of the new colour, so nothing changes
                d.RTVFormats[0] = plan.format;
                d.BlendState.RenderTarget[0] = {TRUE, FALSE, D3D12_BLEND_ZERO, D3D12_BLEND_ONE, D3D12_BLEND_OP_ADD, D3D12_BLEND_ZERO, D3D12_BLEND_ONE, D3D12_BLEND_OP_ADD, D3D12_LOGIC_OP_NOOP, D3D12_COLOR_WRITE_ENABLE_ALL};
            }, plan.name);
            const float background[4] = {1, 1, 1, 1};
            const auto draw = [&](ID3D12PipelineState* with) {
                t.Start(with, 1, nullptr, kSide, kSide);
                t.Draw(0);
                t.Draw(1);
                t.Draw(16);
                t.Draw(17);
            };
            auto read = t.ViewDesc(plan.format, D3D12_SRV_DIMENSION_TEXTURE2D);
            read.Texture2D.MipLevels = 1;
            t.lab.Read(t.views, source.Get(), read);
            t.lab.Do([&] {
                t.list->ClearRenderTargetView(t.Target(0), background, 0, nullptr);
                t.lab.Transition(source.Get(), kRead, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
                draw(pipeline.Get());
                t.lab.Transition(source.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, kRead);
            });
            if (t.Get(target.Get(), 0, kTargetState) != sample.bytes) drawn += std::string(made == plan.format ? " " : " without a type: ") + plan.name;
            if (whole) continue;
            t.lab.Do([&] {
                t.lab.Transition(source.Get(), kRead, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
                draw(adding.Get());
                t.lab.Transition(source.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, kRead);
            });
            if (t.Get(target.Get(), 0, kTargetState) != sample.bytes) mixed += std::string(" ") + plan.name;
        }
        if (plan.written) {
            for (const DXGI_FORMAT made : {plan.format, plan.family}) {
                if (made == DXGI_FORMAT_UNKNOWN) continue;
                const auto target = t.Make(Texture(made, kSide, kSide, 1, 1, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS), kWritten);
                D3D12_UNORDERED_ACCESS_VIEW_DESC view = {};
                view.Format = plan.format;
                view.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
                t.lab.Write(t.bits_view + 1, target.Get(), view);
                t.lab.Do([&] { t.lab.Dispatch(Kind(plan, "keep_float_cs", "keep_uint_cs", "keep_int_cs"), {.reads = t.views, .writes = t.bits_view}, kSide / 8, kSide / 8); });
                if (t.Get(target.Get(), 0, kWritten) != sample.bytes) written += std::string(made == plan.format ? " " : " without a type: ") + plan.name;
                // Clears of whole numbers write the bits as they are, whatever the format is.
                const UINT pattern[4] = {0x15, 0x2a, 0x33, 1};
                t.lab.Do([&] { t.list->ClearUnorderedAccessViewUint(t.lab.GpuAt(t.bits_view + 1), t.lab.At(t.lab.hidden, t.bits_view + 1), target.Get(), pattern, 0, nullptr); });
                UINT64 want[2] = {};
                int at = 0;
                for (size_t c = 0; c < 4; ++c) {
                    if (plan.bits[c]) want[at / 64] |= UINT64{pattern[c]} << at % 64;
                    at += plan.bits[c];
                }
                const Bytes cleared = t.Get(target.Get(), 0, kWritten);
                const bool tiny = plan.type == 'f' && plan.bits[0] < 32;  // such bits are nearly 0, and GPUs may make them 0
                if (!tiny && plan.type != 'f' && (memcmp(cleared.data(), want, SizeOf(plan)) || memcmp(cleared.data() + cleared.size() - SizeOf(plan), want, SizeOf(plan)))) written += std::string(" cleared: ") + plan.name;
            }
            const auto buffer = t.lab.Buffer(sample.bytes);
            t.lab.ReadValues(t.views, buffer.Get(), plan.format, 0, kCount);
            t.lab.Do([&] { t.lab.Dispatch(Kind(plan, "see_values_float_cs", "see_values_uint_cs", "see_values_int_cs"), {.reads = t.views, .writes = t.bits_view}, kCount / 8); });
            values += Compare(plan, t.lab.Get<std::array<uint32_t, 4>>(t.bits.Get(), kCount), sample.seen);
        }
    }
    const std::string count = to_string(Plans().size());
    Expect(seen.empty(), "shaders see " + count + " formats right" + seen);
    Expect(copied.empty(), "their bytes come back" + copied);
    Expect(drawn.empty(), "draws write them, also into textures without a type" + drawn);
    Expect(mixed.empty(), "and can mix them" + mixed);
    Expect(written.empty(), "shaders and clears write them" + written);
    Expect(values.empty(), "shaders read them from buffers" + values);
    Expect(smooth.empty(), "samplers mix neighbours" + smooth);
    Expect(merged.empty(), "four samples become one colour again" + merged);
    Expect(claims.empty(), "CheckFeatureSupport says so" + claims);

    // Two that can only be read.
    const auto alpha = t.Make(Texture(DXGI_FORMAT_A8_UNORM, 4, 1)), shared = t.Make(Texture(DXGI_FORMAT_R9G9B9E5_SHAREDEXP, 4, 1));
    t.Put(alpha.Get(), 0, {0, 51, 102, 255});
    const uint32_t numbers[4] = {15u << 27 | 256, 16u << 27 | 256 << 9, 17u << 27 | 256 << 18, 15u << 27 | 511 | 128 << 9 | 64 << 18};
    t.Put(shared.Get(), 0, Bytes(reinterpret_cast<const uint8_t*>(numbers), reinterpret_cast<const uint8_t*>(numbers) + 16));
    const auto a = t.LookFlat(alpha.Get(), DXGI_FORMAT_A8_UNORM, 4, 1), e = t.LookFlat(shared.Get(), DXGI_FORMAT_R9G9B9E5_SHAREDEXP, 4, 1);
    Expect(Basics::Floats(a[1]) == std::array{0.0f, 0.0f, 0.0f, 0.2f} && Basics::Floats(a[3])[3] == 1 && Basics::Floats(e[0]) == std::array{0.5f, 0.0f, 0.0f, 1.0f} && Basics::Floats(e[1]) == std::array{0.0f, 1.0f, 0.0f, 1.0f} &&
               Basics::Floats(e[2]) == std::array{0.0f, 0.0f, 2.0f, 1.0f} && Basics::Floats(e[3]) == std::array{511 / 512.0f, 0.25f, 0.125f, 1.0f}, "only alpha, and three colours with one exponent");
}

// ---- Compressed formats ----

class BlockWriter {  // puts bits one after another into a block of 16 bytes, lowest first
public:
    void Add(uint32_t value, int count) {
        for (int i = 0; i < count; ++i, ++at_) bytes[static_cast<size_t>(at_ / 8)] = static_cast<uint8_t>(bytes[static_cast<size_t>(at_ / 8)] | (value >> i & 1) << at_ % 8);
    }
    Bytes bytes = Bytes(16);

private:
    int at_ = 0;
};
float Curve(float c) { return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); }

// Every block has one colour, which each format stores in another way. Two levels, and only a part of a larger texture.
void TestBlocks(Basics& t) {
    const uint16_t color565 = static_cast<uint16_t>(20 << 11 | 40 << 5 | 10);
    const float r = 20 / 31.0f, g = 40 / 63.0f, b = 10 / 31.0f;
    const auto low = static_cast<uint8_t>(color565), high = static_cast<uint8_t>(color565 >> 8);
    const Bytes color = {low, high, low, high, 0, 0, 0, 0};
    const auto join = [](Bytes first, const Bytes& second) { first.insert(first.end(), second.begin(), second.end()); return first; };
    BlockWriter seven, six, six_signed;
    seven.Add(1 << 5, 6);  // mode 5: two colours with 7 bits and an alpha with 8
    seven.Add(0, 2);
    for (const uint32_t c : {100u, 100u, 50u, 50u, 25u, 25u}) seven.Add(c, 7);
    seven.Add(200, 8), seven.Add(200, 8);
    const auto wide = [](uint32_t c) { return static_cast<float>(c << 1 | c >> 6) / 255.0f; };
    for (BlockWriter* writer : {&six, &six_signed}) {  // mode 11: two colours with 10 bits
        writer->Add(3, 5);
        for (int i = 0; i < 2; ++i)
            for (const uint32_t c : {400u, 300u, 200u}) writer->Add(c, 10);
    }
    const auto half = [](uint32_t bits) { return SmallFloat(bits, 10); };
    const auto plus = [&](uint32_t c) { return half((((c << 16) + 0x8000) >> 10) * 31 >> 6); };
    const auto both = [&](uint32_t c) { return half((((c << 15) + 0x4000) >> 9) * 31 >> 5); };
    const struct { DXGI_FORMAT format; const char* name; Bytes block; std::array<float, 4> want; } cases[] = {
        {FORMAT(BC1_UNORM), color, {r, g, b, 1}}, {FORMAT(BC1_UNORM_SRGB), color, {Curve(r), Curve(g), Curve(b), 1}},
        {FORMAT(BC2_UNORM), join(Bytes(8, 0x99), color), {r, g, b, 0.6f}}, {FORMAT(BC2_UNORM_SRGB), join(Bytes(8, 0x99), color), {Curve(r), Curve(g), Curve(b), 0.6f}},
        {FORMAT(BC3_UNORM), join({51, 51, 0, 0, 0, 0, 0, 0}, color), {r, g, b, 0.2f}}, {FORMAT(BC3_UNORM_SRGB), join({51, 51, 0, 0, 0, 0, 0, 0}, color), {Curve(r), Curve(g), Curve(b), 0.2f}},
        {FORMAT(BC4_UNORM), {102, 102, 0, 0, 0, 0, 0, 0}, {0.4f, 0, 0, 1}}, {FORMAT(BC4_SNORM), {0xc0, 0xc0, 0, 0, 0, 0, 0, 0}, {-64 / 127.0f, 0, 0, 1}},
        {FORMAT(BC5_UNORM), {102, 102, 0, 0, 0, 0, 0, 0, 204, 204, 0, 0, 0, 0, 0, 0}, {0.4f, 0.8f, 0, 1}}, {FORMAT(BC5_SNORM), {0xc0, 0xc0, 0, 0, 0, 0, 0, 0, 32, 32, 0, 0, 0, 0, 0, 0}, {-64 / 127.0f, 32 / 127.0f, 0, 1}},
        {FORMAT(BC6H_UF16), six.bytes, {plus(400), plus(300), plus(200), 1}}, {FORMAT(BC6H_SF16), six_signed.bytes, {both(400), both(300), both(200), 1}},
        {FORMAT(BC7_UNORM), seven.bytes, {wide(100), wide(50), wide(25), 200 / 255.0f}}, {FORMAT(BC7_UNORM_SRGB), seven.bytes, {Curve(wide(100)), Curve(wide(50)), Curve(wide(25)), 200 / 255.0f}},
    };
    std::string wrong;
    for (const auto& c : cases) {
        const auto texture = t.Make(Texture(c.format, 16, 8, 1, 3));
        for (UINT level = 0; level < 3; ++level) {
            Bytes all;
            for (UINT i = 0; i < (level == 0 ? 8u : level == 1 ? 2u : 1u); ++i) all = join(all, c.block);
            t.Put(texture.Get(), level, all);
            const auto seen = t.LookFlat(texture.Get(), c.format, 16 >> level, 8 >> level, level);
            float worst = 0;
            for (const auto& s : seen)
                for (size_t i = 0; i < 4; ++i) worst = std::max(worst, std::abs(Basics::Floats(s)[i] - c.want[i]) / std::max(1.0f, std::abs(c.want[i])));
            const auto first = Basics::Floats(seen[0]);
            if (worst > 0.004f) wrong += std::string(" ") + c.name + " level " + to_string(level) + ": " + to_string(first[0]) + " " + to_string(first[1]) + " " + to_string(first[2]) + " " + to_string(first[3]);
            if (t.Get(texture.Get(), level) != all) wrong += std::string(" ") + c.name + " does not come back";
        }
        auto deep = Texture(c.format, 8, 8, 2);
        deep.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE3D;
        const auto volume = t.Make(deep), cube = t.Make(Texture(c.format, 8, 8, 6));
        Bytes all;
        for (int i = 0; i < 4; ++i) all = join(all, c.block);
        t.Put(volume.Get(), 0, join(all, all));
        for (UINT i = 0; i < 6; ++i) t.Put(cube.Get(), i, all);
        auto desc = t.ViewDesc(c.format, D3D12_SRV_DIMENSION_TEXTURE3D);
        desc.Texture3D.MipLevels = 1;
        auto seen = t.Look("see_volume_cs", volume.Get(), desc, {8, 8, 0, 2}, 128, {1, 1, 2});
        desc = t.ViewDesc(c.format, D3D12_SRV_DIMENSION_TEXTURECUBE);
        desc.TextureCube.MipLevels = 1;
        const auto sides = t.Look("see_cube_cs", cube.Get(), desc, {}, 6, {1, 1, 1});
        seen.insert(seen.end(), sides.begin(), sides.end());
        for (const auto& s : seen)
            for (size_t i = 0; i < 4; ++i)
                if (std::abs(Basics::Floats(s)[i] - c.want[i]) / std::max(1.0f, std::abs(c.want[i])) > 0.004f && wrong.size() < 300) wrong += std::string(" ") + c.name + " in a volume or cube";
    }
    Expect(wrong.empty(), to_string(std::size(cases)) + " compressed formats, with small levels, in volumes and in cubes" + wrong);
}

// ---- Kinds of textures ----

Bytes Marks(UINT width, UINT height, uint32_t first, UINT slices = 1) {  // each pixel says where it is
    Bytes bytes(size_t{width} * height * slices * 4);
    for (UINT i = 0; i < width * height * slices; ++i) {
        const uint32_t word = Rgba(first, i % 251, i / 251);
        memcpy(bytes.data() + i * 4, &word, 4);
    }
    return bytes;
}
bool SameColors(const Basics::Seen& seen, const Bytes& want, size_t first = 0) {
    for (size_t i = 0; i < want.size() / 4; ++i)
        for (size_t c = 0; c < 4; ++c)
            if (std::abs(std::bit_cast<float>(seen[first + i][c]) * 255 - static_cast<float>(want[i * 4 + c])) > 0.01f) return false;
    return true;
}

void TestKinds(Basics& t) {
    constexpr auto kColor = DXGI_FORMAT_R8G8B8A8_UNORM;
    // 12 layers with 3 levels: an array, a part of it, two cubes and one of them.
    const auto many = t.Make(Texture(kColor, 16, 16, 12, 3));
    for (UINT layer = 0; layer < 12; ++layer)
        for (UINT level = 0; level < 3; ++level) t.Put(many.Get(), layer * 3 + level, Marks(16 >> level, 16 >> level, layer * 10 + level));
    auto desc = t.ViewDesc(kColor, D3D12_SRV_DIMENSION_TEXTURE2DARRAY);
    desc.Texture2DArray.MipLevels = 3;
    desc.Texture2DArray.ArraySize = 12;
    bool good = true;
    for (UINT level = 0; level < 3; ++level) {
        const UINT side = 16 >> level;
        const auto seen = t.Look("see_layers_cs", many.Get(), desc, {side, side, level, 12}, side * side * 12, {2, 2, 12});
        for (UINT layer = 0; layer < 12; ++layer) good &= SameColors(seen, Marks(side, side, layer * 10 + level), side * side * layer);
    }
    Expect(good, "a shader sees all 12 layers and 3 levels of an array");
    desc.Texture2DArray = {1, 2, 5, 3, 0, 0};
    const auto part = t.Look("see_layers_cs", many.Get(), desc, {4, 4, 1, 3}, 48, {1, 1, 3});
    Expect(SameColors(part, Marks(4, 4, 52)) && SameColors(part, Marks(4, 4, 72), 32), "a view of layers 5 to 7, and of levels 1 and 2");
    desc.Texture2DArray = {0, 1, 7, 1, 0, 0};
    Expect(SameColors(t.Look("see_layers_cs", many.Get(), desc, {16, 16, 0, 1}, 256, {2, 2, 1}), Marks(16, 16, 70)), "an array with one layer");
    Expect(SameColors(t.LookFlat(many.Get(), kColor, 16, 16), Marks(16, 16, 0)), "a plain view shows the first layer");

    desc = t.ViewDesc(kColor, D3D12_SRV_DIMENSION_TEXTURECUBE);
    desc.TextureCube.MipLevels = 3;
    const auto sides = [&](const Basics::Seen& seen, UINT first, UINT level, size_t at) {
        for (UINT i = 0; i < 6; ++i)
            if (std::lround(Basics::Floats(seen[at + i])[0] * 255) != static_cast<long>((first + i) * 10 + level)) return false;
        return true;
    };
    Expect(sides(t.Look("see_cube_cs", many.Get(), desc, {0, 0, 0}, 6, {1, 1, 1}), 0, 0, 0) && sides(t.Look("see_cube_cs", many.Get(), desc, {0, 0, 2}, 6, {1, 1, 1}), 0, 2, 0), "the six sides of a cube, in two levels");
    desc = t.ViewDesc(kColor, D3D12_SRV_DIMENSION_TEXTURECUBEARRAY);
    desc.TextureCubeArray = {0, 3, 0, 2, 0};
    const auto two = t.Look("see_cubes_cs", many.Get(), desc, {0, 0, 1}, 12, {1, 2, 1});
    Expect(sides(two, 0, 1, 0) && sides(two, 6, 1, 6), "two cubes in one view");
    desc.TextureCubeArray = {0, 3, 6, 1, 0};
    Expect(sides(t.Look("see_cubes_cs", many.Get(), desc, {}, 6, {1, 1, 1}), 6, 0, 0), "and only the second one");

    auto deep = Texture(kColor, 16, 8, 12, 3);
    deep.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE3D;
    const auto volume = t.Make(deep);
    good = true;
    desc = t.ViewDesc(kColor, D3D12_SRV_DIMENSION_TEXTURE3D);
    desc.Texture3D.MipLevels = 3;
    for (UINT level = 0; level < 3; ++level) {
        const UINT w = 16 >> level, h = 8 >> level, d = 12 >> level;
        const Bytes bytes = Marks(w, h, 30 + level, d);
        t.Put(volume.Get(), level, bytes);
        good &= SameColors(t.Look("see_volume_cs", volume.Get(), desc, {w, h, level, d}, w * h * d, {2, 1, d}), bytes) && t.Get(volume.Get(), level) == bytes;
    }
    Expect(good, "a texture with three dimensions and 3 levels");

    auto line = Texture(kColor, 32, 1);
    line.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE1D;
    const auto one = t.Make(line);
    t.Put(one.Get(), 0, Marks(32, 1, 5));
    desc = t.ViewDesc(kColor, D3D12_SRV_DIMENSION_TEXTURE1D);
    desc.Texture1D.MipLevels = 1;
    const auto single = t.Look("see_row_cs", one.Get(), desc, {32, 1, 0, 1}, 32, {4, 1, 1});
    good = SameColors(single, Marks(32, 1, 5));
    for (size_t i = 0; !good && i < 3; ++i) printf("  %g %g %g %g\n", static_cast<double>(Basics::Floats(single[i])[0] * 255), static_cast<double>(Basics::Floats(single[i])[1] * 255), static_cast<double>(Basics::Floats(single[i])[2] * 255), static_cast<double>(Basics::Floats(single[i])[3] * 255));
    line.DepthOrArraySize = 3;
    const auto lines = t.Make(line);
    for (UINT i = 0; i < 3; ++i) t.Put(lines.Get(), i, Marks(32, 1, 50 + i));
    desc = t.ViewDesc(kColor, D3D12_SRV_DIMENSION_TEXTURE1DARRAY);
    desc.Texture1DArray = {0, 1, 1, 2, 0};
    const auto rows = t.Look("see_rows_cs", lines.Get(), desc, {32, 1, 0, 2}, 64, {4, 1, 2});
    if (!good) printf("  a single row is wrong\n");
    Expect(good && SameColors(rows, Marks(32, 1, 51)) && SameColors(rows, Marks(32, 1, 52), 32), "textures with one dimension, alone and as an array");

    line.DepthOrArraySize = 1;
    line.MipLevels = 3;
    line.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    const auto fine = t.Make(line, kWritten);
    D3D12_UNORDERED_ACCESS_VIEW_DESC row_view = {};
    row_view.Format = kColor;
    row_view.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE1D;
    row_view.Texture1D.MipSlice = 2;
    t.lab.Write(t.bits_view + 1, fine.Get(), row_view);
    t.lab.Do([&] { t.lab.Dispatch("write_row_cs", {.reads = t.views, .writes = t.bits_view}, 2); });
    const Bytes written = t.Get(fine.Get(), 2, kWritten);
    good = written.size() == 32;
    for (size_t i = 0; good && i < 8; ++i) good &= written[i * 4] == i * 16 && written[i * 4 + 2] == 7;
    Expect(good, "and a shader writes a small level of one");

    // Shaders write into parts of them.
    const auto marks = [](UINT w, UINT h, UINT d, UINT wide, UINT high) {
        Bytes bytes;
        for (UINT z = 0; z < d; ++z)
            for (UINT y = 0; y < h; ++y)
                for (UINT x = 0; x < w; ++x) {
                    const bool inside = x < wide && y < high;
                    for (const UINT c : {inside ? x * 16 + y : 0, inside ? z * 40 : 0, inside ? 7u : 0, inside ? 255u : 0}) bytes.push_back(static_cast<uint8_t>(c));
                }
        return bytes;
    };
    constexpr auto kWritable = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    const auto layers = t.Make(Texture(kColor, 8, 8, 6, 2, kWritable), kWritten);
    D3D12_UNORDERED_ACCESS_VIEW_DESC write = {};
    write.Format = kColor;
    write.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2DARRAY;
    write.Texture2DArray = {1, 2, 3, 0};
    t.lab.Write(t.bits_view + 1, layers.Get(), write);
    const UINT zeros[4] = {}, nines[4] = {9, 9, 9, 9};
    write.Texture2DArray = {1, 0, 6, 0};
    t.lab.Write(t.bits_view + 2, layers.Get(), write);
    t.lab.Do([&] {
        t.list->ClearUnorderedAccessViewUint(t.lab.GpuAt(t.bits_view + 2), t.lab.At(t.lab.hidden, t.bits_view + 2), layers.Get(), nines, 0, nullptr);
        t.lab.Wait();
        t.lab.Dispatch("write_layers_cs", {.reads = t.views, .writes = t.bits_view}, 1, 1, 3);
    });
    const Bytes three = marks(4, 4, 3, 4, 4);
    good = t.Get(layers.Get(), 1 * 2 + 1, kWritten) == Bytes(64, 9) && t.Get(layers.Get(), 5 * 2 + 1, kWritten) == Bytes(64, 9);
    for (UINT i = 0; i < 3; ++i) good &= t.Get(layers.Get(), (2 + i) * 2 + 1, kWritten) == Bytes(three.begin() + i * 64, three.begin() + i * 64 + 64);
    Expect(good, "a shader writes three layers of one level, after a clear of all six");
    deep = Texture(kColor, 8, 8, 6, 1, kWritable);
    deep.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE3D;
    const auto block = t.Make(deep, kWritten);
    write = {};
    write.Format = kColor;
    write.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE3D;
    write.Texture3D.WSize = UINT_MAX;
    t.lab.Write(t.bits_view + 1, block.Get(), write);
    t.lab.Do([&] {
        t.list->ClearUnorderedAccessViewUint(t.lab.GpuAt(t.bits_view + 1), t.lab.At(t.lab.hidden, t.bits_view + 1), block.Get(), zeros, 0, nullptr);
        t.lab.Wait();
        t.lab.Dispatch("write_volume_cs", {.reads = t.views, .writes = t.bits_view}, 1, 1, 6);
    });
    Expect(t.Get(block.Get(), 0, kWritten) == marks(8, 8, 6, 4, 4), "and a texture with three dimensions, after a clear");

    // Views without a texture, and other orders of the colours.
    good = true;
    for (const auto& [kind, shader] : {std::pair{D3D12_SRV_DIMENSION_TEXTURE2DARRAY, "see_layers_cs"}, {D3D12_SRV_DIMENSION_TEXTURE3D, "see_volume_cs"}, {D3D12_SRV_DIMENSION_TEXTURECUBE, "see_cube_cs"}}) {
        desc = t.ViewDesc(kColor, kind);
        if (kind == D3D12_SRV_DIMENSION_TEXTURE2DARRAY) desc.Texture2DArray = {0, 1, 0, 1, 0, 0};
        else if (kind == D3D12_SRV_DIMENSION_TEXTURE3D) desc.Texture3D.MipLevels = 1;
        else desc.TextureCube.MipLevels = 1;
        for (const auto& s : t.Look(shader, nullptr, desc, {2, 2, 0, 1}, 4, {1, 1, 1})) good &= s[0] == 0 && s[1] == 0 && s[2] == 0;
    }
    Expect(good, "empty views of an array, a volume and a cube read as 0");
    const auto colors = t.Make(Texture(kColor, 1, 1, 1, 1));
    t.Put(colors.Get(), 0, {51, 102, 153, 204});
    desc = t.ViewDesc(kColor, D3D12_SRV_DIMENSION_TEXTURE2D);
    desc.Texture2D.MipLevels = 1;
    desc.Shader4ComponentMapping = D3D12_ENCODE_SHADER_4_COMPONENT_MAPPING(2, 5, 0, 4);
    const auto turned = Basics::Floats(t.Look("see_float_cs", colors.Get(), desc, {1, 1, 0}, 1, {1, 1, 1})[0]);
    Expect(std::abs(turned[0] - 0.6f) < 1e-6f && turned[1] == 1 && std::abs(turned[2] - 0.2f) < 1e-6f && turned[3] == 0, "a view with another order of the colours");

    // A view that keeps shaders away from large levels, as games do while those are still loading. The picture is larger
    // than the texture, so the GPU would take the largest level.
    const auto target = t.Make(Texture(kColor, 64, 64, 1, 1, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET), kTargetState);
    t.device->CreateRenderTargetView(target.Get(), nullptr, t.Target(0));
    const auto stretch = t.Pipeline("rect_vs", "stretch_ps", {}, "that stretches a texture");
    uint32_t got[2] = {};
    for (const int clamped : {0, 1}) {
        desc = t.ViewDesc(kColor, D3D12_SRV_DIMENSION_TEXTURE2D);
        desc.Texture2D.MipLevels = 3;
        desc.Texture2D.ResourceMinLODClamp = static_cast<float>(clamped);
        t.lab.Read(t.views, many.Get(), desc);
        t.lab.Do([&] {
            t.lab.Transition(many.Get(), kRead, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            t.Start(stretch.Get(), 1, nullptr, 64, 64);
            t.list->SetGraphicsRootDescriptorTable(6, t.lab.samplers->GetGPUDescriptorHandleForHeapStart());
            t.Draw(0);
            t.lab.Transition(many.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, kRead);
        });
        got[clamped] = Pixel(t.Get(target.Get(), 0, kTargetState), 64, 10, 10) & 255;
    }
    Expect(got[0] == 0 && got[1] == 1, "a view with a smallest level");
}

// ---- Copies between textures ----

void TestCopies(Basics& t) {
    constexpr auto kColor = DXGI_FORMAT_R8G8B8A8_UNORM;
    const auto from = t.Make(Texture(kColor, 32, 32, 3, 2), kTo);
    const auto to = t.Make(Texture(DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, 32, 32, 3, 2), kTo);
    for (UINT i = 0; i < 6; ++i) t.Put(from.Get(), i, Marks(32 >> i % 2, 32 >> i % 2, 100 + i), kTo);
    t.lab.Do([&] {
        t.lab.Transition(from.Get(), kTo, kFrom);
        t.list->CopyResource(to.Get(), from.Get());
        t.lab.Transition(from.Get(), kFrom, kTo);
    });
    bool good = true;
    for (UINT i = 0; i < 6; ++i) good &= t.Get(to.Get(), i, kTo) == Marks(32 >> i % 2, 32 >> i % 2, 100 + i);
    Expect(good, "all layers and levels go into another texture, also into one with the curve of sRGB");
    const D3D12_BOX box = {4, 8, 0, 12, 20, 1};
    const auto target = Basics::Part(to.Get(), 5), source = Basics::Part(from.Get(), 2);  // layer 2 level 1, and layer 1 level 0
    t.lab.Do([&] {
        t.lab.Transition(from.Get(), kTo, kFrom);
        t.list->CopyTextureRegion(&target, 3, 2, 0, &source, &box);
        t.lab.Transition(from.Get(), kFrom, kTo);
    });
    const Bytes got = t.Get(to.Get(), 5, kTo), old = Marks(16, 16, 105), picture = Marks(32, 32, 102);
    good = true;
    for (UINT y = 0; y < 16; ++y)
        for (UINT x = 0; x < 16; ++x) {
            const bool inside = x >= 3 && x < 11 && y >= 2 && y < 14;
            good &= Pixel(got, 16, x, y) == (inside ? Pixel(picture, 32, x + 1, y + 6) : Pixel(old, 16, x, y));
        }
    Expect(good, "a rectangle goes to another place in another level and layer");

    auto deep = Texture(kColor, 8, 8, 8);
    deep.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE3D;
    const auto a = t.Make(deep, kTo), b = t.Make(deep, kTo);
    t.Put(a.Get(), 0, Marks(8, 8, 1, 8), kTo);
    t.Put(b.Get(), 0, Marks(8, 8, 2, 8), kTo);
    const D3D12_BOX inner = {2, 2, 1, 6, 6, 4};
    const auto into = Basics::Part(b.Get(), 0), out = Basics::Part(a.Get(), 0);
    t.lab.Do([&] {
        t.lab.Transition(a.Get(), kTo, kFrom);
        t.list->CopyTextureRegion(&into, 0, 1, 5, &out, &inner);
        t.lab.Transition(a.Get(), kFrom, kTo);
    });
    const Bytes volume = t.Get(b.Get(), 0, kTo), first = Marks(8, 8, 1, 8), second = Marks(8, 8, 2, 8);
    good = true;
    for (UINT z = 0; z < 8; ++z)
        for (UINT y = 0; y < 8; ++y)
            for (UINT x = 0; x < 8; ++x) {
                const bool inside = x < 4 && y >= 1 && y < 5 && z >= 5;
                good &= Pixel(volume, 8, x, z * 8 + y) == (inside ? Pixel(first, 8, x + 2, (z - 4) * 8 + y + 1) : Pixel(second, 8, x, z * 8 + y));
            }
    Expect(good, "and a block of a texture with three dimensions");

    const auto small = t.Make(Texture(DXGI_FORMAT_BC1_UNORM, 16, 16), kTo), copy = t.Make(Texture(DXGI_FORMAT_BC1_UNORM, 16, 16), kTo);
    Bytes blocks(128), empty(128);
    for (size_t i = 0; i < 128; ++i) blocks[i] = static_cast<uint8_t>(i);
    t.Put(small.Get(), 0, blocks, kTo);
    t.Put(copy.Get(), 0, empty, kTo);
    const D3D12_BOX middle = {4, 4, 0, 12, 8, 1};
    const auto blocks_to = Basics::Part(copy.Get(), 0), blocks_from = Basics::Part(small.Get(), 0);
    t.lab.Do([&] {
        t.lab.Transition(small.Get(), kTo, kFrom);
        t.list->CopyTextureRegion(&blocks_to, 8, 12, 0, &blocks_from, &middle);
        t.lab.Transition(small.Get(), kFrom, kTo);
    });
    Bytes want = empty;
    std::copy_n(blocks.begin() + 5 * 8, 16, want.begin() + 14 * 8);
    Expect(t.Get(copy.Get(), 0, kTo) == want, "and blocks of a compressed one");
}

// ---- Several targets ----

void TestManyTargets(Basics& t) {
    constexpr DXGI_FORMAT kFormats[8] = {DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R32G32B32A32_UINT, DXGI_FORMAT_R16G16_SINT, DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_R11G11B10_FLOAT, DXGI_FORMAT_R32_FLOAT, DXGI_FORMAT_B8G8R8A8_UNORM};
    ComPtr<ID3D12Resource> targets[8];
    for (UINT i = 0; i < 8; ++i) {
        targets[i] = t.Make(Texture(kFormats[i], kWidth, kHeight, 1, 1, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET), kTargetState);
        t.device->CreateRenderTargetView(targets[i].Get(), nullptr, t.Target(i));
    }
    const auto all = [&](auto& d) {
        d.NumRenderTargets = 8;
        std::copy_n(kFormats, 8, d.RTVFormats);
        for (auto& target : d.BlendState.RenderTarget) target.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    };
    const auto pipeline = t.Pipeline("rect_vs", "eight_ps", all, "for eight targets");
    const auto separate = t.Pipeline("rect_vs", "eight_ps", [&](auto& d) {
        all(d);
        d.BlendState.IndependentBlendEnable = TRUE;
        d.BlendState.RenderTarget[3] = {TRUE, FALSE, D3D12_BLEND_ONE, D3D12_BLEND_ONE, D3D12_BLEND_OP_ADD, D3D12_BLEND_ONE, D3D12_BLEND_ONE, D3D12_BLEND_OP_ADD, D3D12_LOGIC_OP_NOOP, D3D12_COLOR_WRITE_ENABLE_ALL};
        d.BlendState.RenderTarget[7].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_GREEN;
        d.BlendState.RenderTarget[0].RenderTargetWriteMask = 0;
    }, "with a rule for each target");
    const float black[4] = {}, background[4] = {0.2f, 0, 0, 0};
    t.lab.Do([&] {
        for (UINT i = 0; i < 8; ++i) t.list->ClearRenderTargetView(t.Target(i), i == 3 ? background : black, 0, nullptr);
        t.Start(pipeline.Get(), 8, nullptr, kWidth, kHeight, Rgba(11, 22, 33));
        t.Draw(21);
        t.list->SetPipelineState(separate.Get());
        t.Draw(40);
    });
    const auto seen = [&](UINT i, UINT square, const char* shader = "see_float_cs") { return t.LookFlat(targets[i].Get(), kFormats[i], kWidth, 120, 0, kTargetState, shader)[(square / 16 * 20 + 9) * kWidth + square % 16 * 20 + 9]; };
    const auto close = [&](UINT i, UINT square, std::array<float, 4> want) {
        const auto got = Basics::Floats(seen(i, square));
        for (size_t c = 0; c < 4; ++c)
            if (std::abs(got[c] - want[c]) > 0.004f) {
                printf("  target %u, square %u: %g %g %g %g\n", i, square, static_cast<double>(got[0]), static_cast<double>(got[1]), static_cast<double>(got[2]), static_cast<double>(got[3]));
                return false;
            }
        return true;
    };
    const float id = 21 / 256.0f;
    Expect(close(0, 21, {11 / 255.0f, 22 / 255.0f, 33 / 255.0f, 1}) && seen(1, 21, "see_uint_cs") == std::array<uint32_t, 4>{1021, 2, 3, 4} && seen(2, 21, "see_int_cs") == std::array<uint32_t, 4>{static_cast<uint32_t>(-26), static_cast<uint32_t>(-6), 0, 1} &&
               close(3, 21, {0.125f, id, 0.5f, 1}) && close(4, 21, {0.25f, id, 0.5f, 1}) && close(5, 21, {0.375f, id, 0.5f, 1}) && close(6, 21, {0.5f, 0, 0, 1}) && close(7, 21, {0.625f, id, 0.5f, 1}), "one draw into eight targets with six formats");
    Expect(close(0, 40, {0, 0, 0, 0}) && close(3, 40, {0.325f, 40 / 256.0f, 0.5f, 1}) && close(4, 40, {0.25f, 40 / 256.0f, 0.5f, 1}) && close(7, 40, {0, 40 / 256.0f, 0, 0}), "each target has its own way of mixing and its own mask");
    Expect(close(3, 0, {0.2f, 0, 0, 0}) && close(5, 0, {0, 0, 0, 1}), "and its own clear");

    // Two places are left out, and the handles do not follow each other.
    const auto swapped = t.Pipeline("rect_vs", "eight_ps", [&](auto& d) {
        all(d);
        std::fill(std::begin(d.RTVFormats), std::end(d.RTVFormats), DXGI_FORMAT_UNKNOWN);
        d.NumRenderTargets = 4;
        d.RTVFormats[0] = kFormats[7];
        d.RTVFormats[3] = kFormats[0];
    }, "for two targets far apart");
    t.lab.Do([&] {
        t.Start(swapped.Get(), 0, nullptr, kWidth, kHeight, Rgba(200, 100, 50));
        const D3D12_CPU_DESCRIPTOR_HANDLE apart[4] = {t.Target(7), t.Target(1), t.Target(2), t.Target(0)};
        t.list->OMSetRenderTargets(4, apart, FALSE, nullptr);
        t.Draw(60);
    });
    Expect(close(7, 60, {200 / 255.0f, 100 / 255.0f, 50 / 255.0f, 1}) && close(0, 60, {0.125f, 60 / 256.0f, 0.5f, 1}) && seen(1, 60, "see_uint_cs") == std::array<uint32_t, 4>{0, 0, 0, 0}, "targets that are left out stay as they are");

    // Rectangles of a clear, for colours, whole numbers and depth.
    const D3D12_RECT parts[2] = {{10, 5, 30, 25}, {300, 100, 1000, 120}};
    const float white[4] = {1, 1, 1, 1}, seven[4] = {7, 8, 9, 10};
    t.lab.Do([&] {
        t.list->ClearRenderTargetView(t.Target(0), black, 0, nullptr);
        t.list->ClearRenderTargetView(t.Target(0), white, 2, parts);
        t.list->ClearRenderTargetView(t.Target(1), seven, 1, parts);
    });
    const auto colors = t.LookFlat(targets[0].Get(), kFormats[0], kWidth, 120, 0, kTargetState), wholes = t.LookFlat(targets[1].Get(), kFormats[1], kWidth, 120, 0, kTargetState, "see_uint_cs");
    size_t lit = 0, sevens = 0;
    for (const auto& s : colors) lit += Basics::Floats(s) == std::array{1.0f, 1.0f, 1.0f, 1.0f};
    for (const auto& s : wholes) sevens += s == std::array<uint32_t, 4>{7, 8, 9, 10};
    Expect(lit == 400 + 400 && Basics::Floats(colors[5 * kWidth + 10])[0] == 1 && Basics::Floats(colors[4 * kWidth + 10])[0] == 0 && sevens == 400, "a clear of only some rectangles");
}

// Draws and clears into one level or layer of a texture, and into several layers at once.
void TestTargetParts(Basics& t) {
    constexpr auto kColor = DXGI_FORMAT_R8G8B8A8_UNORM;
    const auto flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    const auto many = t.Make(Texture(kColor, 80, 80, 8, 2, flags), kTargetState);
    const auto pipeline = t.Pipeline("rect_vs", "packed_ps", {}, "for one target");
    D3D12_RENDER_TARGET_VIEW_DESC view = {};
    view.Format = kColor;
    view.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2DARRAY;
    view.Texture2DArray = {0, 0, UINT_MAX, 0};
    t.device->CreateRenderTargetView(many.Get(), &view, t.Target(1));
    view.Texture2DArray = {1, 0, 8, 0};
    t.device->CreateRenderTargetView(many.Get(), &view, t.Target(2));
    view.Texture2DArray = {1, 3, 1, 0};
    t.device->CreateRenderTargetView(many.Get(), &view, t.Target(0));
    const float first[4] = {0.2f, 0, 0, 1}, second[4] = {0, 0.4f, 0, 1};
    t.lab.Do([&] {
        t.list->ClearRenderTargetView(t.Target(1), first, 0, nullptr);
        t.list->ClearRenderTargetView(t.Target(2), second, 0, nullptr);
        t.Start(pipeline.Get(), 1, nullptr, 40, 40, Rgba(1, 2, 3));
        t.Draw(17);
    });
    bool good = true;
    for (UINT layer = 0; layer < 8; ++layer) {
        const Bytes large = t.Get(many.Get(), layer * 2, kTargetState), small = t.Get(many.Get(), layer * 2 + 1, kTargetState);
        good &= Pixel(large, 80, 0, 0) == Rgba(51, 0, 0) && Pixel(large, 80, 79, 79) == Rgba(51, 0, 0) && Pixel(small, 40, 10, 10) == Rgba(0, 102, 0) && Pixel(small, 40, 30, 30) == (layer == 3 ? Rgba(1, 2, 3) : Rgba(0, 102, 0));
    }
    Expect(good, "a clear of all layers, and a draw into one layer of a smaller level");

    // Clears of several layers and of a single one among them, in both orders.
    const float third[4] = {0, 0, 0.6f, 1};
    view.Texture2DArray = {1, 2, UINT_MAX, 0};
    t.device->CreateRenderTargetView(many.Get(), &view, t.Target(3));
    t.lab.Do([&] {
        t.list->ClearRenderTargetView(t.Target(3), first, 0, nullptr);
        t.list->ClearRenderTargetView(t.Target(0), third, 0, nullptr);
    });
    const uint32_t fourth = Pixel(t.Get(many.Get(), 3 * 2 + 1, kTargetState), 40, 5, 5), fifth = Pixel(t.Get(many.Get(), 4 * 2 + 1, kTargetState), 40, 5, 5);
    t.lab.Do([&] {
        t.list->ClearRenderTargetView(t.Target(0), third, 0, nullptr);
        t.list->ClearRenderTargetView(t.Target(3), second, 0, nullptr);
    });
    Expect(fourth == Rgba(0, 0, 153) && fifth == Rgba(51, 0, 0) && Pixel(t.Get(many.Get(), 3 * 2 + 1, kTargetState), 40, 5, 5) == Rgba(0, 102, 0), "of two clears of the same pixels, the later one wins");

    // The shader sends each triangle into six layers, starting at the first one of the view.
    view.Texture2DArray = {0, 1, 6, 0};
    t.device->CreateRenderTargetView(many.Get(), &view, t.Target(0));
    const Bytes geometry = Load("compute.spread_gs.dxil");
    const auto spread = t.Pipeline("rect_vs", "spread_ps", [&](auto& d) { d.GS = {geometry.data(), geometry.size()}; }, "that chooses the layer");
    t.lab.Do([&] {
        t.Start(spread.Get(), 1, nullptr, 80, 80);
        t.Draw(18);
    });
    good = true;
    for (UINT layer = 0; layer < 8; ++layer) {
        const uint32_t got = Pixel(t.Get(many.Get(), layer * 2, kTargetState), 80, 50, 30);
        good &= got == (layer >= 1 && layer <= 6 ? Rgba(layer * 40, 18, 7) : Rgba(51, 0, 0));
    }
    Expect(good, "a shader draws into six layers at once, as for the shadows of a lamp");

    auto deep = Texture(kColor, 80, 80, 8, 1, flags);
    deep.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE3D;
    const auto volume = t.Make(deep, kTargetState);
    view.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE3D;
    view.Texture3D = {0, 0, UINT_MAX};
    t.device->CreateRenderTargetView(volume.Get(), &view, t.Target(1));
    view.Texture3D = {0, 5, 1};
    t.device->CreateRenderTargetView(volume.Get(), &view, t.Target(0));
    t.lab.Do([&] {
        t.list->ClearRenderTargetView(t.Target(1), second, 0, nullptr);
        t.Start(pipeline.Get(), 1, nullptr, 80, 80, Rgba(9, 8, 7));
        t.Draw(0);
    });
    const Bytes all = t.Get(volume.Get(), 0, kTargetState);
    Expect(Pixel(all, 80, 5, 5 * 80 + 5) == Rgba(9, 8, 7) && Pixel(all, 80, 5, 4 * 80 + 5) == Rgba(0, 102, 0) && Pixel(all, 80, 25, 5 * 80 + 5) == Rgba(0, 102, 0) && Pixel(all, 80, 5, 7 * 80 + 5) == Rgba(0, 102, 0), "and into one step of a texture with three dimensions");
}

// ---- Stencil and depth ----

uint8_t Apply(D3D12_STENCIL_OP operation, uint8_t old, uint8_t number) {
    switch (operation) {
    case D3D12_STENCIL_OP_ZERO: return 0;
    case D3D12_STENCIL_OP_REPLACE: return number;
    case D3D12_STENCIL_OP_INCR_SAT: return old == 255 ? 255 : static_cast<uint8_t>(old + 1);
    case D3D12_STENCIL_OP_DECR_SAT: return old == 0 ? 0 : static_cast<uint8_t>(old - 1);
    case D3D12_STENCIL_OP_INVERT: return static_cast<uint8_t>(~old);
    case D3D12_STENCIL_OP_INCR: return static_cast<uint8_t>(old + 1);
    case D3D12_STENCIL_OP_DECR: return static_cast<uint8_t>(old - 1);
    default: return old;
    }
}
template <typename T>
bool Holds(D3D12_COMPARISON_FUNC function, T a, T b) {
    switch (function) {
    case D3D12_COMPARISON_FUNC_LESS: return a < b;
    case D3D12_COMPARISON_FUNC_EQUAL: return a == b;
    case D3D12_COMPARISON_FUNC_LESS_EQUAL: return a <= b;
    case D3D12_COMPARISON_FUNC_GREATER: return a > b;
    case D3D12_COMPARISON_FUNC_NOT_EQUAL: return a != b;
    case D3D12_COMPARISON_FUNC_GREATER_EQUAL: return a >= b;
    case D3D12_COMPARISON_FUNC_ALWAYS: return true;
    default: return false;
    }
}

void TestStencil(Basics& t, DXGI_FORMAT made, DXGI_FORMAT draw, DXGI_FORMAT read, DXGI_FORMAT read_stencil, const std::string& name) {
    const auto buffer = t.Make(Texture(made, kWidth, kHeight, 1, 1, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL), kDepthState);
    D3D12_DEPTH_STENCIL_VIEW_DESC view = {};
    view.Format = draw;
    view.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
    t.device->CreateDepthStencilView(buffer.Get(), &view, t.Depth());
    const auto depth_view = t.Depth();
    const auto pipeline = [&](const std::function<void(D3D12_DEPTH_STENCIL_DESC&)>& change) {
        return t.Pipeline("rect_vs", "", [&](auto& d) {
            d.NumRenderTargets = 0;
            d.RTVFormats[0] = DXGI_FORMAT_UNKNOWN;
            d.DSVFormat = draw;
            constexpr D3D12_DEPTH_STENCILOP_DESC kKeep = {D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_KEEP, D3D12_COMPARISON_FUNC_ALWAYS};
            d.DepthStencilState = {TRUE, D3D12_DEPTH_WRITE_MASK_ALL, D3D12_COMPARISON_FUNC_LESS_EQUAL, TRUE, 0xff, 0xff, kKeep, kKeep};
            change(d.DepthStencilState);
        }, "with a stencil test");
    };
    std::vector<uint8_t> want(160, 0x5a);
    std::vector<float> depth(160, 0.75f);
    const auto stencils = [&] {
        auto desc = t.ViewDesc(read_stencil, D3D12_SRV_DIMENSION_TEXTURE2D);
        desc.Texture2D = {0, 1, 1, 0};
        std::vector<uint8_t> got(160);
        const auto seen = t.Look("see_uint_cs", buffer.Get(), desc, {kWidth, 120, 0}, kWidth * 120, {40, 15, 1}, kDepthState);
        for (UINT i = 0; i < 96; ++i) got[i] = static_cast<uint8_t>(seen[(i / 16 * 20 + 10) * kWidth + i % 16 * 20 + 10][1]);  // in green, as Direct3D says
        std::copy(want.begin() + 96, want.end(), got.begin() + 96);  // the rest does not fit into the buffer, and nothing is there
        return got;
    };

    // Prepare: each square gets a number of its own. Then the eight things that a test can do, in three cases each.
    const auto set = pipeline([](auto& s) { s.DepthEnable = FALSE; s.FrontFace.StencilPassOp = s.BackFace.StencilPassOp = D3D12_STENCIL_OP_REPLACE; });
    ComPtr<ID3D12PipelineState> doing[8];
    for (int i = 0; i < 8; ++i)
        doing[i] = pipeline([&](auto& s) {
            const auto operation = static_cast<D3D12_STENCIL_OP>(i + 1);
            s.StencilWriteMask = 0x7f;
            s.StencilReadMask = 0x0f;
            s.FrontFace = s.BackFace = {operation, operation, operation, D3D12_COMPARISON_FUNC_LESS_EQUAL};
            if (i % 3 == 1) s.FrontFace.StencilFailOp = s.BackFace.StencilFailOp = D3D12_STENCIL_OP_KEEP;
            if (i % 3 == 2) s.FrontFace.StencilDepthFailOp = s.BackFace.StencilDepthFailOp = D3D12_STENCIL_OP_ZERO;
        });
    ComPtr<ID3D12PipelineState> comparing[8];
    for (int i = 0; i < 8; ++i)
        comparing[i] = pipeline([&](auto& s) { s.DepthEnable = FALSE; s.FrontFace = s.BackFace = {D3D12_STENCIL_OP_INVERT, D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_KEEP, static_cast<D3D12_COMPARISON_FUNC>(i + 1)}; });
    const Numbers noise = Noise(160, 17);
    t.lab.Do([&] {
        t.list->ClearDepthStencilView(depth_view, D3D12_CLEAR_FLAG_DEPTH, 0.75f, 0, 0, nullptr);
        t.list->ClearDepthStencilView(depth_view, D3D12_CLEAR_FLAG_STENCIL, 0, 0x5a, 0, nullptr);
        t.Start(set.Get(), 0, &depth_view);
        for (uint32_t i = 0; i < 72; ++i) {
            want[i] = i < 48 && i % 6 == 0 ? 255 : i < 48 && i % 6 == 1 ? 0 : static_cast<uint8_t>(noise[i]);
            t.list->OMSetStencilRef(want[i]);
            t.Draw(i);
        }
        constexpr uint8_t kNumber = 0x65;
        t.list->OMSetStencilRef(kNumber);
        for (uint32_t i = 0; i < 48; ++i) {
            const auto operation = static_cast<D3D12_STENCIL_OP>(i / 6 + 1);
            const bool deeper = i % 2, passes = (kNumber & 15) <= (want[i] & 15);
            t.list->SetPipelineState(doing[i / 6].Get());
            t.Draw(i, deeper ? 0.9f : 0.25f);
            const auto what = !passes ? (i / 6 % 3 == 1 ? D3D12_STENCIL_OP_KEEP : operation) : deeper ? (i / 6 % 3 == 2 ? D3D12_STENCIL_OP_ZERO : operation) : operation;
            want[i] = static_cast<uint8_t>((want[i] & 0x80) | (Apply(what, want[i], kNumber) & 0x7f));
            if (passes && !deeper) depth[i] = 0.25f;
        }
        for (uint32_t i = 48; i < 72; ++i) {  // less, equal and greater, with all eight comparisons
            const auto number = static_cast<uint8_t>(want[i] + (i % 3) - 1);
            t.list->OMSetStencilRef(number);
            t.list->SetPipelineState(comparing[(i - 48) / 3].Get());
            t.Draw(i);
            if (!Holds(static_cast<D3D12_COMPARISON_FUNC>((i - 48) / 3 + 1), number, want[i])) want[i] = static_cast<uint8_t>(~want[i]);
        }
    });
    ExpectSame(stencils(), want, name + ": eight ways to change the stencil number, eight comparisons, and masks");
    const auto seen = t.LookFlat(buffer.Get(), read, kWidth, 120, 0, kDepthState);
    std::vector<float> got = depth;
    for (UINT i = 0; i < 96; ++i) got[i] = Basics::Floats(seen[(i / 16 * 20 + 10) * kWidth + i % 16 * 20 + 10])[0];
    ExpectSame(got, depth, name + ": the depth changes only where both tests pass");
    const Bytes plane = t.Get(buffer.Get(), 1, kDepthState);
    bool good = plane.size() == kWidth * kHeight;
    for (UINT i = 0; good && i < 160; ++i) good &= plane[(i / 16 * 20 + 10) * kWidth + i % 16 * 20 + 10] == want[i];
    Expect(good, name + ": the stencil numbers can be copied out");

    // Front and back sides with their own rule and number, and clears of only one part.
    const auto sides = pipeline([](auto& s) { s.DepthEnable = FALSE; s.FrontFace.StencilPassOp = D3D12_STENCIL_OP_REPLACE; s.BackFace.StencilPassOp = D3D12_STENCIL_OP_INCR; });
    auto mirrored = t.places;
    for (size_t i = 0; i < 80; ++i) std::swap(mirrored[i].left, mirrored[i].right);  // the other way round, so seen from the back
    const auto other = t.lab.Buffer(mirrored);
    const D3D12_RECT part = {0, 0, 40, 20};
    t.lab.Do([&] {
        t.list->ClearDepthStencilView(depth_view, D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL, 0.5f, 9, 0, nullptr);
        t.Start(sides.Get(), 0, &depth_view);
        t.list->SetGraphicsRootShaderResourceView(4, other->GetGPUVirtualAddress());
        t.list->OMSetStencilRef(77);
        t.Draw(5);
        t.Draw(85);
        t.list->ClearDepthStencilView(depth_view, D3D12_CLEAR_FLAG_STENCIL, 0, 33, 1, &part);
    });
    want.assign(160, 9);
    want[5] = 10, want[85] = 77, want[0] = want[1] = 33;
    ExpectSame(stencils(), want, name + ": both sides of a triangle, and a clear of a part");
    const auto after = t.LookFlat(buffer.Get(), read, kWidth, 20, 0, kDepthState);
    Expect(Basics::Floats(after[0]) == std::array{0.5f, 0.0f, 0.0f, 1.0f}, name + ": a clear of the stencil numbers leaves the depth");
    // The same for the whole buffer, in both directions.
    t.lab.Do([&] { t.list->ClearDepthStencilView(depth_view, D3D12_CLEAR_FLAG_STENCIL, 0, 44, 0, nullptr); });
    const float kept = Basics::Floats(t.LookFlat(buffer.Get(), read, kWidth, 20, 0, kDepthState)[0])[0];
    t.lab.Do([&] { t.list->ClearDepthStencilView(depth_view, D3D12_CLEAR_FLAG_DEPTH, 0.25f, 99, 0, nullptr); });
    want.assign(160, 44);
    Expect(kept == 0.5f && stencils() == want && Basics::Floats(t.LookFlat(buffer.Get(), read, kWidth, 20, 0, kDepthState)[0])[0] == 0.25f, name + ": each part can be cleared alone");
}

void TestDepthBias(Basics& t) {
    std::string wrong;
    for (const auto& [made, draw, read, step] : {std::tuple{DXGI_FORMAT_R32_TYPELESS, DXGI_FORMAT_D32_FLOAT, DXGI_FORMAT_R32_FLOAT, std::ldexp(1.0f, -24)},  // at a depth of 0.5 to 1
                                                 std::tuple{DXGI_FORMAT_R16_TYPELESS, DXGI_FORMAT_D16_UNORM, DXGI_FORMAT_R16_UNORM, std::ldexp(1.0f, -16)},
                                                 std::tuple{DXGI_FORMAT_R24G8_TYPELESS, DXGI_FORMAT_D24_UNORM_S8_UINT, DXGI_FORMAT_R24_UNORM_X8_TYPELESS, std::ldexp(1.0f, -24)}}) {
        const auto buffer = t.Make(Texture(made, kWidth, kHeight, 1, 1, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL), kDepthState);
        D3D12_DEPTH_STENCIL_VIEW_DESC view = {};
        view.Format = draw;
        view.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
        t.device->CreateDepthStencilView(buffer.Get(), &view, t.Depth());
        const auto depth_view = t.Depth();
        const auto pipeline = [&, draw = draw](INT bias, float clamp) {
            return t.Pipeline("rect_vs", "", [&](auto& d) {
                d.NumRenderTargets = 0;
                d.RTVFormats[0] = DXGI_FORMAT_UNKNOWN;
                d.DSVFormat = draw;
                d.DepthStencilState.DepthEnable = TRUE;
                d.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
                d.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
                d.RasterizerState.DepthBias = bias;
                d.RasterizerState.DepthBiasClamp = clamp;
            }, "with depth bias");
        };
        const int many = draw == DXGI_FORMAT_D16_UNORM ? 100 : 100000;
        const auto more = pipeline(many, 0), less = pipeline(-many, 0), clamped = pipeline(many * 40, 0.01f), none = pipeline(0, 0);
        t.lab.Do([&] {
            t.list->ClearDepthStencilView(depth_view, D3D12_CLEAR_FLAG_DEPTH, 1, 0, 0, nullptr);
            t.Start(more.Get(), 0, &depth_view);
            t.Draw(0, 0.625f);
            t.list->SetPipelineState(less.Get());
            t.Draw(1, 0.625f);
            t.list->SetPipelineState(clamped.Get());
            t.Draw(2, 0.625f);
            t.list->SetPipelineState(none.Get());
            t.Draw(3, 0.625f);
        });
        const auto seen = t.LookFlat(buffer.Get(), read, kWidth, 20, 0, kDepthState);
        const float move = static_cast<float>(many) * step, want[4] = {0.625f + move, 0.625f - move, 0.635f, 0.625f};
        for (UINT i = 0; i < 4; ++i) {
            const float got = Basics::Floats(seen[10 * kWidth + i * 20 + 10])[0];
            if (std::abs(got - want[i]) > (draw == DXGI_FORMAT_D16_UNORM ? 3.1e-5f : 2e-7f)) wrong += " format " + to_string(draw) + " square " + to_string(i) + ": " + to_string(got) + " and not " + to_string(want[i]);
        }
    }
    Expect(wrong.empty(), "depth bias moves the depth by the right amount, and has a limit" + wrong);
}

void TestShadows(Basics& t) {
    std::string wrong;
    for (const auto& [made, draw, read] : {std::tuple{DXGI_FORMAT_R32_TYPELESS, DXGI_FORMAT_D32_FLOAT, DXGI_FORMAT_R32_FLOAT}, std::tuple{DXGI_FORMAT_R24G8_TYPELESS, DXGI_FORMAT_D24_UNORM_S8_UINT, DXGI_FORMAT_R24_UNORM_X8_TYPELESS}}) {
        const auto buffer = t.Make(Texture(made, kWidth, kHeight, 1, 1, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL), kDepthState);
        D3D12_DEPTH_STENCIL_VIEW_DESC view = {};
        view.Format = draw;
        view.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
        t.device->CreateDepthStencilView(buffer.Get(), &view, t.Depth());
        const auto depth_view = t.Depth();
        const auto pipeline = t.Pipeline("rect_vs", "", [&, draw = draw](auto& d) {
            d.NumRenderTargets = 0;
            d.RTVFormats[0] = DXGI_FORMAT_UNKNOWN;
            d.DSVFormat = draw;
            d.DepthStencilState.DepthEnable = TRUE;
            d.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
            d.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
        }, "for a shadow map");
        t.lab.Do([&] {
            t.list->ClearDepthStencilView(depth_view, D3D12_CLEAR_FLAG_DEPTH, 1, 0, 0, nullptr);
            t.Start(pipeline.Get(), 0, &depth_view);
            for (uint32_t i = 0; i < 8; ++i) t.Draw(i, static_cast<float>(i) / 8);
        });
        for (int f = 1; f <= 8; ++f) {
            const auto function = static_cast<D3D12_COMPARISON_FUNC>(f);
            D3D12_SAMPLER_DESC sampler = {};
            sampler.Filter = D3D12_FILTER_COMPARISON_MIN_MAG_MIP_LINEAR;
            sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            sampler.ComparisonFunc = function;
            sampler.MaxLOD = D3D12_FLOAT32_MAX;
            t.device->CreateSampler(&sampler, t.lab.samplers->GetCPUDescriptorHandleForHeapStart());
            auto desc = t.ViewDesc(read, D3D12_SRV_DIMENSION_TEXTURE2D);
            desc.Texture2D.MipLevels = 1;
            const auto seen = t.Look("see_shadow_cs", buffer.Get(), desc, {0, 0, 0, 0, kWidth, kHeight}, 128, {1, 8, 1}, kDepthState);
            for (int square = 0; square < 8; ++square)
                for (int i = 0; i < 16; ++i)
                    if (Basics::Floats(seen[static_cast<size_t>(square * 16 + i)])[0] != (Holds(function, static_cast<float>(i) / 16, static_cast<float>(square) / 8) ? 1.0f : 0.0f) && wrong.size() < 200)
                        wrong += " function " + to_string(f) + ": " + to_string(i) + "/16 against " + to_string(square) + "/8";
        }
    }
    Expect(wrong.empty(), "shadow samplers compare in eight ways, with both kinds of depth buffers" + wrong);

    // The five ways to go on outside of a texture, with a row of 8 colours.
    const auto row = t.Make(Texture(DXGI_FORMAT_R8G8B8A8_UNORM, 8, 1));
    t.Put(row.Get(), 0, Marks(8, 1, 0));
    for (const auto mode : {D3D12_TEXTURE_ADDRESS_MODE_MIRROR_ONCE, D3D12_TEXTURE_ADDRESS_MODE_CLAMP}) {
        D3D12_SAMPLER_DESC sampler = {};
        sampler.Filter = D3D12_FILTER_MIN_MAG_MIP_POINT;
        sampler.AddressU = sampler.AddressV = sampler.AddressW = mode;
        sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
        sampler.MaxLOD = D3D12_FLOAT32_MAX;
        t.device->CreateSampler(&sampler, t.lab.samplers->GetCPUDescriptorHandleForHeapStart());
        auto desc = t.ViewDesc(DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_SRV_DIMENSION_TEXTURE2D);
        desc.Texture2D.MipLevels = 1;
        const auto seen = t.Look("see_smooth_cs", row.Get(), desc, {}, 16, {1, 1, 1});
        // The places are -0.5 to 1.375 in steps of an eighth. Look between two pixels' borders only: a place on a border could be either.
        const long at = std::lround(Basics::Floats(seen[0])[1] * 255), last = std::lround(Basics::Floats(seen[15])[1] * 255);
        Expect(mode == D3D12_TEXTURE_ADDRESS_MODE_CLAMP ? at == 0 && last == 7 : (at == 3 || at == 4) && last == 7, mode == D3D12_TEXTURE_ADDRESS_MODE_CLAMP ? "and a sampler that stops at the border" : "a sampler that mirrors a texture once");
    }
}

// ---- Several samples for each pixel ----

void TestSamples(Basics& t) {
    constexpr auto kColor = DXGI_FORMAT_R8G8B8A8_UNORM;
    for (const UINT samples : {2u, 4u}) {
        const std::string name = to_string(samples) + " samples";
        D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS levels = {kColor, samples, {}, 0};
        Need(t.device->CheckFeatureSupport(D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS, &levels, sizeof levels), "CheckFeatureSupport");
        // With 4 samples, the textures have no type, and only their views say what they are. Unity makes its targets like that.
        const auto stored = samples == 4 ? DXGI_FORMAT_R8G8B8A8_TYPELESS : kColor;
        const auto can = [&](DXGI_FORMAT format) {
            D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS some = {format, samples, {}, 0};
            return SUCCEEDED(t.device->CheckFeatureSupport(D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS, &some, sizeof some)) && some.NumQualityLevels;
        };
        Expect(can(DXGI_FORMAT_R8G8B8A8_TYPELESS) && can(DXGI_FORMAT_R16G16B16A16_TYPELESS) && can(DXGI_FORMAT_R32_TYPELESS) && can(DXGI_FORMAT_R32G8X24_TYPELESS) && !can(DXGI_FORMAT_BC1_TYPELESS), name + ": also for textures without a type");
        auto desc = Texture(stored, 40, 40, 2, 1, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
        desc.SampleDesc.Count = samples;
        const auto target = t.Make(desc, kTargetState);
        const auto flat = t.Make(Texture(stored, 40, 40, 2, 1, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET), D3D12_RESOURCE_STATE_RESOLVE_DEST);
        desc.Format = DXGI_FORMAT_D32_FLOAT;
        desc.DepthOrArraySize = 1;
        desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
        const auto depth = t.Make(desc, kDepthState);
        t.device->CreateDepthStencilView(depth.Get(), nullptr, t.Depth());
        D3D12_RENDER_TARGET_VIEW_DESC view = {};
        view.Format = kColor;
        view.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2DMSARRAY;
        view.Texture2DMSArray = {1, 1};
        t.device->CreateRenderTargetView(target.Get(), &view, t.Target(0));
        const auto make = [&](BOOL coverage) {
            return t.Pipeline("rect_vs", "packed_ps", [&](auto& d) {
                d.SampleDesc.Count = samples;
                d.DSVFormat = DXGI_FORMAT_D32_FLOAT;
                d.DepthStencilState.DepthEnable = TRUE;
                d.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
                d.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS;
                d.RasterizerState.MultisampleEnable = TRUE;
                d.BlendState.AlphaToCoverageEnable = coverage;
            }, "for " + name);
        };
        const auto plain = make(FALSE), covering = make(TRUE);
        auto odd = t.places;
        odd[0] = {4.5f, 4, 12.5f, 12};   // its sides go through the middle of pixels
        odd[1] = {4.5f, 4, 30.5f, 12};   // behind the first one
        odd[2] = {0, 20, 40, 40};
        const auto rectangles = t.lab.Buffer(odd);
        const float black[4] = {0, 0, 0, 1};
        const auto depth_view = t.Depth();
        t.lab.Do([&] {
            t.list->ClearRenderTargetView(t.Target(0), black, 0, nullptr);
            t.list->ClearDepthStencilView(depth_view, D3D12_CLEAR_FLAG_DEPTH, 1, 0, 0, nullptr);
            t.Start(plain.Get(), 1, &depth_view, 40, 40, Rgba(200, 0, 0));
            t.list->SetGraphicsRootShaderResourceView(4, rectangles->GetGPUVirtualAddress());
            t.Draw(0, 0.25f);
            t.list->SetGraphicsRoot32BitConstant(0, Rgba(0, 100, 0), 6);
            t.Draw(1, 0.5f);
            t.list->SetPipelineState(covering.Get());
            t.list->SetGraphicsRoot32BitConstant(0, Rgba(200, 200, 200, 128), 6);
            t.Draw(2, 0.5f);
            t.lab.Transition(target.Get(), kTargetState, D3D12_RESOURCE_STATE_RESOLVE_SOURCE);
            t.list->ResolveSubresource(flat.Get(), 1, target.Get(), 1, kColor);
            t.lab.Transition(target.Get(), D3D12_RESOURCE_STATE_RESOLVE_SOURCE, kTargetState);
        });
        auto read = t.ViewDesc(kColor, D3D12_SRV_DIMENSION_TEXTURE2DMSARRAY);
        read.Texture2DMSArray = {0, 2};
        std::vector<Basics::Seen> parts;
        for (UINT s = 0; s < samples; ++s) parts.push_back(t.Look("see_sample_layers_cs", target.Get(), read, {40, 40, 0, 2, s}, 3200, {5, 5, 2}, kTargetState));
        const auto at = [&](UINT s, UINT x, UINT y) { return std::lround(Basics::Floats(parts[s][1600 + y * 40 + x])[0] * 255); };
        const auto green = [&](UINT s, UINT x, UINT y) { return std::lround(Basics::Floats(parts[s][1600 + y * 40 + x])[1] * 255); };
        UINT left = 0, inside = 0, right = 0, covered = 0;
        for (UINT s = 0; s < samples; ++s) {
            left += at(s, 4, 6) == 200;
            inside += at(s, 8, 6) == 200;
            right += at(s, 12, 6) == 200 && green(s, 12, 6) == 0;
            covered += at(s, 20, 30) == 200;
        }
        Expect(levels.NumQualityLevels >= 1 && left == samples / 2 && inside == samples && right == samples / 2, name + ": a side through the middle of a pixel covers half of them, " + to_string(left) + " and " + to_string(right));
        Expect(green(0, 12, 6) + green(samples - 1, 12, 6) == 100 && green(0, 20, 6) == 100, name + ": each has a depth of its own");
        Expect(covered == samples / 2, name + ": an alpha of one half covers half of them, " + to_string(covered));
        const Bytes merged = t.Get(flat.Get(), 1, D3D12_RESOURCE_STATE_RESOLVE_DEST);
        bool good = true;
        for (UINT y = 0; y < 40; ++y)
            for (UINT x = 0; x < 40; ++x)
                for (size_t c = 0; c < 3; ++c) {
                    float sum = 0;
                    for (UINT s = 0; s < samples; ++s) sum += Basics::Floats(parts[s][1600 + y * 40 + x])[c] * 255;
                    good &= std::abs(sum / static_cast<float>(samples) - static_cast<float>(merged[(y * 40 + x) * 4 + c])) <= 1.01f;
                }
        Expect(good, name + ": a resolve is the average of them, in every pixel");
        read = t.ViewDesc(kColor, D3D12_SRV_DIMENSION_TEXTURE2DMS);
        desc = Texture(kColor, 40, 40, 1, 1, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
        desc.SampleDesc.Count = samples;
        const auto single = t.Make(desc, kTargetState);
        t.device->CreateRenderTargetView(single.Get(), nullptr, t.Target(0));
        const float gray[4] = {0.4f, 0.4f, 0.4f, 1};
        const D3D12_RECT part = {0, 0, 10, 10};
        t.lab.Do([&] {
            t.list->ClearRenderTargetView(t.Target(0), gray, 0, nullptr);
            t.list->ClearRenderTargetView(t.Target(0), black, 1, &part);
        });
        const auto seen = t.Look("see_samples_cs", single.Get(), read, {40, 40, 0, samples}, 1600 * samples, {5, 5, samples}, kTargetState);
        Expect(Basics::Floats(seen[1600 * samples - 1])[0] == 0.4f && Basics::Floats(seen[1600 * (samples - 1)])[0] == 0, name + ": clears, also of a part");
    }
}

// ---- Vertex data ----

void TestVertexData(Basics& t) {
    const auto depth = t.Make(Texture(DXGI_FORMAT_D32_FLOAT, kWidth, kHeight, 1, 1, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL), kDepthState);
    t.device->CreateDepthStencilView(depth.Get(), nullptr, t.Depth());
    const auto depth_view = t.Depth();
    const auto notes = t.lab.Buffer(65536);
    const auto pipeline = [&](const char* shader, const D3D12_INPUT_ELEMENT_DESC& element, const char* name) {
        return t.Pipeline(shader, "", [&](auto& d) {
            d.NumRenderTargets = 0;
            d.RTVFormats[0] = DXGI_FORMAT_UNKNOWN;
            d.DSVFormat = DXGI_FORMAT_D32_FLOAT;
            d.DepthStencilState.DepthEnable = TRUE;
            d.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
            d.InputLayout = {&element, 1};
        }, name);
    };
    std::string wrong;
    auto plans = Plans();
    std::erase_if(plans, [](const Plan& plan) { return !plan.vertex; });
    for (const auto& [format, name, type] : {std::tuple{FORMAT(R32G32B32_FLOAT), 'f'}, std::tuple{FORMAT(R32G32B32_UINT), 'u'}, std::tuple{FORMAT(R32G32B32_SINT), 'i'}})  // these are only for vertices
        plans.push_back({format, DXGI_FORMAT_UNKNOWN, name, type, {32, 32, 32}});
    for (const Plan& plan : plans) {
        const UINT size = SizeOf(plan), stride = (size + 3) / 4 * 4;
        const Sample sample = MakeSample(plan, 30, 900 + static_cast<uint32_t>(plan.format));
        Bytes spread(30 * stride);
        for (UINT i = 0; i < 30; ++i) memcpy(spread.data() + i * stride, sample.bytes.data() + i * size, size);
        const auto buffer = t.lab.Buffer(spread);
        const D3D12_INPUT_ELEMENT_DESC element = {"VALUE", 0, plan.format, 2, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0};
        const auto with = pipeline(Kind(plan, "value_float_vs", "value_uint_vs", "value_int_vs"), element, plan.name);
        const D3D12_VERTEX_BUFFER_VIEW view = {buffer->GetGPUVirtualAddress(), static_cast<UINT>(spread.size()), stride};
        t.lab.Do([&] {
            t.Start(with.Get(), 0, &depth_view);
            t.list->SetGraphicsRootUnorderedAccessView(5, notes->GetGPUVirtualAddress());
            t.list->SetGraphicsRoot32BitConstant(0, 30, 0);
            t.list->IASetVertexBuffers(2, 1, &view);
            t.list->DrawInstanced(30, 1, 0, 0);
        });
        wrong += Compare(plan, t.lab.Get<std::array<uint32_t, 4>>(notes.Get(), 30), sample.seen);
    }
    Expect(wrong.empty(), "vertex shaders read values in " + to_string(plans.size()) + " formats" + wrong);

    // Other distances between the vertices. With 0 they all read the same value, which is how programs fill in what a mesh does
    // not have. A buffer also need not begin at a multiple of 4 bytes when its values are smaller.
    {
        const auto numbers = t.lab.Buffer([] { Bytes b(4096); for (size_t i = 0; i < b.size(); ++i) b[i] = static_cast<uint8_t>(i * 7 + i / 256); return b; }());
        const auto byte = [](UINT i) { return static_cast<uint32_t>(static_cast<uint8_t>(i * 7 + i / 256)); };
        const D3D12_INPUT_ELEMENT_DESC whole = {"VALUE", 0, DXGI_FORMAT_R8_UINT, 2, 1, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0};
        const auto with = pipeline("value_uint_vs", whole, "for other distances");
        std::string bad;
        for (const auto& [stride, start] : {std::pair{0u, 0u}, std::pair{0u, 5u}, std::pair{1u, 0u}, std::pair{3u, 0u}, std::pair{7u, 2u}, std::pair{12u, 1u}, std::pair{0u, 64u}}) {
            const D3D12_VERTEX_BUFFER_VIEW view = {numbers->GetGPUVirtualAddress() + start, stride ? 1024u : 16u, stride};
            t.lab.Do([&] {
                t.Start(with.Get(), 0, &depth_view);
                t.list->SetGraphicsRootUnorderedAccessView(5, notes->GetGPUVirtualAddress());
                t.list->SetGraphicsRoot32BitConstant(0, 30, 0);
                t.list->IASetVertexBuffers(2, 1, &view);
                t.list->DrawInstanced(30, 1, 0, 0);
            });
            const auto got = t.lab.Get<std::array<uint32_t, 4>>(notes.Get(), 30);
            for (UINT i = 0; i < 30; ++i)
                if (got[i][0] != byte(start + 1 + i * stride)) { bad += " stride " + to_string(stride) + " from " + to_string(start) + ": vertex " + to_string(i) + " reads " + to_string(got[i][0]) + " and not " + to_string(byte(start + 1 + i * stride)); break; }
        }
        Expect(bad.empty(), "vertex buffers with a distance of 0, or of any other number of bytes" + bad);
    }

    // A slot without a buffer: all vertices read zeros, also after another draw had one there. Whether a part that the format
    // does not have is 0 or 1 then, implementations do not agree.
    {
        const Numbers numbers = Noise(120, 77);
        const auto buffer = t.lab.Buffer(numbers);
        const D3D12_VERTEX_BUFFER_VIEW view = {buffer->GetGPUVirtualAddress(), 480, 16}, nothing = {};
        std::string bad;
        for (const DXGI_FORMAT format : {DXGI_FORMAT_R32G32B32A32_UINT, DXGI_FORMAT_R8_UINT}) {
            const D3D12_INPUT_ELEMENT_DESC element = {"VALUE", 0, format, 2, 2032, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0};
            const auto with = pipeline("value_uint_vs", element, "for a slot without a buffer");
            for (const int before : {0, 1, 2}) {  // nothing was there, or a buffer was taken away without or with a draw
                t.lab.Do([&] {
                    t.Start(with.Get(), 0, &depth_view);
                    t.list->SetGraphicsRootUnorderedAccessView(5, notes->GetGPUVirtualAddress());
                    t.list->SetGraphicsRoot32BitConstant(0, 30, 0);
                    if (before) t.list->IASetVertexBuffers(2, 1, &view);
                    if (before == 2) t.list->DrawInstanced(1, 1, 0, 0);
                    if (before) t.list->IASetVertexBuffers(2, 1, &nothing);
                    t.list->DrawInstanced(30, 1, 0, 0);
                });
                for (const auto& got : t.lab.Get<std::array<uint32_t, 4>>(notes.Get(), 30))
                    if (got[0] || got[1] || got[2] || got[3] > (format == DXGI_FORMAT_R8_UINT ? 1u : 0u)) { bad += " case " + to_string(before) + " format " + to_string(static_cast<int>(format)) + " reads " + to_string(got[0]) + " " + to_string(got[3]); break; }
            }
        }
        Expect(bad.empty(), "a vertex slot without a buffer gives zeros" + bad);
    }

    // Data that belongs to instances. Every value is used by one, by two or by all of them.
    std::vector<std::array<uint32_t, 4>> values;
    for (uint32_t i = 0; i < 20; ++i) values.push_back({i, i * 2, i * 3, 7});
    const auto buffer = t.lab.Buffer(values);
    const D3D12_VERTEX_BUFFER_VIEW view = {buffer->GetGPUVirtualAddress(), 320, 16};
    for (const UINT step : {1u, 2u, 0u}) {
        const D3D12_INPUT_ELEMENT_DESC element = {"VALUE", 0, DXGI_FORMAT_R32G32B32A32_UINT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA, step};
        const auto with = pipeline("value_uint_vs", element, "with data for each instance");
        t.lab.Do([&] {
            t.Start(with.Get(), 0, &depth_view);
            t.list->SetGraphicsRootUnorderedAccessView(5, notes->GetGPUVirtualAddress());
            t.list->SetGraphicsRoot32BitConstant(0, 3, 0);
            t.list->IASetVertexBuffers(0, 1, &view);
            t.list->DrawInstanced(3, 7, 0, 4);
        });
        const auto got = t.lab.Get<std::array<uint32_t, 4>>(notes.Get(), 21);
        std::vector<uint32_t> firsts, want;
        for (uint32_t i = 0; i < 21; ++i) {
            firsts.push_back(got[i][0]);
            want.push_back(step ? 4 + i / 3 / step : 4);
        }
        ExpectSame(firsts, want, step == 1 ? "a value for each instance, from the fifth one on" : step ? "a value for two instances" : "a value for all instances");
    }
}

// ---- Edges, lines and strips ----

void TestShapes(Basics& t) {
    const auto target = t.Make(Texture(DXGI_FORMAT_R8G8B8A8_UNORM, kWidth, kHeight, 1, 1, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET), kTargetState);
    t.device->CreateRenderTargetView(target.Get(), nullptr, t.Target(0));
    const auto wire = t.Pipeline("rect_vs", "packed_ps", [](auto& d) { d.RasterizerState.FillMode = D3D12_FILL_MODE_WIREFRAME; }, "for edges");
    const auto lines = t.Pipeline("rect_vs", "packed_ps", [](auto& d) { d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE; }, "for lines");
    const auto cut = t.Pipeline("indexed_vs", "packed_ps", [](auto& d) { d.IBStripCutValue = D3D12_INDEX_BUFFER_STRIP_CUT_VALUE_0xFFFF; }, "that cuts strips");
    auto places = t.places;
    places[0] = {100.5f, 50.5f, 160.5f, 90.5f};
    places[1] = {20, 130.5f, 60, 150.5f};
    const auto rectangles = t.lab.Buffer(places);
    const auto indices = t.lab.Buffer(std::vector<uint16_t>{0, 1, 2, 3, 0xffff, 12, 13, 14, 15});
    const D3D12_INDEX_BUFFER_VIEW index_view = {indices->GetGPUVirtualAddress(), 18, DXGI_FORMAT_R16_UINT};
    const float black[4] = {};
    t.lab.Do([&] {
        t.list->ClearRenderTargetView(t.Target(0), black, 0, nullptr);
        t.Start(wire.Get(), 1, nullptr, kWidth, kHeight, Rgba(255, 0, 0));
        t.list->SetGraphicsRootShaderResourceView(4, rectangles->GetGPUVirtualAddress());
        t.Draw(0);
        t.list->SetPipelineState(lines.Get());
        t.list->SetGraphicsRoot32BitConstant(0, Rgba(0, 255, 0), 6);
        t.list->SetGraphicsRoot32BitConstant(0, 1, 0);
        t.list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_LINELIST);
        t.list->DrawInstanced(2, 1, 0, 0);
        t.list->SetPipelineState(cut.Get());
        t.list->SetGraphicsRootShaderResourceView(4, t.rectangles->GetGPUVirtualAddress());
        t.list->SetGraphicsRoot32BitConstant(0, Rgba(0, 0, 255), 6);
        t.list->SetGraphicsRoot32BitConstant(0, 145, 0);
        t.list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        t.list->IASetIndexBuffer(&index_view);
        t.list->DrawIndexedInstanced(9, 1, 0, 0, 0);
    });
    const Bytes picture = t.Get(target.Get(), 0, kTargetState);
    UINT red = 0, green = 0, blue = 0, rows = 0;
    for (UINT y = 0; y < kHeight; ++y) {
        UINT here = 0;
        for (UINT x = 0; x < kWidth; ++x) {
            const uint32_t pixel = Pixel(picture, kWidth, x, y);
            red += pixel == Rgba(255, 0, 0);
            here += pixel == Rgba(0, 255, 0);
            blue += pixel == Rgba(0, 0, 255);
        }
        green += here;
        rows += here != 0;
    }
    // Two sides of each length and a diagonal. Each engine may choose other pixels for a line, but about as many.
    Expect(red > 200 && red < 290 && Pixel(picture, kWidth, 110, 80) == 0, "only the edges of triangles, " + to_string(red) + " pixels");
    Expect(rows == 1 && green >= 39 && green <= 41 && Pixel(picture, kWidth, 40, 130) == Rgba(0, 255, 0), "a line, " + to_string(green) + " pixels");
    Expect(blue == 800 && Pixel(picture, kWidth, 30, 190) == Rgba(0, 0, 255) && Pixel(picture, kWidth, 50, 190) == 0 && Pixel(picture, kWidth, 90, 190) == Rgba(0, 0, 255), "a strip that is cut into two, " + to_string(blue) + " pixels");
}

// ---- Mistakes. Other engines may not get over these ----

void TestMistakes(Basics& t) {
    constexpr auto kColor = DXGI_FORMAT_R8G8B8A8_UNORM;
    const auto target = t.Make(Texture(kColor, kWidth, kHeight, 1, 1, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET), kTargetState);
    const auto other = t.Make(Texture(DXGI_FORMAT_R16G16B16A16_FLOAT, 64, 64, 6, 2, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET), kTargetState);
    t.device->CreateRenderTargetView(target.Get(), nullptr, t.Target(0));
    t.device->CreateRenderTargetView(other.Get(), nullptr, t.Target(1));
    const auto pipeline = t.Pipeline("rect_vs", "packed_ps", {}, "for one target");
    const auto wrong = [&](const char* what, HRESULT want, const std::function<void()>& record) {
        Need(t.lab.allocator->Reset(), "reset the allocator");
        Need(t.list->Reset(t.lab.allocator.Get(), nullptr), "reset the list");
        t.Start(pipeline.Get(), 1);
        record();
        const HRESULT hr = t.list->Close();
        if (hr != want) printf("  HRESULT 0x%08x\n", static_cast<unsigned>(hr));
        Expect(hr == want, what);
    };
    const D3D12_CPU_DESCRIPTOR_HANDLE wide = t.Target(1);
    wrong("a draw into a target with another format", E_INVALIDARG, [&] { t.list->OMSetRenderTargets(1, &wide, FALSE, nullptr); t.Draw(0); });
    wrong("nine targets", E_INVALIDARG, [&] { t.list->OMSetRenderTargets(9, &wide, TRUE, nullptr); });
    wrong("a copy between formats that do not fit", E_INVALIDARG, [&] { const auto a = Basics::Part(target.Get(), 0), b = Basics::Part(other.Get(), 0); t.list->CopyTextureRegion(&a, 0, 0, 0, &b, nullptr); });
    wrong("a copy of everything between different sizes", E_INVALIDARG, [&] { t.list->CopyResource(target.Get(), other.Get()); });
    wrong("a copy from a layer that does not exist", E_INVALIDARG, [&] { const auto a = Basics::Part(other.Get(), 0), b = Basics::Part(other.Get(), 12); t.list->CopyTextureRegion(&a, 0, 0, 0, &b, nullptr); });
    wrong("a resolve of a texture with one sample", E_INVALIDARG, [&] { t.list->ResolveSubresource(target.Get(), 0, target.Get(), 0, kColor); });
    ComPtr<ID3D12Resource> none;
    const auto texture = [&](const char* what, HRESULT want, const D3D12_RESOURCE_DESC& desc) {
        D3D12_HEAP_PROPERTIES memory = {};
        memory.Type = D3D12_HEAP_TYPE_DEFAULT;
        const HRESULT hr = t.device->CreateCommittedResource(&memory, D3D12_HEAP_FLAG_NONE, &desc, kCommon, nullptr, IID_PPV_ARGS(none.ReleaseAndGetAddressOf()));
        if (hr != want) printf("  HRESULT 0x%08x\n", static_cast<unsigned>(hr));
        Expect(hr == want && !none, what);
    };
    auto desc = Texture(kColor, 64, 64, 1, 1, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
    desc.SampleDesc.Count = 8;
    texture("a texture with more samples than the GPU has", E_INVALIDARG, desc);
    desc.SampleDesc.Count = 4;
    desc.MipLevels = 3;
    texture("samples and levels in one texture", E_INVALIDARG, desc);
    texture("a compressed texture whose size is no multiple of 4", E_INVALIDARG, Texture(DXGI_FORMAT_BC7_UNORM, 30, 32));
    desc.SampleDesc.Count = 4;
    desc.MipLevels = 1;
    const auto info = [&](UINT64 alignment) { auto d = desc; d.Alignment = alignment; D3D12_RESOURCE_ALLOCATION_INFO i = {}; i = t.device->GetResourceAllocationInfo(0, 1, &d); return i; };
    const auto normal = info(0), small = info(65536);
    Expect(normal.Alignment == 4 << 20 && normal.SizeInBytes == 4 << 20 && small.Alignment == 65536 && small.SizeInBytes >= 65536 && small.SizeInBytes % 65536 == 0 && small.SizeInBytes < 4 << 20, "samples need places of 4 MB, or of 64 KB for small textures");
    // Views that do not fit are empty, and the log says why. Nothing may end the program.
    auto view = t.ViewDesc(kColor, D3D12_SRV_DIMENSION_TEXTURECUBE);
    view.TextureCube.MipLevels = 1;
    t.lab.Read(t.views, target.Get(), view);
    view = t.ViewDesc(DXGI_FORMAT_R32G32_FLOAT, D3D12_SRV_DIMENSION_TEXTURE2D);
    view.Texture2D.MipLevels = 1;
    t.lab.Read(t.views, target.Get(), view);
    view = t.ViewDesc(DXGI_FORMAT_R16G16B16A16_FLOAT, D3D12_SRV_DIMENSION_TEXTURE2DARRAY);
    view.Texture2DArray = {0, 1, 4, 3, 0, 0};
    const auto seen = t.Look("see_layers_cs", other.Get(), view, {2, 2, 0, 1}, 4, {1, 1, 1}, kTargetState);
    Expect(seen[0][0] == 0 && t.device->GetDeviceRemovedReason() == S_OK, "views that do not fit their texture are empty and do no harm");
}

}  // namespace

int main() {
    Setup setup;
    const ULONG references = Count(setup.device.Get());
    {
        const auto lab = std::make_unique<Lab>(setup);
        const auto basics = std::make_unique<Basics>(*lab);
        TestFormats(*basics);
        TestBlocks(*basics);
        TestKinds(*basics);
        TestCopies(*basics);
        TestManyTargets(*basics);
        TestTargetParts(*basics);
        TestStencil(*basics, DXGI_FORMAT_R24G8_TYPELESS, DXGI_FORMAT_D24_UNORM_S8_UINT, DXGI_FORMAT_R24_UNORM_X8_TYPELESS, DXGI_FORMAT_X24_TYPELESS_G8_UINT, "D24S8");
        TestStencil(*basics, DXGI_FORMAT_R32G8X24_TYPELESS, DXGI_FORMAT_D32_FLOAT_S8X24_UINT, DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS, DXGI_FORMAT_X32_TYPELESS_G8X24_UINT, "D32S8");
        TestDepthBias(*basics);
        TestShadows(*basics);
        TestSamples(*basics);
        TestVertexData(*basics);
        TestShapes(*basics);
        printf("mistakes\n");
        TestMistakes(*basics);  // last, because other engines do not get over them
    }
    setup.Finish();
    Expect(setup.device->GetDeviceRemovedReason() == S_OK, "the device is still well");
    Expect(Count(setup.device.Get()) == references, "every object let go of the device");
    printf(failures ? "FAILED %d\n" : "DONE, %d failures\n", failures);
    return failures ? 1 : 0;
}
