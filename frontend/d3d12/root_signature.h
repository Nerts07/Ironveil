#pragma once
#include <cstdint>
#include <span>
#include <vector>

#include "../common/windows_api.h"

namespace ironveil {

// One entry of a root signature, as command lists need it.
struct RootParameter {
    D3D12_ROOT_PARAMETER_TYPE type;
    uint32_t constants;  // how many 32-bit constants, if it has those
};

// Reads a serialized root signature. Fails when it is damaged or has something that we do not support yet.
HRESULT ReadRootSignature(std::span<const uint8_t> blob, std::vector<RootParameter>& parameters, std::vector<D3D12_STATIC_SAMPLER_DESC>& samplers);

}  // namespace ironveil
