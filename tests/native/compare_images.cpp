// Compares a picture with a reference. Usage: compare_images REFERENCE OTHER
// Exits with 0 when no colour of any pixel differs by more than 2 of 255.
#include <CoreGraphics/CoreGraphics.h>
#include <ImageIO/ImageIO.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

struct Picture {
    size_t width = 0, height = 0;
    std::vector<unsigned char> rgba;
};

static Picture Load(const char* path) {
    CFURLRef url = CFURLCreateFromFileSystemRepresentation(nullptr, reinterpret_cast<const UInt8*>(path), static_cast<CFIndex>(strlen(path)), false);
    CGImageSourceRef source = CGImageSourceCreateWithURL(url, nullptr);
    CGImageRef image = source ? CGImageSourceCreateImageAtIndex(source, 0, nullptr) : nullptr;
    if (!image) { printf("FAIL cannot read %s\n", path); exit(1); }
    Picture picture{CGImageGetWidth(image), CGImageGetHeight(image), {}};
    picture.rgba.resize(picture.width * picture.height * 4);
    // Drawn in the picture's own colours, so that no colour profile changes the numbers.
    CGContextRef context = CGBitmapContextCreate(picture.rgba.data(), picture.width, picture.height, 8, picture.width * 4, CGImageGetColorSpace(image),
                                                 static_cast<CGBitmapInfo>(kCGImageAlphaNoneSkipLast) | kCGBitmapByteOrder32Big);
    CGContextSetBlendMode(context, kCGBlendModeCopy);
    CGContextDrawImage(context, CGRectMake(0, 0, static_cast<CGFloat>(picture.width), static_cast<CGFloat>(picture.height)), image);
    CGContextRelease(context);
    CGImageRelease(image);
    CFRelease(source);
    CFRelease(url);
    return picture;
}

int main(int argc, char** argv) {
    if (argc != 3) return 2;
    const Picture reference = Load(argv[1]), other = Load(argv[2]);
    if (reference.width != other.width || reference.height != other.height) {
        printf("FAIL the sizes differ: %zux%zu and %zux%zu\n", reference.width, reference.height, other.width, other.height);
        return 1;
    }
    size_t wrong = 0;
    int largest = 0;
    for (size_t i = 0; i < reference.rgba.size(); i += 4) {
        int difference = 0;
        for (size_t channel = 0; channel < 3; ++channel) difference = std::max(difference, std::abs(reference.rgba[i + channel] - other.rgba[i + channel]));
        largest = std::max(largest, difference);
        wrong += difference > 2;
    }
    printf("%s reference %zux%zu: %zu pixels differ, largest difference %d of 255\n", wrong ? "FAIL" : "PASS", reference.width, reference.height, wrong, largest);
    return wrong ? 1 : 0;
}
