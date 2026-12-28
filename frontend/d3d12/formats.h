// What we can do with each format. Only what has a test is in this list, and everything else is refused.
#pragma once
#include "../common/windows_api.h"

namespace ironveil {

enum FormatUse : UINT {
    kTexture = 1,  // shaders read it from a texture, and it can be copied
    kWrite = 2,    // shaders write it
    kTarget = 4,   // draws write it
    kDepth = 8,    // a depth buffer
    kValues = 16,  // shaders read or write it in a buffer
    kVertex = 32   // it can be in a vertex buffer
};

struct Format {
    UINT size;  // bytes for each pixel or value, or for each block
    UINT uses;
    UINT block = 1;  // compressed formats store squares of this many pixels, called blocks
    bool Can(FormatUse use) const { return (uses & use) != 0; }
    UINT Blocks(UINT pixels) const { return (pixels + block - 1) / block; }
    UINT Whole(UINT pixels) const { return Blocks(pixels) * block; }  // up to the end of the last block
};

inline Format FormatOf(DXGI_FORMAT format) {
    switch (format) {
    case DXGI_FORMAT_R32G32B32A32_FLOAT: return {16, kTexture | kWrite | kValues | kVertex};
    case DXGI_FORMAT_R32G32B32_FLOAT: return {12, kVertex};
    case DXGI_FORMAT_R32G32_FLOAT: return {8, kVertex};
    case DXGI_FORMAT_R16G16B16A16_FLOAT: return {8, kTexture | kWrite | kTarget | kValues};
    case DXGI_FORMAT_R10G10B10A2_UNORM: return {4, kTexture | kTarget};
    case DXGI_FORMAT_B8G8R8A8_UNORM: return {4, kTexture | kTarget};
    case DXGI_FORMAT_R8G8B8A8_UNORM: return {4, kTexture | kWrite | kTarget | kValues | kVertex};
    case DXGI_FORMAT_R32_FLOAT:
    case DXGI_FORMAT_R32_UINT:
    case DXGI_FORMAT_R32_SINT: return {4, kTexture | kWrite | kValues};
    case DXGI_FORMAT_D32_FLOAT:
    case DXGI_FORMAT_R32_TYPELESS: return {4, kDepth};  // see DepthOf
    case DXGI_FORMAT_D16_UNORM:
    case DXGI_FORMAT_R16_TYPELESS: return {2, kDepth};
    case DXGI_FORMAT_BC1_UNORM: return {8, kTexture, 4};
    default: return {0, 0};
    }
}

// A depth buffer that shaders can read is made without a type. Its views say what it is: one format to draw into it, and
// another to read it.
struct DepthFormat {
    DXGI_FORMAT draw, read;  // read is unknown when shaders cannot read it
};
inline DepthFormat DepthOf(DXGI_FORMAT format) {
    switch (format) {
    case DXGI_FORMAT_R32_TYPELESS: return {DXGI_FORMAT_D32_FLOAT, DXGI_FORMAT_R32_FLOAT};
    case DXGI_FORMAT_R16_TYPELESS: return {DXGI_FORMAT_D16_UNORM, DXGI_FORMAT_R16_UNORM};
    case DXGI_FORMAT_D32_FLOAT:
    case DXGI_FORMAT_D16_UNORM: return {format, DXGI_FORMAT_UNKNOWN};
    default: return {DXGI_FORMAT_UNKNOWN, DXGI_FORMAT_UNKNOWN};
    }
}

}  // namespace ironveil
