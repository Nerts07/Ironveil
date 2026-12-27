// Checks the Direct3D 12 frontend where a single triangle does not look: COM rules, mistakes of the program, fences,
// threads and drawing states. It draws into textures, so most of it needs no window.
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

#include "../common/expected_triangle.h"
#include "../triangle/platform.h"

using Microsoft::WRL::ComPtr;
using Bytes = std::vector<uint8_t>;

namespace {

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

// ---- COM ----

void TestCom(Setup& setup) {
    ID3D12Device* device = setup.device.Get();
    ComPtr<IUnknown> a, b;
    ComPtr<ID3D12Object> object;
    Need(device->QueryInterface(IID_PPV_ARGS(&a)), "IUnknown of the device");
    Need(device->QueryInterface(IID_PPV_ARGS(&object)), "ID3D12Object of the device");
    Need(object->QueryInterface(IID_PPV_ARGS(&b)), "IUnknown through ID3D12Object");
    Expect(a.Get() == b.Get(), "an object is the same IUnknown through every interface");

    void* nothing = &setup;
    Expect(device->QueryInterface(__uuidof(ID3D12Fence), &nothing) == E_NOINTERFACE && !nothing, "an interface that an object does not have is refused and cleared");
    Expect(device->QueryInterface(__uuidof(ID3D12Device), nullptr) == E_POINTER, "QueryInterface without a place for the result");

    ComPtr<ID3D12Fence> fence;
    const ULONG before = Count(device);
    Need(device->CreateFence(7, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)), "CreateFence");
    Expect(Count(fence.Get()) == 1, "a new object has one reference");
    Expect(Count(device) == before + 1, "an object keeps its device alive");
    for (const IID& iid : {__uuidof(ID3D12Fence), __uuidof(ID3D12Pageable), __uuidof(ID3D12DeviceChild), __uuidof(ID3D12Object), __uuidof(IUnknown)}) {
        ComPtr<IUnknown> part;
        if (FAILED(fence->QueryInterface(iid, reinterpret_cast<void**>(part.GetAddressOf())))) Expect(false, "a fence lacks one of its interfaces");
    }
    ComPtr<ID3D12Device> parent;
    Expect(SUCCEEDED(fence->GetDevice(IID_PPV_ARGS(&parent))) && parent.Get() == device, "GetDevice gives the device back");
    parent.Reset();
    fence.Reset();
    Expect(Count(device) == before, "releasing the object releases the device");
    Expect(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, __uuidof(ID3D12Fence), nullptr) == S_FALSE && Count(device) == before, "a creation without a result only tests, and leaks nothing");
    Expect(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device), nullptr) == S_FALSE, "D3D12CreateDevice can test for support");
    ComPtr<ID3D12Device> none;
    Expect(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&none)) == DXGI_ERROR_UNSUPPORTED && !none, "a feature level we do not have is refused");

    // Private data.
    const GUID key = {1, 2, 3, {4, 5, 6, 7, 8, 9, 10, 11}};
    uint32_t number = 0xabcd1234, back = 0;
    UINT size = sizeof back;
    Expect(device->GetPrivateData(key, &size, &back) == DXGI_ERROR_NOT_FOUND && size == 0, "private data that was never set");
    Need(device->SetPrivateData(key, sizeof number, &number), "SetPrivateData");
    size = 2;
    Expect(device->GetPrivateData(key, &size, &back) == DXGI_ERROR_MORE_DATA && size == 4 && !back, "private data that does not fit");
    Expect(SUCCEEDED(device->GetPrivateData(key, &size, &back)) && back == number, "private data comes back");
    ComPtr<ID3D12Fence> attached;
    Need(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&attached)), "CreateFence");
    ComPtr<ID3D12CommandAllocator> owner;
    Need(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&owner)), "CreateCommandAllocator");
    Need(owner->SetPrivateDataInterface(key, attached.Get()), "SetPrivateDataInterface");
    Expect(Count(attached.Get()) == 2, "attached objects are kept alive");
    owner.Reset();
    Expect(Count(attached.Get()) == 1, "and released with their owner");
    const GUID debug_name = {0x4cca5fd8, 0x921f, 0x42c8, {0x85, 0x66, 0x70, 0xca, 0xf2, 0xa9, 0xb7, 0x41}};
    Need(attached->SetName(L"name"), "SetName");
    size = 0;
    Expect(attached->GetPrivateData(debug_name, &size, nullptr) == S_OK && size == 5 * sizeof(wchar_t), "a name is stored as private data");
    Expect(attached->SetName(nullptr) == S_OK && attached->GetPrivateData(debug_name, &size, nullptr) == DXGI_ERROR_NOT_FOUND, "and can be removed");

    // One device for each GPU.
    ComPtr<ID3D12Device> again;
    Need(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&again)), "D3D12CreateDevice");
    Expect(again.Get() == device, "a second device is the same one");
}

// Must run while no device exists.
void TestDeviceLife() {
    void* nothing = &failures;
    Expect(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Fence), &nothing) == E_NOINTERFACE && !nothing, "a device with an unknown interface");
    std::vector<std::thread> threads;
    std::vector<int> good(8, 0);
    for (int& count : good)
        threads.emplace_back([&count] {
            for (int i = 0; i < 200; ++i) {
                ComPtr<ID3D12Device> device;
                count += SUCCEEDED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device))) && device->GetNodeCount() == 1;
            }
        });
    for (auto& thread : threads) thread.join();
    int total = 0;
    for (const int count : good) total += count;
    Expect(total == 1600, "eight threads create and release the device, " + std::to_string(total) + " of 1600");
}

// ---- Questions about the device ----

void TestFeatures(Setup& setup) {
    ID3D12Device* device = setup.device.Get();
    const D3D_FEATURE_LEVEL wanted[] = {D3D_FEATURE_LEVEL_12_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_11_1};
    D3D12_FEATURE_DATA_FEATURE_LEVELS levels = {3, wanted, {}};
    Expect(SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_FEATURE_LEVELS, &levels, sizeof levels)) && levels.MaxSupportedFeatureLevel == D3D_FEATURE_LEVEL_11_0,
           "claims feature level 11_0 and no more");
    D3D12_FEATURE_DATA_D3D12_OPTIONS options = {};
    Expect(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS, &options, sizeof options) == E_NOTIMPL, "does not claim options without a test");
    Expect(device->CheckFeatureSupport(D3D12_FEATURE_FEATURE_LEVELS, &levels, 4) == E_INVALIDARG, "a question with the wrong size");
    ComPtr<ID3D12Heap> heap;
    const D3D12_HEAP_DESC heap_desc = {65536, {D3D12_HEAP_TYPE_DEFAULT, {}, {}, 0, 0}, 0, D3D12_HEAP_FLAG_NONE};
    Expect(device->CreateHeap(&heap_desc, IID_PPV_ARGS(&heap)) == E_NOTIMPL && !heap, "a missing function says so");
    Expect(device->GetResourceAllocationInfo(0, 0, nullptr).SizeInBytes == UINT64_MAX, "a missing function without HRESULT gives Direct3D's sign for failure");
}

void TestRootSignature(Setup& setup) {
    // Written by Microsoft's compiler from "RootFlags(0)": dxc -T rootsig_1_0.
    const uint8_t dxc[68] = {0x44, 0x58, 0x42, 0x43, 0x1d, 0xfc, 0x4a, 0xd6, 0x35, 0x77, 0xc2, 0x5d, 0x4a, 0xcb, 0xda, 0x9e, 0xfa, 0xa7, 0xd8, 0x6b, 1, 0, 0,
                             0,    0x44, 0,    0,    0,    1,    0,    0,    0,    0x24, 0,    0,    0,    0x52, 0x54, 0x53, 0x30, 0x18, 0, 0, 0, 1, 0,
                             0,    0,    0,    0,    0,    0,    0x18, 0,    0,    0,    0,    0,    0,    0,    0x18, 0,    0,    0,    0, 0, 0, 0};
    const D3D12_ROOT_SIGNATURE_DESC empty = {};
    ComPtr<ID3DBlob> blob;
    Need(D3D12SerializeRootSignature(&empty, D3D_ROOT_SIGNATURE_VERSION_1, &blob, nullptr), "serialize");
    Expect(blob->GetBufferSize() == sizeof dxc && !memcmp(blob->GetBufferPointer(), dxc, sizeof dxc), "a root signature has the same bytes as from Microsoft's compiler");
    Bytes damaged(dxc, dxc + sizeof dxc);
    damaged[64] = 1;
    ComPtr<ID3D12RootSignature> root;
    Expect(setup.device->CreateRootSignature(0, damaged.data(), damaged.size(), IID_PPV_ARGS(&root)) == E_INVALIDARG && !root, "a damaged root signature is refused");
    D3D12_ROOT_PARAMETER parameter = {};
    const D3D12_ROOT_SIGNATURE_DESC more = {1, &parameter, 0, nullptr, D3D12_ROOT_SIGNATURE_FLAG_NONE};
    Expect(D3D12SerializeRootSignature(&more, D3D_ROOT_SIGNATURE_VERSION_1, &blob, nullptr) == E_NOTIMPL, "a root signature with parameters says it is missing");
}

void TestPipelines(Setup& setup) {
    const auto refuse = [&](const char* what, HRESULT want, const std::function<void(D3D12_GRAPHICS_PIPELINE_STATE_DESC&)>& change) {
        auto desc = setup.PipelineDesc();
        change(desc);
        ComPtr<ID3D12PipelineState> pipeline;
        Expect(setup.device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&pipeline)) == want && !pipeline, std::string("a pipeline with ") + what + " is refused");
    };
    refuse("a depth test", E_NOTIMPL, [](auto& d) { d.DepthStencilState.DepthEnable = TRUE; });
    refuse("blending", E_NOTIMPL, [](auto& d) { d.BlendState.RenderTarget[0].BlendEnable = TRUE; });
    refuse("wireframe", E_NOTIMPL, [](auto& d) { d.RasterizerState.FillMode = D3D12_FILL_MODE_WIREFRAME; });
    refuse("an untested format", E_NOTIMPL, [](auto& d) { d.RTVFormats[0] = DXGI_FORMAT_R16G16B16A16_FLOAT; });
    refuse("no vertex shader", E_INVALIDARG, [](auto& d) { d.VS = {}; });
    refuse("swapped shaders", E_NOTIMPL, [](auto& d) { std::swap(d.VS, d.PS); });
    Bytes damaged = setup.vertex;
    damaged[damaged.size() / 2] ^= 0x55;
    refuse("a damaged shader", E_NOTIMPL, [&](auto& d) { d.VS = {damaged.data(), damaged.size()}; });
}

// ---- Drawing ----

void TestDrawing(Setup& setup) {
    Canvas canvas(setup);
    const auto normal = setup.Pipeline();
    const auto draw = [&](const char* what, bool first, const std::function<void()>& record, const std::function<bool()>& check) {
        if (!first) canvas.Again();
        record();
        canvas.Run();
        Expect(check(), what);
    };
    const auto triangle = [&] { return canvas.IsTriangle(); };
    const auto background = [&] { return canvas.AllPixels(expected::kClear[0], expected::kClear[1], expected::kClear[2]); };

    draw("a triangle in a texture", true, [&] { canvas.Clear(); canvas.Bind(normal.Get()); canvas.list->DrawInstanced(3, 1, 0, 0); }, triangle);
    // Direct3D counts SV_VertexID from 0 in every draw. Metal does not, so this shows whether we hide the difference.
    draw("a draw that starts at vertex 3", false, [&] { canvas.Clear(); canvas.Bind(normal.Get()); canvas.list->DrawInstanced(3, 1, 3, 0); }, triangle);
    draw("a draw of two instances from instance 5", false, [&] { canvas.Clear(); canvas.Bind(normal.Get()); canvas.list->DrawInstanced(3, 2, 0, 5); }, triangle);
    draw("a triangle strip", false, [&] { canvas.Clear(); canvas.Bind(normal.Get()); canvas.list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP); canvas.list->DrawInstanced(3, 1, 0, 0); }, triangle);

    const auto front = setup.Pipeline([](auto& d) { d.RasterizerState.CullMode = D3D12_CULL_MODE_FRONT; });
    const auto none = setup.Pipeline([](auto& d) { d.RasterizerState.CullMode = D3D12_CULL_MODE_NONE; });
    const auto counter = setup.Pipeline([](auto& d) { d.RasterizerState.FrontCounterClockwise = TRUE; });
    draw("culling front faces hides it", false, [&] { canvas.Clear(); canvas.Bind(front.Get()); canvas.list->DrawInstanced(3, 1, 0, 0); }, background);
    draw("culling nothing shows it", false, [&] { canvas.Clear(); canvas.Bind(none.Get()); canvas.list->DrawInstanced(3, 1, 0, 0); }, triangle);
    draw("counter-clockwise fronts hide it", false, [&] { canvas.Clear(); canvas.Bind(counter.Get()); canvas.list->DrawInstanced(3, 1, 0, 0); }, background);

    draw("a viewport in a corner", false, [&] {
        canvas.Clear(); canvas.Bind(normal.Get());
        const D3D12_VIEWPORT part = {160, 100, 160, 100, 0, 1};
        canvas.list->RSSetViewports(1, &part);
        canvas.list->DrawInstanced(3, 1, 0, 0);
    }, [&] { return canvas.IsTriangle({160, 100, 320, 200}); });
    draw("a scissor, also partly outside the target", false, [&] {
        canvas.Clear(); canvas.Bind(normal.Get());
        const D3D12_RECT part = {-50, 60, 170, 5000};
        canvas.list->RSSetScissorRects(1, &part);
        canvas.list->DrawInstanced(3, 1, 0, 0);
    }, [&] { return canvas.IsTriangle({0, 0, 320, 200}, {0, 60, 170, 200}); });
    draw("an empty scissor draws nothing", false, [&] {
        canvas.Clear(); canvas.Bind(normal.Get());
        const D3D12_RECT empty = {10, 10, 10, 10};
        canvas.list->RSSetScissorRects(1, &empty);
        canvas.list->DrawInstanced(3, 1, 0, 0);
    }, background);

    draw("a clear without any draw", false, [&] { canvas.Clear(0, 1, 0); }, [&] { return canvas.AllPixels(0, 255, 0); });
    draw("the last of two clears counts", false, [&] { canvas.Clear(1, 0, 0); canvas.Clear(0, 0, 1); }, [&] { return canvas.AllPixels(0, 0, 255); });
    draw("a clear after a draw covers it", false, [&] { canvas.Clear(1, 0, 0); canvas.Bind(normal.Get()); canvas.list->DrawInstanced(3, 1, 0, 0); canvas.Clear(); }, background);
    draw("a draw without a clear keeps the picture", false, [&] { canvas.Bind(normal.Get()); canvas.list->DrawInstanced(3, 1, 0, 0); }, triangle);

    const auto red = setup.Pipeline([](auto& d) { d.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_RED; });
    draw("a write mask for red only", false, [&] { canvas.Clear(0, 0, 1); canvas.Bind(red.Get()); canvas.list->DrawInstanced(3, 1, 0, 0); },
         [&] { const uint8_t* p = canvas.Pixels() + 100 * kPitch + 160 * 4; return p[0] == 255 && p[1] == 0 && p[2] == 255; });

    // Clears that nothing uses in the same submission must not be forgotten.
    canvas.Again();
    canvas.Clear(1, 1, 0);
    Need(canvas.list->Close(), "Close");
    canvas.Execute();
    canvas.Again();
    canvas.Run();
    Expect(canvas.AllPixels(255, 255, 0), "a clear is still there in the next submission");

    // One recording, executed three times at once.
    canvas.Again();
    canvas.Clear(); canvas.Bind(normal.Get()); canvas.list->DrawInstanced(3, 1, 0, 0); canvas.Copy();
    Need(canvas.list->Close(), "Close");
    ID3D12CommandList* same[] = {canvas.list.Get(), canvas.list.Get(), canvas.list.Get()};
    setup.queue->ExecuteCommandLists(3, same);
    setup.Finish();
    Expect(canvas.IsTriangle(), "a list can be executed many times");
    Expect(setup.device->GetDeviceRemovedReason() == S_OK, "the device is still well");
}

// ---- Mistakes of a program ----

void TestMistakes(Setup& setup) {
    Canvas canvas(setup);
    const auto pipeline = setup.Pipeline();
    Expect(canvas.allocator->Reset() == E_FAIL, "resetting an allocator while a list records");
    Expect(canvas.list->Reset(canvas.allocator.Get(), nullptr) == E_FAIL, "resetting a list that is open");
    ComPtr<ID3D12GraphicsCommandList> second;
    Expect(setup.device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, canvas.allocator.Get(), nullptr, IID_PPV_ARGS(&second)) == E_INVALIDARG, "two lists recording into one allocator");
    Need(canvas.list->Close(), "Close");
    Expect(canvas.list->Close() == E_FAIL, "closing a list twice");

    canvas.Again();
    canvas.Bind(pipeline.Get());
    canvas.list->DrawIndexedInstanced(3, 1, 0, 0, 0);
    Expect(canvas.list->Close() == E_NOTIMPL, "a list with a missing command cannot be closed as if it were fine");
    canvas.Again();
    canvas.list->DrawInstanced(3, 1, 0, 0);
    Expect(canvas.list->Close() == E_INVALIDARG, "a draw without a root signature");

    canvas.Again();
    D3D12_TEXTURE_COPY_LOCATION to = {}, from = {};
    to.pResource = canvas.readback.Get();
    to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    to.PlacedFootprint.Footprint = {DXGI_FORMAT_R8G8B8A8_UNORM, kWidth, kHeight, 1, kPitch + 4};
    from.pResource = canvas.target.Get();
    from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    canvas.list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
    Expect(canvas.list->Close() == E_INVALIDARG, "a copy with a wrong row pitch");

}

// An open list, and one whose memory was thrown away. Neither may do anything. Here we are kinder than Mullion, which
// removes the device: our lists also fail when a command is not implemented yet, and that should not end the program.
void TestWrongLists(Setup& setup) {
    Canvas canvas(setup);
    canvas.Clear(1, 0, 0);
    ID3D12CommandList* lists[] = {canvas.list.Get()};
    setup.queue->ExecuteCommandLists(1, lists);
    Need(canvas.list->Close(), "Close");
    Need(canvas.allocator->Reset(), "reset the allocator");
    setup.queue->ExecuteCommandLists(1, lists);
    setup.Finish();
    Expect(setup.device->GetDeviceRemovedReason() == S_OK, "executing an open or outdated list is ignored safely");
}

// Runs last and on its own, because a removed device is removed for the whole program.
void TestRemoval() {
    {
        Setup setup;
        Canvas canvas(setup);
        // A copy beyond the end of the buffer is only noticed by the backend.
        D3D12_HEAP_PROPERTIES memory = {};
        memory.Type = D3D12_HEAP_TYPE_READBACK;
        const auto small = BufferDesc(1024);
        ComPtr<ID3D12Resource> buffer;
        Need(setup.device->CreateCommittedResource(&memory, D3D12_HEAP_FLAG_NONE, &small, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&buffer)), "small buffer");
        D3D12_TEXTURE_COPY_LOCATION to = {}, from = {};
        to.pResource = buffer.Get();
        to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        to.PlacedFootprint.Footprint = {DXGI_FORMAT_R8G8B8A8_UNORM, kWidth, kHeight, 1, kPitch};
        from.pResource = canvas.target.Get();
        from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        canvas.list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
        Need(canvas.list->Close(), "Close");
        ID3D12CommandList* bad[] = {canvas.list.Get()};
        setup.queue->ExecuteCommandLists(1, bad);
        Expect(setup.device->GetDeviceRemovedReason() == DXGI_ERROR_DEVICE_REMOVED, "a copy beyond a buffer removes the device instead of writing there");
        Expect(setup.fence->GetCompletedValue() == UINT64_MAX && setup.fence->SetEventOnCompletion(99, nullptr) == DXGI_ERROR_DEVICE_REMOVED, "and nobody waits forever for it");
        ComPtr<ID3D12Device> again;
        Expect(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&again)) == DXGI_ERROR_DEVICE_REMOVED && !again, "no new device while the removed one is held");
    }
    ComPtr<ID3D12Device> fresh;
    Expect(SUCCEEDED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&fresh))) && fresh->GetDeviceRemovedReason() == S_OK, "a new device after letting go of the removed one");
}

// ---- Fences and threads ----

void TestFences(Setup& setup) {
    ComPtr<ID3D12Fence> fence;
    Need(setup.device->CreateFence(5, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)), "CreateFence");
    Expect(fence->GetCompletedValue() == 5, "a fence starts at its first value");
    Need(fence->Signal(6), "Signal");
    Expect(fence->GetCompletedValue() == 6, "the CPU can signal");
    Expect(fence->SetEventOnCompletion(6, nullptr) == S_OK, "waiting for a value that is already there");

    // The GPU waits for the CPU: the first queue must not go on before the value is 10.
    ComPtr<ID3D12Fence> after;
    Need(setup.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&after)), "CreateFence");
    Need(setup.queue->Wait(fence.Get(), 10), "Wait");
    Need(setup.queue->Signal(after.Get(), 1), "Signal");
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    const bool held = after->GetCompletedValue() == 0;
    Need(fence->Signal(10), "Signal");
    Need(after->SetEventOnCompletion(1, nullptr), "wait");
    Expect(held && after->GetCompletedValue() == 1, "a queue waits until the CPU signals");

    // One queue waits for another.
    ComPtr<ID3D12CommandQueue> second;
    const D3D12_COMMAND_QUEUE_DESC desc = {};
    Need(setup.device->CreateCommandQueue(&desc, IID_PPV_ARGS(&second)), "CreateCommandQueue");
    Need(second->Wait(fence.Get(), 11), "Wait");
    Need(second->Signal(after.Get(), 2), "Signal");
    Need(setup.queue->Signal(fence.Get(), 11), "Signal");
    Expect(after->SetEventOnCompletion(2, nullptr) == S_OK && after->GetCompletedValue() == 2, "a queue waits for another queue");
}

#ifdef _WIN32
// Windows programs usually wait with an event instead of inside the call.
void TestEvents(Setup& setup) {
    ComPtr<ID3D12Fence> fence;
    Need(setup.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)), "CreateFence");
    HANDLE now = CreateEventW(nullptr, FALSE, FALSE, nullptr), later = CreateEventW(nullptr, FALSE, FALSE, nullptr), last = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    Need(fence->SetEventOnCompletion(0, now), "SetEventOnCompletion");
    Expect(WaitForSingleObject(now, 1000) == WAIT_OBJECT_0, "an event for a value that is already there");
    Need(fence->SetEventOnCompletion(2, last), "SetEventOnCompletion");
    Need(fence->SetEventOnCompletion(1, later), "SetEventOnCompletion");
    Expect(WaitForSingleObject(later, 50) == WAIT_TIMEOUT, "an event is not set too early");
    Need(setup.queue->Signal(fence.Get(), 1), "Signal");
    Expect(WaitForSingleObject(later, 2000) == WAIT_OBJECT_0 && WaitForSingleObject(last, 50) == WAIT_TIMEOUT, "each event is set at its own value");
    Need(fence->Signal(2), "Signal");
    fence.Reset();
    Expect(WaitForSingleObject(last, 2000) == WAIT_OBJECT_0, "an event is set although the program let go of the fence");
    int in_time = 0;
    ComPtr<ID3D12Fence> frames;
    Need(setup.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&frames)), "CreateFence");
    for (UINT64 i = 1; i <= 200; ++i) {
        Need(setup.queue->Signal(frames.Get(), i), "Signal");
        Need(frames->SetEventOnCompletion(i, now), "SetEventOnCompletion");
        in_time += WaitForSingleObject(now, 2000) == WAIT_OBJECT_0 && frames->GetCompletedValue() >= i;
    }
    Expect(in_time == 200, "200 frames waited for with one event");
    CloseHandle(now);
    CloseHandle(later);
    CloseHandle(last);
    // The threads that set the events let go of the fences a moment later.
    for (int i = 0; i < 100 && Count(frames.Get()) > 1; ++i) Sleep(10);
    Expect(Count(frames.Get()) == 1, "no wait keeps the fence for ever");
}
#endif

void TestThreads(Setup& setup) {
    // Every thread has its own canvas, but they share the device, the pipeline and the queue.
    const auto pipeline = setup.Pipeline();
    std::vector<int> good(6, 0);
    std::vector<std::thread> threads;
    for (size_t t = 0; t < good.size(); ++t)
        threads.emplace_back([&, t] {
            Canvas canvas(setup);
            ComPtr<ID3D12Fence> fence;
            Need(setup.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)), "CreateFence");
            for (UINT64 round = 1; round <= 20; ++round) {
                if (round > 1) canvas.Again();
                const bool full = (round + t) % 2;
                canvas.Clear(full ? 1.0f : 0.0f, 0, full ? 0.0f : 1.0f);
                canvas.Bind(pipeline.Get());
                canvas.list->DrawInstanced(3, 1, 0, 0);
                canvas.Copy();
                Need(canvas.list->Close(), "Close");
                ID3D12CommandList* lists[] = {canvas.list.Get()};
                setup.queue->ExecuteCommandLists(1, lists);
                Need(setup.queue->Signal(fence.Get(), round), "Signal");
                Need(fence->SetEventOnCompletion(round, nullptr), "wait");
                const uint8_t *corner = canvas.Pixels(), *middle = corner + 100 * kPitch + 160 * 4;
                good[t] += corner[0] == (full ? 255 : 0) && corner[2] == (full ? 0 : 255) && middle[0] == 255 && middle[1] == 128 && middle[2] == 0;
            }
        });
    for (auto& thread : threads) thread.join();
    int total = 0;
    for (const int count : good) total += count;
    Expect(total == 120, "six threads draw at once, " + std::to_string(total) + " of 120 pictures correct");
}

// ---- DXGI ----

void TestDxgi(Setup& setup) {
    ComPtr<IDXGIFactory4> factory;
    ComPtr<IDXGIFactory> oldest;
    Need(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)), "CreateDXGIFactory2");
    Need(CreateDXGIFactory1(IID_PPV_ARGS(&oldest)), "CreateDXGIFactory1");
    ComPtr<IDXGIAdapter1> adapter, more, same;
    Need(factory->EnumAdapters1(0, &adapter), "EnumAdapters1");
    Expect(factory->EnumAdapters1(1, &more) == DXGI_ERROR_NOT_FOUND && !more, "the list of adapters ends");
    DXGI_ADAPTER_DESC1 desc = {};
    Need(adapter->GetDesc1(&desc), "GetDesc1");
    const LUID luid = setup.device->GetAdapterLuid();
    Expect(luid.LowPart == desc.AdapterLuid.LowPart && luid.HighPart == desc.AdapterLuid.HighPart && desc.DedicatedVideoMemory > (1u << 30), "the adapter and the device are the same GPU");
    Expect(SUCCEEDED(factory->EnumAdapterByLuid(luid, IID_PPV_ARGS(&same))), "an adapter can be found by its number");
    ComPtr<IDXGIFactory4> parent;
    Expect(SUCCEEDED(adapter->GetParent(IID_PPV_ARGS(&parent))) && parent.Get() == factory.Get(), "an adapter knows its factory");
    ComPtr<ID3D12Device> device;
    Expect(D3D12CreateDevice(factory.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)) == E_INVALIDARG, "something that is no adapter");

    Need(platform::OpenWindow("Ironveil: DXGI test", 320, 200, true) ? S_OK : E_FAIL, "open a window");
    DXGI_SWAP_CHAIN_DESC1 chain = {};
    chain.Width = 320;
    chain.Height = 200;
    chain.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    chain.SampleDesc.Count = 1;
    chain.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    chain.BufferCount = 3;
    chain.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    ComPtr<IDXGISwapChain1> swapchain;
    const auto make = [&](IUnknown* maker, const DXGI_SWAP_CHAIN_DESC1& d) { return factory->CreateSwapChainForHwnd(maker, platform::WindowHandle(), &d, nullptr, nullptr, swapchain.ReleaseAndGetAddressOf()); };
    Expect(make(setup.device.Get(), chain) == DXGI_ERROR_INVALID_CALL, "a swap chain needs the queue, not the device");
    auto wrong = chain;
    wrong.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
    Expect(make(setup.queue.Get(), wrong) == DXGI_ERROR_INVALID_CALL, "Direct3D 12 allows only flip swap chains");
    wrong = chain;
    wrong.Format = DXGI_FORMAT_R10G10B10A2_UNORM;
    Expect(make(setup.queue.Get(), wrong) == E_NOTIMPL, "a format we cannot show yet");
#ifdef _WIN32
    wrong = chain;
    wrong.Width = wrong.Height = 0;
    DXGI_SWAP_CHAIN_DESC1 filled = {};
    Need(make(setup.queue.Get(), wrong), "a swap chain without a size");
    Need(swapchain->GetDesc1(&filled), "GetDesc1");
    Expect(filled.Width == 320 && filled.Height == 200, "a swap chain without a size takes that of the window");
    swapchain.Reset();
    HWND child = CreateWindowExA(0, "STATIC", "", WS_CHILD | WS_VISIBLE, 0, 0, 100, 100, platform::WindowHandle(), nullptr, nullptr, nullptr);
    Expect(factory->CreateSwapChainForHwnd(setup.queue.Get(), child, &chain, nullptr, nullptr, &swapchain) == E_NOTIMPL && !swapchain, "a child window says it is missing");
    DestroyWindow(child);
    Expect(factory->CreateSwapChainForHwnd(setup.queue.Get(), child, &chain, nullptr, nullptr, &swapchain) == DXGI_ERROR_INVALID_CALL && !swapchain, "a window that is gone");
#endif
    Need(make(setup.queue.Get(), chain), "CreateSwapChainForHwnd");

    ComPtr<IDXGISwapChain3> newest;
    Need(swapchain.As(&newest), "IDXGISwapChain3");
    std::string order;
    for (int i = 0; i < 4; ++i) {
        order += std::to_string(newest->GetCurrentBackBufferIndex());
        Need(newest->Present(1, 0), "Present");
    }
    Expect(order == "0120", "the back buffers take turns");
    Expect(newest->Present(9, 0) == DXGI_ERROR_INVALID_CALL, "a wrong sync interval");
    ComPtr<ID3D12Resource> held;
    Need(newest->GetBuffer(1, IID_PPV_ARGS(&held)), "GetBuffer");
    Expect(newest->GetBuffer(3, IID_PPV_ARGS(&more)) == DXGI_ERROR_INVALID_CALL, "a back buffer that does not exist");
    Expect(newest->ResizeBuffers(0, 400, 300, DXGI_FORMAT_UNKNOWN, 0) == DXGI_ERROR_INVALID_CALL, "resizing while a back buffer is held");
    held.Reset();
    Expect(newest->ResizeBuffers(2, 400, 300, DXGI_FORMAT_UNKNOWN, 0) == S_OK, "resizing after letting go");
    DXGI_SWAP_CHAIN_DESC1 now = {};
    Need(newest->GetDesc1(&now), "GetDesc1");
    Expect(now.Width == 400 && now.Height == 300 && now.BufferCount == 2 && newest->GetCurrentBackBufferIndex() == 0, "the swap chain knows its new size");
    Need(newest->GetBuffer(0, IID_PPV_ARGS(&held)), "GetBuffer");
    Expect(held->GetDesc().Width == 400, "and its buffers have it");
    setup.Finish();
    held.Reset();
    newest.Reset();
    swapchain.Reset();
    platform::CloseWindow();
}

}  // namespace

int main() {
    TestDeviceLife();
    {
        Setup setup;
        const ULONG device_references = Count(setup.device.Get());
        TestCom(setup);
        TestFeatures(setup);
        TestRootSignature(setup);
        TestPipelines(setup);
        TestDrawing(setup);
        TestMistakes(setup);
        TestFences(setup);
#ifdef _WIN32
        TestEvents(setup);
#endif
        TestThreads(setup);
        TestDxgi(setup);
        TestWrongLists(setup);
        Expect(Count(setup.device.Get()) == device_references, "every object let go of the device");
        setup.fence.Reset();
        setup.root.Reset();
        setup.queue.Reset();
        Expect(setup.device.Reset() == 0, "the device is gone at the end");
    }
    TestRemoval();
    printf(failures ? "FAILED %d\n" : "DONE, %d failures\n", failures);
    return failures ? 1 : 0;
}
