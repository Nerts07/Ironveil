// Checks ConvertShader with good, wrong and damaged shaders. Usage: shader_converter_test FOLDER_WITH_DXIL
#include "shader_checksum.h"
#include "shader_converter.h"

#include <algorithm>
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
[[maybe_unused]] Bytes Rename(Bytes bytes, const char* from, const char* to) {
    for (size_t i = 32; i + 4 <= bytes.size(); ++i)
        if (!memcmp(&bytes[i], from, 4)) { memcpy(&bytes[i], to, 4); return bytes; }
    return {};
}

[[maybe_unused]] Bytes WithChecksum(Bytes bytes) {
    const auto checksum = ironveil::ComputeShaderChecksum(bytes);
    memcpy(&bytes[4], checksum.data(), checksum.size());
    return bytes;
}
size_t RefusedWhenDamaged(const Bytes& shader, ShaderStage stage) {
    size_t refused = 0;
    for (size_t i = 0; i < shader.size(); ++i) {
        Bytes bad = shader;
        bad[i] ^= 0x55;
        refused += !ConvertShader(bad, stage);
    }
    return refused;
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
    ExpectError(Bytes(vertex.begin(), vertex.end() - 40), ShaderStage::kVertex, "damaged", "a shader that is cut short");

    // Without the checksum, Apple's converter crashed on about one in seventeen of these.
    const size_t refused = RefusedWhenDamaged(vertex, ShaderStage::kVertex);
    Expect(refused == vertex.size(), "refuses damage to any byte, " + std::to_string(refused) + " of " + std::to_string(vertex.size()));

    // The end of the checksum depends on the size, so try shaders of every length against a checksum that cannot match.
    for (size_t size = 0; size < 200; ++size)
        if (ironveil::ShaderChecksumMatches(Bytes(size, 0))) Expect(false, "accepts an empty checksum");

    // The older format, which goes through Microsoft's converter first.
    const Bytes old_vertex = Load(folder + "/dxbc/triangle.vertex.dxbc"), old_pixel = Load(folder + "/dxbc/triangle.pixel.dxbc");
    const MetalShader made_vertex = ConvertShader(old_vertex, ShaderStage::kVertex), made_pixel = ConvertShader(old_pixel, ShaderStage::kPixel);
#ifdef IRONVEIL_HAS_DXILCONV
    Expect(made_vertex && made_pixel && is_metallib(made_vertex) && is_metallib(made_pixel), "converts older DXBC shaders " + made_vertex.error + made_pixel.error);
    // The engine finds the vertex buffers for a shader by these names.
    const auto names = [&](const char* file) {
        std::string all;
        for (const auto& input : ConvertShader(Load(folder + file), ShaderStage::kVertex, Load(folder + "/cube.root_1_0.dxil")).inputs) all += input.name + " ";
        return all;
    };
    Expect(names("/dxbc/cube.vertex.dxbc") == names("/cube.vertex.dxil") && !names("/cube.vertex.dxil").empty(), "a DXBC vertex shader has the same inputs as its newer version: " + names("/dxbc/cube.vertex.dxbc"));
    for (const char* file : {"/compute.deep_ps.dxil", "/compute.farther_ps.dxil", "/compute.nearer_ps.dxil", "/dxbc/compute.deep_ps.dxbc"}) Expect(ironveil::WritesDepth(Load(folder + file)), std::string("sees that a shader writes depth: ") + file);
    for (const char* file : {"/compute.packed_ps.dxil", "/dxbc/compute.packed_ps.dxbc"}) Expect(!ironveil::WritesDepth(Load(folder + file)), std::string("and that another one does not: ") + file);
    // The code of a newer shader, called an older one and with a correct checksum. Only the converter itself can notice that.
    ExpectError(WithChecksum(Rename(vertex, "DXIL", "SHEX")), ShaderStage::kVertex, "could not be converted to DXIL", "a DXBC shader without sense");
#else
    ExpectError(old_vertex, ShaderStage::kVertex, "built without", "an older DXBC shader");
#endif
    ExpectError(old_pixel, ShaderStage::kVertex, "not a vertex shader", "a DXBC pixel shader as vertex shader");
    ExpectError(Bytes(old_vertex.begin(), old_vertex.end() - 40), ShaderStage::kVertex, "damaged", "a DXBC shader that is cut short");
    const size_t old_refused = RefusedWhenDamaged(old_vertex, ShaderStage::kVertex);
    Expect(old_refused == old_vertex.size(), "refuses damage to any byte of DXBC, " + std::to_string(old_refused) + " of " + std::to_string(old_vertex.size()));

    // Games compile shaders on many threads. Every thread must get the same bytes as before.
    std::vector<std::thread> threads;
    std::vector<int> same(8, 0);
    for (size_t t = 0; t < same.size(); ++t)
        threads.emplace_back([&, t] {
            for (int i = 0; i < 10; ++i) {
                same[t] += ConvertShader(vertex, ShaderStage::kVertex).metallib == good_vertex.metallib;
                same[t] += ConvertShader(pixel, ShaderStage::kPixel).metallib == good_pixel.metallib;
                same[t] += ConvertShader(old_vertex, ShaderStage::kVertex).metallib == made_vertex.metallib;
                same[t] += ConvertShader(old_pixel, ShaderStage::kPixel).metallib == made_pixel.metallib;
            }
        });
    for (auto& thread : threads) thread.join();
    int total = 0;
    for (const int count : same) total += count;
    Expect(total == 320, "8 threads get the same result every time, " + std::to_string(total) + " of 320");

    printf(failures ? "FAILED %d\n" : "DONE, %d failures\n", failures);
    return failures ? 1 : 0;
}
