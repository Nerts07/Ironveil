// The Direct3D 12 and DXGI definitions, from the right place for each system.
#pragma once
#ifdef _WIN32
#error "the Windows build of the frontend starts with milestone 4"
#else
#include <wsl/winadapter.h>

#include <directx/d3d12.h>
#include <dxguids/dxguids.h>

#include "../dxgi/dxgi_native.h"

// DirectX-Headers does not declare this one. The ID is the one written beside the interface in d3dcommon.h.
__CRT_UUID_DECL(ID3D10Blob, 0x8ba5fb08, 0x5195, 0x40e2, 0xac, 0x58, 0x0d, 0x98, 0x9c, 0x3a, 0x01, 0x02)
#endif
#include <wrl/client.h>
