// The checksum inside every compiled Direct3D shader.
#pragma once
#include <cstdint>
#include <span>

namespace ironveil {

// True when the shader is exactly what its compiler wrote. Windows refuses a shader whose checksum is wrong.
// We must too, because Apple's converter can crash on damaged input. The checksum protects against damage, not against
// someone who wants to do harm: anybody can compute it.
bool ShaderChecksumMatches(std::span<const uint8_t> container);

}  // namespace ironveil
