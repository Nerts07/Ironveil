// What the tests of calculations and drawings share: a queue with buffers, views and pipelines, and a target for rectangles.
// Everything uses one root signature and the shaders of compute.hlsl.
#pragma once
#include <algorithm>
#include <array>
#include <map>

#include "d3d12_support.h"

namespace {  // each test program includes this once

using Numbers = std::vector<uint32_t>;
constexpr D3D12_RESOURCE_STATES kCommon = D3D12_RESOURCE_STATE_COMMON, kWritten = D3D12_RESOURCE_STATE_UNORDERED_ACCESS, kArguments = D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT;
constexpr D3D12_RESOURCE_STATES kFrom = D3D12_RESOURCE_STATE_COPY_SOURCE, kTo = D3D12_RESOURCE_STATE_COPY_DEST, kRead = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
constexpr auto kViews = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;

// Numbers without a pattern, the same in every run.
Numbers Noise(size_t count, uint32_t seed = 1) {
    Numbers numbers(count);
    for (uint32_t& n : numbers) {
        seed = seed * 1664525u + 1013904223u;
        n = seed ^ seed >> 15;
    }
    return numbers;
}

template <typename T>
void ExpectSame(const std::vector<T>& got, const std::vector<T>& want, const std::string& what) {
    size_t wrong = got.size() == want.size() ? 0 : 1;
    for (size_t i = 0; i < std::min(got.size(), want.size()); ++i)
        if (memcmp(&got[i], &want[i], sizeof(T)) && ++wrong <= 3) {
            if constexpr (std::is_floating_point_v<T>) printf("  number %zu: got %g expected %g\n", i, static_cast<double>(got[i]), static_cast<double>(want[i]));
            else printf("  number %zu: got %llx expected %llx\n", i, static_cast<unsigned long long>(got[i]), static_cast<unsigned long long>(want[i]));
        }
    Expect(!wrong, what + (wrong ? ", " + std::to_string(wrong) + " of " + std::to_string(want.size()) + " wrong" : ""));
}

// ---- What every test needs ----

// Which numbers, buffers and views a shader gets.
struct Inputs {
    std::array<uint32_t, 8> numbers = {};
    D3D12_GPU_VIRTUAL_ADDRESS factors = 0, source = 0, target = 0;
    UINT reads = 0, writes = 0;  // where its four views of each kind begin
};

struct Lab {
    Setup& setup;
    ID3D12Device* device;
    D3D12_COMMAND_LIST_TYPE type;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12DescriptorHeap> views, hidden, samplers;  // the same views twice: for shaders, and for clears
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> fence;
    ComPtr<ID3D12Resource> readback;
    const uint8_t* data = nullptr;
    Arena arena;
    std::map<std::string, ComPtr<ID3D12PipelineState>> pipelines;
    UINT64 value = 0;
    UINT used = 0;  // views
    bool newer_barriers = false;  // how Wait says what it wants
    static constexpr UINT kViewCount = 1024;
    static constexpr UINT64 kReadSize = 4u << 20;

    explicit Lab(Setup& s, D3D12_COMMAND_LIST_TYPE kind = D3D12_COMMAND_LIST_TYPE_DIRECT, UINT64 memory = 16u << 20) : setup(s), device(s.device.Get()), type(kind), arena(device, memory) {
        if (kind == D3D12_COMMAND_LIST_TYPE_DIRECT) queue = s.queue;
        else {
            D3D12_COMMAND_QUEUE_DESC desc = {};
            desc.Type = kind;
            Need(device->CreateCommandQueue(&desc, IID_PPV_ARGS(&queue)), "a compute queue");
        }
        Need(MakeRoot(root), "the root signature of the compute shaders");
        const auto heap = [&](D3D12_DESCRIPTOR_HEAP_TYPE which, UINT count, D3D12_DESCRIPTOR_HEAP_FLAGS flags, ComPtr<ID3D12DescriptorHeap>& result) {
            const D3D12_DESCRIPTOR_HEAP_DESC desc = {which, count, flags, 0};
            Need(device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&result)), "CreateDescriptorHeap");
        };
        heap(kViews, kViewCount, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, views);
        heap(kViews, kViewCount, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, hidden);
        heap(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER, 1, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, samplers);
        D3D12_SAMPLER_DESC smooth = {};
        smooth.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
        smooth.AddressU = smooth.AddressV = smooth.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        smooth.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
        smooth.MaxLOD = D3D12_FLOAT32_MAX;
        device->CreateSampler(&smooth, samplers->GetCPUDescriptorHandleForHeapStart());
        Need(device->CreateCommandAllocator(type, IID_PPV_ARGS(&allocator)), "CreateCommandAllocator");
        Need(device->CreateCommandList(0, type, allocator.Get(), nullptr, IID_PPV_ARGS(&list)), "CreateCommandList");
        Need(list->Close(), "Close");
        Need(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)), "CreateFence");
        readback = Make(device, D3D12_HEAP_TYPE_READBACK, BufferDesc(kReadSize), kTo);
        void* mapped = nullptr;
        Need(readback->Map(0, nullptr, &mapped), "Map");
        data = static_cast<const uint8_t*>(mapped);
    }

    // A test can change the parameters or the static sampler.
    HRESULT MakeRoot(ComPtr<ID3D12RootSignature>& result, const std::function<void(D3D12_ROOT_PARAMETER (&)[7])>& change = {}, const std::function<void(D3D12_STATIC_SAMPLER_DESC&)>& change_sampler = {}) const {
        const D3D12_DESCRIPTOR_RANGE reads = {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 4, 0, 0, 0}, writes = {D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 4, 0, 0, 0}, smooth = {D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER, 1, 0, 0, 0};
        D3D12_ROOT_PARAMETER parameters[7] = {};
        parameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        parameters[0].Constants = {0, 0, 8};
        parameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        parameters[1].Descriptor = {1, 0};
        const D3D12_DESCRIPTOR_RANGE* ranges[] = {&reads, &writes, &smooth};
        const int tables[] = {2, 3, 6};
        for (int i = 0; i < 3; ++i) {
            parameters[tables[i]].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            parameters[tables[i]].DescriptorTable = {1, ranges[i]};
        }
        parameters[4].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
        parameters[4].Descriptor = {8, 0};
        parameters[5].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
        parameters[5].Descriptor = {8, 0};
        if (change) change(parameters);
        D3D12_STATIC_SAMPLER_DESC sharp = {};
        sharp.Filter = D3D12_FILTER_MIN_MAG_MIP_POINT;
        sharp.AddressU = sharp.AddressV = sharp.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        sharp.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
        sharp.MaxLOD = D3D12_FLOAT32_MAX;
        sharp.ShaderRegister = 1;
        if (change_sampler) change_sampler(sharp);
        const D3D12_ROOT_SIGNATURE_DESC desc = {7, parameters, 1, &sharp, D3D12_ROOT_SIGNATURE_FLAG_NONE};
        ComPtr<ID3DBlob> blob;
        if (const HRESULT hr = D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, nullptr); FAILED(hr)) return hr;
        return device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(result.ReleaseAndGetAddressOf()));
    }

    // Records, runs and waits.
    void Do(const std::function<void()>& record) {
        Need(allocator->Reset(), "reset the allocator");
        Need(list->Reset(allocator.Get(), nullptr), "reset the list");
        ID3D12DescriptorHeap* heaps[] = {views.Get(), samplers.Get()};
        list->SetDescriptorHeaps(2, heaps);
        record();
        Need(list->Close(), "Close");
        ID3D12CommandList* lists[] = {list.Get()};
        queue->ExecuteCommandLists(1, lists);
        Need(queue->Signal(fence.Get(), ++value), "Signal");
        Need(fence->SetEventOnCompletion(value, nullptr), "wait for the GPU");
        Need(device->GetDeviceRemovedReason(), "the device after a list");
    }

    ID3D12PipelineState* Compute(const std::string& shader) {
        auto& pipeline = pipelines[shader];
        if (!pipeline) {
            const Bytes code = Load(("compute." + shader + ".dxil").c_str());
            D3D12_COMPUTE_PIPELINE_STATE_DESC desc = {};
            desc.pRootSignature = root.Get();
            desc.CS = {code.data(), code.size()};
            Need(device->CreateComputePipelineState(&desc, IID_PPV_ARGS(&pipeline)), ("the pipeline of " + shader).c_str());
        }
        return pipeline.Get();
    }

    // ---- Buffers. Between two lists they return to the common state, so only changes inside a list need a barrier ----

    ComPtr<ID3D12Resource> Buffer(UINT64 size, const void* content = nullptr) {  // zeros without content
        auto desc = BufferDesc(size);
        desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        const auto buffer = Make(device, D3D12_HEAP_TYPE_DEFAULT, desc, kCommon);
        Fill(buffer.Get(), 0, size, content);
        return buffer;
    }
    template <typename T>
    ComPtr<ID3D12Resource> Buffer(const std::vector<T>& content) { return Buffer(content.size() * sizeof(T), content.data()); }
    void Fill(ID3D12Resource* buffer, UINT64 offset, UINT64 size, const void* content) {
        arena.used = 0;  // nothing is running now
        const UINT64 from = arena.Put(content, size);
        if (!content) memset(arena.data + from, 0, size);
        Do([&] { list->CopyBufferRegion(buffer, offset, arena.buffer.Get(), from, size); });
    }
    template <typename T = uint32_t>
    std::vector<T> Get(ID3D12Resource* buffer, size_t count, UINT64 offset = 0) {
        std::vector<T> result(count);
        if (count * sizeof(T) > kReadSize) Need(E_OUTOFMEMORY, "the test's readback memory");
        Do([&] { list->CopyBufferRegion(readback.Get(), 0, buffer, offset, count * sizeof(T)); });
        memcpy(result.data(), data, count * sizeof(T));
        return result;
    }
    D3D12_GPU_VIRTUAL_ADDRESS Upload(const void* content, UINT64 size) { return arena.Address(arena.Put(content, size)); }

    // ---- Views ----

    UINT Take(UINT count = 4) {
        if (used + count > kViewCount) Need(E_OUTOFMEMORY, "the test's views");
        used += count;
        return used - count;
    }
    D3D12_CPU_DESCRIPTOR_HANDLE At(const ComPtr<ID3D12DescriptorHeap>& heap, UINT place) const {
        return {heap->GetCPUDescriptorHandleForHeapStart().ptr + SIZE_T{place} * device->GetDescriptorHandleIncrementSize(kViews)};
    }
    D3D12_GPU_DESCRIPTOR_HANDLE GpuAt(UINT place) const { return {views->GetGPUDescriptorHandleForHeapStart().ptr + UINT64{place} * device->GetDescriptorHandleIncrementSize(kViews)}; }

    static D3D12_SHADER_RESOURCE_VIEW_DESC ReadDesc(DXGI_FORMAT format, UINT64 first, UINT count, UINT stride, D3D12_BUFFER_SRV_FLAGS flags = D3D12_BUFFER_SRV_FLAG_NONE) {
        D3D12_SHADER_RESOURCE_VIEW_DESC desc = {};
        desc.Format = format;
        desc.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
        desc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        desc.Buffer = {first, count, stride, flags};
        return desc;
    }
    static D3D12_UNORDERED_ACCESS_VIEW_DESC WriteDesc(DXGI_FORMAT format, UINT64 first, UINT count, UINT stride, UINT64 counter = 0, D3D12_BUFFER_UAV_FLAGS flags = D3D12_BUFFER_UAV_FLAG_NONE) {
        D3D12_UNORDERED_ACCESS_VIEW_DESC desc = {};
        desc.Format = format;
        desc.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
        desc.Buffer = {first, count, stride, counter, flags};
        return desc;
    }
    void Read(UINT place, ID3D12Resource* buffer, const D3D12_SHADER_RESOURCE_VIEW_DESC& desc) { device->CreateShaderResourceView(buffer, &desc, At(views, place)); }
    void Write(UINT place, ID3D12Resource* buffer, const D3D12_UNORDERED_ACCESS_VIEW_DESC& desc, ID3D12Resource* counter = nullptr) {
        device->CreateUnorderedAccessView(buffer, counter, &desc, At(views, place));
        device->CreateUnorderedAccessView(buffer, counter, &desc, At(hidden, place));
    }
    // Items of a fixed size, plain bytes, and values with a format.
    void ReadItems(UINT place, ID3D12Resource* b, UINT stride, UINT64 first, UINT count) { Read(place, b, ReadDesc(DXGI_FORMAT_UNKNOWN, first, count, stride)); }
    void ReadBytes(UINT place, ID3D12Resource* b, UINT64 first, UINT count) { Read(place, b, ReadDesc(DXGI_FORMAT_R32_TYPELESS, first / 4, count / 4, 0, D3D12_BUFFER_SRV_FLAG_RAW)); }
    void ReadValues(UINT place, ID3D12Resource* b, DXGI_FORMAT format, UINT64 first, UINT count) { Read(place, b, ReadDesc(format, first, count, 0)); }
    void WriteItems(UINT place, ID3D12Resource* b, UINT stride, UINT64 first, UINT count, ID3D12Resource* counter = nullptr, UINT64 counter_offset = 0) {
        Write(place, b, WriteDesc(DXGI_FORMAT_UNKNOWN, first, count, stride, counter_offset), counter);
    }
    void WriteBytes(UINT place, ID3D12Resource* b, UINT64 first, UINT count) { Write(place, b, WriteDesc(DXGI_FORMAT_R32_TYPELESS, first / 4, count / 4, 0, 0, D3D12_BUFFER_UAV_FLAG_RAW)); }
    void WriteValues(UINT place, ID3D12Resource* b, DXGI_FORMAT format, UINT64 first, UINT count) { Write(place, b, WriteDesc(format, first, count, 0)); }

    // ---- Textures. They stay in the state for writing between lists ----

    ComPtr<ID3D12Resource> Texture(DXGI_FORMAT format, UINT width, UINT height, UINT levels) {
        auto desc = TargetDesc();
        desc.Width = width;
        desc.Height = height;
        desc.MipLevels = static_cast<UINT16>(levels);
        desc.Format = format;
        desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        return Make(device, D3D12_HEAP_TYPE_DEFAULT, desc, kWritten);
    }
    void ReadTexture(UINT place, ID3D12Resource* texture, UINT level = 0, UINT count = 1) {
        D3D12_SHADER_RESOURCE_VIEW_DESC desc = {};
        desc.Format = texture->GetDesc().Format;
        desc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        desc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        desc.Texture2D.MostDetailedMip = level;
        desc.Texture2D.MipLevels = count;
        Read(place, texture, desc);
    }
    void WriteTexture(UINT place, ID3D12Resource* texture, UINT level = 0) {
        D3D12_UNORDERED_ACCESS_VIEW_DESC desc = {};
        desc.Format = texture->GetDesc().Format;
        desc.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
        desc.Texture2D.MipSlice = level;
        Write(place, texture, desc);
    }
    void Transition(ID3D12Resource* resource, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to, UINT level = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES) {
        D3D12_RESOURCE_BARRIER barrier = {};
        barrier.Transition = {resource, level, from, to};
        list->ResourceBarrier(1, &barrier);
    }
    void Wait(ID3D12Resource* resource = nullptr) {  // what was written before must be there afterwards
        if (newer_barriers) {
            constexpr auto kAll = D3D12_BARRIER_SYNC_ALL_SHADING;
            constexpr auto kUnordered = D3D12_BARRIER_ACCESS_UNORDERED_ACCESS;
            const D3D12_GLOBAL_BARRIER global = {kAll, kAll, kUnordered, kUnordered};
            const D3D12_BUFFER_BARRIER buffer = {kAll, kAll, kUnordered, kUnordered, resource, 0, UINT64_MAX};
            D3D12_BARRIER_GROUP group = {};
            group.Type = resource ? D3D12_BARRIER_TYPE_BUFFER : D3D12_BARRIER_TYPE_GLOBAL;
            group.NumBarriers = 1;
            if (resource) group.pBufferBarriers = &buffer;
            else group.pGlobalBarriers = &global;
            ComPtr<ID3D12GraphicsCommandList7> newer;
            Need(list.As(&newer), "ID3D12GraphicsCommandList7");
            return newer->Barrier(1, &group);
        }
        D3D12_RESOURCE_BARRIER barrier = {};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        barrier.UAV.pResource = resource;
        list->ResourceBarrier(1, &barrier);
    }
    static UINT PixelSize(DXGI_FORMAT format) { return format == DXGI_FORMAT_R32G32B32A32_FLOAT ? 16 : format == DXGI_FORMAT_R16G16B16A16_FLOAT ? 8 : 4; }
    void CopyTexture(ID3D12Resource* texture, UINT level, ID3D12Resource* buffer, UINT64 offset, bool to_texture) {
        const auto desc = texture->GetDesc();
        const UINT width = std::max(static_cast<UINT>(desc.Width) >> level, 1u), height = std::max(desc.Height >> level, 1u);
        D3D12_TEXTURE_COPY_LOCATION picture = {}, bytes = {};
        picture.pResource = texture;
        picture.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        picture.SubresourceIndex = level;
        bytes.pResource = buffer;
        bytes.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        bytes.PlacedFootprint = {offset, {desc.Format, width, height, 1, Pitch(width, desc.Format)}};
        const auto state = to_texture ? kTo : kFrom;
        Transition(texture, kWritten, state);
        list->CopyTextureRegion(to_texture ? &picture : &bytes, 0, 0, 0, to_texture ? &bytes : &picture, nullptr);
        Transition(texture, state, kWritten);
    }
    static UINT Pitch(UINT width, DXGI_FORMAT format) { return (width * PixelSize(format) + 255) / 256 * 256; }
    void SetPicture(ID3D12Resource* texture, UINT level, const Numbers& words) {  // without gaps between the rows
        const auto desc = texture->GetDesc();
        const UINT width = std::max(static_cast<UINT>(desc.Width) >> level, 1u), height = std::max(desc.Height >> level, 1u), pitch = Pitch(width, desc.Format), row = width * PixelSize(desc.Format);
        arena.used = 0;
        const UINT64 from = arena.Put(nullptr, UINT64{pitch} * height, 512);
        for (UINT y = 0; y < height; ++y) memcpy(arena.data + from + y * pitch, reinterpret_cast<const uint8_t*>(words.data()) + y * row, row);
        Do([&] { CopyTexture(texture, level, arena.buffer.Get(), from, true); });
    }
    Numbers GetPicture(ID3D12Resource* texture, UINT level = 0) {
        const auto desc = texture->GetDesc();
        const UINT width = std::max(static_cast<UINT>(desc.Width) >> level, 1u), height = std::max(desc.Height >> level, 1u), pitch = Pitch(width, desc.Format), row = width * PixelSize(desc.Format);
        Do([&] { CopyTexture(texture, level, readback.Get(), 0, false); });
        Numbers words(row / 4 * height);
        for (UINT y = 0; y < height; ++y) memcpy(reinterpret_cast<uint8_t*>(words.data()) + y * row, data + y * pitch, row);
        return words;
    }

    // ---- Commands ----

    void Arguments(const Inputs& in) {
        list->SetComputeRootSignature(root.Get());
        list->SetComputeRoot32BitConstants(0, 8, in.numbers.data(), 0);
        if (in.factors) list->SetComputeRootConstantBufferView(1, in.factors);
        list->SetComputeRootDescriptorTable(2, GpuAt(in.reads));
        list->SetComputeRootDescriptorTable(3, GpuAt(in.writes));
        if (in.source) list->SetComputeRootShaderResourceView(4, in.source);
        if (in.target) list->SetComputeRootUnorderedAccessView(5, in.target);
        list->SetComputeRootDescriptorTable(6, samplers->GetGPUDescriptorHandleForHeapStart());
    }
    void Dispatch(const char* shader, const Inputs& in, UINT x, UINT y = 1, UINT z = 1) {
        list->SetPipelineState(Compute(shader));
        Arguments(in);
        list->Dispatch(x, y, z);
    }
};

// ---- Drawing ----

constexpr DXGI_FORMAT kDepthFormat = DXGI_FORMAT_D32_FLOAT;
struct Rectangle { float left, top, right, bottom; };

// A target with a depth buffer, and the way to draw rectangles into it.
struct Stage {
    Lab& lab;
    Canvas canvas;
    ComPtr<ID3D12Resource> depth;
    ComPtr<ID3D12DescriptorHeap> depths;
    D3D12_CPU_DESCRIPTOR_HANDLE depth_view;

    explicit Stage(Lab& l) : lab(l), canvas(l.setup) {
        Need(canvas.list->Close(), "Close");
        auto desc = TargetDesc();
        desc.Format = kDepthFormat;
        desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
        depth = Make(lab.device, D3D12_HEAP_TYPE_DEFAULT, desc, D3D12_RESOURCE_STATE_DEPTH_WRITE);
        const D3D12_DESCRIPTOR_HEAP_DESC heap = {D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 1, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
        Need(lab.device->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&depths)), "CreateDescriptorHeap");
        depth_view = depths->GetCPUDescriptorHandleForHeapStart();
        lab.device->CreateDepthStencilView(depth.Get(), nullptr, depth_view);
    }
    ID3D12PipelineState* Pipeline(const std::string& vertex, const std::string& pixel) {
        auto& pipeline = lab.pipelines[vertex + "+" + pixel];
        if (!pipeline) Need(MakePipeline(vertex, pixel, {}, pipeline), ("the pipeline of " + vertex + " and " + pixel).c_str());
        return pipeline.Get();
    }
    using Change = std::function<void(D3D12_GRAPHICS_PIPELINE_STATE_DESC&)>;
    HRESULT MakePipeline(const std::string& vertex, const std::string& pixel, const Change& change, ComPtr<ID3D12PipelineState>& result) const {
        const Bytes vs = Load(("compute." + vertex + ".dxil").c_str()), ps = pixel.empty() ? Bytes() : Load(("compute." + pixel + ".dxil").c_str());
        auto desc = lab.setup.PipelineDesc();
        desc.pRootSignature = lab.root.Get();
        desc.VS = {vs.data(), vs.size()};
        desc.PS = {ps.data(), ps.size()};
        desc.DSVFormat = kDepthFormat;
        desc.DepthStencilState.DepthEnable = TRUE;
        desc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
        desc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;
        if (change) change(desc);
        return lab.device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(result.ReleaseAndGetAddressOf()));
    }
    void Clear() {
        const float black[4] = {};
        lab.list->ClearRenderTargetView(canvas.view, black, 0, nullptr);
        lab.list->ClearDepthStencilView(depth_view, D3D12_CLEAR_FLAG_DEPTH, 1, 0, 0, nullptr);
    }
    // Everything that a draw needs. `first` is the first rectangle, and `z` its depth.
    void Start(const char* vertex, const char* pixel, D3D12_GPU_VIRTUAL_ADDRESS rectangles, D3D12_GPU_VIRTUAL_ADDRESS counts, uint32_t first = 0, float z = 0.5f, uint32_t extra = 0) {
        ID3D12GraphicsCommandList* list = lab.list.Get();
        const D3D12_VIEWPORT viewport = {0, 0, kWidth, kHeight, 0, 1};
        const D3D12_RECT scissor = {0, 0, kWidth, kHeight};
        list->SetPipelineState(Pipeline(vertex, pixel));
        list->SetGraphicsRootSignature(lab.root.Get());
        list->RSSetViewports(1, &viewport);
        list->RSSetScissorRects(1, &scissor);
        list->OMSetRenderTargets(1, &canvas.view, FALSE, &depth_view);
        list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        uint32_t numbers[8] = {first, 0, 0, 0, kWidth, kHeight, extra, 0};
        memcpy(&numbers[2], &z, 4);
        list->SetGraphicsRoot32BitConstants(0, 8, numbers, 0);
        list->SetGraphicsRootShaderResourceView(4, rectangles);
        list->SetGraphicsRootUnorderedAccessView(5, counts);
    }
    void Draw(uint32_t which, float z = 0.5f, uint32_t count = 1) {  // after Start
        uint32_t bits;
        memcpy(&bits, &z, 4);
        lab.list->SetGraphicsRoot32BitConstant(0, which, 0);
        lab.list->SetGraphicsRoot32BitConstant(0, bits, 2);
        lab.list->DrawInstanced(6, count, 0, 0);
    }
};

}  // namespace
