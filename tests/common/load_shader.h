// Reads a compiled test shader. With IRONVEIL_TEST_DXBC set, it takes the one in the older format DXBC, which lies in the folder
// "dxbc" beside it, so that every test can run with both formats. A few shaders have no such version, see scripts/compile-dxbc.sh.
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

inline std::vector<uint8_t> LoadShader(const std::string& folder, const std::string& name) {
    const auto read = [](const std::string& path) {
        std::ifstream file(path, std::ios::binary);
        return std::vector<uint8_t>{std::istreambuf_iterator<char>(file), {}};
    };
    if (getenv("IRONVEIL_TEST_DXBC") && name.ends_with(".dxil")) {
        static int used = 0;
        const auto older = read(folder + "/dxbc/" + name.substr(0, name.size() - 5) + ".dxbc");
        if (!older.empty()) {
            if (!used++) printf("uses DXBC shaders\n");
            return older;
        }
    }
    return read(folder + "/" + name);
}
