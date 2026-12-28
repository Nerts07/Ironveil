// Checks a picture of a whole window, saved with IRONVEIL_SNAPSHOT.
// Usage: check_snapshot FILE.png              does it show the orange triangle on blue?
//        check_snapshot FILE.png --light      the same, when the program gave its colours as amounts of light
//        check_snapshot FILE.png REFERENCE    does it show the cube scene? The cube turns, so only the rest is compared
// The picture has a title bar and the colours of the display, so this converts them back to sRGB and compares a few
// places or averages instead of every pixel.
#include <CoreGraphics/CoreGraphics.h>
#include <ImageIO/ImageIO.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "../common/expected_triangle.h"

struct Picture {
    size_t width = 0, height = 0;
    std::vector<unsigned char> rgba;
};

static Picture Load(const char* path) {
    CFURLRef url = CFURLCreateFromFileSystemRepresentation(nullptr, reinterpret_cast<const UInt8*>(path), static_cast<CFIndex>(strlen(path)), false);
    CGImageSourceRef source = CGImageSourceCreateWithURL(url, nullptr);
    CGImageRef image = source ? CGImageSourceCreateImageAtIndex(source, 0, nullptr) : nullptr;
    if (!image) { printf("FAIL cannot read %s\n", path); exit(1); }
    Picture picture = {CGImageGetWidth(image), CGImageGetHeight(image), {}};
    picture.rgba.resize(picture.width * picture.height * 4);
    CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef context = CGBitmapContextCreate(picture.rgba.data(), picture.width, picture.height, 8, picture.width * 4, space,
                                                 static_cast<CGBitmapInfo>(kCGImageAlphaNoneSkipLast) | kCGBitmapByteOrder32Big);
    CGContextDrawImage(context, CGRectMake(0, 0, static_cast<CGFloat>(picture.width), static_cast<CGFloat>(picture.height)), image);
    return picture;
}

static int CheckTriangle(const Picture& window, bool light) {
    const auto wanted = [&](int color) {  // the definition of sRGB
        const double c = color / 255.0;
        return !light ? color : static_cast<int>(std::lround(255 * (c <= 0.0031308 ? c * 12.92 : 1.055 * std::pow(c, 1 / 2.4) - 0.055)));
    };
    // As parts of the window. The title bar takes about 5% at the top, so stay away from the triangle's edges.
    const struct { const char* name; double x, y; const int* color; } places[] = {
        {"middle", 0.5, 0.6, expected::kTriangle},       {"above the bottom edge", 0.3, 0.85, expected::kTriangle},
        {"top left", 0.1, 0.15, expected::kClear},       {"right of the tip", 0.75, 0.3, expected::kClear},
        {"bottom", 0.5, 0.96, expected::kClear},
    };
    int wrong = 0;
    for (const auto& place : places) {
        const unsigned char* p = &window.rgba[(static_cast<size_t>(place.y * static_cast<double>(window.height)) * window.width +
                                               static_cast<size_t>(place.x * static_cast<double>(window.width))) * 4];
        bool ok = true;
        for (int i = 0; i < 3; ++i) ok &= std::abs(p[i] - wanted(place.color[i])) <= 12;
        if (!ok) printf("wrong colour at the %s: got %d,%d,%d expected %d,%d,%d\n", place.name, p[0], p[1], p[2], wanted(place.color[0]), wanted(place.color[1]), wanted(place.color[2]));
        wrong += !ok;
    }
    return wrong;
}

// The average colour of a part. All numbers are parts of the picture's width, also the heights.
static void Average(const Picture& picture, double top, double x, double y, double size, double (&color)[3]) {
    const double scale = static_cast<double>(picture.width);
    const auto left = static_cast<size_t>(x * scale), right = static_cast<size_t>((x + size) * scale);
    const auto first = static_cast<size_t>(top + y * scale), last = std::min(static_cast<size_t>(top + (y + size) * scale), picture.height);
    double sum[3] = {};
    size_t count = 0;
    for (size_t row = first; row < last; ++row)
        for (size_t column = left; column < right; ++column, ++count)
            for (size_t c = 0; c < 3; ++c) sum[c] += picture.rgba[(row * picture.width + column) * 4 + c];
    for (size_t c = 0; c < 3; ++c) color[c] = sum[c] / static_cast<double>(std::max(count, size_t{1}));
}

static int CheckScene(const Picture& window, const Picture& reference) {
    constexpr double kBlock = 1.0 / 32;
    const double shape = static_cast<double>(reference.height) / static_cast<double>(reference.width);
    const double title = static_cast<double>(window.height) - shape * static_cast<double>(window.width);  // the title bar is on top
    int wrong = 0, compared = 0;
    for (int y = 0; (y + 1) * kBlock <= shape; ++y)
        for (int x = 0; x < 32; ++x) {
            if (x >= 9 && x < 23 && y >= 4 && y < 17) continue;  // the cube
            if ((x == 0 || x == 31) && (y + 2) * kBlock > shape) continue;  // the round corners of the window
            double a[3], b[3];
            Average(window, title, x * kBlock, y * kBlock, kBlock, a);
            Average(reference, 0, x * kBlock, y * kBlock, kBlock, b);
            bool ok = true;
            for (int c = 0; c < 3; ++c) ok &= std::abs(a[c] - b[c]) <= 14;
            if (!ok && ++wrong <= 5) printf("wrong colour in block %d,%d: got %.0f,%.0f,%.0f expected %.0f,%.0f,%.0f\n", x, y, a[0], a[1], a[2], b[0], b[1], b[2]);
            ++compared;
        }
    printf("%d blocks compared, %d wrong\n", compared, wrong);
    return wrong;
}

int main(int argc, char** argv) {
    if (argc != 2 && argc != 3) return 2;
    const Picture window = Load(argv[1]);
    const bool light = argc == 3 && !strcmp(argv[2], "--light");
    const int wrong = argc == 3 && !light ? CheckScene(window, Load(argv[2])) : CheckTriangle(window, light);
    printf("%s the window on the screen, %zux%zu\n", wrong ? "FAIL" : "PASS", window.width, window.height);
    return wrong ? 1 : 0;
}
