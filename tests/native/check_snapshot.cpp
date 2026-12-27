// Checks a picture of a whole window, saved with IRONVEIL_SNAPSHOT: does it show the orange triangle on blue?
// Usage: check_snapshot FILE.png
// The picture has a title bar and the colours of the display, so this converts them back to sRGB and looks at a few
// places instead of every pixel.
#include <CoreGraphics/CoreGraphics.h>
#include <ImageIO/ImageIO.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "../common/expected_triangle.h"

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    CFURLRef url = CFURLCreateFromFileSystemRepresentation(nullptr, reinterpret_cast<const UInt8*>(argv[1]), static_cast<CFIndex>(strlen(argv[1])), false);
    CGImageSourceRef source = CGImageSourceCreateWithURL(url, nullptr);
    CGImageRef image = source ? CGImageSourceCreateImageAtIndex(source, 0, nullptr) : nullptr;
    if (!image) { printf("FAIL cannot read %s\n", argv[1]); return 1; }
    const size_t width = CGImageGetWidth(image), height = CGImageGetHeight(image);
    std::vector<unsigned char> pixels(width * height * 4);
    CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef context = CGBitmapContextCreate(pixels.data(), width, height, 8, width * 4, space, static_cast<CGBitmapInfo>(kCGImageAlphaNoneSkipLast) | kCGBitmapByteOrder32Big);
    CGContextDrawImage(context, CGRectMake(0, 0, static_cast<CGFloat>(width), static_cast<CGFloat>(height)), image);

    // As parts of the window. The title bar takes about 5% at the top, so stay away from the triangle's edges.
    const struct { const char* name; double x, y; const int* color; } places[] = {
        {"middle", 0.5, 0.6, expected::kTriangle},       {"above the bottom edge", 0.3, 0.85, expected::kTriangle},
        {"top left", 0.1, 0.15, expected::kClear},       {"right of the tip", 0.75, 0.3, expected::kClear},
        {"bottom", 0.5, 0.96, expected::kClear},
    };
    int wrong = 0;
    for (const auto& place : places) {
        const unsigned char* p = &pixels[(static_cast<size_t>(place.y * static_cast<double>(height)) * width + static_cast<size_t>(place.x * static_cast<double>(width))) * 4];
        bool ok = true;
        for (int i = 0; i < 3; ++i) ok &= std::abs(p[i] - place.color[i]) <= 12;
        if (!ok) printf("wrong colour at the %s: got %d,%d,%d expected %d,%d,%d\n", place.name, p[0], p[1], p[2], place.color[0], place.color[1], place.color[2]);
        wrong += !ok;
    }
    printf("%s the window on the screen, %zux%zu\n", wrong ? "FAIL" : "PASS", width, height);
    return wrong ? 1 : 0;
}
