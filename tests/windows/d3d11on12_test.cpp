// Checks d3d11.dll of our engine: the Direct3D 11 device on top of Direct3D 12, and normal Direct3D 11 beside it.
// The part about normal Direct3D 11 must give the same on Mullion alone, where the first part is skipped: --normal.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define WIDL_EXPLICIT_AGGREGATE_RETURNS
#include <windows.h>

#include <d3d12.h>
#include <d3d11.h>
#include <d3d11on12.h>
#include <d3d11_4.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <cstdio>
#include <cstring>
#include <iterator>
#include <string>

using Microsoft::WRL::ComPtr;

namespace {

int failures = 0;
void Expect(bool ok, const std::string& what) {
    printf("%s %s\n", ok ? "PASS" : "FAIL", what.c_str());
    fflush(stdout);
    failures += !ok;
}
void Need(HRESULT hr, const char* what) {
    if (SUCCEEDED(hr)) return;
    printf("FAIL %s (HRESULT 0x%08lx)\n", what, static_cast<unsigned long>(hr));
    fflush(stdout);
    ExitProcess(1);
}
ULONG Count(IUnknown* object) {
    object->AddRef();
    return object->Release();
}

void TestOn12(ID3D12Device* below) {
    ComPtr<ID3D12CommandQueue> queue, compute;
    D3D12_COMMAND_QUEUE_DESC desc = {};
    Need(below->CreateCommandQueue(&desc, IID_PPV_ARGS(&queue)), "a queue");
    desc.Type = D3D12_COMMAND_LIST_TYPE_COMPUTE;
    Need(below->CreateCommandQueue(&desc, IID_PPV_ARGS(&compute)), "a queue for calculations");
    IUnknown *queues[] = {queue.Get()}, *wrong[] = {compute.Get()}, *not_a_queue[] = {below}, *none[] = {nullptr};
    const ULONG device_users = Count(below), queue_users = Count(queue.Get());
    {
        ComPtr<ID3D11Device> device;
        ComPtr<ID3D11DeviceContext> context;
        D3D_FEATURE_LEVEL level = {};
        Need(D3D11On12CreateDevice(below, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, queues, 1, 0, &device, &context, &level), "D3D11On12CreateDevice");
        Expect(level == D3D_FEATURE_LEVEL_11_0 && device->GetFeatureLevel() == level && device->GetCreationFlags() == D3D11_CREATE_DEVICE_BGRA_SUPPORT &&
                   device->GetDeviceRemovedReason() == S_OK && !device->GetExceptionMode(), "the device says what it is");

        // The four interfaces of one object, and the way to the graphics card, which must be that of Direct3D 12.
        ComPtr<ID3D11On12Device> on12;
        ComPtr<IDXGIDevice> dxgi;
        ComPtr<IUnknown> a, b, c;
        Expect(device.As(&on12) == S_OK && on12.As(&dxgi) == S_OK && device.As(&a) == S_OK && on12.As(&b) == S_OK && dxgi.As(&c) == S_OK && a.Get() == b.Get() && b.Get() == c.Get(),
               "its interfaces belong to one object");
        ComPtr<IDXGIAdapter> adapter;
        DXGI_ADAPTER_DESC card = {};
        LUID luid = {};
        below->GetAdapterLuid(&luid);
        ComPtr<IDXGIFactory> factory;
        Expect(dxgi->GetAdapter(&adapter) == S_OK && adapter->GetDesc(&card) == S_OK && card.AdapterLuid.LowPart == luid.LowPart && card.AdapterLuid.HighPart == luid.HighPart &&
                   adapter->GetParent(IID_PPV_ARGS(&factory)) == S_OK, "and it leads to the GPU of Direct3D 12");
        adapter.Reset();
        Expect(dxgi->GetParent(IID_PPV_ARGS(&adapter)) == S_OK && adapter, "also as its parent");
        INT priority = 5;
        Expect(dxgi->GetGPUThreadPriority(&priority) == S_OK && !priority && dxgi->SetGPUThreadPriority(0) == S_OK && dxgi->SetGPUThreadPriority(8) == E_INVALIDARG && FAILED(dxgi->SetGPUThreadPriority(3)), "no priority but the normal one");
        ComPtr<ID3D11Device1> newer;
        ComPtr<ID3D12Device> other;
        Expect(device.As(&newer) == E_NOINTERFACE && !newer && device.As(&other) == E_NOINTERFACE, "it does not claim what it is not");

        ComPtr<ID3D11DeviceContext> again, deferred;
        device->GetImmediateContext(&again);
        ComPtr<ID3D11Device> parent;
        context->GetDevice(&parent);
        Expect(again.Get() == context.Get() && parent.Get() == device.Get() && context->GetType() == D3D11_DEVICE_CONTEXT_IMMEDIATE && !context->GetContextFlags(), "there is one context, and it knows its device");
        const GUID name = {0x12345678, 1, 2, {3}};
        UINT size = 4, value = 77, read = 0;
        Expect(device->SetPrivateData(name, 4, &value) == S_OK && dxgi->GetPrivateData(name, &size, &read) == S_OK && read == 77 && context->GetPrivateData(name, &size, &read) == DXGI_ERROR_NOT_FOUND,
               "programs can attach data to it");

        // Nothing can be made, and nobody finds garbage where an object should be.
        auto* const garbage = reinterpret_cast<ID3D11Buffer*>(1);
        ID3D11Buffer* buffers[3] = {garbage, garbage, garbage};
        const D3D11_BUFFER_DESC small = {16, D3D11_USAGE_DEFAULT, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0};
        Expect(device->CreateBuffer(&small, nullptr, &buffers[0]) == E_NOTIMPL && !buffers[0], "a buffer says that it is missing");
        auto* view = reinterpret_cast<ID3D11RenderTargetView*>(1);
        Expect(device->CreateRenderTargetView(nullptr, nullptr, &view) == E_NOTIMPL && !view && device->CreateDeferredContext(0, &deferred) == E_NOTIMPL && !deferred, "and so do views and other contexts");
        ComPtr<ID3D12Resource> texture;
        D3D12_HEAP_PROPERTIES heap = {};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC flat = {};
        flat.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        flat.Width = flat.Height = 16;
        flat.DepthOrArraySize = flat.MipLevels = 1;
        flat.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        flat.SampleDesc.Count = 1;
        flat.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        Need(below->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &flat, D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr, IID_PPV_ARGS(&texture)), "a texture");
        auto* wrapped = reinterpret_cast<ID3D11Texture2D*>(1);
        const D3D11_RESOURCE_FLAGS as = {D3D11_BIND_RENDER_TARGET, 0, 0, 0};
        Expect(on12->CreateWrappedResource(texture.Get(), &as, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT, IID_PPV_ARGS(&wrapped)) == E_NOTIMPL && !wrapped,
               "a picture of Direct3D 12 cannot be given to Direct3D 11, and it says so");
        on12->AcquireWrappedResources(nullptr, 0);
        on12->ReleaseWrappedResources(nullptr, 0);

        // What is set: nothing, and otherwise what Direct3D begins with.
        buffers[0] = garbage;
        UINT strides[3] = {9, 9, 9}, offsets[3] = {9, 9, 9}, viewports = 9, mask = 0, reference = 9;
        float factor[4] = {9, 9, 9, 9};
        auto* shader = reinterpret_cast<ID3D11PixelShader*>(1);
        auto* blend = reinterpret_cast<ID3D11BlendState*>(1);
        auto* depth = reinterpret_cast<ID3D11DepthStencilState*>(1);
        context->ClearState();
        context->IAGetVertexBuffers(0, 3, buffers, strides, offsets);
        context->PSGetShader(&shader, nullptr, nullptr);
        context->RSGetViewports(&viewports, nullptr);
        context->OMGetBlendState(&blend, factor, &mask);
        context->OMGetDepthStencilState(&depth, &reference);
        Expect(!buffers[0] && !buffers[1] && !buffers[2] && !strides[2] && !offsets[2] && !shader && !viewports && !blend && factor[0] == 1 && factor[3] == 1 && mask == 0xffffffff && !depth && !reference,
               "nothing is set in the context");
        context->Draw(3, 0);  // logs, and nothing else
        context->Flush();
        D3D11_MAPPED_SUBRESOURCE mapped = {reinterpret_cast<void*>(1), 1, 1};
        Expect(context->Map(nullptr, 0, D3D11_MAP_WRITE, 0, &mapped) == E_NOTIMPL && !mapped.pData, "a draw does nothing, and there is nothing to map");
        D3D11_FEATURE_DATA_THREADING threads = {TRUE, TRUE};
        D3D11_FEATURE_DATA_D3D11_OPTIONS options = {};
        Expect(device->CheckFeatureSupport(D3D11_FEATURE_THREADING, &threads, sizeof threads) == S_OK && !threads.DriverCommandLists && !threads.DriverConcurrentCreates &&
                   device->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS, &options, sizeof options) == E_NOTIMPL, "and it claims no features");

        // The context alone keeps everything alive.
        on12.Reset(), dxgi.Reset(), a.Reset(), b.Reset(), c.Reset(), again.Reset(), parent.Reset();
        device.Reset();
        Expect(Count(context.Get()) == 1 && context->GetType() == D3D11_DEVICE_CONTEXT_IMMEDIATE && Count(below) > device_users, "a context keeps its device alive");
        ID3D11DeviceContext* last = context.Detach();
        Expect(last->Release() == 0, "and is gone after its last user");
    }
    Expect(Count(below) == device_users && Count(queue.Get()) == queue_users, "then Direct3D 12 has its device and queue back");

    // The rules for making one.
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    D3D_FEATURE_LEVEL level = {};
    const auto make = [&](IUnknown* on, UINT flags, std::initializer_list<D3D_FEATURE_LEVEL> levels, IUnknown** with, UINT count, UINT node) {
        level = {};
        return D3D11On12CreateDevice(on, flags, levels.size() ? levels.begin() : nullptr, static_cast<UINT>(levels.size()), with, count, node, device.ReleaseAndGetAddressOf(), nullptr, &level);
    };
    Expect(make(below, 0, {D3D_FEATURE_LEVEL_12_0, D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_10_1}, queues, 1, 0) == S_OK && level == D3D_FEATURE_LEVEL_10_1 && device->GetFeatureLevel() == level,
           "the first level of the list that Direct3D 12 has, too");
    Expect(FAILED(make(below, 0, {D3D_FEATURE_LEVEL_12_0}, queues, 1, 0)) && !device, "no device when there is none");
    Expect(make(below, 0, {}, nullptr, 0, 1) == S_OK && device, "a device without a queue, for the first GPU");
    Expect(make(nullptr, 0, {}, queues, 1, 0) == E_INVALIDARG && !device && make(queue.Get(), 0, {}, queues, 1, 0) == E_INVALIDARG && make(below, 0, {}, queues, 1, 2) == E_INVALIDARG, "only on a Direct3D 12 device, and its first GPU");
    Expect(make(below, 0, {}, wrong, 1, 0) == E_INVALIDARG && make(below, 0, {}, not_a_queue, 1, 0) == E_INVALIDARG && make(below, 0, {}, none, 1, 0) == E_INVALIDARG && make(below, 0, {}, nullptr, 1, 0) == E_INVALIDARG && !device,
           "only with queues that can draw");
    Expect(make(below, D3D11_CREATE_DEVICE_DEBUG, {}, queues, 1, 0) == DXGI_ERROR_SDK_COMPONENT_MISSING && make(below, D3D11_CREATE_DEVICE_VIDEO_SUPPORT, {}, queues, 1, 0) == E_NOTIMPL && !device, "no debug layer, and no video");
    level = {};
    Expect(D3D11On12CreateDevice(below, 0, nullptr, 0, queues, 1, 0, nullptr, nullptr, &level) == S_FALSE && level == D3D_FEATURE_LEVEL_11_0, "a question without a place for the answer");
    Expect(D3D11On12CreateDevice(below, 0, nullptr, 0, queues, 1, 0, nullptr, &context, nullptr) == S_OK && context, "only the context");
    context.Reset();
    Expect(Count(below) == device_users && Count(queue.Get()) == queue_users, "and nothing is left behind");
}

// Which calls work is written down from Mullion alone. The device then calculates, so it is a real one.
void TestNormal() {
    ComPtr<IDXGIFactory1> factory;
    ComPtr<IDXGIAdapter> adapter;
    Need(CreateDXGIFactory1(IID_PPV_ARGS(&factory)), "a DXGI factory");
    Need(factory->EnumAdapters(0, &adapter), "a GPU");
    const D3D_DRIVER_TYPE types[] = {D3D_DRIVER_TYPE_UNKNOWN, D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_REFERENCE, D3D_DRIVER_TYPE_NULL, D3D_DRIVER_TYPE_SOFTWARE, D3D_DRIVER_TYPE_WARP};
    std::string got;
    for (const auto type : types)
        for (IDXGIAdapter* with : {static_cast<IDXGIAdapter*>(nullptr), adapter.Get()}) {
            ComPtr<ID3D11Device> device;
            const HRESULT hr = D3D11CreateDevice(with, type, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, nullptr);
            got += hr == S_OK && device ? 'y' : hr == E_INVALIDARG && !device ? 'n' : '?';
        }
    Expect(got == "nyynynynnnyn", "normal devices for each type, without and with a GPU: " + got);
    D3D_FEATURE_LEVEL level = {};
    Expect(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, nullptr, &level, nullptr) == S_FALSE && level >= D3D_FEATURE_LEVEL_11_0, "a question for the level");

    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    Need(D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context), "a normal device");
    D3D11_TEXTURE2D_DESC desc = {8, 8, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    ComPtr<ID3D11Texture2D> target, copy;
    ComPtr<ID3D11RenderTargetView> view;
    Need(device->CreateTexture2D(&desc, nullptr, &target), "a texture");
    Need(device->CreateRenderTargetView(target.Get(), nullptr, &view), "a view");
    desc.Usage = D3D11_USAGE_STAGING, desc.BindFlags = 0, desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    Need(device->CreateTexture2D(&desc, nullptr, &copy), "a texture to read");
    const float color[4] = {0.2f, 0.4f, 0.6f, 1};
    context->ClearRenderTargetView(view.Get(), color);
    context->CopyResource(copy.Get(), target.Get());
    D3D11_MAPPED_SUBRESOURCE data = {};
    Need(context->Map(copy.Get(), 0, D3D11_MAP_READ, 0, &data), "Map");
    const auto* pixel = static_cast<const unsigned char*>(data.pData) + 5 * data.RowPitch + 12;
    Expect(pixel[0] == 51 && pixel[1] == 102 && pixel[2] == 153 && pixel[3] == 255, "a normal device draws");
}

}  // namespace

// Programs often load DLLs by their short names, and also late. After Mullion's are there, too, they must still get ours.
void TestNames() {
    char ours[MAX_PATH] = "", found[MAX_PATH] = "";
    GetModuleFileNameA(GetModuleHandleA("ironveil.dll"), ours, MAX_PATH);
    std::string folder(ours);
    folder.resize(folder.find_last_of('\\') + 1);
    bool right = folder.size() > 3;
    for (const char* name : {"dxgi.dll", "d3d11.dll", "d3d12.dll"}) {
        const HMODULE by_name = LoadLibraryA(name);
        GetModuleFileNameA(by_name, found, MAX_PATH);
        right &= !_strnicmp(found, folder.c_str(), folder.size()) && by_name == GetModuleHandleA(name);
        printf("%s is %s\n", name, found);
    }
    Expect(right, "by their short names, programs find the DLLs of our engine");
}

int main(int argc, char** argv) {
    if (argc < 2 || strcmp(argv[1], "--normal")) {
        ComPtr<ID3D12Device> below;
        Need(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&below)), "D3D12CreateDevice");
        TestOn12(below.Get());
        TestNormal();
        TestNames();
        ComPtr<ID3D12CommandQueue> queue;
        const D3D12_COMMAND_QUEUE_DESC desc = {};
        Expect(below->GetDeviceRemovedReason() == S_OK && below->CreateCommandQueue(&desc, IID_PPV_ARGS(&queue)) == S_OK, "Direct3D 12 still works beside it");
    } else {
        TestNormal();
    }
    printf(failures ? "FAILED %d\n" : "DONE, %d failures\n", failures);
    return failures ? 1 : 0;
}
