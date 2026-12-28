// Compares two pictures that capture.cpp has saved. Usage: compare_pictures A.raw B.raw [column of pixels to leave out]
// Prints one line and ends with 0 when they are the same, apart from rounding. Used by scripts/run-samples.sh.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

struct Picture {
    unsigned width = 0, height = 0, format = 0, row = 0;
    std::vector<uint8_t> pixels;
};

bool Load(const char* path, Picture& picture) {
    std::ifstream file(path, std::ios::binary);
    std::string line;
    if (!std::getline(file, line) || sscanf(line.c_str(), "PICTURE %u %u %u %u", &picture.width, &picture.height, &picture.format, &picture.row) != 4) return false;
    picture.pixels.assign(std::istreambuf_iterator<char>(file), {});
    return picture.pixels.size() == size_t{picture.row} * picture.height;
}

// Red, green and blue, where 255 is the brightest that an ordinary display shows.
void Decode(const Picture& p, size_t x, size_t y, float (&color)[3]) {
    const uint8_t* at = p.pixels.data() + y * p.row;
    if (p.format == 10) {  // four 16-bit floats
        _Float16 half[4];
        memcpy(half, at + x * 8, 8);
        for (int i = 0; i < 3; ++i) color[i] = static_cast<float>(half[i]) * 255;
    } else if (p.format == 24) {  // 10 bits each
        uint32_t word;
        memcpy(&word, at + x * 4, 4);
        for (int i = 0; i < 3; ++i) color[i] = static_cast<float>(word >> i * 10 & 1023) * 255 / 1023;
    } else {
        for (int i = 0; i < 3; ++i) color[i] = at[x * 4 + static_cast<size_t>(i)];
    }
}

int main(int argc, char** argv) {
    Picture a, b;
    if (argc < 3 || argc > 4 || !Load(argv[1], a) || !Load(argv[2], b)) {
        puts("a picture is missing");
        return 1;
    }
    if (a.width != b.width || a.height != b.height || a.format != b.format || (a.format != 28 && a.format != 24 && a.format != 10)) {
        printf("%ux%u format %u is not %ux%u format %u\n", a.width, a.height, a.format, b.width, b.height, b.format);
        return 1;
    }
    const size_t skip = argc == 4 ? strtoul(argv[3], nullptr, 10) : SIZE_MAX;
    size_t rounding = 0, wrong = 0;
    float largest = 0;
    for (size_t y = 0; y < a.height; ++y)
        for (size_t x = 0; x < a.width; ++x) {
            if (x == skip) continue;
            float ca[3], cb[3], difference = 0;
            Decode(a, x, y, ca);
            Decode(b, x, y, cb);
            for (int i = 0; i < 3; ++i) difference = std::max(difference, std::isfinite(ca[i]) && std::isfinite(cb[i]) ? std::abs(ca[i] - cb[i]) : 1000);
            rounding += difference > 0 && difference <= 2;
            wrong += difference > 2;
            largest = std::max(largest, difference);
        }
    const double all = static_cast<double>(a.width) * a.height;
    if (!wrong && !rounding) puts("equal");
    else printf("%.3f%% rounded differently, %zu pixels (%.3f%%) wrong, by up to %.0f\n", 100 * static_cast<double>(rounding) / all, wrong, 100 * static_cast<double>(wrong) / all, largest);
    return static_cast<double>(wrong) > all / 10000;  // one in ten thousand, for edges that round to the other side
}
