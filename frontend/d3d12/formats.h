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
    UINT size;  // bytes for each pixel or value
    UINT uses;
    bool Can(FormatUse use) const { return (uses & use) != 0; }
};

inline Format FormatOf(DXGI_FORMAT format) {
    switch (format) {
    case DXGI_FORMAT_R32G32B32A32_FLOAT: return {16, kTexture | kWrite | kValues | kVertex};
    case DXGI_FORMAT_R32G32B32_FLOAT: return {12, kVertex};
    case DXGI_FORMAT_R32G32_FLOAT: return {8, kVertex};
    case DXGI_FORMAT_R16G16B16A16_FLOAT: return {8, kTexture | kWrite | kValues};
    case DXGI_FORMAT_R8G8B8A8_UNORM: return {4, kTexture | kWrite | kTarget | kValues | kVertex};
    case DXGI_FORMAT_R32_FLOAT:
    case DXGI_FORMAT_R32_UINT:
    case DXGI_FORMAT_R32_SINT: return {4, kTexture | kWrite | kValues};
    case DXGI_FORMAT_D32_FLOAT: return {4, kDepth};
    default: return {0, 0};
    }
}

}  // namespace ironveil
