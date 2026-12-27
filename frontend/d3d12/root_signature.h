#pragma once
#include <cstdint>
#include <span>

#include "../common/windows_api.h"

namespace ironveil {

// Whether we can use a serialized root signature: undamaged, and without parameters for now.
HRESULT CheckRootSignature(std::span<const uint8_t> blob);

}  // namespace ironveil
