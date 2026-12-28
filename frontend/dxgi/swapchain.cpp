#include "swapchain.h"

#include <algorithm>

#include "../d3d12/formats.h"
#include "output.h"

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

constexpr UINT kKnownFlags = DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING | DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;

HRESULT CheckDesc(const DXGI_SWAP_CHAIN_DESC1& desc) {
    if (desc.SwapEffect != DXGI_SWAP_EFFECT_FLIP_DISCARD && desc.SwapEffect != DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL) return DXGI_ERROR_INVALID_CALL;  // a rule of Direct3D 12
    if (desc.BufferCount < 2 || desc.BufferCount > DXGI_MAX_SWAP_CHAIN_BUFFERS || desc.SampleDesc.Count != 1) return DXGI_ERROR_INVALID_CALL;
    if (desc.Format != DXGI_FORMAT_R8G8B8A8_UNORM && desc.Format != DXGI_FORMAT_R10G10B10A2_UNORM && desc.Format != DXGI_FORMAT_R16G16B16A16_FLOAT)
        return NotImplemented("a swap chain format other than RGBA with 8, 10 or 16 bits");
    if (desc.Stereo) return NotImplemented("a stereo swap chain");
    if (desc.Scaling != DXGI_SCALING_STRETCH) return NotImplemented("a swap chain that is not stretched to the window");
    if (desc.AlphaMode != DXGI_ALPHA_MODE_UNSPECIFIED && desc.AlphaMode != DXGI_ALPHA_MODE_IGNORE) return NotImplemented("a transparent swap chain");
    if (desc.Flags & ~kKnownFlags) return NotImplemented("a swap chain with special flags");
#ifndef _WIN32
    if (desc.Flags & DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT) return NotImplemented("a swap chain with a waitable object outside of Windows");
#endif
    return S_OK;
}

// What the numbers of a back buffer mean: sRGB colours, or amounts of light. We have no HDR displays yet.
DXGI_COLOR_SPACE_TYPE SpaceOf(DXGI_FORMAT format) { return format == DXGI_FORMAT_R16G16B16A16_FLOAT ? DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709 : DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709; }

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
#ifdef _WIN32
    if (desc.Flags & DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT)
        if (const HRESULT hr = Latency::Create(queue.Parent(), swapchain->latency_); FAILED(hr)) return hr;
#endif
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
        if (const HRESULT hr = Resource::CreateTexture(queue_->Parent(), picture, {}, &buffer); FAILED(hr)) return hr;
    return S_OK;
}

HRESULT SwapChain::Present(UINT sync_interval, UINT flags) {
    if (sync_interval > 4) return DXGI_ERROR_INVALID_CALL;
    if (sync_interval > 1) return NotImplemented("showing a picture for several refreshes of the display");
    if (flags & ~(DXGI_PRESENT_TEST | DXGI_PRESENT_ALLOW_TEARING)) return NotImplemented("special present flags");
    const std::lock_guard lock(mutex_);
    // This allows a display to change pictures in the middle of a refresh. Macs never do that, but without waiting for the
    // display the picture is there as soon as it can be.
    if (flags & DXGI_PRESENT_ALLOW_TEARING && (sync_interval || !(desc_.Flags & DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING))) return DXGI_ERROR_INVALID_CALL;
    if (flags & DXGI_PRESENT_TEST) return queue_->Parent().GetDeviceRemovedReason();
    iv_swapchain_present_params params = {handle_.Get(), buffers_[current_]->Handle(), sync_interval, 0};
    const HRESULT hr = ToHresult(iv_call(IV_SWAPCHAIN_PRESENT, &params));
    if (FAILED(hr)) return hr;
#ifdef _WIN32
    if (latency_)
        if (const HRESULT counted = latency_->Presented(*queue_.Get()); FAILED(counted)) return counted;
#endif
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
    if (flags != desc.Flags && !(flags & ~kKnownFlags)) return DXGI_ERROR_INVALID_CALL;  // these two stay as they were made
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
    const std::lock_guard lock(mutex_);
    *support = space == SpaceOf(desc_.Format) ? DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT : 0;
    return S_OK;
}

HRESULT SwapChain::SetColorSpace1(DXGI_COLOR_SPACE_TYPE space) {
    const std::lock_guard lock(mutex_);
    return space == SpaceOf(desc_.Format) ? S_OK : NotImplemented("IDXGISwapChain3::SetColorSpace1 for HDR");
}

HRESULT SwapChain::GetContainingOutput(IDXGIOutput** output) {
    if (!output) return DXGI_ERROR_INVALID_CALL;
    *output = nullptr;
#ifdef _WIN32
    return Guard([&] {
        ComPtr<Adapter> adapter;
        Output* made = nullptr;
        if (const HRESULT hr = Adapter::Create(*factory_.Get(), &adapter); FAILED(hr)) return hr;
        if (const HRESULT hr = Output::Create(*adapter.Get(), MonitorFromWindow(window_, MONITOR_DEFAULTTONEAREST), &made); FAILED(hr)) return hr;
        *output = made;
        return S_OK;
    });
#else
    return NotImplemented("IDXGISwapChain::GetContainingOutput outside of Windows");
#endif
}

// ---- The waitable object ----

#ifdef _WIN32
HRESULT SwapChain::GetMaximumFrameLatency(UINT* latency) {
    if (!latency || !latency_) return DXGI_ERROR_INVALID_CALL;
    *latency = latency_->Get();
    return S_OK;
}

HRESULT Latency::Create(Device& device, std::unique_ptr<Latency>& result) {
    std::unique_ptr<Latency> made(new Latency);
    iv_fence_create_params params = {device.Handle(), 0, 0};
    if (const iv_status status = iv_call(IV_FENCE_CREATE, &params); status != IV_OK) return ToHresult(status);
    made->fence_ = BridgeObject(params.fence);
    made->semaphore_ = CreateSemaphoreW(nullptr, static_cast<LONG>(made->latency_), DXGI_MAX_SWAP_CHAIN_BUFFERS, nullptr);
    if (!made->semaphore_) return E_OUTOFMEMORY;
    made->thread_ = std::thread([latency = made.get()] { latency->Work(); });
    result = std::move(made);
    return S_OK;
}

Latency::~Latency() {
    if (thread_.joinable()) {
        {
            const std::lock_guard lock(mutex_);
            stop_ = true;
        }
        changed_.notify_one();
        thread_.join();
    }
    if (semaphore_) CloseHandle(semaphore_);
}

HANDLE Latency::Share() const {
    HANDLE copy = nullptr;
    const HANDLE process = GetCurrentProcess();
    return DuplicateHandle(process, semaphore_, process, &copy, 0, FALSE, DUPLICATE_SAME_ACCESS) ? copy : nullptr;
}

HRESULT Latency::Presented(CommandQueue& queue) {
    UINT64 value;
    {
        const std::lock_guard lock(mutex_);
        value = ++presented_;
    }
    iv_queue_signal_params params = {queue.Handle(), fence_.Get(), value};
    const HRESULT hr = ToHresult(iv_call(IV_QUEUE_SIGNAL, &params));
    changed_.notify_one();
    return hr;
}

void Latency::Work() {
    std::unique_lock lock(mutex_);
    while (true) {
        changed_.wait(lock, [&] { return stop_ || done_ < presented_; });
        if (stop_) return;
        iv_fence_wait_params params = {fence_.Get(), ++done_};
        lock.unlock();
        iv_call(IV_FENCE_WAIT, &params);  // also returns when the device is lost, and nobody should wait then
        lock.lock();
        if (surplus_) --surplus_;
        else ReleaseSemaphore(semaphore_, 1, nullptr);
    }
}

HRESULT Latency::Set(UINT latency) {
    if (!latency || latency > DXGI_MAX_SWAP_CHAIN_BUFFERS) return DXGI_ERROR_INVALID_CALL;
    const std::lock_guard lock(mutex_);
    if (latency < latency_) {
        surplus_ += latency_ - latency;
    } else {
        const UINT more = latency - latency_, kept = std::min(more, surplus_);
        surplus_ -= kept;
        if (more > kept) ReleaseSemaphore(semaphore_, static_cast<LONG>(more - kept), nullptr);
    }
    latency_ = latency;
    return S_OK;
}

UINT Latency::Get() const {
    const std::lock_guard lock(mutex_);
    return latency_;
}
#endif

}  // namespace ironveil
