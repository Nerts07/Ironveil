// Converts one file and gives the result its checksum. Usage: dxbc2dxil in.dxbc out.dxil    Prints how long it took. The status is 0 when it worked.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <vector>

#include "dxilconv.h"
#include "shader_checksum.h"

int main(int argc, char** argv) {
    if (argc != 3) return 2;
    std::ifstream in(argv[1], std::ios::binary);
    const std::vector<char> dxbc{std::istreambuf_iterator<char>(in), {}};
    void* dxil = nullptr;
    size_t size = 0;
    char message[512];
    const auto start = std::chrono::steady_clock::now();
    const int status = dxilconv_convert(dxbc.data(), dxbc.size(), &dxil, &size, message, sizeof message);
    const std::chrono::duration<double, std::milli> took = std::chrono::steady_clock::now() - start;
    if (status) {
        printf("FAILED %s\n", message);
        return 1;
    }
    // Microsoft's converter leaves the checksum empty, which means "not checked", and both Windows and we refuse that.
    const auto checksum = ironveil::ComputeShaderChecksum({static_cast<const uint8_t*>(dxil), size});
    std::copy(checksum.begin(), checksum.end(), static_cast<char*>(dxil) + 4);
    std::ofstream(argv[2], std::ios::binary).write(static_cast<char*>(dxil), static_cast<std::streamsize>(size));
    printf("%.1f ms, %zu to %zu bytes\n", took.count(), dxbc.size(), size);
    dxilconv_free(dxil);
    return 0;
}
