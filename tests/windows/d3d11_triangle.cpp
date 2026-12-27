// Draws a triangle with Direct3D 11 and checks the result by reading the back buffer.
#include "test_window.h"
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
using Microsoft::WRL::ComPtr;

int main(int argc, char** argv) {
    const Options options = ParseOptions(argc, argv);
    TestWindow window;
    OpenTestWindow(window, L"Ironveil D3D11 test");

    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    const D3D_FEATURE_LEVEL wanted = D3D_FEATURE_LEVEL_11_0;
    D3D_FEATURE_LEVEL level;
    CHECK_HR(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &wanted, 1, D3D11_SDK_VERSION, &device,
                               &level, &context));

    ComPtr<IDXGIDevice> dxgi_device;
    ComPtr<IDXGIAdapter> adapter;
    ComPtr<IDXGIFactory2> factory;
    CHECK_HR(device.As(&dxgi_device));
    CHECK_HR(dxgi_device->GetAdapter(&adapter));
    CHECK_HR(adapter->GetParent(IID_PPV_ARGS(&factory)));
    DXGI_ADAPTER_DESC adapter_desc;
    CHECK_HR(adapter->GetDesc(&adapter_desc));
    Log("D3D11 feature level 0x%x on %ls", level, adapter_desc.Description);
    LogModule(L"d3d11.dll");
    LogModule(L"dxgi.dll");

    DXGI_SWAP_CHAIN_DESC1 desc = {};
    desc.Width = window.width;
    desc.Height = window.height;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    ComPtr<IDXGISwapChain1> swapchain;
    CHECK_HR(factory->CreateSwapChainForHwnd(device.Get(), window.hwnd, &desc, nullptr, nullptr, &swapchain));

    ComPtr<ID3DBlob> vs_code, ps_code, errors;
    CHECK_HR(D3DCompile(kShaderSource, strlen(kShaderSource), nullptr, nullptr, nullptr, "vs_main", "vs_5_0", 0, 0,
                        &vs_code, &errors));
    CHECK_HR(D3DCompile(kShaderSource, strlen(kShaderSource), nullptr, nullptr, nullptr, "ps_main", "ps_5_0", 0, 0,
                        &ps_code, &errors));
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    CHECK_HR(device->CreateVertexShader(vs_code->GetBufferPointer(), vs_code->GetBufferSize(), nullptr, &vs));
    CHECK_HR(device->CreatePixelShader(ps_code->GetBufferPointer(), ps_code->GetBufferSize(), nullptr, &ps));

    ComPtr<ID3D11Texture2D> back_buffer;
    ComPtr<ID3D11RenderTargetView> target;
    const auto create_target = [&] {
        CHECK_HR(swapchain->GetBuffer(0, IID_PPV_ARGS(&back_buffer)));
        CHECK_HR(device->CreateRenderTargetView(back_buffer.Get(), nullptr, &target));
    };
    create_target();

    FrameClock clock(options);
    while (window.open) {
        PumpMessages();
        if (!window.open) break;
        if (window.resized) {
            window.resized = false;
            context->ClearState();
            target.Reset();
            back_buffer.Reset();
            CHECK_HR(swapchain->ResizeBuffers(0, window.width, window.height, DXGI_FORMAT_UNKNOWN, 0));
            create_target();
        }

        const D3D11_VIEWPORT viewport = {0, 0, static_cast<float>(window.width), static_cast<float>(window.height), 0, 1};
        context->OMSetRenderTargets(1, target.GetAddressOf(), nullptr);
        context->RSSetViewports(1, &viewport);
        context->ClearRenderTargetView(target.Get(), kClear);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context->VSSetShader(vs.Get(), nullptr, 0);
        context->PSSetShader(ps.Get(), nullptr, 0);
        context->Draw(3, 0);

        if (clock.ShouldCheck()) {
            D3D11_TEXTURE2D_DESC copy_desc;
            back_buffer->GetDesc(&copy_desc);
            copy_desc.Usage = D3D11_USAGE_STAGING;
            copy_desc.BindFlags = 0;
            copy_desc.MiscFlags = 0;
            copy_desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            ComPtr<ID3D11Texture2D> copy;
            CHECK_HR(device->CreateTexture2D(&copy_desc, nullptr, &copy));
            context->CopyResource(copy.Get(), back_buffer.Get());
            D3D11_MAPPED_SUBRESOURCE mapped;
            CHECK_HR(context->Map(copy.Get(), 0, D3D11_MAP_READ, 0, &mapped));
            CheckPixels(static_cast<const uint8_t*>(mapped.pData), mapped.RowPitch, copy_desc.Width, copy_desc.Height);
            context->Unmap(copy.Get(), 0);
        }

        CHECK_HR(swapchain->Present(options.vsync ? 1 : 0, 0));
        clock.EndFrame(window);
    }
    clock.Report();
    Log("DONE");
    return 0;
}
