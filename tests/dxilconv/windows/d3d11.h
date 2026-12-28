// The converter needs a few limits of Direct3D 11, whose header does not exist outside of Windows. The numbers are part of
// Direct3D and never change.
#pragma once
#include "d3dcommon.h"
#define D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT 14
#define D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT 128
#define D3D11_COMMONSHADER_SAMPLER_SLOT_COUNT 16
#define D3D11_COMMONSHADER_TEMP_REGISTER_COUNT 4096
#define D3D11_SHADER_MAX_INTERFACES 253
#define D3D10_REQ_CONSTANT_BUFFER_ELEMENT_COUNT 4096
// The converter includes this one by a Windows path, with backslashes, unless it is there already.
#include "dxc/Support/d3d12TokenizedProgramFormat.hpp"
