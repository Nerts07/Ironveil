// What we can do with each format. Only what has a test is in this list, and everything else is refused.
#pragma once
#include <algorithm>

#include "../common/windows_api.h"

namespace ironveil {

enum FormatUse : UINT {
    kTexture = 1,   // shaders read it from a texture, and it can be copied
    kWrite = 2,     // shaders write it
    kTarget = 4,    // draws write it
    kDepth = 8,     // a depth buffer
    kValues = 16,   // shaders read or write it in a buffer
    kVertex = 32,   // it can be in a vertex buffer
    kSmooth = 64,   // samplers can mix neighbours. Not for whole numbers
    kBlend = 128,   // draws can mix it with what is there
    kNoType = 256   // only the size is fixed, and views say what it means
};

struct Format {
    UINT size = 0;   // bytes for each pixel or value, or for each block
    UINT uses = 0;
    UINT block = 1;  // compressed formats store squares of this many pixels, called blocks
    DXGI_FORMAT family = DXGI_FORMAT_UNKNOWN;  // the format without a type that has the same bytes, or the format itself
    UINT part = 4;   // bytes of one of its colours, at most 4. In a vertex buffer it starts at a multiple of this
    bool Can(FormatUse use) const { return (uses & use) != 0; }
    UINT Blocks(UINT pixels) const { return (pixels + block - 1) / block; }
    UINT Whole(UINT pixels) const { return Blocks(pixels) * block; }  // up to the end of the last block
};

inline Format FormatOf(DXGI_FORMAT format) {
    constexpr UINT kFraction = kTexture | kWrite | kTarget | kValues | kSmooth | kBlend, kWhole = kTexture | kWrite | kTarget | kValues, kPicture = kTexture | kSmooth;
    constexpr UINT kAny = kTexture | kWrite | kTarget | kNoType, kAnyBlock = kTexture | kNoType;
    switch (format) {
    case DXGI_FORMAT_R32G32B32A32_TYPELESS: return {16, kAny, 1, format};
    case DXGI_FORMAT_R32G32B32A32_FLOAT: return {16, kFraction | kVertex, 1, DXGI_FORMAT_R32G32B32A32_TYPELESS};
    case DXGI_FORMAT_R32G32B32A32_UINT:
    case DXGI_FORMAT_R32G32B32A32_SINT: return {16, kWhole | kVertex, 1, DXGI_FORMAT_R32G32B32A32_TYPELESS};
    case DXGI_FORMAT_R32G32B32_FLOAT:
    case DXGI_FORMAT_R32G32B32_UINT:
    case DXGI_FORMAT_R32G32B32_SINT: return {12, kVertex, 1, DXGI_FORMAT_R32G32B32_TYPELESS};
    case DXGI_FORMAT_R16G16B16A16_TYPELESS: return {8, kAny, 1, format, 2};
    case DXGI_FORMAT_R16G16B16A16_FLOAT:
    case DXGI_FORMAT_R16G16B16A16_UNORM:
    case DXGI_FORMAT_R16G16B16A16_SNORM: return {8, kFraction | kVertex, 1, DXGI_FORMAT_R16G16B16A16_TYPELESS, 2};
    case DXGI_FORMAT_R16G16B16A16_UINT:
    case DXGI_FORMAT_R16G16B16A16_SINT: return {8, kWhole | kVertex, 1, DXGI_FORMAT_R16G16B16A16_TYPELESS, 2};
    case DXGI_FORMAT_R32G32_TYPELESS: return {8, kAny, 1, format};
    case DXGI_FORMAT_R32G32_FLOAT: return {8, kFraction | kVertex, 1, DXGI_FORMAT_R32G32_TYPELESS};
    case DXGI_FORMAT_R32G32_UINT:
    case DXGI_FORMAT_R32G32_SINT: return {8, kWhole | kVertex, 1, DXGI_FORMAT_R32G32_TYPELESS};
    case DXGI_FORMAT_R10G10B10A2_TYPELESS: return {4, kAny, 1, format};
    case DXGI_FORMAT_R10G10B10A2_UNORM: return {4, kFraction | kVertex, 1, DXGI_FORMAT_R10G10B10A2_TYPELESS};
    case DXGI_FORMAT_R10G10B10A2_UINT: return {4, kWhole, 1, DXGI_FORMAT_R10G10B10A2_TYPELESS};
    case DXGI_FORMAT_R11G11B10_FLOAT: return {4, kFraction, 1, format};
    case DXGI_FORMAT_R8G8B8A8_TYPELESS: return {4, kAny, 1, format, 1};
    case DXGI_FORMAT_R8G8B8A8_UNORM:
    case DXGI_FORMAT_R8G8B8A8_SNORM: return {4, kFraction | kVertex, 1, DXGI_FORMAT_R8G8B8A8_TYPELESS, 1};
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: return {4, kPicture | kTarget | kBlend, 1, DXGI_FORMAT_R8G8B8A8_TYPELESS, 1};
    case DXGI_FORMAT_R8G8B8A8_UINT:
    case DXGI_FORMAT_R8G8B8A8_SINT: return {4, kWhole | kVertex, 1, DXGI_FORMAT_R8G8B8A8_TYPELESS, 1};
    case DXGI_FORMAT_R16G16_TYPELESS: return {4, kAny, 1, format, 2};
    case DXGI_FORMAT_R16G16_FLOAT:
    case DXGI_FORMAT_R16G16_UNORM:
    case DXGI_FORMAT_R16G16_SNORM: return {4, kFraction | kVertex, 1, DXGI_FORMAT_R16G16_TYPELESS, 2};
    case DXGI_FORMAT_R16G16_UINT:
    case DXGI_FORMAT_R16G16_SINT: return {4, kWhole | kVertex, 1, DXGI_FORMAT_R16G16_TYPELESS, 2};
    case DXGI_FORMAT_R32_TYPELESS: return {4, kAny | kDepth, 1, format};  // for colours, or a depth buffer, see DepthOf
    case DXGI_FORMAT_R32_FLOAT: return {4, kFraction | kVertex, 1, DXGI_FORMAT_R32_TYPELESS};
    case DXGI_FORMAT_R32_UINT:
    case DXGI_FORMAT_R32_SINT: return {4, kWhole | kVertex, 1, DXGI_FORMAT_R32_TYPELESS};
    case DXGI_FORMAT_R8G8_TYPELESS: return {2, kAny, 1, format, 1};
    case DXGI_FORMAT_R8G8_UNORM:
    case DXGI_FORMAT_R8G8_SNORM: return {2, kFraction | kVertex, 1, DXGI_FORMAT_R8G8_TYPELESS, 1};
    case DXGI_FORMAT_R8G8_UINT:
    case DXGI_FORMAT_R8G8_SINT: return {2, kWhole | kVertex, 1, DXGI_FORMAT_R8G8_TYPELESS, 1};
    case DXGI_FORMAT_R16_TYPELESS: return {2, kAny | kDepth, 1, format, 2};
    case DXGI_FORMAT_R16_FLOAT:
    case DXGI_FORMAT_R16_UNORM:
    case DXGI_FORMAT_R16_SNORM: return {2, kFraction | kVertex, 1, DXGI_FORMAT_R16_TYPELESS, 2};
    case DXGI_FORMAT_R16_UINT:
    case DXGI_FORMAT_R16_SINT: return {2, kWhole | kVertex, 1, DXGI_FORMAT_R16_TYPELESS, 2};
    case DXGI_FORMAT_R8_TYPELESS: return {1, kAny, 1, format, 1};
    case DXGI_FORMAT_R8_UNORM:
    case DXGI_FORMAT_R8_SNORM: return {1, kFraction | kVertex, 1, DXGI_FORMAT_R8_TYPELESS, 1};
    case DXGI_FORMAT_R8_UINT:
    case DXGI_FORMAT_R8_SINT: return {1, kWhole | kVertex, 1, DXGI_FORMAT_R8_TYPELESS, 1};
    case DXGI_FORMAT_A8_UNORM: return {1, kPicture, 1, format, 1};
    case DXGI_FORMAT_R9G9B9E5_SHAREDEXP: return {4, kPicture, 1, format};
    case DXGI_FORMAT_B8G8R8A8_TYPELESS: return {4, kTexture | kTarget | kNoType, 1, format, 1};
    case DXGI_FORMAT_B8G8R8A8_UNORM: return {4, kPicture | kTarget | kBlend | kVertex, 1, DXGI_FORMAT_B8G8R8A8_TYPELESS, 1};
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: return {4, kPicture | kTarget | kBlend, 1, DXGI_FORMAT_B8G8R8A8_TYPELESS, 1};
    case DXGI_FORMAT_BC1_TYPELESS: return {8, kAnyBlock, 4, format};
    case DXGI_FORMAT_BC1_UNORM:
    case DXGI_FORMAT_BC1_UNORM_SRGB: return {8, kPicture, 4, DXGI_FORMAT_BC1_TYPELESS};
    case DXGI_FORMAT_BC2_TYPELESS: return {16, kAnyBlock, 4, format};
    case DXGI_FORMAT_BC2_UNORM:
    case DXGI_FORMAT_BC2_UNORM_SRGB: return {16, kPicture, 4, DXGI_FORMAT_BC2_TYPELESS};
    case DXGI_FORMAT_BC3_TYPELESS: return {16, kAnyBlock, 4, format};
    case DXGI_FORMAT_BC3_UNORM:
    case DXGI_FORMAT_BC3_UNORM_SRGB: return {16, kPicture, 4, DXGI_FORMAT_BC3_TYPELESS};
    case DXGI_FORMAT_BC4_TYPELESS: return {8, kAnyBlock, 4, format};
    case DXGI_FORMAT_BC4_UNORM:
    case DXGI_FORMAT_BC4_SNORM: return {8, kPicture, 4, DXGI_FORMAT_BC4_TYPELESS};
    case DXGI_FORMAT_BC5_TYPELESS: return {16, kAnyBlock, 4, format};
    case DXGI_FORMAT_BC5_UNORM:
    case DXGI_FORMAT_BC5_SNORM: return {16, kPicture, 4, DXGI_FORMAT_BC5_TYPELESS};
    case DXGI_FORMAT_BC6H_TYPELESS: return {16, kAnyBlock, 4, format};
    case DXGI_FORMAT_BC6H_UF16:
    case DXGI_FORMAT_BC6H_SF16: return {16, kPicture, 4, DXGI_FORMAT_BC6H_TYPELESS};
    case DXGI_FORMAT_BC7_TYPELESS: return {16, kAnyBlock, 4, format};
    case DXGI_FORMAT_BC7_UNORM:
    case DXGI_FORMAT_BC7_UNORM_SRGB: return {16, kPicture, 4, DXGI_FORMAT_BC7_TYPELESS};
    case DXGI_FORMAT_D32_FLOAT: return {4, kDepth, 1, DXGI_FORMAT_R32_TYPELESS};
    case DXGI_FORMAT_D16_UNORM: return {2, kDepth, 1, DXGI_FORMAT_R16_TYPELESS};
    case DXGI_FORMAT_R24G8_TYPELESS:
    case DXGI_FORMAT_D24_UNORM_S8_UINT: return {4, kDepth, 1, DXGI_FORMAT_R24G8_TYPELESS};
    case DXGI_FORMAT_R32G8X24_TYPELESS:
    case DXGI_FORMAT_D32_FLOAT_S8X24_UINT: return {8, kDepth, 1, DXGI_FORMAT_R32G8X24_TYPELESS};
    default: return {};
    }
}

// A depth buffer that shaders can read is made without a type. Its views say what it is: one format to draw into it, and
// others to read its depth and its stencil values. Direct3D calls depth and stencil two "planes", each with subresources of
// its own. D24 has 32-bit floats inside here, because Apple's GPUs have no depth with 24 bits.
struct DepthFormat {
    DXGI_FORMAT draw = DXGI_FORMAT_UNKNOWN, read = DXGI_FORMAT_UNKNOWN, stencil = DXGI_FORMAT_UNKNOWN;  // the last two are unknown when shaders cannot read it
    bool has_stencil = false;
    UINT Planes() const { return has_stencil ? 2 : 1; }
};
inline DepthFormat DepthOf(DXGI_FORMAT format) {
    switch (format) {
    case DXGI_FORMAT_R32_TYPELESS: return {DXGI_FORMAT_D32_FLOAT, DXGI_FORMAT_R32_FLOAT};
    case DXGI_FORMAT_R16_TYPELESS: return {DXGI_FORMAT_D16_UNORM, DXGI_FORMAT_R16_UNORM};
    case DXGI_FORMAT_R24G8_TYPELESS: return {DXGI_FORMAT_D24_UNORM_S8_UINT, DXGI_FORMAT_R24_UNORM_X8_TYPELESS, DXGI_FORMAT_X24_TYPELESS_G8_UINT, true};
    case DXGI_FORMAT_R32G8X24_TYPELESS: return {DXGI_FORMAT_D32_FLOAT_S8X24_UINT, DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS, DXGI_FORMAT_X32_TYPELESS_G8X24_UINT, true};
    case DXGI_FORMAT_D24_UNORM_S8_UINT:
    case DXGI_FORMAT_D32_FLOAT_S8X24_UINT: return {format, DXGI_FORMAT_UNKNOWN, DXGI_FORMAT_UNKNOWN, true};
    case DXGI_FORMAT_D32_FLOAT:
    case DXGI_FORMAT_D16_UNORM: return {format};
    default: return {};
    }
}

// How copies see one plane of a depth buffer: its depth as 16 or 32 bits, or its stencil values as bytes.
inline DXGI_FORMAT PlaneFormat(DXGI_FORMAT format, UINT plane) {
    return plane ? DXGI_FORMAT_R8_TYPELESS : FormatOf(format).size == 2 ? DXGI_FORMAT_R16_TYPELESS : DXGI_FORMAT_R32_TYPELESS;
}

// Whether two formats are the same apart from the curve of sRGB. A back buffer may be drawn into either way.
inline bool SameButCurve(DXGI_FORMAT a, DXGI_FORMAT b) {
    const auto plain = [](DXGI_FORMAT f) { return f == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB ? DXGI_FORMAT_R8G8B8A8_UNORM : f == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB ? DXGI_FORMAT_B8G8R8A8_UNORM : f; };
    return plain(a) == plain(b);
}
// Whether a view in this format may show a texture that was made in another one.
inline bool CanView(DXGI_FORMAT made, DXGI_FORMAT view) {
    const Format format = FormatOf(made);
    return !FormatOf(view).Can(kNoType) && (SameButCurve(made, view) || (format.Can(kNoType) && FormatOf(view).family == format.family));
}

// The parts of a texture that Direct3D numbers one after another: levels first, then layers, then planes.
struct Subresources {
    UINT levels, layers, planes;
    UINT Count() const { return levels * layers * planes; }
    UINT Level(UINT index) const { return index % levels; }
    UINT Layer(UINT index) const { return index / levels % layers; }
    UINT Plane(UINT index) const { return index / levels / layers; }
};
inline Subresources PartsOf(const D3D12_RESOURCE_DESC& desc) {
    const bool depth = desc.Flags & D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
    return {std::max<UINT>(desc.MipLevels, 1), desc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE3D ? 1 : std::max<UINT>(desc.DepthOrArraySize, 1), depth ? DepthOf(desc.Format).Planes() : 1};
}

}  // namespace ironveil
