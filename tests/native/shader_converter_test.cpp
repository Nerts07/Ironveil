// Checks ConvertShader with good, wrong and damaged shaders. Usage: shader_converter_test FOLDER_WITH_DXIL
#include "shader_checksum.h"
#include "shader_converter.h"

#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

using ironveil::ConvertShader;
using ironveil::MetalShader;
using ironveil::ShaderStage;
using Bytes = std::vector<uint8_t>;

namespace {

int failures = 0;

void Expect(bool ok, const std::string& what) {
    printf("%s %s\n", ok ? "PASS" : "FAIL", what.c_str());
    failures += !ok;
}

void ExpectError(const Bytes& bytes, ShaderStage stage, const char* reason, const char* what) {
    const MetalShader shader = ConvertShader(bytes, stage);
    const bool ok = !shader && shader.metallib.empty() && shader.error.find(reason) != std::string::npos;
    Expect(ok, std::string(what) + ": " + (shader ? "was accepted" : shader.error));
}

Bytes Load(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    Bytes bytes{std::istreambuf_iterator<char>(file), {}};
    if (bytes.empty()) { printf("FAIL cannot read %s\n", path.c_str()); exit(1); }
    return bytes;
}

// Changes the tag of one part, such as DXIL to SHEX, which is how the older format marks its code.
Bytes Rename(Bytes bytes, const char* from, const char* to) {
    for (size_t i = 32; i + 4 <= bytes.size(); ++i)
        if (!memcmp(&bytes[i], from, 4)) { memcpy(&bytes[i], to, 4); return bytes; }
    return {};
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    const std::string folder = argv[1];
    const Bytes vertex = Load(folder + "/triangle.vertex.dxil"), pixel = Load(folder + "/triangle.pixel.dxil");

    const MetalShader good_vertex = ConvertShader(vertex, ShaderStage::kVertex);
    const MetalShader good_pixel = ConvertShader(pixel, ShaderStage::kPixel);
    Expect(good_vertex && good_vertex.entry_point == "vertex_main", "converts the vertex shader " + good_vertex.error);
    Expect(good_pixel && good_pixel.entry_point == "pixel_main", "converts the pixel shader " + good_pixel.error);
    const auto is_metallib = [](const MetalShader& s) { return s.metallib.size() > 4 && !memcmp(s.metallib.data(), "MTLB", 4); };
    Expect(is_metallib(good_vertex) && is_metallib(good_pixel), "both results are Metal libraries");

    ExpectError({}, ShaderStage::kVertex, "not a compiled Direct3D shader", "nothing");
    ExpectError(Bytes(4096, 0x41), ShaderStage::kVertex, "not a compiled Direct3D shader", "other data");
    ExpectError(pixel, ShaderStage::kVertex, "not a vertex shader", "a pixel shader as vertex shader");
    ExpectError(vertex, ShaderStage::kPixel, "not a pixel shader", "a vertex shader as pixel shader");
    ExpectError(Rename(vertex, "DXIL", "SHEX"), ShaderStage::kVertex, "DXBC", "an older DXBC shader");
    ExpectError(Bytes(vertex.begin(), vertex.end() - 40), ShaderStage::kVertex, "damaged", "a shader that is cut short");

    // Without the checksum, Apple's converter crashed on about one in seventeen of these.
    size_t refused = 0;
    for (size_t i = 0; i < vertex.size(); ++i) {
        Bytes bad = vertex;
        bad[i] ^= 0x55;
        refused += !ConvertShader(bad, ShaderStage::kVertex);
    }
    Expect(refused == vertex.size(), "refuses damage to any byte, " + std::to_string(refused) + " of " + std::to_string(vertex.size()));

    // The end of the checksum depends on the size, so try shaders of every length against a checksum that cannot match.
    for (size_t size = 0; size < 200; ++size)
        if (ironveil::ShaderChecksumMatches(Bytes(size, 0))) Expect(false, "accepts an empty checksum");

    // Games compile shaders on many threads. Every thread must get the same bytes as before.
    std::vector<std::thread> threads;
    std::vector<int> same(8, 0);
    for (size_t t = 0; t < same.size(); ++t)
        threads.emplace_back([&, t] {
            for (int i = 0; i < 10; ++i) {
                same[t] += ConvertShader(vertex, ShaderStage::kVertex).metallib == good_vertex.metallib;
                same[t] += ConvertShader(pixel, ShaderStage::kPixel).metallib == good_pixel.metallib;
            }
        });
    for (auto& thread : threads) thread.join();
    int total = 0;
    for (const int count : same) total += count;
    Expect(total == 160, "8 threads get the same result every time, " + std::to_string(total) + " of 160");

    printf(failures ? "FAILED %d\n" : "DONE, %d failures\n", failures);
    return failures ? 1 : 0;
}
