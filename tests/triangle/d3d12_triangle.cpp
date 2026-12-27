// Draws a triangle with nothing but Direct3D 12 and DXGI calls, as a small Windows game would.
// The same source is built for the Mac, where Ironveil answers the calls, and for Windows.
//
// Usage: d3d12_triangle [--shaders FOLDER] [--frames N | --seconds N] [--resize] [--no-vsync] [--save FILE.bmp]
//   --shaders   where triangle.vertex.dxil and triangle.pixel.dxil are
//   --resize    make the window larger after 30 frames and check the picture again
//   --save      write the first checked picture to a file
#include "platform.h"

#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "../common/expected_triangle.h"

using Microsoft::WRL::ComPtr;

namespace {

constexpr UINT kBuffers = 2;
constexpr DXGI_FORMAT kFormat = DXGI_FORMAT_R8G8B8A8_UNORM;

struct Options {
#ifdef TRIANGLE_DXIL_FOLDER
    std::string shaders = TRIANGLE_DXIL_FOLDER;
#else
    std::string shaders = ".";
#endif
    int frames = 0;
    double seconds = 0;
    bool resize = false;
    bool vsync = true;
    const char* save = nullptr;
};

[[noreturn]] void Fail(const char* what, HRESULT hr) {
    printf("FAIL %s (HRESULT 0x%08x)\n", what, static_cast<unsigned>(hr));
    fflush(stdout);
    exit(1);
}
#define CHECK(expression)                                       \
    do {                                                        \
        const HRESULT check_result = (expression);              \
        if (FAILED(check_result)) Fail(#expression, check_result); \
    } while (0)

Options ParseOptions(int argc, char** argv) {
    Options options;
    for (int i = 1; i < argc; ++i) {
        const bool more = i + 1 < argc;
        if (!strcmp(argv[i], "--shaders") && more) options.shaders = argv[++i];
        else if (!strcmp(argv[i], "--frames") && more) options.frames = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--seconds") && more) options.seconds = atof(argv[++i]);
        else if (!strcmp(argv[i], "--resize")) options.resize = true;
        else if (!strcmp(argv[i], "--no-vsync")) options.vsync = false;
        else if (!strcmp(argv[i], "--save") && more) options.save = argv[++i];
        else Fail((std::string("unknown option ") + argv[i]).c_str(), E_INVALIDARG);
    }
    return options;
}

std::vector<unsigned char> LoadFile(const std::string& path) {
    std::vector<unsigned char> bytes;
    FILE* file = fopen(path.c_str(), "rb");
    if (!file) Fail(("cannot open " + path).c_str(), E_FAIL);
    unsigned char block[4096];
    for (size_t read; (read = fread(block, 1, sizeof block, file)) > 0;) bytes.insert(bytes.end(), block, block + read);
    fclose(file);
    return bytes;
}

// A BMP file: a 54-byte header, then rows of blue, green, red and an unused byte, from the bottom up.
void SaveBmp(const char* path, const unsigned char* rgba, size_t pitch, UINT width, UINT height) {
    const UINT size = width * height * 4;
    const UINT header[13] = {54 + size, 0, 54, 40, width, height, 1 | 32 << 16, 0, size, 2835, 2835, 0, 0};
    FILE* file = fopen(path, "wb");
    if (!file) Fail("cannot write the picture", E_FAIL);
    fwrite("BM", 1, 2, file);
    fwrite(header, 4, 13, file);
    std::vector<unsigned char> row(width * 4u);
    for (UINT y = height; y-- > 0;) {
        for (UINT x = 0; x < width; ++x) {
            const unsigned char* pixel = rgba + y * pitch + x * 4;
            const unsigned char swapped[4] = {pixel[2], pixel[1], pixel[0], 255};
            memcpy(&row[x * 4], swapped, 4);
        }
        fwrite(row.data(), 1, row.size(), file);
    }
    fclose(file);
}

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
    const bool test = options.frames > 0 || options.seconds > 0;
    UINT width = 640, height = 480;
    if (!platform::OpenWindow("Ironveil: Direct3D 12 triangle", width, height, test)) Fail("cannot open a window", E_FAIL);

    // The device, its queue and the swap chain.
    ComPtr<IDXGIFactory4> factory;
    ComPtr<IDXGIAdapter1> adapter;
    ComPtr<ID3D12Device> device;
    CHECK(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)));
    CHECK(factory->EnumAdapters1(0, &adapter));
    CHECK(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)));
    DXGI_ADAPTER_DESC1 adapter_desc;
    CHECK(adapter->GetDesc1(&adapter_desc));
    printf("Direct3D 12 on %ls\n", adapter_desc.Description);

    D3D12_COMMAND_QUEUE_DESC queue_desc = {};
    ComPtr<ID3D12CommandQueue> queue;
    CHECK(device->CreateCommandQueue(&queue_desc, IID_PPV_ARGS(&queue)));

    DXGI_SWAP_CHAIN_DESC1 swapchain_desc = {};
    swapchain_desc.Width = width;
    swapchain_desc.Height = height;
    swapchain_desc.Format = kFormat;
    swapchain_desc.SampleDesc.Count = 1;
    swapchain_desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    swapchain_desc.BufferCount = kBuffers;
    swapchain_desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    ComPtr<IDXGISwapChain1> swapchain1;
    ComPtr<IDXGISwapChain3> swapchain;
    CHECK(factory->CreateSwapChainForHwnd(queue.Get(), platform::WindowHandle(), &swapchain_desc, nullptr, nullptr, &swapchain1));
    CHECK(factory->MakeWindowAssociation(platform::WindowHandle(), DXGI_MWA_NO_ALT_ENTER));
    CHECK(swapchain1.As(&swapchain));

    // One render target view for each back buffer.
    D3D12_DESCRIPTOR_HEAP_DESC heap_desc = {};
    heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    heap_desc.NumDescriptors = kBuffers;
    ComPtr<ID3D12DescriptorHeap> targets;
    CHECK(device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&targets)));
    const UINT target_size = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    const auto target_view = [&](UINT index) {
        D3D12_CPU_DESCRIPTOR_HANDLE handle = targets->GetCPUDescriptorHandleForHeapStart();
        handle.ptr += SIZE_T{index} * target_size;
        return handle;
    };
    ComPtr<ID3D12Resource> back_buffers[kBuffers];
    const auto get_back_buffers = [&] {
        for (UINT i = 0; i < kBuffers; ++i) {
            CHECK(swapchain->GetBuffer(i, IID_PPV_ARGS(&back_buffers[i])));
            device->CreateRenderTargetView(back_buffers[i].Get(), nullptr, target_view(i));
        }
    };
    get_back_buffers();

    // The pipeline.
    D3D12_ROOT_SIGNATURE_DESC root_desc = {};
    ComPtr<ID3DBlob> root_blob, errors;
    ComPtr<ID3D12RootSignature> root_signature;
    CHECK(D3D12SerializeRootSignature(&root_desc, D3D_ROOT_SIGNATURE_VERSION_1, &root_blob, &errors));
    CHECK(device->CreateRootSignature(0, root_blob->GetBufferPointer(), root_blob->GetBufferSize(), IID_PPV_ARGS(&root_signature)));

    const auto vertex_shader = LoadFile(options.shaders + "/triangle.vertex.dxil");
    const auto pixel_shader = LoadFile(options.shaders + "/triangle.pixel.dxil");
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pipeline_desc = {};
    pipeline_desc.pRootSignature = root_signature.Get();
    pipeline_desc.VS = {vertex_shader.data(), vertex_shader.size()};
    pipeline_desc.PS = {pixel_shader.data(), pixel_shader.size()};
    pipeline_desc.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    pipeline_desc.SampleMask = UINT_MAX;
    pipeline_desc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    pipeline_desc.RasterizerState.CullMode = D3D12_CULL_MODE_BACK;
    pipeline_desc.RasterizerState.DepthClipEnable = TRUE;
    pipeline_desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pipeline_desc.NumRenderTargets = 1;
    pipeline_desc.RTVFormats[0] = kFormat;
    pipeline_desc.SampleDesc.Count = 1;
    ComPtr<ID3D12PipelineState> pipeline;
    CHECK(device->CreateGraphicsPipelineState(&pipeline_desc, IID_PPV_ARGS(&pipeline)));

    // One allocator per back buffer, because its memory may only be reused when the GPU has finished that frame.
    ComPtr<ID3D12CommandAllocator> allocators[kBuffers];
    for (auto& allocator : allocators) CHECK(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator)));
    ComPtr<ID3D12GraphicsCommandList> list;
    CHECK(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocators[0].Get(), nullptr, IID_PPV_ARGS(&list)));
    CHECK(list->Close());

    ComPtr<ID3D12Fence> fence;
    CHECK(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)));
    UINT64 last_value = 0, frame_values[kBuffers] = {};
    const auto wait_for = [&](UINT64 value) {
        if (fence->GetCompletedValue() < value) CHECK(fence->SetEventOnCompletion(value, nullptr));  // without an event, this waits
    };
    const auto signal = [&] {
        CHECK(queue->Signal(fence.Get(), ++last_value));
        return last_value;
    };

    const double start = platform::Seconds();
    int frame = 0, checked = 0, resized_at = INT_MAX - 100;
    bool good = true;
    while (platform::PumpEvents()) {
        if (options.frames && frame == options.frames) break;
        if (options.seconds > 0 && platform::Seconds() - start >= options.seconds) break;
        if (options.resize && frame == 30) {
            platform::ResizeWindow(800, 600);
            resized_at = frame;
        }
        UINT window_width = 0, window_height = 0;
        platform::WindowSize(window_width, window_height);
        if (window_width && window_height && (window_width != width || window_height != height)) {
            wait_for(signal());
            for (auto& buffer : back_buffers) buffer.Reset();
            width = window_width;
            height = window_height;
            CHECK(swapchain->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, 0));
            get_back_buffers();
        }

        const UINT index = swapchain->GetCurrentBackBufferIndex();
        wait_for(frame_values[index]);
        CHECK(allocators[index]->Reset());
        CHECK(list->Reset(allocators[index].Get(), pipeline.Get()));

        ID3D12Resource* picture = back_buffers[index].Get();
        const D3D12_CPU_DESCRIPTOR_HANDLE view = target_view(index);
        auto barrier = Transition(picture, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
        list->ResourceBarrier(1, &barrier);
        const D3D12_VIEWPORT viewport = {0, 0, static_cast<float>(width), static_cast<float>(height), 0, 1};
        const D3D12_RECT scissor = {0, 0, static_cast<LONG>(width), static_cast<LONG>(height)};
        const float clear[4] = {expected::kClear[0] / 255.0f, expected::kClear[1] / 255.0f, expected::kClear[2] / 255.0f, 1};
        list->SetGraphicsRootSignature(root_signature.Get());
        list->RSSetViewports(1, &viewport);
        list->RSSetScissorRects(1, &scissor);
        list->OMSetRenderTargets(1, &view, FALSE, nullptr);
        list->ClearRenderTargetView(view, clear, 0, nullptr);
        list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        list->DrawInstanced(3, 1, 0, 0);

        // Now and then, also copy the picture to memory that the CPU can read.
        const bool check = test && (frame == 5 || frame == resized_at + 10);
        ComPtr<ID3D12Resource> readback;
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT place = {};
        D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_RENDER_TARGET;
        if (check) {
            place.Footprint.Format = kFormat;
            place.Footprint.Width = width;
            place.Footprint.Height = height;
            place.Footprint.Depth = 1;
            place.Footprint.RowPitch = (width * 4 + D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1) & ~(D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1u);
            D3D12_HEAP_PROPERTIES heap = {};
            heap.Type = D3D12_HEAP_TYPE_READBACK;
            D3D12_RESOURCE_DESC buffer = {};
            buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            buffer.Width = UINT64{place.Footprint.RowPitch} * height;
            buffer.Height = 1;
            buffer.DepthOrArraySize = 1;
            buffer.MipLevels = 1;
            buffer.SampleDesc.Count = 1;
            buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            CHECK(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&readback)));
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

        ID3D12CommandList* lists[] = {list.Get()};
        queue->ExecuteCommandLists(1, lists);
        if (check) {
            wait_for(signal());
            void* data = nullptr;
            CHECK(readback->Map(0, nullptr, &data));
            const auto* pixels = static_cast<const unsigned char*>(data);
            good &= expected::CheckTriangle(pixels, place.Footprint.RowPitch, width, height, expected::Order::kRgba);
            if (options.save && !checked) SaveBmp(options.save, pixels, place.Footprint.RowPitch, width, height);
            readback->Unmap(0, nullptr);
            ++checked;
        }
        CHECK(swapchain->Present(options.vsync ? 1 : 0, 0));
        frame_values[index] = signal();
        ++frame;
    }

    // Everything the GPU still uses must stay until it has finished.
    wait_for(signal());
    CHECK(device->GetDeviceRemovedReason());
    const double seconds = platform::Seconds() - start;
    const int wanted_checks = options.resize ? 2 : 1;
    if (test && checked < wanted_checks) Fail("the program ended before the picture was checked", E_FAIL);
    if (options.frames && frame < options.frames) Fail("the window was closed before the test ended", E_FAIL);
    printf("frames=%d seconds=%.2f fps=%.1f\n%s\n", frame, seconds, frame / seconds, good ? "DONE" : "FAILED");
    platform::CloseWindow();
    return good ? 0 : 1;
}
