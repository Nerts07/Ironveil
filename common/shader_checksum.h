// The checksum inside every compiled Direct3D shader and every serialized root signature.
#pragma once
#include <array>
#include <cstdint>
#include <span>

namespace ironveil {

// The checksum that belongs in a container, which is the whole file including its header.
std::array<uint8_t, 16> ComputeShaderChecksum(std::span<const uint8_t> container);

// True when the shader is exactly what its compiler wrote. Windows refuses a shader whose checksum is wrong.
// We must too, because Apple's converter can crash on damaged input. The checksum protects against damage, not against
// someone who wants to do harm: anybody can compute it.
bool ShaderChecksumMatches(std::span<const uint8_t> container);

}  // namespace ironveil
