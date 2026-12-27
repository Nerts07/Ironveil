// What the Direct3D test programs share: errors, files and pictures. Include platform.h first.
#pragma once
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace program {

[[noreturn]] inline void Fail(const char* what, HRESULT hr) {
    printf("FAIL %s (HRESULT 0x%08x)\n", what, static_cast<unsigned>(hr));
    fflush(stdout);
    exit(1);
}
#define CHECK(expression)                                       \
    do {                                                        \
        const HRESULT check_result = (expression);              \
        if (FAILED(check_result)) Fail(#expression, check_result); \
    } while (0)

inline std::vector<unsigned char> LoadFile(const std::string& path) {
    std::vector<unsigned char> bytes;
    FILE* file = fopen(path.c_str(), "rb");
    if (!file) Fail(("cannot open " + path).c_str(), E_FAIL);
    unsigned char block[4096];
    for (size_t read; (read = fread(block, 1, sizeof block, file)) > 0;) bytes.insert(bytes.end(), block, block + read);
    fclose(file);
    return bytes;
}

// A BMP file: a 54-byte header, then rows of blue, green, red and an unused byte, from the bottom up.
inline void SaveBmp(const char* path, const unsigned char* rgba, size_t pitch, UINT width, UINT height) {
    const UINT size = width * height * 4;
    const UINT header[13] = {54 + size, 0, 54, 40, width, height, 1 | 32 << 16, 0, size, 2835, 2835, 0, 0};
    FILE* file = fopen(path, "wb");
    if (!file) Fail("cannot write the picture", E_FAIL);
    fwrite("BM", 1, 2, file);
    fwrite(header, 4, 13, file);
    std::vector<unsigned char> row(width * 4u);
    for (UINT y = height; y-- > 0;) {
        for (UINT x = 0; x < width; ++x) {
            const unsigned char* pixel = rgba + y * pitch + x * 4;
            const unsigned char swapped[4] = {pixel[2], pixel[1], pixel[0], 255};
            memcpy(&row[x * 4], swapped, 4);
        }
        fwrite(row.data(), 1, row.size(), file);
    }
    fclose(file);
}

inline D3D12_RESOURCE_BARRIER Transition(ID3D12Resource* resource, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
    D3D12_RESOURCE_BARRIER barrier = {};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = resource;
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrier.Transition.StateBefore = before;
    barrier.Transition.StateAfter = after;
    return barrier;
}

}  // namespace program
