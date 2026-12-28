// What the tests of the Direct3D 12 frontend share: counting results, a device with a queue, and a texture to draw into.
#pragma once
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <string>
#include <vector>

#include "../common/expected_triangle.h"
#include "../triangle/platform.h"

using Microsoft::WRL::ComPtr;
using Bytes = std::vector<uint8_t>;

namespace {  // each test program includes this once

int failures = 0;
void Expect(bool ok, const std::string& what) {
    printf("%s %s\n", ok ? "PASS" : "FAIL", what.c_str());
    failures += !ok;
}
void Need(HRESULT hr, const char* what) {
    if (SUCCEEDED(hr)) return;
    printf("FAIL %s (HRESULT 0x%08x)\n", what, static_cast<unsigned>(hr));
    exit(1);
}
Bytes Load(const char* name) {
    std::ifstream file(std::string(TRIANGLE_DXIL_FOLDER) + "/" + name, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), {}};
}
ULONG Count(IUnknown* object) {
    object->AddRef();
    return object->Release();
}

constexpr UINT kWidth = 320, kHeight = 200, kPitch = 1280;  // a pitch that is a multiple of 256

struct Setup {
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12Fence> fence;
    UINT64 value = 0;
    Bytes vertex = Load("triangle.vertex.dxil"), pixel = Load("triangle.pixel.dxil");

    Setup() {
        Need(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)), "D3D12CreateDevice");
        const D3D12_COMMAND_QUEUE_DESC desc = {};
        Need(device->CreateCommandQueue(&desc, IID_PPV_ARGS(&queue)), "CreateCommandQueue");
        const D3D12_ROOT_SIGNATURE_DESC root_desc = {};
        ComPtr<ID3DBlob> blob;
        Need(D3D12SerializeRootSignature(&root_desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, nullptr), "D3D12SerializeRootSignature");
        Need(device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&root)), "CreateRootSignature");
        Need(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)), "CreateFence");
    }

    D3D12_GRAPHICS_PIPELINE_STATE_DESC PipelineDesc() const {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC desc = {};
        desc.pRootSignature = root.Get();
        desc.VS = {vertex.data(), vertex.size()};
        desc.PS = {pixel.data(), pixel.size()};
        desc.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        desc.SampleMask = UINT_MAX;
        desc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        desc.RasterizerState.CullMode = D3D12_CULL_MODE_BACK;
        desc.RasterizerState.DepthClipEnable = TRUE;
        desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        desc.NumRenderTargets = 1;
        desc.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count = 1;
        return desc;
    }
    ComPtr<ID3D12PipelineState> Pipeline(const std::function<void(D3D12_GRAPHICS_PIPELINE_STATE_DESC&)>& change = {}) const {
        auto desc = PipelineDesc();
        if (change) change(desc);
        ComPtr<ID3D12PipelineState> pipeline;
        Need(device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&pipeline)), "CreateGraphicsPipelineState");
        return pipeline;
    }
    void Finish() {
        Need(queue->Signal(fence.Get(), ++value), "Signal");
        Need(fence->SetEventOnCompletion(value, nullptr), "wait for the GPU");
    }
};

D3D12_RESOURCE_DESC TargetDesc() {
    D3D12_RESOURCE_DESC desc = {};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = kWidth;
    desc.Height = kHeight;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    return desc;
}
D3D12_RESOURCE_DESC BufferDesc(UINT64 size) {
    D3D12_RESOURCE_DESC desc = {};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width = size;
    desc.Height = 1;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    return desc;
}

// A texture to draw into, with everything needed to record commands and to look at the result.
struct Canvas {
    Setup& setup;
    ComPtr<ID3D12Resource> target, readback;
    ComPtr<ID3D12DescriptorHeap> heap;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    D3D12_CPU_DESCRIPTOR_HANDLE view = {};

    explicit Canvas(Setup& s) : setup(s) {
        ID3D12Device* device = setup.device.Get();
        D3D12_HEAP_PROPERTIES memory = {};
        memory.Type = D3D12_HEAP_TYPE_DEFAULT;
        const auto desc = TargetDesc();
        Need(device->CreateCommittedResource(&memory, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr, IID_PPV_ARGS(&target)), "render target");
        memory.Type = D3D12_HEAP_TYPE_READBACK;
        const auto buffer = BufferDesc(UINT64{kPitch} * kHeight);
        Need(device->CreateCommittedResource(&memory, D3D12_HEAP_FLAG_NONE, &buffer, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&readback)), "readback buffer");
        const D3D12_DESCRIPTOR_HEAP_DESC heap_desc = {D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
        Need(device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&heap)), "CreateDescriptorHeap");
        view = heap->GetCPUDescriptorHandleForHeapStart();
        device->CreateRenderTargetView(target.Get(), nullptr, view);
        Need(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator)), "CreateCommandAllocator");
        Need(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr, IID_PPV_ARGS(&list)), "CreateCommandList");
    }

    void Clear(float r = expected::kClear[0] / 255.0f, float g = expected::kClear[1] / 255.0f, float b = expected::kClear[2] / 255.0f) {
        const float color[4] = {r, g, b, 1};
        list->ClearRenderTargetView(view, color, 0, nullptr);
    }
    void Bind(ID3D12PipelineState* pipeline) {
        const D3D12_VIEWPORT viewport = {0, 0, kWidth, kHeight, 0, 1};
        const D3D12_RECT scissor = {0, 0, kWidth, kHeight};
        list->SetPipelineState(pipeline);
        list->SetGraphicsRootSignature(setup.root.Get());
        list->RSSetViewports(1, &viewport);
        list->RSSetScissorRects(1, &scissor);
        list->OMSetRenderTargets(1, &view, FALSE, nullptr);
        list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    }
    void Copy() {
        D3D12_TEXTURE_COPY_LOCATION to = {}, from = {};
        to.pResource = readback.Get();
        to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        to.PlacedFootprint.Footprint = {DXGI_FORMAT_R8G8B8A8_UNORM, kWidth, kHeight, 1, kPitch};
        from.pResource = target.Get();
        from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
    }
    void Execute() {
        ID3D12CommandList* lists[] = {list.Get()};
        setup.queue->ExecuteCommandLists(1, lists);
        setup.Finish();
    }
    const uint8_t* Pixels() {
        void* data = nullptr;
        Need(readback->Map(0, nullptr, &data), "Map");
        return static_cast<const uint8_t*>(data);
    }
    const uint8_t* Run() {
        Copy();
        Need(list->Close(), "Close");
        Execute();
        return Pixels();
    }
    void Again() {
        Need(allocator->Reset(), "reset the allocator");
        Need(list->Reset(allocator.Get(), nullptr), "reset the list");
    }
    bool AllPixels(int r, int g, int b) {
        const uint8_t* pixels = Pixels();
        for (UINT y = 0; y < kHeight; ++y)
            for (UINT x = 0; x < kWidth; ++x) {
                const uint8_t* p = pixels + y * kPitch + x * 4;
                if (std::abs(p[0] - r) > 1 || std::abs(p[1] - g) > 1 || std::abs(p[2] - b) > 1) return false;
            }
        return true;
    }
    bool IsTriangle(expected::Rect part = {0, 0, kWidth, kHeight}, expected::Rect visible = {0, 0, kWidth, kHeight}) {
        return expected::CheckTriangle(Pixels(), kPitch, kWidth, kHeight, expected::Order::kRgba, part, visible);
    }
};

inline ComPtr<ID3D12Resource> Make(ID3D12Device* device, D3D12_HEAP_TYPE type, const D3D12_RESOURCE_DESC& desc, D3D12_RESOURCE_STATES state) {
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

}  // namespace
