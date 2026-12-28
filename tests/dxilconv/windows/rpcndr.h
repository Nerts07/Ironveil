// What Microsoft's generated headers, such as d3dcommon.h, ask for on a system that is not Windows. The types come from DXC's
// own adapter. The stand-ins in DirectX-Headers define them too, but differently, so the two cannot be used together.
#pragma once
#include "dxc/WinAdapter.h"
#define __RPCNDR_H_VERSION__ 500
#define COM_NO_WINDOWS_H
#define interface struct
#ifndef EXTERN_C
#define EXTERN_C extern "C"
#endif
#ifndef STDMETHODCALLTYPE
#define STDMETHODCALLTYPE
#endif
