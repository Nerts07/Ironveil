// Helpers for calling the bridge.
#pragma once
#include <utility>

#include "bridge.h"
#include "windows_api.h"

namespace ironveil {

inline HRESULT ToHresult(iv_status status) {
    switch (status) {
    case IV_OK: return S_OK;
    case IV_ERROR_INVALID: return E_INVALIDARG;
    case IV_ERROR_UNSUPPORTED: return E_NOTIMPL;
    case IV_ERROR_OUT_OF_MEMORY: return E_OUTOFMEMORY;
    case IV_ERROR_DEVICE_LOST: return DXGI_ERROR_DEVICE_REMOVED;
    case IV_ERROR_NOT_VISIBLE: return DXGI_STATUS_OCCLUDED;
    case IV_ERROR_OUTDATED: return D3D12_ERROR_DRIVER_VERSION_MISMATCH;
    default: return E_FAIL;
    }
}

inline iv_address ToAddress(const void* pointer) { return reinterpret_cast<iv_address>(pointer); }

// Owns a handle from the backend.
class BridgeObject {
public:
    BridgeObject() = default;
    explicit BridgeObject(iv_object handle) : handle_(handle) {}
    BridgeObject(BridgeObject&& other) noexcept : handle_(std::exchange(other.handle_, 0)) {}
    BridgeObject& operator=(BridgeObject&& other) noexcept {
        std::swap(handle_, other.handle_);
        return *this;
    }
    ~BridgeObject() {
        if (!handle_) return;
        iv_object_release_params params = {handle_};
        iv_call(IV_OBJECT_RELEASE, &params);
    }
    iv_object Get() const { return handle_; }

private:
    iv_object handle_ = 0;
};

}  // namespace ironveil
