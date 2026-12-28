#pragma once
#include <condition_variable>
#include <memory>
#include <thread>

#include "../common/bridge_object.h"
#include "../d3d12/command_list.h"
#include "factory.h"

namespace ironveil {

#ifdef _WIN32
// Tells a program when it may begin the next picture, so that it does not work far ahead of the display. The program waits
// for a semaphore, which counts how many more pictures may be in work. The backend cannot call us when a picture is done.
// So a thread waits for each one and then adds it to the semaphore.
class Latency {
public:
    static HRESULT Create(Device& device, std::unique_ptr<Latency>& result);
    ~Latency();
    HANDLE Share() const;                          // a handle that belongs to the program
    HRESULT Presented(CommandQueue& queue);        // once for each picture
    HRESULT Set(UINT latency);
    UINT Get() const;

private:
    Latency() = default;
    void Work();

    BridgeObject fence_;
    HANDLE semaphore_ = nullptr;
    mutable std::mutex mutex_;  // protects everything below
    std::condition_variable changed_;
    UINT64 presented_ = 0, done_ = 0;
    UINT latency_ = 1;  // Direct3D begins with 1
    UINT surplus_ = 0;  // how many pictures not to add, after the program asked for fewer
    bool stop_ = false;
    std::thread thread_;
};
#endif

// The back buffers of a window: the program draws into one, presents it, and goes on with the next.
// Programs may present on one thread and ask questions on another, so a lock protects everything that changes.
class SwapChain final : public DxgiObject<IDXGISwapChain4, IDXGISwapChain3, IDXGISwapChain2, IDXGISwapChain1, IDXGISwapChain, IDXGIDeviceSubObject> {
public:
    static HRESULT Create(Factory& factory, CommandQueue& queue, HWND window, const DXGI_SWAP_CHAIN_DESC1& desc, SwapChain** result);

    HRESULT STDMETHODCALLTYPE GetParent(REFIID riid, void** parent) override { return factory_->QueryInterface(riid, parent); }
    HRESULT STDMETHODCALLTYPE GetDevice(REFIID riid, void** device) override { return queue_->GetDevice(riid, device); }

    HRESULT STDMETHODCALLTYPE Present(UINT sync_interval, UINT flags) override;
    HRESULT STDMETHODCALLTYPE GetBuffer(UINT index, REFIID riid, void** surface) override;
    HRESULT STDMETHODCALLTYPE SetFullscreenState(BOOL fullscreen, IDXGIOutput*) override { return fullscreen ? NotImplemented("IDXGISwapChain::SetFullscreenState to full screen") : S_OK; }
    HRESULT STDMETHODCALLTYPE GetFullscreenState(BOOL* fullscreen, IDXGIOutput** output) override;
    HRESULT STDMETHODCALLTYPE GetDesc(DXGI_SWAP_CHAIN_DESC* desc) override;
    HRESULT STDMETHODCALLTYPE ResizeBuffers(UINT count, UINT width, UINT height, DXGI_FORMAT format, UINT flags) override;
    HRESULT STDMETHODCALLTYPE ResizeTarget(const DXGI_MODE_DESC*) override { return NotImplemented("IDXGISwapChain::ResizeTarget"); }
    HRESULT STDMETHODCALLTYPE GetContainingOutput(IDXGIOutput** output) override;
    HRESULT STDMETHODCALLTYPE GetFrameStatistics(DXGI_FRAME_STATISTICS*) override { return NotImplemented("IDXGISwapChain::GetFrameStatistics"); }
    HRESULT STDMETHODCALLTYPE GetLastPresentCount(UINT* count) override;
    HRESULT STDMETHODCALLTYPE GetDesc1(DXGI_SWAP_CHAIN_DESC1* desc) override;
    HRESULT STDMETHODCALLTYPE GetFullscreenDesc(DXGI_SWAP_CHAIN_FULLSCREEN_DESC* desc) override;
    HRESULT STDMETHODCALLTYPE GetHwnd(HWND* window) override;
    HRESULT STDMETHODCALLTYPE GetCoreWindow(REFIID, void**) override { return NotImplemented("IDXGISwapChain1::GetCoreWindow"); }
    HRESULT STDMETHODCALLTYPE Present1(UINT sync_interval, UINT flags, const DXGI_PRESENT_PARAMETERS* parameters) override;
    BOOL STDMETHODCALLTYPE IsTemporaryMonoSupported() override { return FALSE; }
    HRESULT STDMETHODCALLTYPE GetRestrictToOutput(IDXGIOutput** output) override;
    HRESULT STDMETHODCALLTYPE SetBackgroundColor(const DXGI_RGBA*) override { return NotImplemented("IDXGISwapChain1::SetBackgroundColor"); }
    HRESULT STDMETHODCALLTYPE GetBackgroundColor(DXGI_RGBA*) override { return NotImplemented("IDXGISwapChain1::GetBackgroundColor"); }
    HRESULT STDMETHODCALLTYPE SetRotation(DXGI_MODE_ROTATION rotation) override { return rotation == DXGI_MODE_ROTATION_IDENTITY ? S_OK : NotImplemented("IDXGISwapChain1::SetRotation"); }
    HRESULT STDMETHODCALLTYPE GetRotation(DXGI_MODE_ROTATION* rotation) override;
    HRESULT STDMETHODCALLTYPE SetSourceSize(UINT, UINT) override { return NotImplemented("IDXGISwapChain2::SetSourceSize"); }
    HRESULT STDMETHODCALLTYPE GetSourceSize(UINT* width, UINT* height) override;
#ifdef _WIN32  // these three are only for swap chains with a waitable object, which cannot be made elsewhere
    HRESULT STDMETHODCALLTYPE SetMaximumFrameLatency(UINT latency) override { return latency_ ? latency_->Set(latency) : DXGI_ERROR_INVALID_CALL; }
    HRESULT STDMETHODCALLTYPE GetMaximumFrameLatency(UINT* latency) override;
    HANDLE STDMETHODCALLTYPE GetFrameLatencyWaitableObject() override { return latency_ ? latency_->Share() : nullptr; }
#else
    HRESULT STDMETHODCALLTYPE SetMaximumFrameLatency(UINT) override { return DXGI_ERROR_INVALID_CALL; }
    HRESULT STDMETHODCALLTYPE GetMaximumFrameLatency(UINT*) override { return DXGI_ERROR_INVALID_CALL; }
    HANDLE STDMETHODCALLTYPE GetFrameLatencyWaitableObject() override { return nullptr; }
#endif
    HRESULT STDMETHODCALLTYPE SetMatrixTransform(const DXGI_MATRIX_3X2_F*) override { return NotImplemented("IDXGISwapChain2::SetMatrixTransform"); }
    HRESULT STDMETHODCALLTYPE GetMatrixTransform(DXGI_MATRIX_3X2_F*) override { return NotImplemented("IDXGISwapChain2::GetMatrixTransform"); }
    UINT STDMETHODCALLTYPE GetCurrentBackBufferIndex() override;
    HRESULT STDMETHODCALLTYPE CheckColorSpaceSupport(DXGI_COLOR_SPACE_TYPE space, UINT* support) override;
    HRESULT STDMETHODCALLTYPE SetColorSpace1(DXGI_COLOR_SPACE_TYPE space) override;
    HRESULT STDMETHODCALLTYPE ResizeBuffers1(UINT, UINT, UINT, DXGI_FORMAT, UINT, const UINT*, IUnknown* const*) override { return NotImplemented("IDXGISwapChain3::ResizeBuffers1"); }
    HRESULT STDMETHODCALLTYPE SetHDRMetaData(DXGI_HDR_METADATA_TYPE type, UINT, void*) override { return type == DXGI_HDR_METADATA_TYPE_NONE ? S_OK : NotImplemented("IDXGISwapChain4::SetHDRMetaData"); }

private:
    SwapChain(Factory& factory, CommandQueue& queue, HWND window, const DXGI_SWAP_CHAIN_DESC1& desc) : factory_(&factory), queue_(&queue), window_(window), desc_(desc) {}
    HRESULT MakeBuffers(const DXGI_SWAP_CHAIN_DESC1& desc, std::vector<ComPtr<Resource>>& buffers);

    // The order matters: the backend's swap chain must go before the queue it uses.
    ComPtr<Factory> factory_;
    ComPtr<CommandQueue> queue_;
    const HWND window_;
    BridgeObject handle_;
#ifdef _WIN32
    std::unique_ptr<Latency> latency_;  // only when the program asked for a waitable object
#endif

    std::mutex mutex_;  // protects everything below
    DXGI_SWAP_CHAIN_DESC1 desc_;
    std::vector<ComPtr<Resource>> buffers_;
    UINT current_ = 0;
    UINT presents_ = 0;
};

}  // namespace ironveil
