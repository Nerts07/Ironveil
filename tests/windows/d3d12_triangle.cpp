// Draws a triangle with Direct3D 12 and checks the result by copying the back buffer to a readback buffer.
#define WIDL_EXPLICIT_AGGREGATE_RETURNS  // GCC and MSVC return small structs differently; this picks the MSVC way
#include "test_window.h"
#include <d3d12.h>
#include <d3dcompiler.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
using Microsoft::WRL::ComPtr;

namespace {
constexpr UINT kBuffers = 2;

D3D12_RESOURCE_BARRIER Transition(ID3D12Resource* resource, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
    D3D12_RESOURCE_BARRIER barrier = {};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = resource;
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrier.Transition.StateBefore = before;
    barrier.Transition.StateAfter = after;
    return barrier;
}
}  // namespace

int main(int argc, char** argv) {
    const Options options = ParseOptions(argc, argv);
    TestWindow window;
    OpenTestWindow(window, L"Ironveil D3D12 test");

    ComPtr<IDXGIFactory4> factory;
    ComPtr<IDXGIAdapter1> adapter;
    ComPtr<ID3D12Device> device;
    CHECK_HR(CreateDXGIFactory1(IID_PPV_ARGS(&factory)));
    CHECK_HR(factory->EnumAdapters1(0, &adapter));
    CHECK_HR(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)));
    DXGI_ADAPTER_DESC1 adapter_desc;
    CHECK_HR(adapter->GetDesc1(&adapter_desc));
    Log("D3D12 device on %ls", adapter_desc.Description);
    LogModule(L"d3d12.dll");
    LogModule(L"dxgi.dll");

    D3D12_COMMAND_QUEUE_DESC queue_desc = {};
    ComPtr<ID3D12CommandQueue> queue;
    CHECK_HR(device->CreateCommandQueue(&queue_desc, IID_PPV_ARGS(&queue)));

    DXGI_SWAP_CHAIN_DESC1 desc = {};
    desc.Width = window.width;
    desc.Height = window.height;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = kBuffers;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    ComPtr<IDXGISwapChain1> swapchain1;
    ComPtr<IDXGISwapChain3> swapchain;
    CHECK_HR(factory->CreateSwapChainForHwnd(queue.Get(), window.hwnd, &desc, nullptr, nullptr, &swapchain1));
    CHECK_HR(swapchain1.As(&swapchain));

    D3D12_DESCRIPTOR_HEAP_DESC heap_desc = {};
    heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    heap_desc.NumDescriptors = kBuffers;
    ComPtr<ID3D12DescriptorHeap> rtv_heap;
    CHECK_HR(device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&rtv_heap)));
    const UINT rtv_size = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    const auto rtv = [&](UINT index) {
        D3D12_CPU_DESCRIPTOR_HANDLE handle;
        rtv_heap->GetCPUDescriptorHandleForHeapStart(&handle);
        handle.ptr += static_cast<SIZE_T>(index) * rtv_size;
        return handle;
    };

    ComPtr<ID3D12Resource> back_buffers[kBuffers];
    const auto create_targets = [&] {
        for (UINT i = 0; i < kBuffers; ++i) {
            CHECK_HR(swapchain->GetBuffer(i, IID_PPV_ARGS(&back_buffers[i])));
            device->CreateRenderTargetView(back_buffers[i].Get(), nullptr, rtv(i));
        }
    };
    create_targets();

    D3D12_ROOT_SIGNATURE_DESC root_desc = {};
    ComPtr<ID3DBlob> root_blob, vs_code, ps_code, errors;
    ComPtr<ID3D12RootSignature> root_signature;
    CHECK_HR(D3D12SerializeRootSignature(&root_desc, D3D_ROOT_SIGNATURE_VERSION_1, &root_blob, &errors));
    CHECK_HR(device->CreateRootSignature(0, root_blob->GetBufferPointer(), root_blob->GetBufferSize(),
                                         IID_PPV_ARGS(&root_signature)));
    CHECK_HR(D3DCompile(kShaderSource, strlen(kShaderSource), nullptr, nullptr, nullptr, "vs_main", "vs_5_0", 0, 0,
                        &vs_code, &errors));
    CHECK_HR(D3DCompile(kShaderSource, strlen(kShaderSource), nullptr, nullptr, nullptr, "ps_main", "ps_5_0", 0, 0,
                        &ps_code, &errors));

    D3D12_GRAPHICS_PIPELINE_STATE_DESC pso_desc = {};
    pso_desc.pRootSignature = root_signature.Get();
    pso_desc.VS = {vs_code->GetBufferPointer(), vs_code->GetBufferSize()};
    pso_desc.PS = {ps_code->GetBufferPointer(), ps_code->GetBufferSize()};
    pso_desc.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    pso_desc.SampleMask = UINT_MAX;
    pso_desc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    pso_desc.RasterizerState.CullMode = D3D12_CULL_MODE_BACK;
    pso_desc.RasterizerState.DepthClipEnable = TRUE;
    pso_desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pso_desc.NumRenderTargets = 1;
    pso_desc.RTVFormats[0] = desc.Format;
    pso_desc.SampleDesc.Count = 1;
    ComPtr<ID3D12PipelineState> pso;
    CHECK_HR(device->CreateGraphicsPipelineState(&pso_desc, IID_PPV_ARGS(&pso)));

    ComPtr<ID3D12CommandAllocator> allocators[kBuffers];
    for (auto& allocator : allocators)
        CHECK_HR(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator)));
    ComPtr<ID3D12GraphicsCommandList> list;
    CHECK_HR(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocators[0].Get(), nullptr,
                                       IID_PPV_ARGS(&list)));
    CHECK_HR(list->Close());

    // The fence tells the CPU when the GPU has finished a frame, so its allocator can be reused.
    ComPtr<ID3D12Fence> fence;
    CHECK_HR(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)));
    HANDLE fence_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    UINT64 last_value = 0;
    UINT64 frame_values[kBuffers] = {};
    const auto wait_for = [&](UINT64 value) {
        if (fence->GetCompletedValue() >= value) return;
        CHECK_HR(fence->SetEventOnCompletion(value, fence_event));
        if (WaitForSingleObject(fence_event, 10000) != WAIT_OBJECT_0) Fail("GPU fence timed out", E_FAIL);
    };
    const auto signal = [&] {
        CHECK_HR(queue->Signal(fence.Get(), ++last_value));
        return last_value;
    };

    FrameClock clock(options);
    while (window.open) {
        PumpMessages();
        if (!window.open) break;
        if (window.resized) {
            window.resized = false;
            wait_for(signal());
            for (auto& buffer : back_buffers) buffer.Reset();
            CHECK_HR(swapchain->ResizeBuffers(0, window.width, window.height, DXGI_FORMAT_UNKNOWN, 0));
            create_targets();
        }

        const UINT index = swapchain->GetCurrentBackBufferIndex();
        wait_for(frame_values[index]);
        CHECK_HR(allocators[index]->Reset());
        CHECK_HR(list->Reset(allocators[index].Get(), pso.Get()));

        ID3D12Resource* target = back_buffers[index].Get();
        const D3D12_CPU_DESCRIPTOR_HANDLE target_view = rtv(index);
        auto barrier = Transition(target, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
        list->ResourceBarrier(1, &barrier);
        const D3D12_VIEWPORT viewport = {0, 0, static_cast<float>(window.width), static_cast<float>(window.height), 0, 1};
        const D3D12_RECT scissor = {0, 0, static_cast<LONG>(window.width), static_cast<LONG>(window.height)};
        list->SetGraphicsRootSignature(root_signature.Get());
        list->RSSetViewports(1, &viewport);
        list->RSSetScissorRects(1, &scissor);
        list->OMSetRenderTargets(1, &target_view, FALSE, nullptr);
        list->ClearRenderTargetView(target_view, kClear, 0, nullptr);
        list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        list->DrawInstanced(3, 1, 0, 0);

        const bool check = clock.ShouldCheck();
        ComPtr<ID3D12Resource> readback;
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint = {};
        D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_RENDER_TARGET;
        if (check) {
            footprint.Footprint.Format = desc.Format;
            footprint.Footprint.Width = window.width;
            footprint.Footprint.Height = window.height;
            footprint.Footprint.Depth = 1;
            footprint.Footprint.RowPitch = (window.width * 4 + D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1) &
                                           ~(D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1);
            D3D12_HEAP_PROPERTIES heap = {};
            heap.Type = D3D12_HEAP_TYPE_READBACK;
            D3D12_RESOURCE_DESC buffer = {};
            buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            buffer.Width = static_cast<UINT64>(footprint.Footprint.RowPitch) * window.height;
            buffer.Height = 1;
            buffer.DepthOrArraySize = 1;
            buffer.MipLevels = 1;
            buffer.SampleDesc.Count = 1;
            buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            CHECK_HR(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer,
                                                     D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&readback)));
            barrier = Transition(target, state, D3D12_RESOURCE_STATE_COPY_SOURCE);
            state = D3D12_RESOURCE_STATE_COPY_SOURCE;
            list->ResourceBarrier(1, &barrier);
            D3D12_TEXTURE_COPY_LOCATION to = {}, from = {};
            to.pResource = readback.Get();
            to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            to.PlacedFootprint = footprint;
            from.pResource = target;
            from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
        }
        barrier = Transition(target, state, D3D12_RESOURCE_STATE_PRESENT);
        list->ResourceBarrier(1, &barrier);
        CHECK_HR(list->Close());

        ID3D12CommandList* lists[] = {list.Get()};
        queue->ExecuteCommandLists(1, lists);
        if (check) {
            wait_for(signal());
            void* data = nullptr;
            CHECK_HR(readback->Map(0, nullptr, &data));
            CheckPixels(static_cast<const uint8_t*>(data), footprint.Footprint.RowPitch, window.width, window.height);
            readback->Unmap(0, nullptr);
        }
        CHECK_HR(swapchain->Present(options.vsync ? 1 : 0, 0));
        frame_values[index] = signal();
        clock.EndFrame(window);
    }
    wait_for(signal());
    CHECK_HR(device->GetDeviceRemovedReason());
    CloseHandle(fence_event);
    clock.Report();
    Log("DONE");
    return 0;
}
