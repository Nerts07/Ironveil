// Checks what milestone 5 added where the cube does not look: mip levels, samplers, depth, vertex and index buffers, root
// arguments, descriptors, copies, the order of work on the GPU, and mistakes of the program.
// Everything is drawn with the shaders of the cube, as flat rectangles whose colour says what the GPU has read.
#include "d3d12_support.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <thread>

namespace {

using Color = std::array<int, 3>;
constexpr Color kLevels[7] = {{250, 20, 20}, {20, 250, 20}, {20, 20, 250}, {250, 250, 20}, {20, 250, 250}, {250, 20, 250}, {250, 250, 250}};
constexpr UINT kSize = 64;  // of the test textures, which have 7 levels
constexpr auto kTextures = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
constexpr auto kSamplers = D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER;

struct Vertex { float position[3], normal[3], uv[2]; };
struct Object { float to_screen[16], to_world[16], uv_scale[4]; };

struct Quad {
    float left = -1, top = 1, right = 1, bottom = -1, z = 0;
    float u = 1, v = 1;            // how often the texture repeats
    UINT texture = 0, sampler = 0; // places in the heaps
    float light = 1;               // 0: 35% as bright
};

D3D12_SAMPLER_DESC Sampler(D3D12_FILTER filter, D3D12_TEXTURE_ADDRESS_MODE mode = D3D12_TEXTURE_ADDRESS_MODE_WRAP) {
    D3D12_SAMPLER_DESC desc = {};
    desc.Filter = filter;
    desc.AddressU = desc.AddressV = desc.AddressW = mode;
    desc.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
    desc.MaxAnisotropy = 1;
    desc.MaxLOD = D3D12_FLOAT32_MAX;
    return desc;
}
D3D12_STATIC_SAMPLER_DESC StaticSampler(UINT place, D3D12_FILTER filter) {
    D3D12_STATIC_SAMPLER_DESC desc = {};
    desc.Filter = filter;
    desc.AddressU = desc.AddressV = desc.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    desc.MaxAnisotropy = 16;
    desc.ComparisonFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;
    desc.BorderColor = D3D12_STATIC_BORDER_COLOR_OPAQUE_WHITE;
    desc.MaxLOD = D3D12_FLOAT32_MAX;
    desc.ShaderRegister = place;
    desc.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    return desc;
}

// The root signature of the cube, whose parts a test can change.
struct RootDesc {
    D3D12_DESCRIPTOR_RANGE textures = {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 2, 0, 0, D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND};
    D3D12_DESCRIPTOR_RANGE samplers = {D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER, 1, 0, 0, D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND};
    std::vector<D3D12_ROOT_PARAMETER> parameters = std::vector<D3D12_ROOT_PARAMETER>(4);
    std::vector<D3D12_STATIC_SAMPLER_DESC> statics = {StaticSampler(1, D3D12_FILTER_MIN_MAG_MIP_POINT)};
    D3D12_ROOT_SIGNATURE_FLAGS flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

    RootDesc() {
        parameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        parameters[0].Constants = {1, 0, 4};
        parameters[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        parameters[1] = Table(&textures, D3D12_SHADER_VISIBILITY_PIXEL);
        parameters[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        parameters[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;
        parameters[3] = Table(&samplers, D3D12_SHADER_VISIBILITY_PIXEL);
    }
    RootDesc(const RootDesc&) = delete;  // the parameters point into this object
    static D3D12_ROOT_PARAMETER Table(const D3D12_DESCRIPTOR_RANGE* range, D3D12_SHADER_VISIBILITY who) {
        D3D12_ROOT_PARAMETER parameter = {};
        parameter.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        parameter.DescriptorTable = {1, range};
        parameter.ShaderVisibility = who;
        return parameter;
    }
    HRESULT Serialize(ID3DBlob** blob) const {
        const D3D12_ROOT_SIGNATURE_DESC desc = {static_cast<UINT>(parameters.size()), parameters.data(), static_cast<UINT>(statics.size()), statics.data(), flags};
        return D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, blob, nullptr);
    }
    HRESULT Create(ID3D12Device* device, ComPtr<ID3D12RootSignature>& root) const {
        ComPtr<ID3DBlob> blob;
        Need(Serialize(&blob), "D3D12SerializeRootSignature");
        return device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(root.ReleaseAndGetAddressOf()));
    }
};

const D3D12_INPUT_ELEMENT_DESC kLayout[3] = {
    {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
    {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, D3D12_APPEND_ALIGNED_ELEMENT, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
    {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, D3D12_APPEND_ALIGNED_ELEMENT, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
};

ComPtr<ID3D12Resource> Make(ID3D12Device* device, D3D12_HEAP_TYPE type, const D3D12_RESOURCE_DESC& desc, D3D12_RESOURCE_STATES state) {
    D3D12_HEAP_PROPERTIES heap = {};
    heap.Type = type;
    ComPtr<ID3D12Resource> resource;
    Need(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr, IID_PPV_ARGS(&resource)), "CreateCommittedResource");
    return resource;
}

// Memory that the CPU writes, handed out piece by piece.
struct Arena {
    ComPtr<ID3D12Resource> buffer;
    uint8_t* data = nullptr;
    UINT64 used = 0, size;
    Arena(ID3D12Device* device, UINT64 bytes) : buffer(Make(device, D3D12_HEAP_TYPE_UPLOAD, BufferDesc(bytes), D3D12_RESOURCE_STATE_GENERIC_READ)), size(bytes) {
        Need(buffer->Map(0, nullptr, reinterpret_cast<void**>(&data)), "Map");
    }
    UINT64 Put(const void* content, UINT64 bytes, UINT64 alignment = 256) {  // returns the offset
        used = (used + alignment - 1) / alignment * alignment;
        if (used + bytes > size) Need(E_OUTOFMEMORY, "the test's upload memory");
        if (content) memcpy(data + used, content, bytes);
        used += bytes;
        return used - bytes;
    }
    D3D12_GPU_VIRTUAL_ADDRESS Address(UINT64 offset) const { return buffer->GetGPUVirtualAddress() + offset; }
};

struct Scene {
    Setup& setup;
    ID3D12Device* device;
    Canvas canvas;
    ID3D12GraphicsCommandList* list;
    Bytes vertex = Load("cube.vertex.dxil"), pixel = Load("cube.pixel.dxil");
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12PipelineState> normal;
    ComPtr<ID3D12DescriptorHeap> textures, samplers, depths;
    ComPtr<ID3D12Resource> depth, levels, halves, clear;
    Arena arena;
    D3D12_CPU_DESCRIPTOR_HANDLE depth_view;
    bool first = true;

    explicit Scene(Setup& s) : setup(s), device(s.device.Get()), canvas(s), list(canvas.list.Get()), arena(device, 48u << 20) {
        Need(RootDesc().Create(device, root), "the root signature of the cube");
        normal = Pipeline();
        const auto heap = [&](D3D12_DESCRIPTOR_HEAP_TYPE type, UINT count, D3D12_DESCRIPTOR_HEAP_FLAGS flags, ComPtr<ID3D12DescriptorHeap>& result) {
            const D3D12_DESCRIPTOR_HEAP_DESC desc = {type, count, flags, 0};
            Need(device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&result)), "CreateDescriptorHeap");
        };
        heap(kTextures, 64, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, textures);
        heap(kSamplers, 32, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, samplers);
        heap(D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 1, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, depths);
        auto depth_desc = TargetDesc();
        depth_desc.Format = DXGI_FORMAT_D32_FLOAT;
        depth_desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
        depth = Make(device, D3D12_HEAP_TYPE_DEFAULT, depth_desc, D3D12_RESOURCE_STATE_DEPTH_WRITE);
        depth_view = depths->GetCPUDescriptorHandleForHeapStart();
        device->CreateDepthStencilView(depth.Get(), nullptr, depth_view);

        // Texture 0: each level has its own colour. Texture 1: left half red, right half green. Both without a badge.
        clear = Texture(1, 1, [](UINT, UINT, UINT) { return std::array<int, 4>{0, 0, 0, 0}; });
        levels = Texture(kSize, 7, [](UINT level, UINT, UINT) { return std::array<int, 4>{kLevels[level][0], kLevels[level][1], kLevels[level][2], 255}; });
        halves = Texture(kSize, 1, [](UINT, UINT x, UINT) { return x < kSize / 2 ? std::array<int, 4>{250, 0, 0, 255} : std::array<int, 4>{0, 250, 0, 255}; });
        Bind(0, levels.Get());
        Bind(1, halves.Get());
        const auto linear = Sampler(D3D12_FILTER_MIN_MAG_MIP_LINEAR), point = Sampler(D3D12_FILTER_MIN_MAG_MIP_POINT);
        device->CreateSampler(&linear, At(samplers, kSamplers, 0));
        device->CreateSampler(&point, At(samplers, kSamplers, 1));
    }

    D3D12_GRAPHICS_PIPELINE_STATE_DESC PipelineDesc() const {
        auto desc = setup.PipelineDesc();
        desc.pRootSignature = root.Get();
        desc.VS = {vertex.data(), vertex.size()};
        desc.PS = {pixel.data(), pixel.size()};
        desc.InputLayout = {kLayout, 3};
        desc.DSVFormat = DXGI_FORMAT_D32_FLOAT;
        desc.DepthStencilState.DepthEnable = TRUE;
        desc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
        desc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;
        return desc;
    }
    ComPtr<ID3D12PipelineState> Pipeline(const std::function<void(D3D12_GRAPHICS_PIPELINE_STATE_DESC&)>& change = {}) const {
        auto desc = PipelineDesc();
        if (change) change(desc);
        ComPtr<ID3D12PipelineState> pipeline;
        Need(device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&pipeline)), "CreateGraphicsPipelineState");
        return pipeline;
    }
    D3D12_CPU_DESCRIPTOR_HANDLE At(const ComPtr<ID3D12DescriptorHeap>& heap, D3D12_DESCRIPTOR_HEAP_TYPE type, UINT index) const {
        return {heap->GetCPUDescriptorHandleForHeapStart().ptr + SIZE_T{index} * device->GetDescriptorHandleIncrementSize(type)};
    }
    D3D12_GPU_DESCRIPTOR_HANDLE GpuAt(const ComPtr<ID3D12DescriptorHeap>& heap, D3D12_DESCRIPTOR_HEAP_TYPE type, UINT index) const {
        return {heap->GetGPUDescriptorHandleForHeapStart().ptr + UINT64{index} * device->GetDescriptorHandleIncrementSize(type)};
    }
    // A pair for the shader: the texture, and the badge on top of it.
    void Bind(UINT place, ID3D12Resource* texture, UINT first_level = 0, UINT count = UINT_MAX, ID3D12Resource* badge = nullptr) {
        D3D12_SHADER_RESOURCE_VIEW_DESC view = {};
        view.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        view.Texture2D.MostDetailedMip = first_level;
        view.Texture2D.MipLevels = count;
        device->CreateShaderResourceView(texture, &view, At(textures, kTextures, place * 2));
        device->CreateShaderResourceView(badge ? badge : clear.Get(), nullptr, At(textures, kTextures, place * 2 + 1));
    }
    template <typename Pixel>
    ComPtr<ID3D12Resource> Texture(UINT size, UINT count, Pixel color) {
        auto desc = TargetDesc();
        desc.Width = desc.Height = size;
        desc.MipLevels = static_cast<UINT16>(count);
        desc.Flags = D3D12_RESOURCE_FLAG_NONE;
        const auto texture = Make(device, D3D12_HEAP_TYPE_DEFAULT, desc, D3D12_RESOURCE_STATE_COPY_DEST);
        std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> places(count);
        UINT64 total = 0;
        device->GetCopyableFootprints(&desc, 0, count, 0, places.data(), nullptr, nullptr, &total);
        const UINT64 base = arena.Put(nullptr, total, 512);
        for (UINT level = 0; level < count; ++level) {
            auto place = places[level];
            place.Offset += base;
            for (UINT y = 0; y < place.Footprint.Height; ++y)
                for (UINT x = 0; x < place.Footprint.Width; ++x)
                    for (size_t c = 0; c < 4; ++c) arena.data[place.Offset + y * place.Footprint.RowPitch + x * 4 + c] = static_cast<uint8_t>(color(level, x, y)[c]);
            CopyIn(texture.Get(), level, place, 0, 0, nullptr);
        }
        Transition(texture.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        return texture;
    }
    void CopyIn(ID3D12Resource* texture, UINT level, const D3D12_PLACED_SUBRESOURCE_FOOTPRINT& place, UINT x, UINT y, const D3D12_BOX* box) {
        D3D12_TEXTURE_COPY_LOCATION to = {}, from = {};
        to.pResource = texture;
        to.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        to.SubresourceIndex = level;
        from.pResource = arena.buffer.Get();
        from.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        from.PlacedFootprint = place;
        list->CopyTextureRegion(&to, x, y, 0, &from, box);
    }
    void Transition(ID3D12Resource* resource, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
        D3D12_RESOURCE_BARRIER barrier = {};
        barrier.Transition = {resource, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, from, to};
        list->ResourceBarrier(1, &barrier);
    }

    // Everything that a draw needs apart from the rectangle.
    void Start(ID3D12PipelineState* pipeline = nullptr, const D3D12_CPU_DESCRIPTOR_HANDLE* target = nullptr) {
        const D3D12_VIEWPORT viewport = {0, 0, kWidth, kHeight, 0, 1};
        const D3D12_RECT scissor = {0, 0, kWidth, kHeight};
        list->SetPipelineState(pipeline ? pipeline : normal.Get());
        list->SetGraphicsRootSignature(root.Get());
        list->RSSetViewports(1, &viewport);
        list->RSSetScissorRects(1, &scissor);
        list->OMSetRenderTargets(1, target ? target : &canvas.view, FALSE, &depth_view);
        list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ID3D12DescriptorHeap* heaps[] = {textures.Get(), samplers.Get()};
        list->SetDescriptorHeaps(2, heaps);
    }
    void Clear(float z = 1) {
        canvas.Clear(0, 0, 0);
        list->ClearDepthStencilView(depth_view, D3D12_CLEAR_FLAG_DEPTH, z, 0, 0, nullptr);
    }
    static Object ObjectFor(const Quad& quad) {
        return {{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}, {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}, {quad.u, quad.v, 0, 0}};
    }
    D3D12_GPU_VIRTUAL_ADDRESS Constants(const Quad& quad) {
        const Object object = ObjectFor(quad);
        return arena.Address(arena.Put(&object, sizeof object));
    }
    void Arguments(const Quad& quad) {
        const float to_light[4] = {0, 0, -quad.light, 0};
        list->SetGraphicsRoot32BitConstants(0, 4, to_light, 0);
        list->SetGraphicsRootDescriptorTable(1, GpuAt(textures, kTextures, quad.texture * 2));
        list->SetGraphicsRootConstantBufferView(2, Constants(quad));
        list->SetGraphicsRootDescriptorTable(3, GpuAt(samplers, kSamplers, quad.sampler));
    }
    static std::array<Vertex, 4> Corners(const Quad& q) {
        return {{{{q.left, q.top, q.z}, {0, 0, -1}, {0, 0}}, {{q.right, q.top, q.z}, {0, 0, -1}, {1, 0}},
                 {{q.left, q.bottom, q.z}, {0, 0, -1}, {0, 1}}, {{q.right, q.bottom, q.z}, {0, 0, -1}, {1, 1}}}};
    }
    template <typename T>
    D3D12_VERTEX_BUFFER_VIEW Vertices(const T* data, size_t count) {
        const UINT64 bytes = count * sizeof(T);
        return {arena.Address(arena.Put(data, bytes, 4)), static_cast<UINT>(bytes), sizeof(T)};
    }
    template <typename T>
    D3D12_INDEX_BUFFER_VIEW Indices(std::initializer_list<T> data) {
        const UINT64 bytes = data.size() * sizeof(T);
        return {arena.Address(arena.Put(data.begin(), bytes, sizeof(T))), static_cast<UINT>(bytes), sizeof(T) == 2 ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT};
    }
    void Mesh(const Quad& quad) {
        const auto corners = Corners(quad);
        const auto vertices = Vertices(corners.data(), corners.size());
        const auto indices = Indices<uint16_t>({0, 1, 2, 2, 1, 3});
        list->IASetVertexBuffers(0, 1, &vertices);
        list->IASetIndexBuffer(&indices);
    }
    void Draw(const Quad& quad) {
        Arguments(quad);
        Mesh(quad);
        list->DrawIndexedInstanced(6, 1, 0, 0, 0);
    }

    // Records, runs and waits. Afterwards the pixels can be read.
    void Do(const std::function<void()>& record) {
        if (!first) canvas.Again();
        first = false;
        record();
        canvas.Run();
    }
    Color At(UINT x, UINT y) {
        const uint8_t* p = canvas.Pixels() + y * kPitch + x * 4;
        return {p[0], p[1], p[2]};
    }
    bool Is(UINT x, UINT y, const Color& want, int tolerance = 3) {
        const Color got = At(x, y);
        for (size_t i = 0; i < 3; ++i)
            if (std::abs(got[i] - want[i]) > tolerance) {
                printf("  at %u,%u: got %d,%d,%d expected %d,%d,%d\n", x, y, got[0], got[1], got[2], want[0], want[1], want[2]);
                return false;
            }
        return true;
    }
    bool Filled(const Color& want, int tolerance = 3) { return Is(20, 20, want, tolerance) && Is(161, 101, want, tolerance) && Is(300, 180, want, tolerance); }
};

// So many texels for each pixel that Direct3D takes exactly this mip level.
Quad AtLevel(double level, UINT texture = 0, UINT sampler = 0) {
    Quad quad;
    quad.u = static_cast<float>(kWidth / double{kSize} * exp2(level));
    quad.v = static_cast<float>(kHeight / double{kSize} * exp2(level));
    quad.texture = texture;
    quad.sampler = sampler;
    return quad;
}

// ---- Root signatures ----

void TestRootSignatures(Setup& setup) {
    ID3D12Device* device = setup.device.Get();
    const auto same = [](ID3DBlob* ours, const char* file) {
        const Bytes theirs = Load(file);
        return ours && !theirs.empty() && ours->GetBufferSize() == theirs.size() && !memcmp(ours->GetBufferPointer(), theirs.data(), theirs.size());
    };
    ComPtr<ID3DBlob> blob;
    const RootDesc cube;
    Need(cube.Serialize(&blob), "serialize");
    Expect(same(blob.Get(), "cube.root_1_0.dxil"), "a root signature with all kinds of parameters has the same bytes as from Microsoft's compiler");

    // The same in version 1.1, whose structs have flags.
    const D3D12_DESCRIPTOR_RANGE1 textures = {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 2, 0, 0, D3D12_DESCRIPTOR_RANGE_FLAG_NONE, D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND};
    const D3D12_DESCRIPTOR_RANGE1 samplers = {D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER, 1, 0, 0, D3D12_DESCRIPTOR_RANGE_FLAG_NONE, D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND};
    D3D12_ROOT_PARAMETER1 parameters[4] = {};
    for (size_t i = 0; i < 4; ++i) {
        parameters[i].ParameterType = cube.parameters[i].ParameterType;
        parameters[i].ShaderVisibility = cube.parameters[i].ShaderVisibility;
    }
    parameters[0].Constants = {1, 0, 4};
    parameters[1].DescriptorTable = {1, &textures};
    parameters[3].DescriptorTable = {1, &samplers};
    D3D12_VERSIONED_ROOT_SIGNATURE_DESC newer = {};
    newer.Version = D3D_ROOT_SIGNATURE_VERSION_1_1;
    newer.Desc_1_1 = {4, parameters, 1, cube.statics.data(), cube.flags};
    Need(D3D12SerializeVersionedRootSignature(&newer, &blob, nullptr), "serialize 1.1");
    Expect(same(blob.Get(), "cube.root_1_1.dxil"), "and in version 1.1");
    D3D12_FEATURE_DATA_ROOT_SIGNATURE feature = {static_cast<D3D_ROOT_SIGNATURE_VERSION>(99)};
    Expect(device->CheckFeatureSupport(D3D12_FEATURE_ROOT_SIGNATURE, &feature, sizeof feature) == S_OK && feature.HighestVersion == D3D_ROOT_SIGNATURE_VERSION_1_1, "claims root signatures up to version 1.1");

    const auto refuse = [&](const char* what, HRESULT want, const std::function<void(RootDesc&)>& change) {
        RootDesc desc;
        change(desc);
        ComPtr<ID3D12RootSignature> root;
        Expect(desc.Create(device, root) == want && !root, std::string("a root signature with ") + what + " is refused");
    };
    refuse("an unordered access view", E_NOTIMPL, [](auto& d) { d.textures.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV; });
    refuse("the address of a shader resource", E_NOTIMPL, [](auto& d) { d.parameters[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV; });
    refuse("a static sampler with a border", E_NOTIMPL, [](auto& d) { d.statics[0].AddressV = D3D12_TEXTURE_ADDRESS_MODE_BORDER; });
    refuse("a static sampler for comparisons", E_NOTIMPL, [](auto& d) { d.statics[0].Filter = D3D12_FILTER_COMPARISON_MIN_MAG_MIP_LINEAR; });
    refuse("direct use of descriptor heaps", E_NOTIMPL, [](auto& d) { d.flags = D3D12_ROOT_SIGNATURE_FLAG_CBV_SRV_UAV_HEAP_DIRECTLY_INDEXED; });
    refuse("more than 64 numbers", E_INVALIDARG, [](auto& d) { d.parameters[0].Constants.Num32BitValues = 61; });
}

// ---- Copies ----

void TestCopies(Scene& scene) {
    ID3D12Device* device = scene.device;
    auto desc = TargetDesc();
    desc.Width = 300;
    desc.Height = 70;
    desc.MipLevels = 0;  // all of them
    desc.Flags = D3D12_RESOURCE_FLAG_NONE;
    Expect(Make(device, D3D12_HEAP_TYPE_DEFAULT, desc, D3D12_RESOURCE_STATE_COPY_DEST)->GetDesc().MipLevels == 9, "a texture of 300x70 has 9 levels");
    desc.MipLevels = 9;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT places[9];
    UINT rows[9];
    UINT64 row_sizes[9], total = 0;
    device->GetCopyableFootprints(&desc, 0, 9, 1024, places, rows, row_sizes, &total);
    // 300 pixels are 1200 bytes, so 1280 with the padding. 69 such rows and a last one without padding are 89520 bytes.
    Expect(places[0].Offset == 1024 && places[0].Footprint.RowPitch == 1280 && rows[0] == 70 && row_sizes[0] == 1200 && places[1].Offset == 1024 + 89600 && places[1].Footprint.Width == 150 &&
               places[1].Footprint.RowPitch == 768 && rows[1] == 35 && places[8].Footprint.Width == 1 && rows[8] == 1 && row_sizes[8] == 4 && total == places[8].Offset - 1024 + 4,
           "where the levels of a texture go in a buffer");
    device->GetCopyableFootprints(&desc, 5, 9, 0, nullptr, nullptr, nullptr, &total);
    Expect(total == UINT64_MAX, "levels that do not exist have no place");
    const auto buffer_desc = BufferDesc(1000);
    device->GetCopyableFootprints(&buffer_desc, 0, 1, 0, places, rows, row_sizes, &total);
    Expect(places[0].Footprint.Width == 1000 && places[0].Footprint.RowPitch == 1024 && rows[0] == 1 && row_sizes[0] == 1000 && total == 1000, "a buffer is one row");

    // Each level of a texture, and a part of a picture put into the middle of one level.
    const auto target = Make(device, D3D12_HEAP_TYPE_READBACK, BufferDesc(65536), D3D12_RESOURCE_STATE_COPY_DEST);
    const auto read = [&](ID3D12Resource* texture, UINT level, UINT64 offset, const D3D12_BOX* box) {
        const UINT size = kSize >> level;
        D3D12_TEXTURE_COPY_LOCATION to = {}, from = {};
        to.pResource = target.Get();
        to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        to.PlacedFootprint = {offset, {DXGI_FORMAT_R8G8B8A8_UNORM, size, size, 1, 256}};
        from.pResource = texture;
        from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        from.SubresourceIndex = level;
        scene.list->CopyTextureRegion(&to, 0, 0, 0, &from, box);
    };
    ComPtr<ID3D12Resource> patched;
    const auto number = [](UINT x, UINT y) { return static_cast<uint32_t>(0xff000000u | x | y << 8 | (x * y & 255) << 16); };
    scene.Do([&] {
        scene.Transition(scene.levels.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_SOURCE);
        for (UINT level = 0; level < 6; ++level) read(scene.levels.Get(), level + 1, level * 8192, nullptr);
        scene.Transition(scene.levels.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        patched = scene.Texture(kSize, 7, [](UINT, UINT, UINT) { return std::array<int, 4>{9, 9, 9, 9}; });
        scene.Transition(patched.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST);
        const UINT64 offset = scene.arena.Put(nullptr, 40 * 256, 512);
        for (UINT y = 0; y < 40; ++y)
            for (UINT x = 0; x < 50; ++x) {
                const uint32_t value = number(x, y);
                memcpy(scene.arena.data + offset + y * 256 + x * 4, &value, 4);
            }
        const D3D12_BOX part = {30, 20, 0, 40, 32, 1};
        scene.CopyIn(patched.Get(), 1, {offset, {DXGI_FORMAT_R8G8B8A8_UNORM, 50, 40, 1, 256}}, 5, 3, &part);
        scene.Transition(patched.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COPY_SOURCE);
        const D3D12_BOX around = {4, 2, 0, 16, 16, 1};
        read(patched.Get(), 1, 6 * 8192, &around);
    });
    uint8_t* data = nullptr;
    Need(target->Map(0, nullptr, reinterpret_cast<void**>(&data)), "Map");
    bool good = true;
    for (UINT level = 0; level < 6; ++level)
        for (UINT y = 0; y < kSize >> (level + 1); ++y)
            for (UINT x = 0; x < kSize >> (level + 1); ++x)
                for (size_t c = 0; c < 3; ++c) good &= data[level * 8192 + y * 256 + x * 4 + c] == kLevels[level + 1][c];
    Expect(good, "every level of a texture comes back as it was sent");
    good = true;
    for (UINT y = 0; y < 14; ++y)
        for (UINT x = 0; x < 12; ++x) {
            const bool inside = x >= 1 && x < 11 && y >= 1 && y < 13;
            uint32_t value = 0;
            memcpy(&value, data + 6 * 8192 + y * 256 + x * 4, 4);
            const uint32_t want = inside ? number(x - 1 + 30, y - 1 + 20) : 0x09090909u;
            if (value != want && good) printf("  at %u,%u: got %08x expected %08x\n", x, y, value, want);
            good &= value == want;
        }
    Expect(good, "a part of a picture lands in the middle of a level, and nothing around it changes");

    // From the CPU to memory of the GPU and back, with offsets on both sides.
    const auto middle = Make(device, D3D12_HEAP_TYPE_DEFAULT, BufferDesc(4096), D3D12_RESOURCE_STATE_COPY_DEST);
    std::vector<uint32_t> numbers(256);
    for (size_t i = 0; i < numbers.size(); ++i) numbers[i] = static_cast<uint32_t>(i * 2654435761u);
    scene.Do([&] {
        const UINT64 offset = scene.arena.Put(numbers.data(), 1024);
        scene.list->CopyBufferRegion(middle.Get(), 12, scene.arena.buffer.Get(), offset, 1024);
        scene.Transition(middle.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COPY_SOURCE);
        scene.list->CopyBufferRegion(target.Get(), 100, middle.Get(), 16, 1020);
    });
    Expect(!memcmp(data + 100, numbers.data() + 1, 1020), "bytes go through a buffer that only the GPU can use");
    void* nothing = nullptr;
    Expect(middle->Map(0, nullptr, &nothing) == E_INVALIDARG && !nothing, "and the CPU cannot map that one");
}

// ---- Textures and samplers ----

void TestTextures(Scene& scene) {
    ID3D12Device* device = scene.device;
    bool good = true;
    for (int level = 0; level < 7; ++level) {
        scene.Do([&] { scene.Clear(); scene.Start(); scene.Draw(AtLevel(level)); });
        good &= scene.Filled(kLevels[level]);
    }
    Expect(good, "smaller pictures use the right one of 7 levels");
    scene.Do([&] { scene.Clear(); scene.Start(); scene.Draw(AtLevel(1.5)); });
    Expect(scene.Filled({20, 135, 135}, 6), "between two levels, both are mixed");

    const auto shows = [&](const char* what, const Quad& quad, const Color& want) {
        scene.Do([&] { scene.Clear(); scene.Start(); scene.Draw(quad); });
        Expect(scene.Filled(want), what);
    };
    scene.Bind(2, scene.levels.Get(), 2, 2);
    shows("a view that starts at level 2", AtLevel(0, 2), kLevels[2]);
    shows("and ends at level 3", AtLevel(6, 2), kLevels[3]);
    scene.Bind(3, scene.levels.Get(), 4);
    shows("a view of all levels from 4 on", AtLevel(5, 3), kLevels[5]);

    auto desc = Sampler(D3D12_FILTER_MIN_MAG_MIP_LINEAR);
    const auto with = [&](UINT place) { device->CreateSampler(&desc, scene.At(scene.samplers, kSamplers, place)); return place; };
    desc.MipLODBias = 1;
    shows("a sampler that prefers smaller levels", AtLevel(2, 0, with(2)), kLevels[3]);
    desc.MipLODBias = 0;
    desc.MinLOD = 3;
    shows("a sampler that starts at level 3", AtLevel(0, 0, with(3)), kLevels[3]);
    desc.MinLOD = 0;
    desc.MaxLOD = 1;
    shows("a sampler that ends at level 1", AtLevel(5, 0, with(4)), kLevels[1]);

    // Eight times as many texels from top to bottom as from left to right.
    Quad tilted = AtLevel(0);
    tilted.v *= 8;
    shows("a tilted surface without anisotropy", tilted, kLevels[3]);
    desc = Sampler(D3D12_FILTER_ANISOTROPIC);
    desc.MaxAnisotropy = 16;
    tilted.sampler = with(5);
    shows("and with it, which keeps the sharp level", tilted, kLevels[0]);

    // Red and green halves, repeated twice from left to right. The places are in the four halves.
    const Color red = {250, 0, 0}, green = {0, 250, 0};
    const struct { const char* name; D3D12_TEXTURE_ADDRESS_MODE mode; Color want[4]; } modes[] = {
        {"a repeated texture", D3D12_TEXTURE_ADDRESS_MODE_WRAP, {red, green, red, green}},
        {"a mirrored texture", D3D12_TEXTURE_ADDRESS_MODE_MIRROR, {red, green, green, red}},
        {"a texture whose edge goes on", D3D12_TEXTURE_ADDRESS_MODE_CLAMP, {red, green, green, green}},
    };
    UINT place = 6;
    for (const auto& mode : modes) {
        desc = Sampler(D3D12_FILTER_MIN_MAG_MIP_POINT, mode.mode);
        device->CreateSampler(&desc, scene.At(scene.samplers, kSamplers, place));
        Quad quad;
        quad.u = 2;
        quad.texture = 1;
        quad.sampler = place++;
        scene.Do([&] { scene.Clear(); scene.Start(); scene.Draw(quad); });
        Expect(scene.Is(40, 100, mode.want[0]) && scene.Is(120, 100, mode.want[1]) && scene.Is(200, 100, mode.want[2]) && scene.Is(280, 100, mode.want[3]), mode.name);
    }

    // Close to the border between red and green, 5 pixels for each texel.
    Quad large;
    large.texture = 1;
    scene.Do([&] { scene.Clear(); scene.Start(); scene.Draw(large); });
    const Color mixed = scene.At(160, 10);
    large.sampler = 1;
    scene.Do([&] { scene.Clear(); scene.Start(); scene.Draw(large); });
    Expect(mixed[0] > 60 && mixed[1] > 60 && scene.Is(159, 10, red) && scene.Is(160, 10, green), "a smooth sampler mixes neighbours and a sharp one does not");

    // The badge covers the middle and is read with a static sampler. A second one beside it must not take its place.
    ComPtr<ID3D12Resource> badge;
    scene.Do([&] { badge = scene.Texture(2, 1, [](UINT, UINT x, UINT) { return x ? std::array<int, 4>{0, 0, 250, 255} : std::array<int, 4>{250, 250, 0, 255}; }); });
    scene.Bind(4, scene.levels.Get(), 0, UINT_MAX, badge.Get());
    const auto original = scene.root;
    for (const bool before : {false, true}) {
        RootDesc two;
        two.statics.insert(before ? two.statics.begin() : two.statics.end(), StaticSampler(7, D3D12_FILTER_MIN_MAG_MIP_LINEAR));
        Need(two.Create(device, scene.root), "a root signature with two static samplers");
        const auto pipeline = scene.Pipeline();
        scene.Do([&] { scene.Clear(); scene.Start(pipeline.Get()); scene.Draw(AtLevel(0, 4)); });
        Expect(scene.Is(20, 20, kLevels[0]) && scene.Is(158, 100, {250, 250, 0}) && scene.Is(161, 100, {0, 0, 250}), before ? "a static sampler after another one" : "a static sampler before another one");
    }
    scene.root = original;

    // Descriptors made in a heap that shaders do not see, copied in ranges that are cut differently on both sides.
    ComPtr<ID3D12DescriptorHeap> hidden;
    const D3D12_DESCRIPTOR_HEAP_DESC hidden_desc = {kTextures, 8, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
    Need(device->CreateDescriptorHeap(&hidden_desc, IID_PPV_ARGS(&hidden)), "CreateDescriptorHeap");
    Expect(hidden->GetGPUDescriptorHandleForHeapStart().ptr == 0, "a hidden heap has no address for the GPU");
    for (UINT i = 0; i < 3; ++i) {
        D3D12_SHADER_RESOURCE_VIEW_DESC view = {DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_SRV_DIMENSION_TEXTURE2D, D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING, {}};
        view.Texture2D = {i + 1, 1, 0, 0};
        device->CreateShaderResourceView(scene.levels.Get(), &view, scene.At(hidden, kTextures, i * 2));
        device->CreateShaderResourceView(scene.clear.Get(), nullptr, scene.At(hidden, kTextures, i * 2 + 1));
    }
    const D3D12_CPU_DESCRIPTOR_HANDLE to[2] = {scene.At(scene.textures, kTextures, 20), scene.At(scene.textures, kTextures, 30)};
    const D3D12_CPU_DESCRIPTOR_HANDLE from[3] = {scene.At(hidden, kTextures, 2), scene.At(hidden, kTextures, 0), scene.At(hidden, kTextures, 4)};
    const UINT to_sizes[2] = {3, 3}, from_sizes[3] = {2, 2, 2};
    device->CopyDescriptors(2, to, to_sizes, 3, from, from_sizes, kTextures);
    device->CopyDescriptorsSimple(2, scene.At(scene.textures, kTextures, 40), scene.At(hidden, kTextures, 4), kTextures);
    // Now 20 and 21 show level 2, 22 and 30 level 1, and 31 and 32 level 3.
    device->CopyDescriptorsSimple(1, scene.At(scene.textures, kTextures, 23), scene.At(scene.textures, kTextures, 30), kTextures);
    device->CopyDescriptorsSimple(1, scene.At(scene.textures, kTextures, 34), scene.At(scene.textures, kTextures, 31), kTextures);
    device->CopyDescriptorsSimple(1, scene.At(scene.textures, kTextures, 35), scene.At(scene.textures, kTextures, 32), kTextures);
    shows("copied descriptors", AtLevel(0, 10), kLevels[2]);
    shows("copied over the end of a range", AtLevel(0, 11), kLevels[1]);
    shows("copied into the second range", AtLevel(0, 17), kLevels[3]);
    shows("copied the simple way", AtLevel(0, 20), kLevels[3]);
}

// ---- Depth ----

void TestDepth(Scene& scene) {
    // Three rectangles nearer than, as far as and further than what is there already.
    const struct { D3D12_COMPARISON_FUNC function; const char* name; bool shown[3]; } functions[] = {
        {D3D12_COMPARISON_FUNC_NEVER, "never", {false, false, false}},        {D3D12_COMPARISON_FUNC_LESS, "less", {true, false, false}},
        {D3D12_COMPARISON_FUNC_EQUAL, "equal", {false, true, false}},         {D3D12_COMPARISON_FUNC_LESS_EQUAL, "less or equal", {true, true, false}},
        {D3D12_COMPARISON_FUNC_GREATER, "greater", {false, false, true}},     {D3D12_COMPARISON_FUNC_NOT_EQUAL, "not equal", {true, false, true}},
        {D3D12_COMPARISON_FUNC_GREATER_EQUAL, "greater or equal", {false, true, true}}, {D3D12_COMPARISON_FUNC_ALWAYS, "always", {true, true, true}},
    };
    const auto part = [](int index, float z, int level) {
        Quad quad = AtLevel(level);
        quad.left = -1 + static_cast<float>(index) * 0.5f;
        quad.right = quad.left + 0.5f;
        quad.u /= 4;
        quad.z = z;
        return quad;
    };
    const Color black = {0, 0, 0};
    for (const auto& f : functions) {
        const auto pipeline = scene.Pipeline([&](auto& d) { d.DepthStencilState.DepthFunc = f.function; });
        scene.Do([&] {
            scene.Clear(0.5f);
            scene.Start(pipeline.Get());
            for (int i = 0; i < 3; ++i) scene.Draw(part(i, 0.25f + 0.25f * static_cast<float>(i), 1));
        });
        bool good = true;
        for (UINT i = 0; i < 3; ++i) good &= scene.Is(40 + i * 80, 100, f.shown[i] ? kLevels[1] : black);
        Expect(good, std::string("the depth test \"") + f.name + "\"");
    }

    const auto no_write = scene.Pipeline([](auto& d) { d.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO; });
    const auto no_test = scene.Pipeline([](auto& d) { d.DepthStencilState.DepthEnable = FALSE; });
    const auto no_buffer = scene.Pipeline([](auto& d) { d.DepthStencilState = {}; d.DSVFormat = DXGI_FORMAT_UNKNOWN; });
    scene.Do([&] {
        scene.Clear();
        scene.Start();
        scene.Draw(part(0, 0.3f, 1));
        scene.Draw(part(0, 0.6f, 2));  // hidden behind the first
        scene.list->SetPipelineState(no_write.Get());
        scene.Draw(part(1, 0.3f, 1));
        scene.list->SetPipelineState(scene.normal.Get());
        scene.Draw(part(1, 0.6f, 2));  // shown, because the first left no depth
        scene.Draw(part(2, 0.3f, 1));
        scene.list->SetPipelineState(no_test.Get());
        scene.Draw(part(2, 0.6f, 2));  // shown, because nothing is tested
        scene.Draw(part(3, 0.3f, 1));
        scene.list->SetPipelineState(scene.normal.Get());
        scene.Draw(part(3, 0.6f, 2));  // shown, because the first was not tested and so left no depth
    });
    Expect(scene.Is(40, 100, kLevels[1]) && scene.Is(120, 100, kLevels[2]) && scene.Is(200, 100, kLevels[2]) && scene.Is(280, 100, kLevels[2]), "depth is written only when it should be");

    scene.Do([&] {
        scene.Clear();
        scene.Start();
        scene.Draw(part(0, 0.3f, 1));
        scene.list->ClearDepthStencilView(scene.depth_view, D3D12_CLEAR_FLAG_DEPTH, 1, 0, 0, nullptr);
        scene.Draw(part(0, 0.6f, 2));
        scene.Draw(part(1, 0.4f, 3));
    });
    Expect(scene.Is(40, 100, kLevels[2]), "clearing the depth between two draws");
    scene.Do([&] {  // no clear at all: colour and depth of the last submission are still there
        scene.Start();
        scene.Draw(part(1, 0.5f, 4));
        scene.Draw(part(2, 0.5f, 4));
    });
    Expect(scene.Is(40, 100, kLevels[2]) && scene.Is(120, 100, kLevels[3]) && scene.Is(200, 100, kLevels[4]), "depth stays for the next submission");
    scene.Do([&] { scene.Clear(0); scene.Start(no_buffer.Get()); scene.Draw(part(0, 0.5f, 1)); scene.list->SetPipelineState(scene.normal.Get()); scene.Draw(part(1, 0.5f, 1)); });
    Expect(scene.Is(40, 100, kLevels[1]) && scene.Is(120, 100, black), "a pipeline without a depth buffer beside one with it");
}

// ---- Vertices and indices ----

void TestMeshes(Scene& scene) {
    const auto shows = [&](const char* what, const std::function<void()>& draw, const Color& want) {
        scene.Do([&] { scene.Clear(); scene.Start(); scene.Arguments(AtLevel(1)); draw(); });
        Expect(scene.Filled(want), what);
    };
    const Color good = kLevels[1], nothing = {0, 0, 0};
    const auto corners = Scene::Corners({});
    std::vector<Vertex> many(10);  // four empty vertices, the rectangle, and two more
    std::copy(corners.begin(), corners.end(), many.begin() + 4);

    shows("32-bit indices", [&] {
        const auto vertices = scene.Vertices(corners.data(), 4);
        const auto indices = scene.Indices<uint32_t>({0, 1, 2, 2, 1, 3});
        scene.list->IASetVertexBuffers(0, 1, &vertices); scene.list->IASetIndexBuffer(&indices); scene.list->DrawIndexedInstanced(6, 1, 0, 0, 0);
    }, good);
    shows("a first index and a base vertex", [&] {
        const auto vertices = scene.Vertices(many.data(), many.size());
        const auto indices = scene.Indices<uint16_t>({9, 9, 9, 0, 1, 2, 2, 1, 3});
        scene.list->IASetVertexBuffers(0, 1, &vertices); scene.list->IASetIndexBuffer(&indices); scene.list->DrawIndexedInstanced(6, 1, 3, 4, 0);
    }, good);
    shows("a negative base vertex", [&] {
        const auto vertices = scene.Vertices(corners.data(), 4);
        const auto indices = scene.Indices<uint16_t>({1000, 1001, 1002, 1002, 1001, 1003});
        scene.list->IASetVertexBuffers(0, 1, &vertices); scene.list->IASetIndexBuffer(&indices); scene.list->DrawIndexedInstanced(6, 1, 0, -1000, 0);
    }, good);
    shows("a triangle strip with indices", [&] {
        const auto vertices = scene.Vertices(corners.data(), 4);
        const auto indices = scene.Indices<uint16_t>({0, 1, 2, 3});
        scene.list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        scene.list->IASetVertexBuffers(0, 1, &vertices); scene.list->IASetIndexBuffer(&indices); scene.list->DrawIndexedInstanced(4, 1, 0, 0, 0);
    }, good);
    shows("no draw beyond the end of the indices", [&] {
        const auto vertices = scene.Vertices(corners.data(), 4);
        auto indices = scene.Indices<uint16_t>({0, 1, 2, 2, 1, 3});
        indices.SizeInBytes = 4;
        scene.list->IASetVertexBuffers(0, 1, &vertices); scene.list->IASetIndexBuffer(&indices); scene.list->DrawIndexedInstanced(6, 1, 2, 0, 0);
    }, nothing);
    scene.Do([&] {
        scene.Clear(); scene.Start(); scene.Arguments(AtLevel(1));
        const auto vertices = scene.Vertices(corners.data(), 4);
        auto indices = scene.Indices<uint16_t>({0, 1, 2, 2, 1, 3});
        indices.SizeInBytes = 6;  // only the first triangle
        scene.list->IASetVertexBuffers(0, 1, &vertices); scene.list->IASetIndexBuffer(&indices); scene.list->DrawIndexedInstanced(6, 1, 0, 0, 0);
    });
    Expect(scene.Is(20, 20, good) && scene.Is(300, 180, nothing), "and of a draw that goes beyond the end, only the part before it");
    shows("vertices without indices, from the fifth on", [&] {
        const std::array<Vertex, 10> list = {{{}, {}, {}, {}, corners[0], corners[1], corners[2], corners[2], corners[1], corners[3]}};
        const auto vertices = scene.Vertices(list.data(), list.size());
        scene.list->IASetVertexBuffers(0, 1, &vertices); scene.list->DrawInstanced(6, 1, 4, 0);
    }, good);
    // Two rectangles from two buffers in one pass. The second buffer has larger steps.
    struct Wide { Vertex vertex; float unused[5]; };
    scene.Do([&] {
        scene.Clear(); scene.Start(); scene.Arguments(AtLevel(1));
        Quad left, right;
        left.right = right.left = 0;
        scene.Mesh(left);
        scene.list->DrawIndexedInstanced(6, 1, 0, 0, 0);
        const auto wide_corners = Scene::Corners(right);
        Wide wide[4] = {};
        for (size_t i = 0; i < 4; ++i) wide[i].vertex = wide_corners[i];
        const auto vertices = scene.Vertices(wide, 4);
        scene.list->IASetVertexBuffers(0, 1, &vertices);
        scene.list->DrawIndexedInstanced(6, 1, 0, 0, 0);
    });
    const Color dense = scene.At(280, 100);
    Expect(scene.Is(100, 100, scene.At(20, 20)) && dense[0] + dense[1] + dense[2] > 100, "changing the vertex buffer and its step between two draws");

    // Positions and the rest in two buffers, other formats, names in other cases and fixed offsets.
    const D3D12_INPUT_ELEMENT_DESC split[4] = {
        {"TexCoord", 0, DXGI_FORMAT_R32G32_FLOAT, 3, 8, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"position", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"Normal", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 3, 4, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"COLOR", 5, DXGI_FORMAT_R32G32_FLOAT, 9, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},  // which the shader does not read
    };
    const auto pipeline = scene.Pipeline([&](auto& d) { d.InputLayout = {split, 4}; });
    struct Rest { uint32_t unused, normal; float uv[2]; };
    scene.Do([&] {
        scene.Clear(); scene.Start(pipeline.Get()); scene.Arguments(AtLevel(1));
        const float to_light[4] = {0, 1, 0, 0};  // these normals point up, which bytes can store
        scene.list->SetGraphicsRoot32BitConstants(0, 4, to_light, 0);
        float positions[4][4];
        Rest rest[4];
        for (size_t i = 0; i < 4; ++i) {
            const Vertex& c = corners[i];
            const float position[4] = {c.position[0], c.position[1], c.position[2], 7};
            memcpy(positions[i], position, sizeof position);
            rest[i] = {0xffffffff, 0x0000ff00, {c.uv[0], c.uv[1]}};
        }
        const auto indices = scene.Indices<uint16_t>({0, 1, 2, 2, 1, 3});
        const D3D12_VERTEX_BUFFER_VIEW views[3] = {scene.Vertices(positions, 4), {}, scene.Vertices(rest, 4)};
        scene.list->IASetVertexBuffers(1, 3, views);
        scene.list->IASetIndexBuffer(&indices);
        scene.list->DrawIndexedInstanced(6, 1, 0, 0, 0);
    });
    Expect(scene.Filled(good), "vertex data from two buffers in three formats");

    const auto refuse = [&](const char* what, HRESULT want, const std::function<void(D3D12_INPUT_ELEMENT_DESC (&)[3])>& change) {
        D3D12_INPUT_ELEMENT_DESC layout[3] = {kLayout[0], kLayout[1], kLayout[2]};
        change(layout);
        auto desc = scene.PipelineDesc();
        desc.InputLayout = {layout, 3};
        ComPtr<ID3D12PipelineState> none;
        Expect(scene.device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&none)) == want && !none, std::string("a pipeline with ") + what + " is refused");
    };
    refuse("an input that the layout lacks", E_INVALIDARG, [](auto& l) { l[1].SemanticName = "TANGENT"; });
    refuse("data for each instance", E_NOTIMPL, [](auto& l) { l[1].InputSlotClass = D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA; });
    refuse("an untested vertex format", E_NOTIMPL, [](auto& l) { l[1].Format = DXGI_FORMAT_R16G16B16A16_FLOAT; });
}

// SV_VertexID does not include the base vertex in Direct3D. In Metal it does.
void TestVertexNumbers(Setup& setup) {
    Canvas canvas(setup);
    Arena arena(setup.device.Get(), 4096);
    const uint16_t indices[] = {77, 0, 1, 2};
    const D3D12_INDEX_BUFFER_VIEW view = {arena.Address(arena.Put(indices, sizeof indices)), sizeof indices, DXGI_FORMAT_R16_UINT};
    const auto pipeline = setup.Pipeline();
    canvas.Clear();
    canvas.Bind(pipeline.Get());
    canvas.list->IASetIndexBuffer(&view);
    canvas.list->DrawIndexedInstanced(3, 2, 1, 50, 6);
    canvas.Run();
    Expect(canvas.IsTriangle(), "vertices keep their number with a base vertex");
}

// ---- Root arguments ----

void TestArguments(Scene& scene) {
    ID3D12Device* device = scene.device;
    // Many draws in one list, each with other arguments: a mosaic of all levels at different brightness.
    constexpr int kColumns = 40, kRows = 25;
    scene.Do([&] {
        scene.Clear();
        scene.Start();
        for (int i = 0; i < kColumns * kRows; ++i) {
            const int x = i % kColumns, y = i / kColumns;
            Quad quad;
            quad.left = -1 + 2.0f * static_cast<float>(x) / kColumns;
            quad.right = quad.left + 2.0f / kColumns;
            quad.top = 1 - 2.0f * static_cast<float>(y) / kRows;
            quad.bottom = quad.top - 2.0f / kRows;
            const int level = i % 7;
            quad.u = quad.v = static_cast<float>(8 / 64.0 * exp2(level));
            quad.light = i % 3 ? 1.0f : 0.0f;
            scene.Draw(quad);
        }
    });
    int right = 0;
    for (int i = 0; i < kColumns * kRows; ++i) {
        Color want = kLevels[i % 7];
        if (i % 3 == 0) for (int& c : want) c = static_cast<int>(c * 0.35 + 0.5);
        right += scene.Is(static_cast<UINT>(i % kColumns * 8 + 4), static_cast<UINT>(i / kColumns * 8 + 4), want);
    }
    Expect(right == kColumns * kRows, "1000 draws with different arguments, " + std::to_string(right) + " correct");

    ComPtr<ID3D12RootSignature> equal;
    Need(RootDesc().Create(device, equal), "an equal root signature");
    scene.Do([&] {
        scene.Clear(); scene.Start();
        scene.Arguments(AtLevel(1)); scene.Mesh({});
        const float minus = -1, zero = 0;
        scene.list->SetGraphicsRoot32BitConstants(0, 1, &zero, 2);                // no light
        uint32_t bits = 0;
        memcpy(&bits, &minus, 4);
        scene.list->SetGraphicsRoot32BitConstant(0, bits, 2);                     // and light again
        scene.list->SetGraphicsRootSignature(equal.Get());                        // keeps all arguments
        scene.list->DrawIndexedInstanced(6, 1, 0, 0, 0);
    });
    Expect(scene.Filled(kLevels[1]), "single constants, and an equal root signature that keeps the arguments");

    // Another shape of the same thing: the constants of the object through a descriptor, those of the light by address.
    RootDesc other;
    D3D12_DESCRIPTOR_RANGE ranges[2] = {{D3D12_DESCRIPTOR_RANGE_TYPE_CBV, 1, 0, 0, 5}, {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 2, 0, 0, 1}};
    other.parameters.resize(3);
    other.parameters[0] = RootDesc::Table(&other.samplers, D3D12_SHADER_VISIBILITY_ALL);
    other.parameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    other.parameters[1].Descriptor = {1, 0};
    other.parameters[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    other.parameters[2] = RootDesc::Table(ranges, D3D12_SHADER_VISIBILITY_ALL);
    other.parameters[2].DescriptorTable.NumDescriptorRanges = 2;
    const auto original = scene.root;
    Need(other.Create(device, scene.root), "a root signature with a table of two ranges");
    const auto pipeline = scene.Pipeline();
    const Quad quad = AtLevel(4);
    const D3D12_CONSTANT_BUFFER_VIEW_DESC view = {scene.Constants(quad), 256};
    device->CreateConstantBufferView(&view, scene.At(scene.textures, kTextures, 55));  // the table starts at 50
    device->CreateShaderResourceView(scene.levels.Get(), nullptr, scene.At(scene.textures, kTextures, 51));
    device->CreateShaderResourceView(scene.clear.Get(), nullptr, scene.At(scene.textures, kTextures, 52));
    const float to_light[4] = {0, 0, -1, 0};
    scene.Do([&] {
        scene.Clear(); scene.Start(pipeline.Get()); scene.Mesh(quad);
        scene.list->SetGraphicsRootDescriptorTable(0, scene.GpuAt(scene.samplers, kSamplers, 0));
        scene.list->SetGraphicsRootConstantBufferView(1, scene.arena.Address(scene.arena.Put(to_light, 16)));
        scene.list->SetGraphicsRootDescriptorTable(2, scene.GpuAt(scene.textures, kTextures, 50));
        scene.list->DrawIndexedInstanced(6, 1, 0, 0, 0);
    });
    Expect(scene.Filled(kLevels[4]), "constants through a descriptor, and a table of two ranges with fixed places");
    scene.root = original;
}

// ---- The order of work on the GPU ----

// Metal does not see what shaders read through addresses and descriptors, so we must keep these in order ourselves.
void TestOrder(Scene& scene) {
    ID3D12Device* device = scene.device;
    constexpr UINT kRounds = 20, kBig = 8u << 20;
    const auto part = [](UINT round, int level) {
        Quad quad = AtLevel(level);
        quad.left = -1 + 2.0f * static_cast<float>(round) / kRounds;
        quad.right = quad.left + 2.0f / kRounds;
        quad.u /= kRounds;
        return quad;
    };
    const auto right = [&](UINT step) {
        UINT count = 0;
        for (UINT i = 0; i < kRounds; ++i) count += scene.Is(i * 16 + 8, 100, kLevels[(i * step) % 7]);
        return count;
    };

    // The constants are at the end of a large copy, so a draw that does not wait reads old ones.
    const auto constants = Make(device, D3D12_HEAP_TYPE_DEFAULT, BufferDesc(kBig), D3D12_RESOURCE_STATE_COPY_DEST);
    std::vector<UINT64> sources;
    for (UINT i = 0; i < 4; ++i) sources.push_back(scene.arena.Put(nullptr, kBig));
    UINT good = 0;
    for (UINT start = 0; start < kRounds; start += 4)
        scene.Do([&] {
            if (!start) scene.Clear();
            for (UINT i = 0; i < 4; ++i) {
                const Quad quad = part(start + i, static_cast<int>((start + i) * 3 % 7));
                const Object object = Scene::ObjectFor(quad);
                memcpy(scene.arena.data + sources[i] + kBig - 256, &object, sizeof object);
                scene.list->CopyBufferRegion(constants.Get(), 0, scene.arena.buffer.Get(), sources[i], kBig);
                scene.Transition(constants.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER);
                scene.Start();
                scene.Arguments(quad);
                scene.list->SetGraphicsRootConstantBufferView(2, constants->GetGPUVirtualAddress() + kBig - 256);
                scene.Mesh(quad);
                scene.list->DrawIndexedInstanced(6, 1, 0, 0, 0);
                scene.Transition(constants.Get(), D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER, D3D12_RESOURCE_STATE_COPY_DEST);
            }
        });
    good = right(3);
    Expect(good == kRounds, "a draw waits for the copy of its constants, " + std::to_string(good) + " of 20");

    // Draw into a texture, then read it through a descriptor, again and again in one list.
    const auto picture = Make(device, D3D12_HEAP_TYPE_DEFAULT, TargetDesc(), D3D12_RESOURCE_STATE_RENDER_TARGET);
    ComPtr<ID3D12DescriptorHeap> heap;
    const D3D12_DESCRIPTOR_HEAP_DESC heap_desc = {D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
    Need(device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&heap)), "CreateDescriptorHeap");
    const auto view = heap->GetCPUDescriptorHandleForHeapStart();
    device->CreateRenderTargetView(picture.Get(), nullptr, view);
    scene.Bind(6, picture.Get());
    scene.Do([&] {
        scene.Clear();
        for (UINT i = 0; i < kRounds; ++i) {
            scene.Start(nullptr, &view);
            scene.list->ClearDepthStencilView(scene.depth_view, D3D12_CLEAR_FLAG_DEPTH, 1, 0, 0, nullptr);
            for (int layer = 0; layer < 30; ++layer) scene.Draw(AtLevel(layer == 29 ? static_cast<int>(i * 5 % 7) : 0));
            scene.Transition(picture.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            scene.Start();
            Quad copy = part(i, 0);
            copy.u = copy.v = 1;
            copy.texture = 6;
            scene.Draw(copy);
            scene.Transition(picture.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
        }
    });
    good = right(5);
    Expect(good == kRounds, "a draw waits for the picture it reads, " + std::to_string(good) + " of 20");

    // Clear a texture and only read it. The second time, the pass that reads it has already begun.
    Quad left, other;
    left.right = other.left = 0;
    left.texture = other.texture = 6;
    const auto fill = [&](const Color& color) {
        const float numbers[4] = {static_cast<float>(color[0]) / 255, static_cast<float>(color[1]) / 255, static_cast<float>(color[2]) / 255, 1};
        scene.Transition(picture.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
        scene.list->ClearRenderTargetView(view, numbers, 0, nullptr);
        scene.Transition(picture.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    };
    scene.Do([&] {
        scene.Transition(picture.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        scene.Clear();
        fill(kLevels[3]);
        scene.Start();
        scene.Draw(left);
        fill(kLevels[4]);
        scene.Draw(other);
    });
    Expect(scene.Is(80, 100, kLevels[3]) && scene.Is(240, 100, kLevels[4]), "a texture that is only cleared and then read");
}

// ---- Addresses, threads and mistakes ----

void TestAddresses(Scene& scene) {
    std::vector<ComPtr<ID3D12Resource>> buffers;
    UINT64 all = 0;
    for (UINT i = 1; i <= 64; ++i) {
        buffers.push_back(Make(scene.device, i % 2 ? D3D12_HEAP_TYPE_UPLOAD : D3D12_HEAP_TYPE_DEFAULT, BufferDesc(i * 24), D3D12_RESOURCE_STATE_GENERIC_READ));
        all |= buffers.back()->GetGPUVirtualAddress();
    }
    // Constant buffers must start at multiples of 256, and programs count from the start of their buffer.
    Expect(all % 256 == 0, "every buffer starts at a multiple of 256");
}

void TestThreads(Setup& setup) {
    std::vector<int> good(4, 0);
    std::vector<std::thread> threads;
    for (size_t t = 0; t < good.size(); ++t)
        threads.emplace_back([&, t] {
            Canvas canvas(setup);
            ComPtr<ID3D12Fence> fence;
            Need(setup.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)), "CreateFence");
            Need(canvas.list->Close(), "Close");
            for (UINT64 round = 1; round <= 40; ++round) {
                // Buffers come and go on every thread while the others look for theirs by address.
                Arena arena(setup.device.Get(), 65536);
                const auto indices = std::array<uint16_t, 3>{0, 1, 2};
                const D3D12_INDEX_BUFFER_VIEW view = {arena.Address(arena.Put(indices.data(), 6)), 6, DXGI_FORMAT_R16_UINT};
                const auto pipeline = setup.Pipeline();
                canvas.Again();
                canvas.Clear();
                canvas.Bind(pipeline.Get());
                canvas.list->IASetIndexBuffer(&view);
                canvas.list->DrawIndexedInstanced(3, 1, 0, 0, 0);
                canvas.Copy();
                Need(canvas.list->Close(), "Close");
                ID3D12CommandList* lists[] = {canvas.list.Get()};
                setup.queue->ExecuteCommandLists(1, lists);
                Need(setup.queue->Signal(fence.Get(), round), "Signal");
                Need(fence->SetEventOnCompletion(round, nullptr), "wait");
                good[t] += canvas.IsTriangle();
            }
        });
    for (auto& thread : threads) thread.join();
    int total = 0;
    for (const int count : good) total += count;
    Expect(total == 160, "four threads make, use and release buffers, " + std::to_string(total) + " of 160 pictures correct");
}

void TestMistakes(Scene& scene) {
    ID3D12GraphicsCommandList* list = scene.list;
    const auto wrong = [&](const char* what, HRESULT want, const std::function<void()>& record) {
        scene.canvas.Again();
        scene.Start();
        scene.Arguments({});
        scene.Mesh({});
        record();
        Expect(list->Close() == want, what);
    };
    const float numbers[8] = {};
    const D3D12_GPU_VIRTUAL_ADDRESS end = scene.arena.Address(scene.arena.size);
    wrong("a correct list closes", S_OK, [&] { list->DrawIndexedInstanced(6, 1, 0, 0, 0); });
    wrong("constants for a parameter that is a table", E_INVALIDARG, [&] { list->SetGraphicsRoot32BitConstants(1, 1, numbers, 0); });
    wrong("too many constants", E_INVALIDARG, [&] { list->SetGraphicsRoot32BitConstants(0, 4, numbers, 1); });
    wrong("a parameter that does not exist", E_INVALIDARG, [&] { list->SetGraphicsRootConstantBufferView(4, 0); });
    wrong("a constant buffer at a wrong address", E_INVALIDARG, [&] { list->SetGraphicsRootConstantBufferView(2, scene.arena.Address(16)); });
    wrong("a table for a parameter that is an address", E_INVALIDARG, [&] { list->SetGraphicsRootDescriptorTable(2, {}); });
    wrong("vertices beyond the end of their buffer", E_INVALIDARG, [&] { const D3D12_VERTEX_BUFFER_VIEW view = {end - 64, 65, 32}; list->IASetVertexBuffers(0, 1, &view); });
    wrong("indices in no buffer at all", E_INVALIDARG, [&] { const D3D12_INDEX_BUFFER_VIEW view = {0x1000, 12, DXGI_FORMAT_R16_UINT}; list->IASetIndexBuffer(&view); });
    wrong("indices that start between two", E_INVALIDARG, [&] { const D3D12_INDEX_BUFFER_VIEW view = {scene.arena.Address(2), 12, DXGI_FORMAT_R32_UINT}; list->IASetIndexBuffer(&view); });
    wrong("a hidden descriptor heap", E_INVALIDARG, [&] { ID3D12DescriptorHeap* heap = scene.depths.Get(); list->SetDescriptorHeaps(1, &heap); });
    wrong("a draw without the depth buffer", E_INVALIDARG, [&] { list->OMSetRenderTargets(1, &scene.canvas.view, FALSE, nullptr); list->DrawIndexedInstanced(6, 1, 0, 0, 0); });
    wrong("a draw with the root signature of another pipeline", E_INVALIDARG, [&] { list->SetGraphicsRootSignature(scene.setup.root.Get()); list->DrawIndexedInstanced(6, 1, 0, 0, 0); });
    wrong("a copy beyond the end of a buffer", E_INVALIDARG, [&] { list->CopyBufferRegion(scene.canvas.readback.Get(), 0, scene.arena.buffer.Get(), scene.arena.size - 4, 8); });
    wrong("a copy of three bytes says it is missing", E_NOTIMPL, [&] { list->CopyBufferRegion(scene.canvas.readback.Get(), 0, scene.arena.buffer.Get(), 0, 3); });
    wrong("a picture that does not fit into its level", E_INVALIDARG, [&] {
        const D3D12_PLACED_SUBRESOURCE_FOOTPRINT place = {0, {DXGI_FORMAT_R8G8B8A8_UNORM, 33, 32, 1, 256}};
        scene.CopyIn(scene.levels.Get(), 1, place, 0, 0, nullptr);
    });

    const auto refuse = [&](const char* what, HRESULT want, D3D12_HEAP_TYPE type, D3D12_RESOURCE_STATES state, const D3D12_RESOURCE_DESC& desc) {
        D3D12_HEAP_PROPERTIES heap = {};
        heap.Type = type;
        ComPtr<ID3D12Resource> none;
        Expect(scene.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr, IID_PPV_ARGS(&none)) == want && !none, what);
    };
    auto texture = TargetDesc();
    texture.Flags = D3D12_RESOURCE_FLAG_NONE;
    refuse("a texture in upload memory", E_INVALIDARG, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, texture);
    refuse("upload memory in a wrong state", E_INVALIDARG, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_COPY_DEST, BufferDesc(256));
    texture.MipLevels = 10;
    refuse("a texture with too many levels", E_INVALIDARG, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST, texture);
    texture.MipLevels = 1;
    texture.Format = DXGI_FORMAT_BC1_UNORM;
    refuse("an untested texture format", E_NOTIMPL, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST, texture);
    auto buffer = BufferDesc(256);
    buffer.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    refuse("a buffer for unordered access", E_NOTIMPL, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST, buffer);
    ComPtr<ID3D12DescriptorHeap> heap;
    const D3D12_DESCRIPTOR_HEAP_DESC large = {kSamplers, 2049, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0}, target = {D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 1, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0};
    Expect(scene.device->CreateDescriptorHeap(&large, IID_PPV_ARGS(&heap)) == E_INVALIDARG && scene.device->CreateDescriptorHeap(&target, IID_PPV_ARGS(&heap)) == E_INVALIDARG, "descriptor heaps that Direct3D does not allow");
}

}  // namespace

int main() {
    Setup setup;
    const ULONG references = Count(setup.device.Get());
    TestRootSignatures(setup);
    {
        const auto scene = std::make_unique<Scene>(setup);
        TestCopies(*scene);
        TestTextures(*scene);
        TestDepth(*scene);
        TestMeshes(*scene);
        TestArguments(*scene);
        TestOrder(*scene);
        TestAddresses(*scene);
        TestMistakes(*scene);
    }
    TestVertexNumbers(setup);
    TestThreads(setup);
    setup.Finish();
    Expect(setup.device->GetDeviceRemovedReason() == S_OK, "the device is still well");
    Expect(Count(setup.device.Get()) == references, "every object let go of the device");
    printf(failures ? "FAILED %d\n" : "DONE, %d failures\n", failures);
    return failures ? 1 : 0;
}
