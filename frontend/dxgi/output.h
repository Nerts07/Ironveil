// A display. Only Windows builds have it: a native Mac program has no Windows functions to ask for displays.
#pragma once
#ifdef _WIN32
#include "factory.h"

namespace ironveil {

class Output final : public DxgiObject<IDXGIOutput6, IDXGIOutput5, IDXGIOutput4, IDXGIOutput3, IDXGIOutput2, IDXGIOutput1, IDXGIOutput> {
public:
    static HRESULT Create(Adapter& adapter, HMONITOR monitor, Output** result);

    HRESULT STDMETHODCALLTYPE GetParent(REFIID riid, void** parent) override { return adapter_->QueryInterface(riid, parent); }
    HRESULT STDMETHODCALLTYPE GetDesc(DXGI_OUTPUT_DESC* desc) override;
    HRESULT STDMETHODCALLTYPE GetDesc1(DXGI_OUTPUT_DESC1* desc) override;

    HRESULT STDMETHODCALLTYPE GetDisplayModeList(DXGI_FORMAT, UINT, UINT*, DXGI_MODE_DESC*) override { return NotImplemented("IDXGIOutput::GetDisplayModeList"); }
    HRESULT STDMETHODCALLTYPE FindClosestMatchingMode(const DXGI_MODE_DESC*, DXGI_MODE_DESC*, IUnknown*) override { return NotImplemented("IDXGIOutput::FindClosestMatchingMode"); }
    HRESULT STDMETHODCALLTYPE WaitForVBlank() override { return NotImplemented("IDXGIOutput::WaitForVBlank"); }
    HRESULT STDMETHODCALLTYPE TakeOwnership(IUnknown*, BOOL) override { return NotImplemented("IDXGIOutput::TakeOwnership"); }
    void STDMETHODCALLTYPE ReleaseOwnership() override { NotImplemented("IDXGIOutput::ReleaseOwnership"); }
    HRESULT STDMETHODCALLTYPE GetGammaControlCapabilities(DXGI_GAMMA_CONTROL_CAPABILITIES*) override { return NotImplemented("IDXGIOutput::GetGammaControlCapabilities"); }
    HRESULT STDMETHODCALLTYPE SetGammaControl(const DXGI_GAMMA_CONTROL*) override { return NotImplemented("IDXGIOutput::SetGammaControl"); }
    HRESULT STDMETHODCALLTYPE GetGammaControl(DXGI_GAMMA_CONTROL*) override { return NotImplemented("IDXGIOutput::GetGammaControl"); }
    HRESULT STDMETHODCALLTYPE SetDisplaySurface(IDXGISurface*) override { return NotImplemented("IDXGIOutput::SetDisplaySurface"); }
    HRESULT STDMETHODCALLTYPE GetDisplaySurfaceData(IDXGISurface*) override { return NotImplemented("IDXGIOutput::GetDisplaySurfaceData"); }
    HRESULT STDMETHODCALLTYPE GetFrameStatistics(DXGI_FRAME_STATISTICS*) override { return NotImplemented("IDXGIOutput::GetFrameStatistics"); }
    HRESULT STDMETHODCALLTYPE GetDisplayModeList1(DXGI_FORMAT, UINT, UINT*, DXGI_MODE_DESC1*) override { return NotImplemented("IDXGIOutput1::GetDisplayModeList1"); }
    HRESULT STDMETHODCALLTYPE FindClosestMatchingMode1(const DXGI_MODE_DESC1*, DXGI_MODE_DESC1*, IUnknown*) override { return NotImplemented("IDXGIOutput1::FindClosestMatchingMode1"); }
    HRESULT STDMETHODCALLTYPE GetDisplaySurfaceData1(IDXGIResource*) override { return NotImplemented("IDXGIOutput1::GetDisplaySurfaceData1"); }
    HRESULT STDMETHODCALLTYPE DuplicateOutput(IUnknown*, IDXGIOutputDuplication**) override { return NotImplemented("IDXGIOutput1::DuplicateOutput"); }
    BOOL STDMETHODCALLTYPE SupportsOverlays() override { return FALSE; }
    HRESULT STDMETHODCALLTYPE CheckOverlaySupport(DXGI_FORMAT, IUnknown*, UINT*) override { return NotImplemented("IDXGIOutput3::CheckOverlaySupport"); }
    HRESULT STDMETHODCALLTYPE CheckOverlayColorSpaceSupport(DXGI_FORMAT, DXGI_COLOR_SPACE_TYPE, IUnknown*, UINT*) override { return NotImplemented("IDXGIOutput4::CheckOverlayColorSpaceSupport"); }
    HRESULT STDMETHODCALLTYPE DuplicateOutput1(IUnknown*, UINT, UINT, const DXGI_FORMAT*, IDXGIOutputDuplication**) override { return NotImplemented("IDXGIOutput5::DuplicateOutput1"); }
    HRESULT STDMETHODCALLTYPE CheckHardwareCompositionSupport(UINT*) override { return NotImplemented("IDXGIOutput6::CheckHardwareCompositionSupport"); }

private:
    Output(Adapter& adapter, const DXGI_OUTPUT_DESC& desc) : adapter_(&adapter), desc_(desc) {}
    ComPtr<Adapter> adapter_;
    const DXGI_OUTPUT_DESC desc_;  // as it was when the program asked for the display
};

}  // namespace ironveil
#endif
