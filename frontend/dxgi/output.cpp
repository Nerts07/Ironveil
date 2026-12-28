#include "output.h"

#ifdef _WIN32
#include <algorithm>

namespace ironveil {

HRESULT Output::Create(Adapter& adapter, HMONITOR monitor, Output** result) {
    MONITORINFOEXW info = {};
    info.cbSize = sizeof info;
    if (!GetMonitorInfoW(monitor, &info)) return DXGI_ERROR_NOT_FOUND;
    DXGI_OUTPUT_DESC desc = {};
    static_assert(sizeof desc.DeviceName == sizeof info.szDevice);
    memcpy(desc.DeviceName, info.szDevice, sizeof desc.DeviceName);
    desc.DesktopCoordinates = info.rcMonitor;
    desc.AttachedToDesktop = TRUE;
    desc.Rotation = DXGI_MODE_ROTATION_IDENTITY;
    desc.Monitor = monitor;
    *result = new Output(adapter, desc);
    return S_OK;
}

HRESULT Output::GetDesc(DXGI_OUTPUT_DESC* desc) {
    if (!desc) return DXGI_ERROR_INVALID_CALL;
    *desc = desc_;
    return S_OK;
}

HRESULT Output::GetDesc1(DXGI_OUTPUT_DESC1* desc) {
    if (!desc) return DXGI_ERROR_INVALID_CALL;
    // We show everything as sRGB, whatever the display could do. So describe a display that shows just that.
    *desc = {};
    memcpy(desc->DeviceName, desc_.DeviceName, sizeof desc->DeviceName);
    desc->DesktopCoordinates = desc_.DesktopCoordinates;
    desc->AttachedToDesktop = desc_.AttachedToDesktop;
    desc->Rotation = desc_.Rotation;
    desc->Monitor = desc_.Monitor;
    desc->BitsPerColor = 8;
    desc->ColorSpace = DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;
    constexpr float kRed[2] = {0.64f, 0.33f}, kGreen[2] = {0.3f, 0.6f}, kBlue[2] = {0.15f, 0.06f}, kWhite[2] = {0.3127f, 0.329f};
    std::copy_n(kRed, 2, desc->RedPrimary);
    std::copy_n(kGreen, 2, desc->GreenPrimary);
    std::copy_n(kBlue, 2, desc->BluePrimary);
    std::copy_n(kWhite, 2, desc->WhitePoint);
    desc->MinLuminance = 0.5f;
    desc->MaxLuminance = desc->MaxFullFrameLuminance = 80;  // candelas per square metre: the white of the sRGB standard
    return S_OK;
}

HRESULT Adapter::EnumOutputs(UINT index, IDXGIOutput** result) {
    if (!result) return DXGI_ERROR_INVALID_CALL;
    *result = nullptr;
    return Guard([&] {
        std::vector<HMONITOR> monitors;
        const auto add = [](HMONITOR monitor, HDC, RECT*, LPARAM list) -> BOOL {
            reinterpret_cast<std::vector<HMONITOR>*>(list)->push_back(monitor);
            return TRUE;
        };
        if (!EnumDisplayMonitors(nullptr, nullptr, add, reinterpret_cast<LPARAM>(&monitors)) || index >= monitors.size()) return DXGI_ERROR_NOT_FOUND;
        std::stable_partition(monitors.begin(), monitors.end(), [](HMONITOR monitor) {  // the main display comes first
            MONITORINFO info = {};
            info.cbSize = sizeof info;
            return GetMonitorInfoW(monitor, &info) && (info.dwFlags & MONITORINFOF_PRIMARY);
        });
        Output* output = nullptr;
        if (const HRESULT hr = Output::Create(*this, monitors[index], &output); FAILED(hr)) return hr;
        *result = output;
        return S_OK;
    });
}

}  // namespace ironveil
#endif
