// A spinning, textured cube above a long floor, with nothing but Direct3D 12 and DXGI calls. Built for the Mac and for
// Windows from this one source, like the triangle.
//
// The cube is drawn before the floor, so the picture is only right when the depth test works. The floor runs far into
// the distance, and every smaller copy (mip level) of its texture has a colour of its own, so a wrong one is visible.
// The angle depends on the frame and not on the time, so every run draws the same pictures.
//
// Usage: d3d12_cube [--shaders FOLDER] [--frames N | --seconds N] [--save PREFIX]
//   --save   write the pictures of frames 20, 80 and 140 to PREFIX-1.bmp, PREFIX-2.bmp and PREFIX-3.bmp
#include "../triangle/platform.h"

#include <climits>
#include <cmath>
#include <cstdint>

#include "../common/program.h"

using namespace program;
using Microsoft::WRL::ComPtr;

namespace {

constexpr UINT kBuffers = 2, kWidth = 640, kHeight = 480;
constexpr DXGI_FORMAT kFormat = DXGI_FORMAT_R8G8B8A8_UNORM, kDepthFormat = DXGI_FORMAT_D32_FLOAT;
constexpr int kPictures[3] = {20, 80, 140};

struct Vertex { float position[3], normal[3], uv[2]; };
struct Matrix { float m[4][4]; };
struct Object { Matrix to_screen, to_world; float uv_scale[4]; };
constexpr UINT kObjectSize = (sizeof(Object) + 255) & ~255u;  // constant buffers start at multiples of 256

// Row vectors: a point times A times B is first A, then B.
Matrix operator*(const Matrix& a, const Matrix& b) {
    Matrix r = {};
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
            for (int k = 0; k < 4; ++k) r.m[i][j] += a.m[i][k] * b.m[k][j];
    return r;
}
Matrix Scale(float x, float y, float z) { return {{{x, 0, 0, 0}, {0, y, 0, 0}, {0, 0, z, 0}, {0, 0, 0, 1}}}; }
Matrix Move(float x, float y, float z) { return {{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {x, y, z, 1}}}; }
Matrix TurnY(double a) { const float s = static_cast<float>(sin(a)), c = static_cast<float>(cos(a)); return {{{c, 0, -s, 0}, {0, 1, 0, 0}, {s, 0, c, 0}, {0, 0, 0, 1}}}; }
Matrix TurnX(double a) { const float s = static_cast<float>(sin(a)), c = static_cast<float>(cos(a)); return {{{1, 0, 0, 0}, {0, c, s, 0}, {0, -s, c, 0}, {0, 0, 0, 1}}}; }
Matrix Perspective(float aspect, float near_z, float far_z) {
    const float scale = 1.6f, depth = far_z / (far_z - near_z);
    return {{{scale / aspect, 0, 0, 0}, {0, scale, 0, 0}, {0, 0, depth, 1}, {0, 0, -near_z * depth, 0}}};
}

// Six faces of four corners. Each face needs its own, because the normals differ.
void MakeCube(std::vector<Vertex>& vertices, std::vector<uint16_t>& indices) {
    for (int face = 0; face < 6; ++face) {
        const int axis = face / 2;
        const float side = face % 2 ? 1.0f : -1.0f;
        for (int corner = 0; corner < 4; ++corner) {
            const float u = corner & 1 ? 1.0f : 0.0f, v = corner & 2 ? 1.0f : 0.0f;
            Vertex vertex = {};
            vertex.position[axis] = vertex.normal[axis] = side;
            vertex.position[(axis + 1) % 3] = (u * 2 - 1) * side;
            vertex.position[(axis + 2) % 3] = v * 2 - 1;
            vertex.uv[0] = u;
            vertex.uv[1] = v;
            vertices.push_back(vertex);
        }
        for (const int i : {0, 1, 2, 2, 1, 3}) indices.push_back(static_cast<uint16_t>(face * 4 + i));
    }
}

struct Level { UINT size; std::vector<uint8_t> rgba; };

// A checkerboard. Each smaller level is drawn anew, in another tint.
std::vector<Level> MakePattern(UINT size) {
    static constexpr uint8_t kTints[9][3] = {{235, 235, 235}, {255, 150, 90}, {120, 220, 110}, {110, 160, 255}, {250, 220, 80},
                                             {220, 110, 220}, {90, 220, 220}, {200, 80, 80},   {255, 255, 255}};
    std::vector<Level> levels;
    for (UINT level = 0; size; ++level, size /= 2) {
        Level made = {size, std::vector<uint8_t>(size * size * 4u)};
        const UINT cell = std::max(size / 8, 1u);
        for (UINT y = 0; y < size; ++y)
            for (UINT x = 0; x < size; ++x)
                for (UINT c = 0; c < 4; ++c)
                    made.rgba[(y * size + x) * 4 + c] = c == 3 ? 255 : static_cast<uint8_t>((x / cell + y / cell) % 2 ? kTints[level][c] : kTints[level][c] / 3);
        levels.push_back(made);
    }
    return levels;
}

// The letter F, which looks different turned and mirrored in every way. Empty places are transparent.
std::vector<Level> MakeBadge() {
    static constexpr const char* kRows[8] = {"........", ".#####..", ".#......", ".####...", ".#......", ".#......", ".#......", "........"};
    Level made = {8, std::vector<uint8_t>(8 * 8 * 4)};
    for (size_t y = 0; y < 8; ++y)
        for (size_t x = 0; x < 8; ++x)
            if (kRows[y][x] == '#') {
                const uint8_t red[4] = {220, 30, 40, 255};
                memcpy(&made.rgba[(y * 8 + x) * 4], red, 4);
            }
    return {made};
}

D3D12_HEAP_PROPERTIES Heap(D3D12_HEAP_TYPE type) { D3D12_HEAP_PROPERTIES heap = {}; heap.Type = type; return heap; }
D3D12_RESOURCE_DESC BufferDesc(UINT64 size) {
    D3D12_RESOURCE_DESC desc = {};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width = size;
    desc.Height = desc.DepthOrArraySize = desc.MipLevels = 1;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    return desc;
}
D3D12_RESOURCE_DESC TextureDesc(UINT width, UINT height, UINT levels, DXGI_FORMAT format, D3D12_RESOURCE_FLAGS flags) {
    D3D12_RESOURCE_DESC desc = {};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = width;
    desc.Height = height;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = static_cast<UINT16>(levels);
    desc.Format = format;
    desc.SampleDesc.Count = 1;
    desc.Flags = flags;
    return desc;
}

}  // namespace

int main(int argc, char** argv) {
#ifdef TRIANGLE_DXIL_FOLDER
    std::string shaders = TRIANGLE_DXIL_FOLDER;
#else
    std::string shaders = ".";
#endif
    int frames = 0;
    double seconds = 0;
    const char* save = nullptr;
    for (int i = 1; i < argc; ++i) {
        const bool more = i + 1 < argc;
        if (!strcmp(argv[i], "--shaders") && more) shaders = argv[++i];
        else if (!strcmp(argv[i], "--frames") && more) frames = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--seconds") && more) seconds = atof(argv[++i]);
        else if (!strcmp(argv[i], "--save") && more) save = argv[++i];
        else Fail((std::string("unknown option ") + argv[i]).c_str(), E_INVALIDARG);
    }
    const bool test = frames > 0 || seconds > 0;
    if (!platform::OpenWindow("Ironveil: Direct3D 12 cube", kWidth, kHeight, test)) Fail("cannot open a window", E_FAIL);

    // ---- Device, queue, swap chain ----
    ComPtr<IDXGIFactory4> factory;
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    CHECK(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)));
    CHECK(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)));
    const D3D12_COMMAND_QUEUE_DESC queue_desc = {};
    CHECK(device->CreateCommandQueue(&queue_desc, IID_PPV_ARGS(&queue)));
    DXGI_SWAP_CHAIN_DESC1 chain = {};
    chain.Width = kWidth;
    chain.Height = kHeight;
    chain.Format = kFormat;
    chain.SampleDesc.Count = 1;
    chain.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    chain.BufferCount = kBuffers;
    chain.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    ComPtr<IDXGISwapChain1> swapchain1;
    ComPtr<IDXGISwapChain3> swapchain;
    CHECK(factory->CreateSwapChainForHwnd(queue.Get(), platform::WindowHandle(), &chain, nullptr, nullptr, &swapchain1));
    CHECK(swapchain1.As(&swapchain));

    ComPtr<ID3D12Fence> fence;
    UINT64 last_value = 0, frame_values[kBuffers] = {};
    CHECK(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)));
    const auto wait_for = [&](UINT64 value) { if (fence->GetCompletedValue() < value) CHECK(fence->SetEventOnCompletion(value, nullptr)); };
    const auto signal = [&] { CHECK(queue->Signal(fence.Get(), ++last_value)); return last_value; };

    // ---- Descriptor heaps ----
    const auto make_heap = [&](D3D12_DESCRIPTOR_HEAP_TYPE type, UINT count, bool shaders_see_it) {
        D3D12_DESCRIPTOR_HEAP_DESC desc = {type, count, shaders_see_it ? D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE : D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
        ComPtr<ID3D12DescriptorHeap> heap;
        CHECK(device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&heap)));
        return heap;
    };
    const auto at = [&](const ComPtr<ID3D12DescriptorHeap>& heap, D3D12_DESCRIPTOR_HEAP_TYPE type, UINT index) {
        D3D12_CPU_DESCRIPTOR_HANDLE handle = heap->GetCPUDescriptorHandleForHeapStart();
        handle.ptr += SIZE_T{index} * device->GetDescriptorHandleIncrementSize(type);
        return handle;
    };
    const auto targets = make_heap(D3D12_DESCRIPTOR_HEAP_TYPE_RTV, kBuffers, false);
    const auto depths = make_heap(D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 1, false);
    const auto textures = make_heap(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 8, true);
    const auto samplers = make_heap(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER, 2, true);
    constexpr UINT kFirstTexture = 3;  // not at the start, so that a wrong offset is noticed

    ComPtr<ID3D12Resource> back_buffers[kBuffers];
    for (UINT i = 0; i < kBuffers; ++i) {
        CHECK(swapchain->GetBuffer(i, IID_PPV_ARGS(&back_buffers[i])));
        device->CreateRenderTargetView(back_buffers[i].Get(), nullptr, at(targets, D3D12_DESCRIPTOR_HEAP_TYPE_RTV, i));
    }
    const auto make = [&](D3D12_HEAP_TYPE type, const D3D12_RESOURCE_DESC& desc, D3D12_RESOURCE_STATES state, const D3D12_CLEAR_VALUE* clear = nullptr) {
        const auto heap = Heap(type);
        ComPtr<ID3D12Resource> resource;
        CHECK(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, clear, IID_PPV_ARGS(&resource)));
        return resource;
    };
    D3D12_CLEAR_VALUE far_away = {};
    far_away.Format = kDepthFormat;
    far_away.DepthStencil.Depth = 1;
    const auto depth = make(D3D12_HEAP_TYPE_DEFAULT, TextureDesc(kWidth, kHeight, 1, kDepthFormat, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL), D3D12_RESOURCE_STATE_DEPTH_WRITE, &far_away);
    const auto depth_view = at(depths, D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 0);
    device->CreateDepthStencilView(depth.Get(), nullptr, depth_view);

    // ---- Root signature and pipeline ----
    const D3D12_DESCRIPTOR_RANGE texture_range = {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 2, 0, 0, D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND};
    const D3D12_DESCRIPTOR_RANGE sampler_range = {D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER, 1, 0, 0, D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND};
    D3D12_ROOT_PARAMETER parameters[4] = {};
    parameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    parameters[0].Constants = {1, 0, 4};
    parameters[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    parameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    parameters[1].DescriptorTable = {1, &texture_range};
    parameters[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    parameters[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    parameters[2].Descriptor = {0, 0};
    parameters[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;
    parameters[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    parameters[3].DescriptorTable = {1, &sampler_range};
    parameters[3].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_STATIC_SAMPLER_DESC sharp = {};
    sharp.Filter = D3D12_FILTER_MIN_MAG_MIP_POINT;
    sharp.AddressU = sharp.AddressV = sharp.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sharp.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
    sharp.MaxLOD = D3D12_FLOAT32_MAX;
    sharp.ShaderRegister = 1;
    sharp.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    const D3D12_ROOT_SIGNATURE_DESC root_desc = {4, parameters, 1, &sharp, D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT};
    ComPtr<ID3DBlob> root_blob, errors;
    ComPtr<ID3D12RootSignature> root;
    CHECK(D3D12SerializeRootSignature(&root_desc, D3D_ROOT_SIGNATURE_VERSION_1, &root_blob, &errors));
    CHECK(device->CreateRootSignature(0, root_blob->GetBufferPointer(), root_blob->GetBufferSize(), IID_PPV_ARGS(&root)));

    const auto vertex_shader = LoadShader(shaders, "cube.vertex.dxil"), pixel_shader = LoadShader(shaders, "cube.pixel.dxil");
    const D3D12_INPUT_ELEMENT_DESC layout[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, D3D12_APPEND_ALIGNED_ELEMENT, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, D3D12_APPEND_ALIGNED_ELEMENT, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
    };
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pipeline_desc = {};
    pipeline_desc.pRootSignature = root.Get();
    pipeline_desc.VS = {vertex_shader.data(), vertex_shader.size()};
    pipeline_desc.PS = {pixel_shader.data(), pixel_shader.size()};
    pipeline_desc.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    pipeline_desc.SampleMask = UINT_MAX;
    pipeline_desc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    pipeline_desc.RasterizerState.CullMode = D3D12_CULL_MODE_BACK;
    pipeline_desc.RasterizerState.DepthClipEnable = TRUE;
    pipeline_desc.DepthStencilState.DepthEnable = TRUE;
    pipeline_desc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
    pipeline_desc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS;
    pipeline_desc.InputLayout = {layout, 3};
    pipeline_desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pipeline_desc.NumRenderTargets = 1;
    pipeline_desc.RTVFormats[0] = kFormat;
    pipeline_desc.DSVFormat = kDepthFormat;
    pipeline_desc.SampleDesc.Count = 1;
    ComPtr<ID3D12PipelineState> pipeline;
    CHECK(device->CreateGraphicsPipelineState(&pipeline_desc, IID_PPV_ARGS(&pipeline)));

    ComPtr<ID3D12CommandAllocator> allocators[kBuffers];
    for (auto& allocator : allocators) CHECK(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator)));
    ComPtr<ID3D12GraphicsCommandList> list;
    CHECK(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocators[0].Get(), nullptr, IID_PPV_ARGS(&list)));

    // ---- Upload the mesh and the textures through memory that the CPU can write ----
    std::vector<ComPtr<ID3D12Resource>> uploads;  // must live until the GPU has copied from them
    const auto upload_buffer = [&](UINT64 size) {
        uploads.push_back(make(D3D12_HEAP_TYPE_UPLOAD, BufferDesc(size), D3D12_RESOURCE_STATE_GENERIC_READ));
        uint8_t* data = nullptr;
        CHECK(uploads.back()->Map(0, nullptr, reinterpret_cast<void**>(&data)));
        return data;
    };
    std::vector<Vertex> vertices;
    std::vector<uint16_t> indices;
    MakeCube(vertices, indices);
    const UINT64 vertex_size = vertices.size() * sizeof(Vertex), index_size = indices.size() * sizeof(uint16_t);
    const auto mesh = make(D3D12_HEAP_TYPE_DEFAULT, BufferDesc(vertex_size + index_size), D3D12_RESOURCE_STATE_COPY_DEST);
    uint8_t* mesh_data = upload_buffer(vertex_size + index_size);
    memcpy(mesh_data, vertices.data(), vertex_size);
    memcpy(mesh_data + vertex_size, indices.data(), index_size);
    list->CopyBufferRegion(mesh.Get(), 0, uploads.back().Get(), 0, vertex_size + index_size);
    auto ready = Transition(mesh.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER | D3D12_RESOURCE_STATE_INDEX_BUFFER);
    list->ResourceBarrier(1, &ready);

    const auto upload_texture = [&](const std::vector<Level>& levels, UINT slot) {
        const auto count = static_cast<UINT>(levels.size());
        const auto desc = TextureDesc(levels[0].size, levels[0].size, count, kFormat, D3D12_RESOURCE_FLAG_NONE);
        const auto texture = make(D3D12_HEAP_TYPE_DEFAULT, desc, D3D12_RESOURCE_STATE_COPY_DEST);
        std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> places(count);
        std::vector<UINT> rows(count);
        std::vector<UINT64> row_sizes(count);
        UINT64 total = 0;
        device->GetCopyableFootprints(&desc, 0, count, 0, places.data(), rows.data(), row_sizes.data(), &total);
        uint8_t* data = upload_buffer(total);
        for (UINT i = 0; i < count; ++i) {
            for (UINT y = 0; y < rows[i]; ++y)
                memcpy(data + places[i].Offset + y * places[i].Footprint.RowPitch, levels[i].rgba.data() + y * row_sizes[i], static_cast<size_t>(row_sizes[i]));
            D3D12_TEXTURE_COPY_LOCATION to = {}, from = {};
            to.pResource = texture.Get();
            to.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            to.SubresourceIndex = i;
            from.pResource = uploads.back().Get();
            from.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            from.PlacedFootprint = places[i];
            list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
        }
        const auto barrier = Transition(texture.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        list->ResourceBarrier(1, &barrier);
        D3D12_SHADER_RESOURCE_VIEW_DESC view = {};
        view.Format = kFormat;
        view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        view.Texture2D.MipLevels = count;
        device->CreateShaderResourceView(texture.Get(), &view, at(textures, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, slot));
        return texture;
    };
    const auto pattern = upload_texture(MakePattern(256), kFirstTexture);
    const auto badge = upload_texture(MakeBadge(), kFirstTexture + 1);
    D3D12_SAMPLER_DESC smooth = {};
    smooth.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
    smooth.AddressU = smooth.AddressV = smooth.AddressW = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
    smooth.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
    smooth.MaxLOD = D3D12_FLOAT32_MAX;
    device->CreateSampler(&smooth, at(samplers, D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER, 1));
    CHECK(list->Close());
    ID3D12CommandList* lists[] = {list.Get()};
    queue->ExecuteCommandLists(1, lists);
    wait_for(signal());
    uploads.clear();

    // Two objects for each back buffer. The memory stays mapped and is written while the GPU draws the other frame.
    const auto constants = make(D3D12_HEAP_TYPE_UPLOAD, BufferDesc(UINT64{kObjectSize} * 2 * kBuffers), D3D12_RESOURCE_STATE_GENERIC_READ);
    uint8_t* constant_data = nullptr;
    CHECK(constants->Map(0, nullptr, reinterpret_cast<void**>(&constant_data)));

    // ---- Draw ----
    constexpr int kWarm = 30;  // the speed counts from this picture on, without the start of the program
    const double start = platform::Seconds();
    double warm = start;
    int frame = 0, saved = 0;
    while (platform::PumpEvents()) {
        if (frame == kWarm) warm = platform::Seconds();
        if ((frames && frame == frames) || (seconds > 0 && platform::Seconds() - start >= seconds)) break;
        const UINT index = swapchain->GetCurrentBackBufferIndex();
        wait_for(frame_values[index]);
        CHECK(allocators[index]->Reset());
        CHECK(list->Reset(allocators[index].Get(), pipeline.Get()));

        const double angle = frame * 3.14159265358979 / 180;
        const Matrix camera = Move(0, -1.2f, 6) * Perspective(static_cast<float>(kWidth) / kHeight, 0.5f, 100);
        const Matrix cube = TurnY(angle) * TurnX(angle * 0.6) * Move(0, 1.3f, 0), floor = Scale(6, 0.1f, 40) * Move(0, -1.1f, 38);
        const Object objects[2] = {{cube * camera, cube, {1, 1, 0, 0}}, {floor * camera, floor, {40, 6, 0, 0}}};
        for (UINT i = 0; i < 2; ++i) memcpy(constant_data + (index * 2 + i) * kObjectSize, &objects[i], sizeof(Object));

        ID3D12Resource* picture = back_buffers[index].Get();
        const auto view = at(targets, D3D12_DESCRIPTOR_HEAP_TYPE_RTV, index);
        auto barrier = Transition(picture, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
        list->ResourceBarrier(1, &barrier);
        const D3D12_VIEWPORT viewport = {0, 0, kWidth, kHeight, 0, 1};
        const D3D12_RECT scissor = {0, 0, kWidth, kHeight};
        const float sky[4] = {0.1f, 0.15f, 0.25f, 1}, to_light[4] = {0.36f, 0.8f, -0.48f, 0};
        list->OMSetRenderTargets(1, &view, FALSE, &depth_view);
        list->ClearRenderTargetView(view, sky, 0, nullptr);
        list->ClearDepthStencilView(depth_view, D3D12_CLEAR_FLAG_DEPTH, 1, 0, 0, nullptr);
        list->RSSetViewports(1, &viewport);
        list->RSSetScissorRects(1, &scissor);
        ID3D12DescriptorHeap* heaps[] = {textures.Get(), samplers.Get()};
        list->SetDescriptorHeaps(2, heaps);
        list->SetGraphicsRootSignature(root.Get());
        list->SetGraphicsRoot32BitConstants(0, 4, to_light, 0);
        D3D12_GPU_DESCRIPTOR_HANDLE table = textures->GetGPUDescriptorHandleForHeapStart();
        table.ptr += UINT64{kFirstTexture} * device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        list->SetGraphicsRootDescriptorTable(1, table);
        table = samplers->GetGPUDescriptorHandleForHeapStart();
        table.ptr += device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
        list->SetGraphicsRootDescriptorTable(3, table);
        list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        const D3D12_VERTEX_BUFFER_VIEW vertex_view = {mesh->GetGPUVirtualAddress(), static_cast<UINT>(vertex_size), sizeof(Vertex)};
        const D3D12_INDEX_BUFFER_VIEW index_view = {mesh->GetGPUVirtualAddress() + vertex_size, static_cast<UINT>(index_size), DXGI_FORMAT_R16_UINT};
        list->IASetVertexBuffers(0, 1, &vertex_view);
        list->IASetIndexBuffer(&index_view);
        for (UINT i = 0; i < 2; ++i) {
            list->SetGraphicsRootConstantBufferView(2, constants->GetGPUVirtualAddress() + (index * 2 + i) * kObjectSize);
            list->DrawIndexedInstanced(static_cast<UINT>(indices.size()), 1, 0, 0, 0);
        }

        const bool keep = save && saved < 3 && frame == kPictures[saved];
        ComPtr<ID3D12Resource> readback;
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT place = {};
        D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_RENDER_TARGET;
        if (keep) {
            place.Footprint = {kFormat, kWidth, kHeight, 1, kWidth * 4};
            readback = make(D3D12_HEAP_TYPE_READBACK, BufferDesc(UINT64{kWidth} * 4 * kHeight), D3D12_RESOURCE_STATE_COPY_DEST);
            barrier = Transition(picture, state, D3D12_RESOURCE_STATE_COPY_SOURCE);
            state = D3D12_RESOURCE_STATE_COPY_SOURCE;
            list->ResourceBarrier(1, &barrier);
            D3D12_TEXTURE_COPY_LOCATION to = {}, from = {};
            to.pResource = readback.Get();
            to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            to.PlacedFootprint = place;
            from.pResource = picture;
            from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
        }
        barrier = Transition(picture, state, D3D12_RESOURCE_STATE_PRESENT);
        list->ResourceBarrier(1, &barrier);
        CHECK(list->Close());
        queue->ExecuteCommandLists(1, lists);
        if (keep) {
            wait_for(signal());
            void* data = nullptr;
            CHECK(readback->Map(0, nullptr, &data));
            SaveBmp((std::string(save) + "-" + std::to_string(++saved) + ".bmp").c_str(), static_cast<const unsigned char*>(data), place.Footprint.RowPitch, kWidth, kHeight);
            readback->Unmap(0, nullptr);
        }
        CHECK(swapchain->Present(1, 0));
        frame_values[index] = signal();
        ++frame;
    }
    wait_for(signal());
    CHECK(device->GetDeviceRemovedReason());
    if (save && saved < 3) Fail("the program ended before all pictures were saved", E_FAIL);
    const double now = platform::Seconds(), time = now - start;
    printf("frames=%d seconds=%.2f fps=%.1f\nDONE\n", frame, time, frame > kWarm ? (frame - kWarm) / (now - warm) : 0);
    platform::CloseWindow();
    return 0;
}
