// The Direct3D 12 and DXGI definitions, from the right place for each system.
#pragma once
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <directx/d3d12.h>
#include <dxguids/dxguids.h>

#include <dxgi1_6.h>
#else
#include <wsl/winadapter.h>

#include <directx/d3d12.h>
#include <dxguids/dxguids.h>

#include "../dxgi/dxgi_native.h"
#endif
#include <wrl/client.h>

#ifndef D3D12_ERROR_DRIVER_VERSION_MISMATCH
#define D3D12_ERROR_DRIVER_VERSION_MISMATCH ((HRESULT)0x887E0002L)
#endif

// DirectX-Headers does not declare this one. The ID is the one written beside the interface in d3dcommon.h.
__CRT_UUID_DECL(ID3D10Blob, 0x8ba5fb08, 0x5195, 0x40e2, 0xac, 0x58, 0x0d, 0x98, 0x9c, 0x3a, 0x01, 0x02)

// A function of a COM interface that returns a struct. Microsoft's compiler lets the caller pass a place for the result,
// also for small structs. GCC does that only for large ones, so for Windows the place is written out as a parameter.
#ifdef _WIN32
#define IRONVEIL_RETURNS_STRUCT(Type, Name, value) \
    Type* STDMETHODCALLTYPE Name(Type* result) override { *result = (value); return result; }
#else
#define IRONVEIL_RETURNS_STRUCT(Type, Name, value) \
    Type STDMETHODCALLTYPE Name() override { return value; }
#endif
