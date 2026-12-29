// A stand-in for a game, to measure how long input takes to reach the screen.
//
// It counts key presses and draws nothing but that count, as the colour of the whole picture. tests/tools/lag_probe.m sends
// the keys and asks macOS when each picture was shown. tests/tools/input_lag.py puts both together.
//
// Real engines differ in what delays input, so all of that can be chosen here:
//   --api d3d11|d3d12
//   --threads 1|2|3   1: one thread does everything. 2: the picture is drawn on a second thread, as in Unity.
//                     3: simulation, rendering and presenting have a thread each, as in Unreal Engine.
//   --cpu MS          work of the processor for each picture, shared between the threads
//   --gpu N           work of the graphics chip for each picture, as rounds of a loop for each pixel
//   --latency N       what the game itself asks for: a waitable swap chain, or IDXGIDevice1::SetMaximumFrameLatency with --old
//   --fence           waits until the picture before is finished on the graphics chip, as Unreal Engine does
//   --window-thread   the window lives on a thread of its own, which only collects input
//   --old             a swap chain of the old kind (DISCARD), as in many games for Direct3D 11
//   --no-vsync, --fullscreen, --seconds N, --out FILE
#define WIDL_EXPLICIT_AGGREGATE_RETURNS  // GCC and MSVC return small structs differently; this picks the MSVC way
#include "test_window.h"
#include <d3d11_1.h>
#include <d3d12.h>
#include <d3dcompiler.h>
#include <dxgi1_5.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
using Microsoft::WRL::ComPtr;

namespace {

struct Settings {
    bool d3d12 = false, vsync = true, fence = false, window_thread = false, old = false, fullscreen = false;
    int threads = 1, gpu = 0, latency = 0;
    double cpu = 1, seconds = 10;
    const char* out = nullptr;
};

int64_t Now() {
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    return now.QuadPart;
}
int64_t Frequency() {
    static const int64_t frequency = [] { LARGE_INTEGER value; QueryPerformanceFrequency(&value); return value.QuadPart; }();
    return frequency;
}

// Keeps the processor busy, as a game does. Sleeping would let macOS slow the processor down.
void Work(double milliseconds) {
    const int64_t end = Now() + static_cast<int64_t>(milliseconds / 1000 * static_cast<double>(Frequency()));
    volatile double sink = 1;
    while (Now() < end)
        for (int i = 0; i < 200; ++i) sink = sink * 1.0000001 + 0.0000001;
}

// ---- Input ----

std::atomic<uint32_t> inputs = 0;  // how many key events have arrived
std::atomic<bool> running = true;

LRESULT CALLBACK Procedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    switch (message) {
    case WM_INPUT: {
        RAWINPUT input = {};
        UINT size = sizeof input;
        if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lparam), RID_INPUT, &input, &size, sizeof(RAWINPUTHEADER)) != static_cast<UINT>(-1) &&
            input.header.dwType == RIM_TYPEKEYBOARD && input.data.keyboard.VKey == 'K')
            ++inputs;
        return DefWindowProcW(window, message, wparam, lparam);
    }
    case WM_DESTROY:
        running = false;
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

HWND MakeWindow(bool fullscreen) {
    WNDCLASSW type = {};
    type.lpfnWndProc = Procedure;
    type.hInstance = GetModuleHandleW(nullptr);
    type.hCursor = LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_ARROW));
    type.lpszClassName = L"IronveilLag";
    RegisterClassW(&type);
    const int width = GetSystemMetrics(SM_CXSCREEN), height = GetSystemMetrics(SM_CYSCREEN);
    // The small window stays on top, because macOS shows covered ones in another rhythm. It does not take the keyboard from
    // the person who is using the Mac: the test sends its keys straight to this window.
    const HWND window = fullscreen
        ? CreateWindowExW(0, type.lpszClassName, L"Ironveil lag test", WS_POPUP, 0, 0, width, height, nullptr, nullptr, type.hInstance, nullptr)
        : CreateWindowExW(WS_EX_TOPMOST | WS_EX_NOACTIVATE, type.lpszClassName, L"Ironveil lag test", WS_OVERLAPPEDWINDOW, 8, 40, 340, 260, nullptr, nullptr, type.hInstance, nullptr);
    if (!window) Fail("CreateWindowExW", HRESULT_FROM_WIN32(GetLastError()));
    ShowWindow(window, fullscreen ? SW_SHOW : SW_SHOWNOACTIVATE);
    if (fullscreen) SetForegroundWindow(window);
    // Raw input, as many games use it. This way it also comes to a window that is not in front.
    const RAWINPUTDEVICE keyboard = {1, 6, RIDEV_INPUTSINK, window};
    if (!RegisterRawInputDevices(&keyboard, 1, sizeof keyboard)) Fail("RegisterRawInputDevices", HRESULT_FROM_WIN32(GetLastError()));
    return window;
}

// ---- One picture on its way through the threads ----

struct Picture {
    uint32_t number = 0, inputs = 0;
    int64_t begun = 0, sampled = 0, presenting = 0, presented = 0;  // times of QueryPerformanceCounter
};
std::vector<Picture> history;

// Hands one picture at a time to the next thread. `Put` waits until the next thread has taken it, which happens when that one
// is done with the picture before. So each thread is one picture ahead of the next, as in Unreal Engine and Unity.
class Handover {
public:
    void Put(const Picture& picture) {
        std::unique_lock lock(mutex_);
        picture_ = picture;
        full_ = true;
        changed_.notify_all();
        changed_.wait(lock, [&] { return !full_ || !running; });
    }
    bool Take(Picture& picture) {
        std::unique_lock lock(mutex_);
        changed_.wait(lock, [&] { return full_ || !running; });
        if (!full_) return false;
        picture = picture_;
        full_ = false;
        changed_.notify_all();
        return true;
    }
    void Wake() {
        const std::lock_guard lock(mutex_);
        changed_.notify_all();
    }

private:
    std::mutex mutex_;  // protects everything below
    std::condition_variable changed_;
    Picture picture_;
    bool full_ = false;
};

// ---- Drawing ----

constexpr char kShader[] = R"(
cbuffer Numbers : register(b0) { float4 colour; uint rounds; }
float4 vs(uint id : SV_VertexID) : SV_Position { return float4(id == 1 ? 3 : -1, id == 2 ? 3 : -1, 0, 1); }
float4 ps(float4 place : SV_Position) : SV_Target {
    float x = place.x * 0.001;
    [loop] for (uint i = 0; i < rounds; ++i) x = sin(x * 1.7 + i) + 0.5;
    return float4(colour.rgb, 1) + (x > 1000 ? 1 : 0);
}
)";
struct Numbers { float colour[4]; uint32_t rounds, padding[3]; };

Numbers NumbersFor(const Picture& picture, int gpu) {
    // The colour says which picture this is and what it knows: red has the number of inputs, green and blue the number of the
    // picture. Only eight steps each, so that they can still be told apart after macOS has converted the colours.
    const auto step = [](uint32_t value) { return static_cast<float>((value & 7) * 32 + 16) / 255.0f; };
    return {{step(picture.inputs), step(picture.number), step(picture.number >> 3), 1}, static_cast<uint32_t>(gpu), {}};
}

ComPtr<ID3DBlob> Compile(const char* entry, const char* target) {
    ComPtr<ID3DBlob> code, errors;
    CHECK_HR(D3DCompile(kShader, strlen(kShader), nullptr, nullptr, nullptr, entry, target, 0, 0, &code, &errors));
    return code;
}

class Renderer {
public:
    virtual ~Renderer() = default;
    virtual void Draw(const Picture& picture) = 0;  // everything of a picture except Present
    virtual void Present(UINT interval) = 0;
    virtual void Finish() = 0;
    HANDLE waitable = nullptr;
};

DXGI_SWAP_CHAIN_DESC1 Describe(HWND window, const Settings& settings) {
    RECT client;
    GetClientRect(window, &client);
    DXGI_SWAP_CHAIN_DESC1 desc = {};
    desc.Width = static_cast<UINT>(client.right);
    desc.Height = static_cast<UINT>(client.bottom);
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = settings.old ? 1 : 3;
    desc.SwapEffect = settings.old ? DXGI_SWAP_EFFECT_DISCARD : DXGI_SWAP_EFFECT_FLIP_DISCARD;
    if (settings.latency && !settings.old) desc.Flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
    return desc;
}

void AskForLatency(IDXGISwapChain1* swapchain, const Settings& settings, HANDLE& waitable) {
    if (!settings.latency || settings.old) return;
    ComPtr<IDXGISwapChain2> newer;
    CHECK_HR(swapchain->QueryInterface(IID_PPV_ARGS(&newer)));
    CHECK_HR(newer->SetMaximumFrameLatency(static_cast<UINT>(settings.latency)));
    waitable = newer->GetFrameLatencyWaitableObject();
}

class Renderer11 final : public Renderer {
public:
    Renderer11(HWND window, const Settings& settings) : settings_(settings) {
        const D3D_FEATURE_LEVEL wanted = D3D_FEATURE_LEVEL_11_0;
        CHECK_HR(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &wanted, 1, D3D11_SDK_VERSION, &device_, nullptr, &context_));
        ComPtr<IDXGIDevice1> dxgi;
        ComPtr<IDXGIAdapter> adapter;
        ComPtr<IDXGIFactory2> factory;
        CHECK_HR(device_.As(&dxgi));
        if (settings.latency && settings.old) CHECK_HR(dxgi->SetMaximumFrameLatency(static_cast<UINT>(settings.latency)));
        CHECK_HR(dxgi->GetAdapter(&adapter));
        CHECK_HR(adapter->GetParent(IID_PPV_ARGS(&factory)));
        const DXGI_SWAP_CHAIN_DESC1 desc = Describe(window, settings);
        CHECK_HR(factory->CreateSwapChainForHwnd(device_.Get(), window, &desc, nullptr, nullptr, &swapchain_));
        AskForLatency(swapchain_.Get(), settings, waitable);
        ComPtr<ID3D11Texture2D> buffer;
        CHECK_HR(swapchain_->GetBuffer(0, IID_PPV_ARGS(&buffer)));
        CHECK_HR(device_->CreateRenderTargetView(buffer.Get(), nullptr, &target_));
        const auto vs = Compile("vs", "vs_5_0"), ps = Compile("ps", "ps_5_0");
        CHECK_HR(device_->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &vs_));
        CHECK_HR(device_->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &ps_));
        D3D11_BUFFER_DESC numbers = {sizeof(Numbers), D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0};
        CHECK_HR(device_->CreateBuffer(&numbers, nullptr, &numbers_));
        const D3D11_QUERY_DESC query = {D3D11_QUERY_EVENT, 0};
        for (auto& done : done_) CHECK_HR(device_->CreateQuery(&query, &done));
        viewport_ = {0, 0, static_cast<float>(desc.Width), static_cast<float>(desc.Height), 0, 1};
    }
    void Draw(const Picture& picture) override {
        D3D11_MAPPED_SUBRESOURCE memory;
        CHECK_HR(context_->Map(numbers_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &memory));
        *static_cast<Numbers*>(memory.pData) = NumbersFor(picture, settings_.gpu);
        context_->Unmap(numbers_.Get(), 0);
        context_->OMSetRenderTargets(1, target_.GetAddressOf(), nullptr);
        context_->RSSetViewports(1, &viewport_);
        context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context_->VSSetShader(vs_.Get(), nullptr, 0);
        context_->PSSetShader(ps_.Get(), nullptr, 0);
        context_->VSSetConstantBuffers(0, 1, numbers_.GetAddressOf());
        context_->PSSetConstantBuffers(0, 1, numbers_.GetAddressOf());
        context_->Draw(3, 0);
    }
    void Present(UINT interval) override {
        CHECK_HR(swapchain_->Present(interval, 0));
        if (!settings_.fence) return;
        context_->End(done_[number_ % 2].Get());
        if (number_++)
            while (context_->GetData(done_[number_ % 2].Get(), nullptr, 0, 0) == S_FALSE) Sleep(0);
    }
    void Finish() override {}

private:
    const Settings settings_;
    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11DeviceContext> context_;
    ComPtr<IDXGISwapChain1> swapchain_;
    ComPtr<ID3D11RenderTargetView> target_;
    ComPtr<ID3D11VertexShader> vs_;
    ComPtr<ID3D11PixelShader> ps_;
    ComPtr<ID3D11Buffer> numbers_;
    ComPtr<ID3D11Query> done_[2];
    D3D11_VIEWPORT viewport_;
    uint32_t number_ = 0;
};

class Renderer12 final : public Renderer {
public:
    Renderer12(HWND window, const Settings& settings) : settings_(settings) {
        ComPtr<IDXGIFactory4> factory;
        CHECK_HR(CreateDXGIFactory1(IID_PPV_ARGS(&factory)));
        CHECK_HR(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device_)));
        const D3D12_COMMAND_QUEUE_DESC queue = {};
        CHECK_HR(device_->CreateCommandQueue(&queue, IID_PPV_ARGS(&queue_)));
        const DXGI_SWAP_CHAIN_DESC1 desc = Describe(window, settings);
        ComPtr<IDXGISwapChain1> swapchain;
        CHECK_HR(factory->CreateSwapChainForHwnd(queue_.Get(), window, &desc, nullptr, nullptr, &swapchain));
        CHECK_HR(swapchain.As(&swapchain_));
        AskForLatency(swapchain_.Get(), settings, waitable);

        const D3D12_DESCRIPTOR_HEAP_DESC heap = {D3D12_DESCRIPTOR_HEAP_TYPE_RTV, kBuffers, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
        CHECK_HR(device_->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&views_)));
        for (UINT i = 0; i < kBuffers; ++i) {
            CHECK_HR(swapchain_->GetBuffer(i, IID_PPV_ARGS(&buffers_[i])));
            device_->CreateRenderTargetView(buffers_[i].Get(), nullptr, View(i));
            CHECK_HR(device_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocators_[i])));
        }
        D3D12_ROOT_PARAMETER parameter = {};
        parameter.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        parameter.Constants.Num32BitValues = sizeof(Numbers) / 4;
        const D3D12_ROOT_SIGNATURE_DESC root = {1, &parameter, 0, nullptr, D3D12_ROOT_SIGNATURE_FLAG_NONE};
        ComPtr<ID3DBlob> blob, errors;
        CHECK_HR(D3D12SerializeRootSignature(&root, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &errors));
        CHECK_HR(device_->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&root_)));
        const auto vs = Compile("vs", "vs_5_0"), ps = Compile("ps", "ps_5_0");
        D3D12_GRAPHICS_PIPELINE_STATE_DESC pipeline = {};
        pipeline.pRootSignature = root_.Get();
        pipeline.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
        pipeline.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
        pipeline.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        pipeline.SampleMask = UINT_MAX;
        pipeline.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        pipeline.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        pipeline.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        pipeline.NumRenderTargets = 1;
        pipeline.RTVFormats[0] = desc.Format;
        pipeline.SampleDesc.Count = 1;
        CHECK_HR(device_->CreateGraphicsPipelineState(&pipeline, IID_PPV_ARGS(&pipeline_)));
        CHECK_HR(device_->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocators_[0].Get(), nullptr, IID_PPV_ARGS(&list_)));
        CHECK_HR(list_->Close());
        CHECK_HR(device_->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence_)));
        event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        viewport_ = {0, 0, static_cast<float>(desc.Width), static_cast<float>(desc.Height), 0, 1};
        scissor_ = {0, 0, static_cast<LONG>(desc.Width), static_cast<LONG>(desc.Height)};
    }
    void Draw(const Picture& picture) override {
        const UINT index = swapchain_->GetCurrentBackBufferIndex();
        WaitFor(values_[index]);
        CHECK_HR(allocators_[index]->Reset());
        CHECK_HR(list_->Reset(allocators_[index].Get(), pipeline_.Get()));
        Barrier(index, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
        const D3D12_CPU_DESCRIPTOR_HANDLE view = View(index);
        const Numbers numbers = NumbersFor(picture, settings_.gpu);
        list_->SetGraphicsRootSignature(root_.Get());
        list_->SetGraphicsRoot32BitConstants(0, sizeof(Numbers) / 4, &numbers, 0);
        list_->RSSetViewports(1, &viewport_);
        list_->RSSetScissorRects(1, &scissor_);
        list_->OMSetRenderTargets(1, &view, FALSE, nullptr);
        list_->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        list_->DrawInstanced(3, 1, 0, 0);
        Barrier(index, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
        CHECK_HR(list_->Close());
        ID3D12CommandList* lists[] = {list_.Get()};
        queue_->ExecuteCommandLists(1, lists);
        current_ = index;
    }
    void Present(UINT interval) override {
        CHECK_HR(swapchain_->Present(interval, 0));
        const UINT64 before = last_;
        CHECK_HR(queue_->Signal(fence_.Get(), ++last_));
        values_[current_] = last_;
        if (settings_.fence) WaitFor(before);
    }
    void Finish() override { WaitFor(last_); }

private:
    static constexpr UINT kBuffers = 3;
    D3D12_CPU_DESCRIPTOR_HANDLE View(UINT index) {
        D3D12_CPU_DESCRIPTOR_HANDLE handle;
        views_->GetCPUDescriptorHandleForHeapStart(&handle);
        handle.ptr += static_cast<SIZE_T>(index) * device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        return handle;
    }
    void Barrier(UINT index, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
        D3D12_RESOURCE_BARRIER barrier = {};
        barrier.Transition.pResource = buffers_[index].Get();
        barrier.Transition.StateBefore = before;
        barrier.Transition.StateAfter = after;
        list_->ResourceBarrier(1, &barrier);
    }
    void WaitFor(UINT64 value) {
        if (fence_->GetCompletedValue() >= value) return;
        CHECK_HR(fence_->SetEventOnCompletion(value, event_));
        if (WaitForSingleObject(event_, 10000) != WAIT_OBJECT_0) Fail("the GPU did not finish", E_FAIL);
    }

    const Settings settings_;
    ComPtr<ID3D12Device> device_;
    ComPtr<ID3D12CommandQueue> queue_;
    ComPtr<IDXGISwapChain3> swapchain_;
    ComPtr<ID3D12DescriptorHeap> views_;
    ComPtr<ID3D12Resource> buffers_[kBuffers];
    ComPtr<ID3D12CommandAllocator> allocators_[kBuffers];
    ComPtr<ID3D12RootSignature> root_;
    ComPtr<ID3D12PipelineState> pipeline_;
    ComPtr<ID3D12GraphicsCommandList> list_;
    ComPtr<ID3D12Fence> fence_;
    HANDLE event_ = nullptr;
    UINT64 last_ = 0, values_[kBuffers] = {};
    UINT current_ = 0;
    D3D12_VIEWPORT viewport_;
    D3D12_RECT scissor_;
};

void PresentAndNote(Renderer& renderer, Picture& picture, const Settings& settings) {
    picture.presenting = Now();
    renderer.Present(settings.vsync ? 1 : 0);
    picture.presented = Now();
    history.push_back(picture);  // only the thread that presents does this
}

Settings Read(int argc, char** argv) {
    Settings settings;
    for (int i = 1; i < argc; ++i) {
        const std::string word = argv[i];
        const auto value = [&] { return i + 1 < argc ? argv[++i] : ""; };
        if (word == "--api") settings.d3d12 = !strcmp(value(), "d3d12");
        else if (word == "--threads") settings.threads = std::clamp(atoi(value()), 1, 3);
        else if (word == "--cpu") settings.cpu = atof(value());
        else if (word == "--gpu") settings.gpu = atoi(value());
        else if (word == "--latency") settings.latency = atoi(value());
        else if (word == "--seconds") settings.seconds = atof(value());
        else if (word == "--out") settings.out = value();
        else if (word == "--fence") settings.fence = true;
        else if (word == "--window-thread") settings.window_thread = true;
        else if (word == "--old") settings.old = true;
        else if (word == "--no-vsync") settings.vsync = false;
        else if (word == "--fullscreen") settings.fullscreen = true;
        else { Log("FAIL unknown option %s", word.c_str()); ExitProcess(2); }
    }
    return settings;
}

}  // namespace

int main(int argc, char** argv) {
    const Settings settings = Read(argc, argv);
    history.reserve(100000);

    HWND window = nullptr;
    std::thread window_thread;
    if (settings.window_thread) {
        std::atomic<bool> ready = false;
        window_thread = std::thread([&] {
            window = MakeWindow(settings.fullscreen);
            ready = true;
            MSG message;
            while (GetMessageW(&message, nullptr, 0, 0) > 0) {
                TranslateMessage(&message);
                DispatchMessageW(&message);
            }
        });
        while (!ready) Sleep(1);
    } else {
        window = MakeWindow(settings.fullscreen);
    }

    std::unique_ptr<Renderer> renderer;
    if (settings.d3d12) renderer = std::make_unique<Renderer12>(window, settings);
    else renderer = std::make_unique<Renderer11>(window, settings);

    Handover to_render, to_present;
    std::vector<std::thread> threads;
    const double share = settings.cpu / settings.threads;
    if (settings.threads >= 2)
        threads.emplace_back([&] {
            Picture picture;
            while (to_render.Take(picture)) {
                Work(share);
                if (settings.threads == 3) {
                    to_present.Put(picture);
                    continue;
                }
                renderer->Draw(picture);
                PresentAndNote(*renderer, picture, settings);
            }
        });
    if (settings.threads == 3)
        threads.emplace_back([&] {
            Picture picture;
            while (to_present.Take(picture)) {
                Work(share);
                renderer->Draw(picture);
                PresentAndNote(*renderer, picture, settings);
            }
        });

    const int64_t start = Now();
    Picture picture;
    while (running) {
        picture.begun = Now();
        if (renderer->waitable) WaitForSingleObject(renderer->waitable, 1000);
        if (!settings.window_thread) PumpMessages();
        if (!running) break;
        ++picture.number;
        picture.inputs = inputs;
        picture.sampled = Now();
        Work(share);
        if (settings.threads == 1) {
            renderer->Draw(picture);
            PresentAndNote(*renderer, picture, settings);
        } else {
            to_render.Put(picture);
        }
        if (static_cast<double>(Now() - start) / static_cast<double>(Frequency()) >= settings.seconds) break;
    }
    running = false;
    to_render.Wake();
    to_present.Wake();
    for (auto& thread : threads) thread.join();
    renderer->Finish();
    if (settings.window_thread) {
        PostMessageW(window, WM_CLOSE, 0, 0);
        window_thread.join();
    } else {
        DestroyWindow(window);
    }

    if (settings.out) {
        FILE* file = fopen(settings.out, "w");
        if (!file) Fail("the report could not be opened", E_FAIL);
        fprintf(file, "frequency %lld\n", static_cast<long long>(Frequency()));
        for (const Picture& one : history)
            fprintf(file, "%u %u %lld %lld %lld %lld\n", one.number, one.inputs, static_cast<long long>(one.begun), static_cast<long long>(one.sampled),
                    static_cast<long long>(one.presenting), static_cast<long long>(one.presented));
        fclose(file);
    }
    Log("DONE %u pictures, %u inputs", static_cast<unsigned>(history.size()), inputs.load());
    return 0;
}
