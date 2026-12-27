#include "swapchain.h"

#include <algorithm>

namespace ironveil {
namespace {

// A size of 0 means that of the window.
HRESULT FillSize(HWND window, DXGI_SWAP_CHAIN_DESC1& desc) {
    if (desc.Width && desc.Height) return S_OK;
#ifdef _WIN32
    RECT client = {};
    if (!GetClientRect(window, &client)) return DXGI_ERROR_INVALID_CALL;
    if (!desc.Width) desc.Width = static_cast<UINT>(std::max<LONG>(client.right, 8));  // Windows also gives a minimized window 8 by 8
    if (!desc.Height) desc.Height = static_cast<UINT>(std::max<LONG>(client.bottom, 8));
    return S_OK;
#else
    (void)window;
    return NotImplemented("a swap chain that takes its size from the window, outside of Windows");
#endif
}

uint64_t NumberOf(HWND window) {
#ifdef _WIN32
    return reinterpret_cast<uint64_t>(window);
#else
    return static_cast<uint64_t>(window);
#endif
}

HRESULT CheckDesc(const DXGI_SWAP_CHAIN_DESC1& desc) {
    if (desc.SwapEffect != DXGI_SWAP_EFFECT_FLIP_DISCARD && desc.SwapEffect != DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL) return DXGI_ERROR_INVALID_CALL;  // a rule of Direct3D 12
    if (desc.BufferCount < 2 || desc.BufferCount > DXGI_MAX_SWAP_CHAIN_BUFFERS || desc.SampleDesc.Count != 1) return DXGI_ERROR_INVALID_CALL;
    if (desc.Format != DXGI_FORMAT_R8G8B8A8_UNORM) return NotImplemented("a swap chain format other than R8G8B8A8_UNORM");
    if (desc.Stereo) return NotImplemented("a stereo swap chain");
    if (desc.Scaling != DXGI_SCALING_STRETCH) return NotImplemented("a swap chain that is not stretched to the window");
    if (desc.AlphaMode != DXGI_ALPHA_MODE_UNSPECIFIED && desc.AlphaMode != DXGI_ALPHA_MODE_IGNORE) return NotImplemented("a transparent swap chain");
    if (desc.Flags) return NotImplemented("swap chain flags");
    return S_OK;
}

}  // namespace

HRESULT SwapChain::Create(Factory& factory, CommandQueue& queue, HWND window, const DXGI_SWAP_CHAIN_DESC1& wish, SwapChain** result) {
#ifdef _WIN32
    if (!IsWindow(window)) return DXGI_ERROR_INVALID_CALL;
    // The Metal view covers a whole Mac window, and only top-level windows are Mac windows.
    if (GetAncestor(window, GA_ROOT) != window) return NotImplemented("a swap chain in a child window");
#endif
    DXGI_SWAP_CHAIN_DESC1 desc = wish;
    if (const HRESULT hr = FillSize(window, desc); FAILED(hr)) return hr;
    if (const HRESULT hr = CheckDesc(desc); FAILED(hr)) return hr;
    ComPtr<SwapChain> swapchain;
    swapchain.Attach(new SwapChain(factory, queue, window, desc));
    iv_swapchain_create_params params = {queue.Handle(), NumberOf(window), desc.Width, desc.Height, static_cast<uint32_t>(desc.Format), 0, 0};
    if (const iv_status status = iv_call(IV_SWAPCHAIN_CREATE, &params); status != IV_OK) return ToHresult(status);
    swapchain->handle_ = BridgeObject(params.swapchain);
    if (const HRESULT hr = swapchain->MakeBuffers(desc, swapchain->buffers_); FAILED(hr)) return hr;
    *result = swapchain.Detach();
    return S_OK;
}

HRESULT SwapChain::MakeBuffers(const DXGI_SWAP_CHAIN_DESC1& desc, std::vector<ComPtr<Resource>>& buffers) {
    D3D12_RESOURCE_DESC picture = {};
    picture.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    picture.Width = desc.Width;
    picture.Height = desc.Height;
    picture.DepthOrArraySize = 1;
    picture.MipLevels = 1;
    picture.Format = desc.Format;
    picture.SampleDesc.Count = 1;
    picture.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    buffers.resize(desc.BufferCount);
    for (auto& buffer : buffers)
        if (const HRESULT hr = Resource::CreateRenderTarget(queue_->Parent(), picture, &buffer); FAILED(hr)) return hr;
    return S_OK;
}

HRESULT SwapChain::Present(UINT sync_interval, UINT flags) {
    if (sync_interval > 4 || (flags & DXGI_PRESENT_ALLOW_TEARING)) return DXGI_ERROR_INVALID_CALL;  // tearing needs a flag at creation
    if (sync_interval > 1) return NotImplemented("showing a picture for several refreshes of the display");
    if (flags & ~DXGI_PRESENT_TEST) return NotImplemented("present flags");
    const std::lock_guard lock(mutex_);
    if (flags & DXGI_PRESENT_TEST) return queue_->Parent().GetDeviceRemovedReason();
    iv_swapchain_present_params params = {handle_.Get(), buffers_[current_]->Handle(), sync_interval, 0};
    const HRESULT hr = ToHresult(iv_call(IV_SWAPCHAIN_PRESENT, &params));
    if (FAILED(hr)) return hr;
    current_ = (current_ + 1) % static_cast<UINT>(buffers_.size());
    ++presents_;
    return hr;
}

HRESULT SwapChain::Present1(UINT sync_interval, UINT flags, const DXGI_PRESENT_PARAMETERS* parameters) {
    if (!parameters) return DXGI_ERROR_INVALID_CALL;
    if (parameters->DirtyRectsCount || parameters->pScrollRect) return NotImplemented("presenting a part of the picture");
    return Present(sync_interval, flags);
}

HRESULT SwapChain::GetBuffer(UINT index, REFIID riid, void** surface) {
    if (!surface) return DXGI_ERROR_INVALID_CALL;
    *surface = nullptr;
    const std::lock_guard lock(mutex_);
    return index < buffers_.size() ? buffers_[index]->QueryInterface(riid, surface) : DXGI_ERROR_INVALID_CALL;
}

HRESULT SwapChain::ResizeBuffers(UINT count, UINT width, UINT height, DXGI_FORMAT format, UINT flags) {
    const std::lock_guard lock(mutex_);
    DXGI_SWAP_CHAIN_DESC1 desc = desc_;
    if (count) desc.BufferCount = count;
    if (format != DXGI_FORMAT_UNKNOWN) desc.Format = format;
    desc.Width = width;
    desc.Height = height;
    desc.Flags = flags;
    if (const HRESULT hr = FillSize(window_, desc); FAILED(hr)) return hr;
    if (const HRESULT hr = CheckDesc(desc); FAILED(hr)) return hr;
    // The program must have let go of the old buffers. Only our own reference may be left.
    for (const auto& buffer : buffers_) {
        buffer->AddRef();
        if (buffer->Release() == 1) continue;
        Log(LogLevel::kError, "ResizeBuffers while the program still holds a back buffer");
        return DXGI_ERROR_INVALID_CALL;
    }
    return Guard([&] {
        std::vector<ComPtr<Resource>> buffers;
        if (const HRESULT hr = MakeBuffers(desc, buffers); FAILED(hr)) return hr;  // the old ones still work then
        buffers_ = std::move(buffers);
        desc_ = desc;
        current_ = 0;
        return S_OK;
    });
}

// ---- Questions ----

UINT SwapChain::GetCurrentBackBufferIndex() {
    const std::lock_guard lock(mutex_);
    return current_;
}

HRESULT SwapChain::GetLastPresentCount(UINT* count) {
    if (!count) return DXGI_ERROR_INVALID_CALL;
    const std::lock_guard lock(mutex_);
    *count = presents_;
    return S_OK;
}

HRESULT SwapChain::GetDesc1(DXGI_SWAP_CHAIN_DESC1* desc) {
    if (!desc) return DXGI_ERROR_INVALID_CALL;
    const std::lock_guard lock(mutex_);
    *desc = desc_;
    return S_OK;
}

HRESULT SwapChain::GetDesc(DXGI_SWAP_CHAIN_DESC* desc) {
    if (!desc) return DXGI_ERROR_INVALID_CALL;
    const std::lock_guard lock(mutex_);
    *desc = {};
    desc->BufferDesc.Width = desc_.Width;
    desc->BufferDesc.Height = desc_.Height;
    desc->BufferDesc.Format = desc_.Format;
    desc->SampleDesc = desc_.SampleDesc;
    desc->BufferUsage = desc_.BufferUsage;
    desc->BufferCount = desc_.BufferCount;
    desc->OutputWindow = window_;
    desc->Windowed = TRUE;
    desc->SwapEffect = desc_.SwapEffect;
    desc->Flags = desc_.Flags;
    return S_OK;
}

HRESULT SwapChain::GetFullscreenDesc(DXGI_SWAP_CHAIN_FULLSCREEN_DESC* desc) {
    if (!desc) return DXGI_ERROR_INVALID_CALL;
    *desc = {};
    desc->Windowed = TRUE;
    return S_OK;
}

HRESULT SwapChain::GetFullscreenState(BOOL* fullscreen, IDXGIOutput** output) {
    if (fullscreen) *fullscreen = FALSE;
    if (output) *output = nullptr;
    return S_OK;
}

HRESULT SwapChain::GetHwnd(HWND* window) {
    if (!window) return DXGI_ERROR_INVALID_CALL;
    *window = window_;
    return S_OK;
}

HRESULT SwapChain::GetRestrictToOutput(IDXGIOutput** output) {
    if (!output) return DXGI_ERROR_INVALID_CALL;
    *output = nullptr;
    return S_OK;
}

HRESULT SwapChain::GetRotation(DXGI_MODE_ROTATION* rotation) {
    if (!rotation) return DXGI_ERROR_INVALID_CALL;
    *rotation = DXGI_MODE_ROTATION_IDENTITY;
    return S_OK;
}

HRESULT SwapChain::GetSourceSize(UINT* width, UINT* height) {
    if (!width || !height) return DXGI_ERROR_INVALID_CALL;
    const std::lock_guard lock(mutex_);
    *width = desc_.Width;
    *height = desc_.Height;
    return S_OK;
}

HRESULT SwapChain::CheckColorSpaceSupport(DXGI_COLOR_SPACE_TYPE space, UINT* support) {
    if (!support) return DXGI_ERROR_INVALID_CALL;
    // Ordinary sRGB. HDR comes later.
    *support = space == DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709 ? DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT : 0;
    return S_OK;
}

HRESULT SwapChain::SetColorSpace1(DXGI_COLOR_SPACE_TYPE space) {
    return space == DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709 ? S_OK : NotImplemented("IDXGISwapChain3::SetColorSpace1 other than sRGB");
}

}  // namespace ironveil
