// Draws a triangle with Direct3D 9 and checks the result by reading the back buffer. Most 32-bit games use this version.
#include "test_window.h"
#include <d3d9.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
using Microsoft::WRL::ComPtr;

// Direct3D 9 has no SV_VertexID, so the corners come from a vertex buffer.
static const char* kShaders = R"(
float4 vs_main(float3 position : POSITION) : POSITION { return float4(position, 1.0); }
float4 ps_main() : COLOR { return float4(1.0, 128.0 / 255.0, 0.0, 1.0); }
)";
static const float kCorners[9] = {0.0f, 0.75f, 0.0f, 0.75f, -0.75f, 0.0f, -0.75f, -0.75f, 0.0f};

static ComPtr<ID3DBlob> Compile(const char* entry, const char* target) {
    ComPtr<ID3DBlob> code, errors;
    CHECK_HR(D3DCompile(kShaders, strlen(kShaders), nullptr, nullptr, nullptr, entry, target, 0, 0, &code, &errors));
    return code;
}

static void CheckBackBuffer(IDirect3DDevice9* device) {
    ComPtr<IDirect3DSurface9> target, copy;
    CHECK_HR(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &target));
    D3DSURFACE_DESC desc;
    CHECK_HR(target->GetDesc(&desc));
    CHECK_HR(device->CreateOffscreenPlainSurface(desc.Width, desc.Height, desc.Format, D3DPOOL_SYSTEMMEM, &copy, nullptr));
    CHECK_HR(device->GetRenderTargetData(target.Get(), copy.Get()));
    D3DLOCKED_RECT locked;
    CHECK_HR(copy->LockRect(&locked, nullptr, D3DLOCK_READONLY));
    CheckBgraPixels(locked.pBits, locked.Pitch, desc.Width, desc.Height);
    CHECK_HR(copy->UnlockRect());
}

int main(int argc, char** argv) {
    const Options options = ParseOptions(argc, argv);
    TestWindow window;
    OpenTestWindow(window, L"Ironveil D3D9 test");

    ComPtr<IDirect3D9> d3d;
    d3d.Attach(Direct3DCreate9(D3D_SDK_VERSION));
    if (!d3d) Fail("Direct3DCreate9", E_FAIL);
    D3DADAPTER_IDENTIFIER9 adapter;
    CHECK_HR(d3d->GetAdapterIdentifier(D3DADAPTER_DEFAULT, 0, &adapter));

    D3DPRESENT_PARAMETERS present = {};
    present.BackBufferWidth = window.width;
    present.BackBufferHeight = window.height;
    present.BackBufferFormat = D3DFMT_X8R8G8B8;
    present.BackBufferCount = 1;
    present.SwapEffect = D3DSWAPEFFECT_DISCARD;
    present.hDeviceWindow = window.hwnd;
    present.Windowed = TRUE;
    present.PresentationInterval = options.vsync ? D3DPRESENT_INTERVAL_ONE : D3DPRESENT_INTERVAL_IMMEDIATE;
    ComPtr<IDirect3DDevice9> device;
    CHECK_HR(d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, window.hwnd, D3DCREATE_HARDWARE_VERTEXPROCESSING,
                               &present, &device));
    Log("D3D9 on %s", adapter.Description);
    LogModule(L"d3d9.dll");
    // wined3d draws with one of these two.
    Log("drawn by %s", GetModuleHandleW(L"winevulkan.dll") ? "Vulkan" : "OpenGL");

    const ComPtr<ID3DBlob> vs_code = Compile("vs_main", "vs_3_0"), ps_code = Compile("ps_main", "ps_3_0");
    ComPtr<IDirect3DVertexShader9> vs;
    ComPtr<IDirect3DPixelShader9> ps;
    CHECK_HR(device->CreateVertexShader(static_cast<const DWORD*>(vs_code->GetBufferPointer()), &vs));
    CHECK_HR(device->CreatePixelShader(static_cast<const DWORD*>(ps_code->GetBufferPointer()), &ps));
    ComPtr<IDirect3DVertexBuffer9> corners;
    CHECK_HR(device->CreateVertexBuffer(sizeof kCorners, D3DUSAGE_WRITEONLY, D3DFVF_XYZ, D3DPOOL_MANAGED, &corners, nullptr));
    void* memory;
    CHECK_HR(corners->Lock(0, 0, &memory, 0));
    memcpy(memory, kCorners, sizeof kCorners);
    CHECK_HR(corners->Unlock());

    FrameClock clock(options);
    while (window.open) {
        PumpMessages();
        if (!window.open) break;
        if (window.resized) {
            window.resized = false;
            present.BackBufferWidth = window.width;
            present.BackBufferHeight = window.height;
            CHECK_HR(device->Reset(&present));
        }
        CHECK_HR(device->Clear(0, nullptr, D3DCLEAR_TARGET, D3DCOLOR_XRGB(kClearBytes[0], kClearBytes[1], kClearBytes[2]),
                               1.0f, 0));
        CHECK_HR(device->BeginScene());
        CHECK_HR(device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE));
        CHECK_HR(device->SetFVF(D3DFVF_XYZ));
        CHECK_HR(device->SetStreamSource(0, corners.Get(), 0, 3 * sizeof(float)));
        CHECK_HR(device->SetVertexShader(vs.Get()));
        CHECK_HR(device->SetPixelShader(ps.Get()));
        CHECK_HR(device->DrawPrimitive(D3DPT_TRIANGLELIST, 0, 1));
        CHECK_HR(device->EndScene());
        if (clock.ShouldCheck()) CheckBackBuffer(device.Get());
        CHECK_HR(device->Present(nullptr, nullptr, nullptr, nullptr));
        clock.EndFrame(window);
    }
    clock.Report();
    Log("DONE");
    return 0;
}
