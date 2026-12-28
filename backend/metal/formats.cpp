// Every format that the backend knows: Direct3D's number, Metal's name and how the bytes are laid out.
#include <bit>
#include <cmath>

#include "backend.h"

namespace ironveil::metal {
namespace {

using enum MTL::PixelFormat;
struct Entry {
    uint32_t dxgi, typeless;  // DXGI_FORMAT numbers: its own, and that of the same bytes without a type, or 0
    MTL::PixelFormat metal;
    uint8_t bytes, block;     // for each pixel, or for each block of this many pixels in both directions
    char type;                // n and s: fractions without and with a sign, f: float, u and i: whole numbers, c: compressed
    uint8_t bits[4];          // of each colour
};
constexpr Entry kFormats[] = {
    {2, 1, PixelFormatRGBA32Float, 16, 1, 'f', {32, 32, 32, 32}},
    {3, 1, PixelFormatRGBA32Uint, 16, 1, 'u', {32, 32, 32, 32}},
    {4, 1, PixelFormatRGBA32Sint, 16, 1, 'i', {32, 32, 32, 32}},
    {10, 9, PixelFormatRGBA16Float, 8, 1, 'f', {16, 16, 16, 16}},
    {11, 9, PixelFormatRGBA16Unorm, 8, 1, 'n', {16, 16, 16, 16}},
    {12, 9, PixelFormatRGBA16Uint, 8, 1, 'u', {16, 16, 16, 16}},
    {13, 9, PixelFormatRGBA16Snorm, 8, 1, 's', {16, 16, 16, 16}},
    {14, 9, PixelFormatRGBA16Sint, 8, 1, 'i', {16, 16, 16, 16}},
    {16, 15, PixelFormatRG32Float, 8, 1, 'f', {32, 32, 0, 0}},
    {17, 15, PixelFormatRG32Uint, 8, 1, 'u', {32, 32, 0, 0}},
    {18, 15, PixelFormatRG32Sint, 8, 1, 'i', {32, 32, 0, 0}},
    {24, 23, PixelFormatRGB10A2Unorm, 4, 1, 'n', {10, 10, 10, 2}},
    {25, 23, PixelFormatRGB10A2Uint, 4, 1, 'u', {10, 10, 10, 2}},
    {26, 0, PixelFormatRG11B10Float, 4, 1, 'f', {11, 11, 10, 0}},
    {28, 27, PixelFormatRGBA8Unorm, 4, 1, 'n', {8, 8, 8, 8}},
    {29, 27, PixelFormatRGBA8Unorm_sRGB, 4, 1, 'n', {8, 8, 8, 8}},
    {30, 27, PixelFormatRGBA8Uint, 4, 1, 'u', {8, 8, 8, 8}},
    {31, 27, PixelFormatRGBA8Snorm, 4, 1, 's', {8, 8, 8, 8}},
    {32, 27, PixelFormatRGBA8Sint, 4, 1, 'i', {8, 8, 8, 8}},
    {34, 33, PixelFormatRG16Float, 4, 1, 'f', {16, 16, 0, 0}},
    {35, 33, PixelFormatRG16Unorm, 4, 1, 'n', {16, 16, 0, 0}},
    {36, 33, PixelFormatRG16Uint, 4, 1, 'u', {16, 16, 0, 0}},
    {37, 33, PixelFormatRG16Snorm, 4, 1, 's', {16, 16, 0, 0}},
    {38, 33, PixelFormatRG16Sint, 4, 1, 'i', {16, 16, 0, 0}},
    {42, 39, PixelFormatR32Uint, 4, 1, 'u', {32, 0, 0, 0}},
    {41, 39, PixelFormatR32Float, 4, 1, 'f', {32, 0, 0, 0}},
    {43, 39, PixelFormatR32Sint, 4, 1, 'i', {32, 0, 0, 0}},
    {49, 48, PixelFormatRG8Unorm, 2, 1, 'n', {8, 8, 0, 0}},
    {50, 48, PixelFormatRG8Uint, 2, 1, 'u', {8, 8, 0, 0}},
    {51, 48, PixelFormatRG8Snorm, 2, 1, 's', {8, 8, 0, 0}},
    {52, 48, PixelFormatRG8Sint, 2, 1, 'i', {8, 8, 0, 0}},
    {54, 53, PixelFormatR16Float, 2, 1, 'f', {16, 0, 0, 0}},
    {56, 53, PixelFormatR16Unorm, 2, 1, 'n', {16, 0, 0, 0}},
    {57, 53, PixelFormatR16Uint, 2, 1, 'u', {16, 0, 0, 0}},
    {58, 53, PixelFormatR16Snorm, 2, 1, 's', {16, 0, 0, 0}},
    {59, 53, PixelFormatR16Sint, 2, 1, 'i', {16, 0, 0, 0}},
    {61, 60, PixelFormatR8Unorm, 1, 1, 'n', {8, 0, 0, 0}},
    {62, 60, PixelFormatR8Uint, 1, 1, 'u', {8, 0, 0, 0}},
    {63, 60, PixelFormatR8Snorm, 1, 1, 's', {8, 0, 0, 0}},
    {64, 60, PixelFormatR8Sint, 1, 1, 'i', {8, 0, 0, 0}},
    {65, 0, PixelFormatA8Unorm, 1, 1, 'n', {0, 0, 0, 8}},
    {67, 0, PixelFormatRGB9E5Float, 4, 1, 'f', {9, 9, 9, 0}},
    {71, 70, PixelFormatBC1_RGBA, 8, 4, 'c', {}},
    {72, 70, PixelFormatBC1_RGBA_sRGB, 8, 4, 'c', {}},
    {74, 73, PixelFormatBC2_RGBA, 16, 4, 'c', {}},
    {75, 73, PixelFormatBC2_RGBA_sRGB, 16, 4, 'c', {}},
    {77, 76, PixelFormatBC3_RGBA, 16, 4, 'c', {}},
    {78, 76, PixelFormatBC3_RGBA_sRGB, 16, 4, 'c', {}},
    {80, 79, PixelFormatBC4_RUnorm, 8, 4, 'c', {}},
    {81, 79, PixelFormatBC4_RSnorm, 8, 4, 'c', {}},
    {83, 82, PixelFormatBC5_RGUnorm, 16, 4, 'c', {}},
    {84, 82, PixelFormatBC5_RGSnorm, 16, 4, 'c', {}},
    {87, 90, PixelFormatBGRA8Unorm, 4, 1, 'n', {8, 8, 8, 8}},
    {91, 90, PixelFormatBGRA8Unorm_sRGB, 4, 1, 'n', {8, 8, 8, 8}},
    {95, 94, PixelFormatBC6H_RGBUfloat, 16, 4, 'c', {}},
    {96, 94, PixelFormatBC6H_RGBFloat, 16, 4, 'c', {}},
    {98, 97, PixelFormatBC7_RGBAUnorm, 16, 4, 'c', {}},
    {99, 97, PixelFormatBC7_RGBAUnorm_sRGB, 16, 4, 'c', {}},
    // Depth buffers. Apple's GPUs have no depth with 24 bits, so that becomes a float. Shaders see the depth itself under
    // the number that Direct3D has for it, and the stencil values under another one.
    {40, 0, PixelFormatDepth32Float, 4, 1, 'f', {32, 0, 0, 0}},
    {55, 0, PixelFormatDepth16Unorm, 2, 1, 'n', {16, 0, 0, 0}},
    {45, 0, PixelFormatDepth32Float_Stencil8, 4, 1, 'f', {32, 0, 0, 0}},
    {20, 0, PixelFormatDepth32Float_Stencil8, 4, 1, 'f', {32, 0, 0, 0}},
    {47, 0, PixelFormatX32_Stencil8, 1, 1, 'u', {8, 0, 0, 0}},
    {22, 0, PixelFormatX32_Stencil8, 1, 1, 'u', {8, 0, 0, 0}},
};

const Entry* Find(MTL::PixelFormat format) {
    for (const Entry& entry : kFormats)
        if (entry.metal == format) return &entry;
    return nullptr;
}

// Floats with 11 or 10 bits: 5 for the exponent, the rest for the fraction, and no sign.
float SmallFloat(uint32_t bits, int fraction) {
    const uint32_t exponent = bits >> fraction & 31, rest = bits & ((1u << fraction) - 1);
    if (exponent == 31) return rest ? NAN : INFINITY;
    const float part = static_cast<float>(rest) / static_cast<float>(1u << fraction);
    return exponent ? std::ldexp(1 + part, static_cast<int>(exponent) - 15) : std::ldexp(part, -14);
}

}  // namespace

MTL::PixelFormat ToMetalFormat(uint32_t dxgi_format) {
    if (!dxgi_format) return PixelFormatInvalid;
    for (const Entry& entry : kFormats)
        if (entry.dxgi == dxgi_format || entry.typeless == dxgi_format) return entry.metal;  // without a type: the first of its family
    return PixelFormatInvalid;
}
bool HasNoType(uint32_t dxgi_format) {
    for (const Entry& entry : kFormats)
        if (dxgi_format && entry.typeless == dxgi_format) return true;
    return false;
}

bool SameButCurve(MTL::PixelFormat a, MTL::PixelFormat b) {
    const auto plain = [](MTL::PixelFormat f) { return f == PixelFormatRGBA8Unorm_sRGB ? PixelFormatRGBA8Unorm : f == PixelFormatBGRA8Unorm_sRGB ? PixelFormatBGRA8Unorm : f; };
    return plain(a) == plain(b);
}

uint32_t BlockSize(MTL::PixelFormat format) {
    const Entry* entry = Find(format);
    return entry ? entry->block : 1;
}
uint32_t BytesPerBlock(MTL::PixelFormat format) {
    const Entry* entry = Find(format);
    return entry ? entry->bytes : 4;
}
ValueKind KindOf(MTL::PixelFormat format) {
    const Entry* entry = Find(format);
    return entry && entry->type == 'u' ? ValueKind::kUint : entry && entry->type == 'i' ? ValueKind::kInt : ValueKind::kFloat;
}

std::array<uint32_t, 4> FromBits(MTL::PixelFormat format, const uint32_t (&bits)[4]) {
    std::array<uint32_t, 4> result = {bits[0], bits[1], bits[2], bits[3]};
    const Entry* entry = Find(format);
    if (!entry || entry->type == 'u' || entry->type == 'i') return result;
    for (size_t i = 0; i < 4; ++i) {
        const int size = entry->bits[i];
        if (!size) continue;
        const uint32_t value = size == 32 ? bits[i] : bits[i] & ((1u << size) - 1);
        float number = 0;
        if (entry->type == 'n') number = static_cast<float>(value) / static_cast<float>((1u << size) - 1);
        else if (entry->type == 's') number = std::max(static_cast<float>(static_cast<int32_t>(value << (32 - size)) >> (32 - size)) / static_cast<float>((1u << (size - 1)) - 1), -1.0f);
        else if (size == 16) number = static_cast<float>(std::bit_cast<_Float16>(static_cast<uint16_t>(value)));
        else if (size < 16) number = SmallFloat(value, size - 5);
        else number = std::bit_cast<float>(value);
        result[i] = std::bit_cast<uint32_t>(number);
    }
    return result;
}

}  // namespace ironveil::metal
