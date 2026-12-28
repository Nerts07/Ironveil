// Checks the Direct3D 12 frontend where a single triangle does not look: COM rules, mistakes of the program, fences,
// threads and drawing states. It draws into textures, so most of it needs no window.
#include <algorithm>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <string>
#include <array>
#include <thread>
#include <vector>

#include "d3d12_support.h"

namespace {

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
    D3D12_FEATURE_DATA_FORMAT_SUPPORT format = {DXGI_FORMAT_R8G8B8A8_UNORM, {}, {}};
    D3D12_FEATURE_DATA_FORMAT_SUPPORT depth = {DXGI_FORMAT_D16_UNORM, {}, {}}, unknown = {DXGI_FORMAT_R8G8_B8G8_UNORM, {}, {}};
    Expect(device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &format, sizeof format) == S_OK && format.Support1 & D3D12_FORMAT_SUPPORT1_RENDER_TARGET && format.Support1 & D3D12_FORMAT_SUPPORT1_SHADER_SAMPLE &&
               !(format.Support1 & D3D12_FORMAT_SUPPORT1_DEPTH_STENCIL) && device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &depth, sizeof depth) == S_OK && depth.Support1 & D3D12_FORMAT_SUPPORT1_DEPTH_STENCIL &&
               !(depth.Support1 & D3D12_FORMAT_SUPPORT1_RENDER_TARGET) && device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &unknown, sizeof unknown) == S_OK && !unknown.Support1 && !unknown.Support2, "what each format can do");
    D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS one = {DXGI_FORMAT_R8G8B8A8_UNORM, 1, {}, 9}, four = {DXGI_FORMAT_R8G8B8A8_UNORM, 4, {}, 9}, eight = {DXGI_FORMAT_R8G8B8A8_UNORM, 8, {}, 9};
    Expect(device->CheckFeatureSupport(D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS, &one, sizeof one) == S_OK && one.NumQualityLevels == 1 &&
               device->CheckFeatureSupport(D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS, &four, sizeof four) == S_OK && four.NumQualityLevels == 1 &&
               device->CheckFeatureSupport(D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS, &eight, sizeof eight) == S_OK && !eight.NumQualityLevels, "4 samples for each pixel, and not 8");
    UINT nothing = 0;
    Expect(device->CheckFeatureSupport(static_cast<D3D12_FEATURE>(999), &nothing, sizeof nothing) == E_NOTIMPL, "a question that has no answer yet");
    Expect(device->CheckFeatureSupport(D3D12_FEATURE_FEATURE_LEVELS, &levels, 4) == E_INVALIDARG, "a question with the wrong size");
    ComPtr<ID3D12Resource> tiled;
    const auto desc = TargetDesc();
    Expect(device->CreateReservedResource(&desc, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&tiled)) == E_NOTIMPL && !tiled, "a missing function says so");
    Expect(setup.device->GetResourceAllocationInfo(0, 0, nullptr).SizeInBytes == UINT64_MAX, "a wrong question about sizes gives Direct3D's sign for failure");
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
}

void TestPipelines(Setup& setup) {
    const auto refuse = [&](const char* what, HRESULT want, const std::function<void(D3D12_GRAPHICS_PIPELINE_STATE_DESC&)>& change) {
        auto desc = setup.PipelineDesc();
        change(desc);
        ComPtr<ID3D12PipelineState> pipeline;
        Expect(setup.device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&pipeline)) == want && !pipeline, std::string("a pipeline with ") + what + " is refused");
    };
    refuse("a depth format without a type", E_INVALIDARG, [](auto& d) { d.DepthStencilState.DepthEnable = TRUE; d.DSVFormat = DXGI_FORMAT_R24G8_TYPELESS; });
    refuse("8 samples", E_INVALIDARG, [](auto& d) { d.SampleDesc.Count = 8; });
    refuse("logic operations", E_NOTIMPL, [](auto& d) { d.BlendState.RenderTarget[0].LogicOpEnable = TRUE; });
    refuse("an untested format", E_NOTIMPL, [](auto& d) { d.RTVFormats[0] = DXGI_FORMAT_R9G9B9E5_SHAREDEXP; });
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
    canvas.list->ClearState(nullptr);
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
#ifdef _WIN32
        // A wait that began before must end, too.
        ComPtr<ID3D12Fence> never;
        const HANDLE waiting = CreateEventA(nullptr, FALSE, FALSE, nullptr);
        Need(setup.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&never)), "CreateFence");
        Need(never->SetEventOnCompletion(1, waiting), "SetEventOnCompletion");
        const bool too_early = WaitForSingleObject(waiting, 50) == WAIT_OBJECT_0;
#endif
        setup.queue->ExecuteCommandLists(1, bad);
        Expect(setup.device->GetDeviceRemovedReason() == DXGI_ERROR_DEVICE_REMOVED, "a copy beyond a buffer removes the device instead of writing there");
#ifdef _WIN32
        Expect(!too_early && WaitForSingleObject(waiting, 3000) == WAIT_OBJECT_0, "an event is set when the device is lost, and not before");
        CloseHandle(waiting);
#endif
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

    // Five threads with queues of their own, as when a game loads its data. In the past, one of 10000 events was lost.
    std::array<int, 5> set = {};
    std::vector<std::thread> threads;
    for (int& good : set)
        threads.emplace_back([&] {
            D3D12_COMMAND_QUEUE_DESC desc = {};
            desc.Type = D3D12_COMMAND_LIST_TYPE_COPY;
            ComPtr<ID3D12CommandQueue> queue;
            ComPtr<ID3D12Fence> own;
            Need(setup.device->CreateCommandQueue(&desc, IID_PPV_ARGS(&queue)), "CreateCommandQueue");
            Need(setup.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&own)), "CreateFence");
            const HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            for (UINT64 i = 1; i <= 6000; ++i) {
                Need(queue->Signal(own.Get(), i), "Signal");
                Need(own->SetEventOnCompletion(i, event), "SetEventOnCompletion");
                if (WaitForSingleObject(event, 5000) != WAIT_OBJECT_0) break;
                good += own->GetCompletedValue() >= i;
            }
            CloseHandle(event);
        });
    for (auto& thread : threads) thread.join();
    int all = 0;
    for (const int good : set) all += good;
    Expect(all == 30000, "five threads wait for " + std::to_string(all) + " of 30000 events");
    CloseHandle(now);
    CloseHandle(later);
    CloseHandle(last);
    // The thread that sets the events lets go of the fences a moment later.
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
    LARGE_INTEGER driver = {};
    const GUID dxgi_device = {0x54ec77fa, 0x1377, 0x44e6, {0x8c, 0x32, 0x88, 0xfd, 0x5f, 0x44, 0xc8, 0x4c}};
    Expect(adapter->CheckInterfaceSupport(dxgi_device, &driver) == S_OK && driver.QuadPart > 0 && adapter->CheckInterfaceSupport(__uuidof(ID3D12Device), &driver) == DXGI_ERROR_UNSUPPORTED,
           "the driver has a version");
    const LUID luid = setup.device->GetAdapterLuid();
    Expect(luid.LowPart == desc.AdapterLuid.LowPart && luid.HighPart == desc.AdapterLuid.HighPart && desc.DedicatedVideoMemory > (1u << 30), "the adapter and the device are the same GPU");
    Expect(desc.SharedSystemMemory > (1u << 30), "and it says how much memory it can share");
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
    wrong.Format = DXGI_FORMAT_B8G8R8X8_UNORM;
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

    // Formats with more bits. The colours of the last one are amounts of light, and we have no HDR.
    const struct { DXGI_FORMAT format; DXGI_COLOR_SPACE_TYPE space, other; } formats[] = {
        {DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709, DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709},
        {DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709, DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709},
        {DXGI_FORMAT_R10G10B10A2_UNORM, DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709, DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020},
        {DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709, DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709}};
    bool good = true;
    for (const auto& [format, space, other] : formats) {
        UINT yes = 0, no = 1;
        good &= newest->ResizeBuffers(0, 320, 200, format, 0) == S_OK && newest->GetBuffer(1, IID_PPV_ARGS(&held)) == S_OK && held->GetDesc().Format == format;
        held.Reset();
        for (int i = 0; i < 3; ++i) good &= newest->Present(1, 0) == S_OK;
        good &= newest->CheckColorSpaceSupport(space, &yes) == S_OK && yes == DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT && newest->SetColorSpace1(space) == S_OK;
        good &= newest->CheckColorSpaceSupport(other, &no) == S_OK && !no && newest->SetColorSpace1(other) == E_NOTIMPL;
        setup.Finish();
    }
    Expect(good, "pictures with 8, 10 and 16 bits for each colour, one after another");

    // Games draw into a back buffer through a view with the curve of sRGB, though its own format has none.
    {
        Canvas canvas(setup);
        ComPtr<ID3D12Resource> buffer;
        Need(newest->GetBuffer(0, IID_PPV_ARGS(&buffer)), "GetBuffer");
        D3D12_RENDER_TARGET_VIEW_DESC curve = {};
        curve.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
        curve.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
        Need(newest->ResizeBuffers(0, kWidth, kHeight, DXGI_FORMAT_R8G8B8A8_UNORM, chain.Flags) == DXGI_ERROR_INVALID_CALL ? S_OK : E_FAIL, "no resize while a buffer is held");
        buffer.Reset();
        Need(newest->ResizeBuffers(0, kWidth, kHeight, DXGI_FORMAT_R8G8B8A8_UNORM, chain.Flags), "ResizeBuffers");
        Need(newest->GetBuffer(0, IID_PPV_ARGS(&buffer)), "GetBuffer");
        setup.device->CreateRenderTargetView(buffer.Get(), &curve, canvas.view);
        const float half[4] = {0.5f, 0.5f, 0.5f, 1};
        canvas.list->ClearRenderTargetView(canvas.view, half, 0, nullptr);
        D3D12_RESOURCE_BARRIER barrier = {};
        barrier.Transition = {buffer.Get(), 0, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE};
        canvas.list->ResourceBarrier(1, &barrier);
        D3D12_TEXTURE_COPY_LOCATION to = {}, from = {};
        to.pResource = canvas.readback.Get();
        to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        to.PlacedFootprint.Footprint = {DXGI_FORMAT_R8G8B8A8_UNORM, kWidth, kHeight, 1, kPitch};
        from.pResource = buffer.Get();
        canvas.list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
        Need(canvas.list->Close(), "Close");
        ID3D12CommandList* lists[] = {canvas.list.Get()};
        setup.queue->ExecuteCommandLists(1, lists);
        setup.Finish();
        Expect(std::abs(canvas.Pixels()[0] - 188) <= 1, "a back buffer with the curve of sRGB");
    }

    // A picture of half the size, stretched over the window or not. Look at what the window really shows.
    for (const bool stretch : {true, false}) {
        newest.Reset();
        swapchain.Reset();
        auto small = chain;
        small.Scaling = stretch ? DXGI_SCALING_STRETCH : DXGI_SCALING_NONE;
        small.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        UINT width = 0, height = 0;
        platform::WindowSize(width, height);
        small.Width = width / 2;
        small.Height = height / 2;
        Need(make(setup.queue.Get(), small), "a swap chain for a small picture");
        Need(swapchain.As(&newest), "IDXGISwapChain3");
        ComPtr<ID3D12DescriptorHeap> heap;
        ComPtr<ID3D12CommandAllocator> allocator;
        ComPtr<ID3D12GraphicsCommandList> list;
        const D3D12_DESCRIPTOR_HEAP_DESC one = {D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
        Need(setup.device->CreateDescriptorHeap(&one, IID_PPV_ARGS(&heap)), "CreateDescriptorHeap");
        Need(setup.device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator)), "CreateCommandAllocator");
        Need(setup.device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr, IID_PPV_ARGS(&list)), "CreateCommandList");
        Need(list->Close(), "Close");
        const auto view = heap->GetCPUDescriptorHandleForHeapStart();
        const float orange[4] = {1, 0.5f, 0, 1};
        bool shown_right = false;
        for (int i = 0; i < 90 && !shown_right; ++i) {  // macOS needs a moment
            platform::PumpEvents();
            ComPtr<ID3D12Resource> buffer;
            Need(newest->GetBuffer(newest->GetCurrentBackBufferIndex(), IID_PPV_ARGS(&buffer)), "GetBuffer");
            setup.device->CreateRenderTargetView(buffer.Get(), nullptr, view);
            Need(allocator->Reset(), "Reset");
            Need(list->Reset(allocator.Get(), nullptr), "Reset");
            list->ClearRenderTargetView(view, orange, 0, nullptr);
            Need(list->Close(), "Close");
            ID3D12CommandList* lists[] = {list.Get()};
            setup.queue->ExecuteCommandLists(1, lists);
            Need(newest->Present(1, 0), "Present");
            setup.Finish();
            const int w = static_cast<int>(width), h = static_cast<int>(height);
            const int first = platform::ShownAt(w / 4, h / 4), last = platform::ShownAt(w * 3 / 4, h * 3 / 4), right = platform::ShownAt(w * 3 / 4, h / 4), below = platform::ShownAt(w / 4, h * 3 / 4);
            if (first < 0) { shown_right = true; break; }  // not known here
            const auto is_orange = [](int c) { return (c >> 16) > 200 && (c >> 8 & 255) > 90 && (c >> 8 & 255) < 170 && (c & 255) < 90; };
            const auto is_dark = [](int c) { return (c >> 16) < 60 && (c >> 8 & 255) < 60 && (c & 255) < 60; };
            shown_right = is_orange(first) && (stretch ? is_orange(last) && is_orange(right) && is_orange(below) : is_dark(last) && is_dark(right) && is_dark(below));
            if (i == 89) printf("  shown: %06x %06x %06x %06x\n", first, right, below, last);
        }
        Expect(shown_right, stretch ? "a small picture is stretched over the window" : "or stays small at the top left");
    }

    // Without waiting for the display.
    ComPtr<IDXGIFactory5> factory5;
    ComPtr<IDXGIFactory6> factory6;
    BOOL tearing = FALSE;
    Need(factory.As(&factory5), "IDXGIFactory5");
    Need(factory.As(&factory6), "IDXGIFactory6");
    Expect(factory5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &tearing, sizeof tearing) == S_OK && tearing, "pictures can go to the display without waiting for it");
    Expect(SUCCEEDED(factory6->EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(more.ReleaseAndGetAddressOf()))) &&
               factory6->EnumAdapterByGpuPreference(1, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(more.ReleaseAndGetAddressOf())) == DXGI_ERROR_NOT_FOUND, "the fastest GPU is the only one");
    Expect(newest->Present(0, DXGI_PRESENT_ALLOW_TEARING) == DXGI_ERROR_INVALID_CALL, "but not when the swap chain was made without the flag");
    newest.Reset();
    swapchain.Reset();
    chain.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING;
    Need(make(setup.queue.Get(), chain), "a swap chain that allows tearing");
    Need(swapchain.As(&newest), "IDXGISwapChain3");
    Expect(newest->Present(1, DXGI_PRESENT_ALLOW_TEARING) == DXGI_ERROR_INVALID_CALL && newest->ResizeBuffers(0, 320, 200, DXGI_FORMAT_UNKNOWN, 0) == DXGI_ERROR_INVALID_CALL, "tearing with a wait for the display, or lost at a resize");
    // This flag matters only for full screen, and may come and go.
    Expect(newest->ResizeBuffers(0, 320, 200, DXGI_FORMAT_UNKNOWN, DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING | DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH) == S_OK &&
               newest->ResizeBuffers(0, 320, 200, DXGI_FORMAT_UNKNOWN, DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING) == S_OK, "a swap chain that may change the resolution of the display");
    // The speed is no measure: macOS shows every new window at most 60 times a second for its first 20 seconds, and more
    // than 500 times later. So look at the switch that our engine sets.
    bool shown = true, right = true;
    const auto show = [&](UINT interval, UINT flags) {
        for (int i = 0; i < 3; ++i) {
            platform::PumpEvents();
            shown &= newest->Present(interval, flags) == S_OK;
        }
        const int waits = platform::WaitsForDisplay();
        right &= waits < 0 || waits == static_cast<int>(interval);
    };
    show(0, DXGI_PRESENT_ALLOW_TEARING);
    show(1, 0);
    show(0, 0);
    show(1, 0);
    setup.Finish();
    Expect(shown && right, platform::WaitsForDisplay() < 0 ? "pictures with and without vsync, one after another" : "a window has vsync only when the program asks for it");

    // With vsync, a program is never faster than the display, also when nobody can see its window. macOS by itself would let it
    // make twice as many pictures then. It can be slower when the Mac has other work, so ask only that it goes on.
    const auto rate = [&] {
        double start = 0;
        for (int i = 0; i < 70; ++i) {
            if (i == 20) start = platform::Seconds();  // the first ones still belong to what was before
            platform::PumpEvents();
            Need(newest->Present(1, 0), "Present");
        }
        return 50 / (platform::Seconds() - start);
    };
    const double visible = rate();
    platform::HideWindow(true);
    const double hidden = rate();
    platform::HideWindow(false);
    const double again = rate();
    // After a pause, the engine may show three pictures at once, and its clock is 1% fast. So 50 pictures take the time of
    // at least 47 * 0.99, which is 7.5% faster than the display. The fault that this looks for is 100% faster.
    const double refreshes = platform::DisplayRate(), most = refreshes * 1.1;
    printf("pictures in a second: %.1f, hidden %.1f, and visible again %.1f, on a display with %.1f\n", visible, hidden, again, refreshes);
    Expect(refreshes > 0 && visible < most && hidden < most && again < most, "a program with vsync is not faster than the display, also in a hidden window");
    Expect(std::min({visible, hidden, again}) > 5, "and it goes on in a hidden window");
    newest.Reset();
    swapchain.Reset();

    chain.Flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
#ifndef _WIN32
    Expect(make(setup.queue.Get(), chain) == E_NOTIMPL && !swapchain, "a waitable object outside of Windows says it is missing");
#else
    // The program may have one picture in work, then three. Each one that is done allows one more.
    Need(make(setup.queue.Get(), chain), "a swap chain with a waitable object");
    Need(swapchain.As(&newest), "IDXGISwapChain3");
    const HANDLE ready = newest->GetFrameLatencyWaitableObject();
    const auto count = [&](int most) {
        int found = 0;
        while (found < most && WaitForSingleObject(ready, 200) == WAIT_OBJECT_0) ++found;
        return found;
    };
    UINT latency = 0;
    Expect(ready && newest->GetMaximumFrameLatency(&latency) == S_OK && latency == 1 && count(9) == 1, "a new swap chain allows one picture");
    bool turns = true;
    for (int i = 0; i < 20; ++i) turns &= newest->Present(1, 0) == S_OK && WaitForSingleObject(ready, 1000) == WAIT_OBJECT_0;
    Expect(turns && count(9) == 0, "and one more after each");
    Expect(newest->SetMaximumFrameLatency(3) == S_OK && count(9) == 2, "then two more at once");
    Expect(newest->SetMaximumFrameLatency(1) == S_OK && newest->Present(1, 0) == S_OK && newest->Present(1, 0) == S_OK && newest->Present(1, 0) == S_OK && count(9) == 1, "and fewer again");
    Expect(newest->SetMaximumFrameLatency(0) == DXGI_ERROR_INVALID_CALL && newest->SetMaximumFrameLatency(17) == DXGI_ERROR_INVALID_CALL, "wrong numbers of pictures");
    CloseHandle(ready);

    // Displays.
    ComPtr<IDXGIOutput> output, containing, none;
    ComPtr<IDXGIOutput6> newer;
    DXGI_OUTPUT_DESC display = {}, same_display = {};
    DXGI_OUTPUT_DESC1 colors = {};
    Need(adapter->EnumOutputs(0, &output), "EnumOutputs");
    Need(output->GetDesc(&display), "GetDesc");
    Need(newest->GetContainingOutput(&containing), "GetContainingOutput");
    Need(containing->GetDesc(&same_display), "GetDesc");
    Need(output.As(&newer), "IDXGIOutput6");
    Need(newer->GetDesc1(&colors), "GetDesc1");
    Expect(display.DesktopCoordinates.right == GetSystemMetrics(SM_CXSCREEN) && display.DesktopCoordinates.bottom == GetSystemMetrics(SM_CYSCREEN) && display.AttachedToDesktop && display.DeviceName[0], "the first display is the main one");
    Expect(same_display.DesktopCoordinates.right > same_display.DesktopCoordinates.left && colors.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709 && colors.Monitor == display.Monitor, "a window knows its display, which shows sRGB");
    Expect(adapter->EnumOutputs(99, &none) == DXGI_ERROR_NOT_FOUND && !none, "the list of displays ends");
#endif
    setup.Finish();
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
