// Draws a triangle with Direct3D 8, without shaders, as games around the year 2000 did.
#include "test_window.h"
#include <d3d8.h>
#include <wrl/client.h>
using Microsoft::WRL::ComPtr;

struct Corner {
    float x, y, z;
    D3DCOLOR color;
};
constexpr DWORD kCornerFormat = D3DFVF_XYZ | D3DFVF_DIFFUSE;
constexpr D3DCOLOR kOrange = D3DCOLOR_XRGB(255, 128, 0);
static const Corner kCorners[3] = {{0.0f, 0.75f, 0.0f, kOrange}, {0.75f, -0.75f, 0.0f, kOrange}, {-0.75f, -0.75f, 0.0f, kOrange}};

static void CheckBackBuffer(IDirect3DDevice8* device) {
    ComPtr<IDirect3DSurface8> target, copy;
    CHECK_HR(device->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &target));
    D3DSURFACE_DESC desc;
    CHECK_HR(target->GetDesc(&desc));
    CHECK_HR(device->CreateImageSurface(desc.Width, desc.Height, desc.Format, &copy));
    CHECK_HR(device->CopyRects(target.Get(), nullptr, 0, copy.Get(), nullptr));
    D3DLOCKED_RECT locked;
    CHECK_HR(copy->LockRect(&locked, nullptr, D3DLOCK_READONLY));
    CheckBgraPixels(locked.pBits, locked.Pitch, desc.Width, desc.Height);
    CHECK_HR(copy->UnlockRect());
}

int main(int argc, char** argv) {
    const Options options = ParseOptions(argc, argv);
    TestWindow window;
    OpenTestWindow(window, L"Ironveil D3D8 test");

    ComPtr<IDirect3D8> d3d;
    d3d.Attach(Direct3DCreate8(D3D_SDK_VERSION));
    if (!d3d) Fail("Direct3DCreate8", E_FAIL);
    // Direct3D 8 gives a window only a picture in the format that the display has.
    D3DDISPLAYMODE mode;
    CHECK_HR(d3d->GetAdapterDisplayMode(D3DADAPTER_DEFAULT, &mode));
    D3DPRESENT_PARAMETERS present = {};
    present.BackBufferWidth = window.width;
    present.BackBufferHeight = window.height;
    present.BackBufferFormat = mode.Format;
    present.BackBufferCount = 1;
    present.SwapEffect = D3DSWAPEFFECT_DISCARD;
    present.hDeviceWindow = window.hwnd;
    present.Windowed = TRUE;
    ComPtr<IDirect3DDevice8> device;
    CHECK_HR(d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, window.hwnd, D3DCREATE_HARDWARE_VERTEXPROCESSING,
                               &present, &device));
    LogModule(L"d3d8.dll");
    Log("drawn by %s", GetModuleHandleW(L"winevulkan.dll") ? "Vulkan" : "OpenGL");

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
        CHECK_HR(device->SetRenderState(D3DRS_LIGHTING, FALSE));
        CHECK_HR(device->SetVertexShader(kCornerFormat));
        CHECK_HR(device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 1, kCorners, sizeof(Corner)));
        CHECK_HR(device->EndScene());
        if (clock.ShouldCheck()) CheckBackBuffer(device.Get());
        CHECK_HR(device->Present(nullptr, nullptr, nullptr, nullptr));
        clock.EndFrame(window);
    }
    clock.Report();
    Log("DONE");
    return 0;
}
