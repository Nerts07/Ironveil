// Draws Ironveil's icon: a knight whose face is a veil of iron, with fire behind it. Usage: icon <pixels> <picture.pam>
//
// iron.h says how the metal is made. Shape() makes the form and Shade() the colours. The coordinates go from -1 to 1 inside of the
// rounded square, with y upwards. scripts/build-icon.sh makes app/Icon.icns with it.
#include "iron.h"

namespace {

// ---- Form ----

constexpr float kWidest = 0.18f, kHalfWidth = 0.665f, kDome = 0.70f;

// Half the width of the helmet. The veil gets wider at the bottom.
float HalfWidth(float y) {
    if (y > kWidest) {
        const float up = (y - kWidest) / kDome;
        return up >= 1 ? 0 : kHalfWidth * std::pow(Clamp(1 - std::pow(Clamp(up), 1.9f)), 0.60f);
    }
    return kHalfWidth - 0.030f * Step(kWidest, -0.30f, y) + 0.13f * Step(-0.25f, -1.15f, y);
}

// The lower edge of the cap, a wide V.
float Brow(float side) { return 0.155f + 0.235f * side + 0.10f * side * side - 0.045f * Bell(side, 0.07f); }

// Below 0 inside of the eyes.
float Eye(float x, float y) {
    const float side = std::fabs(x), middle = 0.075f + 0.27f * side + 0.06f * side * side, half = 0.052f * Step(0.50f, 0.10f, side) + 0.006f;
    return std::max({std::fabs(y - middle) - half, side - 0.50f, 0.055f - side + 0.25f * (y - middle)});
}

struct Place { float height, inside; };

Place Shape(float x, float y) {
    const float width = HalfWidth(y), side = std::fabs(x);
    if (width <= side) return {-0.25f, 0};
    float height = 0.72f * std::pow(width / kHalfWidth, 0.9f) * std::sqrt(1 - side * side / (width * width));
    if (const float above = y - Brow(side); above > 0) {
        height += 0.070f * Step(0, 0.030f, above);                                 // the cap stands out over the veil
        height += 0.050f * Clamp(1 - side / 0.055f) * Step(0, 0.06f, above);       // crest
        height -= 0.018f * Bell(above - 0.085f, 0.010f);                           // groove along the edge
    } else {
        // Half tubes side by side, as cloth hangs in pleats. They get narrower towards the sides, as around a head.
        const float number = std::asin(x / width * 0.985f) / 1.5708f * 4.5f + 0.10f * std::sin(y * 4.2f) * (x / width);
        const float across = number - std::round(number);
        const float tube = Mix(std::sqrt(1 - 4 * across * across * 0.86f), 0.52f, 0.55f * Bell(0.5f - std::fabs(across), 0.045f));
        height += Step(0.12f + 0.05f * side, 0.34f + 0.05f * side, -above) * (0.105f * tube - 0.07f) * (1 - 0.25f * side);
        height -= 0.10f * Step(0.05f, 0, -above);
        height -= 0.25f * Step(0, 0.02f, -Eye(x, y));
    }
    return {height, Step(0, 0.006f, width - side)};
}

// ---- Light ----

struct Color { Vec seen, glow; };

// `open` is how much light reaches the place, and `shadow` how close the helmet is to a place beside it.
Color Shade(float x, float y, Vec facing, float inside, float open, float shadow) {
    const float side = std::fabs(x), eye = Eye(x, y);
    const float away = std::sqrt(x * x * 1.15f + (y - 0.20f) * (y - 0.20f) * 0.85f);
    Vec back = Mix(Vec{0.003f, 0.003f, 0.006f}, Vec{0.012f, 0.013f, 0.022f}, Step(-1, 1, y));
    back = back + Vec{1.5f, 0.20f, 0.012f} * (0.95f * Bell(away, 0.56f)) + Vec{1.6f, 0.75f, 0.12f} * (0.62f * Bell(away - 0.10f, 0.50f) * Bell(away, 0.62f));
    back = back * (1 - 0.6f * shadow * (1 - inside));

    const float veil = Step(0.02f, -0.02f, y - Brow(side));
    Vec iron = Mirror(facing, {x < 0 ? 0.25f : -0.25f, 1, 0.25f}, 2 * Bell(std::max(eye, 0.0f), 0.15f) * veil) * Vec{0.36f, 0.39f, 0.48f};
    iron = iron * (open * Mix(1, 0.22f, Step(-0.20f, -1.0f, y)));
    // The light from behind on the outline.
    iron = iron + Vec{1.6f, 0.42f, 0.05f} * (std::pow(Clamp(1 - facing.z), 2.2f) * 0.55f * Step(0.9f, -0.3f, y) * Step(0.25f, 0.6f, side));

    const Vec fire = Fire(1.25f * Step(0.010f, -0.032f, eye));
    const float hole = Step(0.004f, -0.004f, eye);
    return {Mix(back, Mix(iron, fire, hole), inside), fire * (hole * inside)};
}

}  // namespace

int main(int count, char** words) {
    if (count != 3) return 2;
    constexpr int kFine = 3;  // each pixel is the middle of 3 times 3
    constexpr float kSquare = 824.0f / 1024;  // Apple's size for the rounded square
    const int pixels = atoi(words[1]), size = pixels * kFine;
    const auto place = [&](int i) { return ((i + 0.5f) / size * 2 - 1) / kSquare; };
    const float step = 2.0f / size / kSquare;

    Picture form(size * size), picture(size * size), glow(size * size);
    ForLines(size, [&](int y) {
        for (int x = 0; x < size; ++x) {
            const Place here = Shape(place(x), -place(y));
            form[y * size + x] = {here.height, here.inside, 0};
        }
    });
    // Smoothed a little against jagged creases. The larger blurs tell which places lie deep, where little light comes in.
    Picture smooth = form, near = form, far = form;
    Blur(smooth, size, size * 0.0011f);
    Blur(near, size, size * 0.012f);
    Blur(far, size, size * 0.035f);
    ForLines(size, [&](int y) {
        for (int x = 0; x < size; ++x) {
            const int i = y * size + x;
            const auto height = [&](int dx, int dy) { return smooth[std::clamp(y + dy, 0, size - 1) * size + std::clamp(x + dx, 0, size - 1)].x; };
            const Vec facing = Unit({-(height(1, 0) - height(-1, 0)) / (2 * step), (height(0, 1) - height(0, -1)) / (2 * step), 1});
            const float deep = 5 * std::max(near[i].x - form[i].x, 0.0f) + 3 * std::max(far[i].x - form[i].x, 0.0f);
            const Color color = Shade(place(x), -place(y), facing, form[i].y, Clamp(1 - deep, 0.05f), far[i].y);
            picture[i] = color.seen;
            glow[i] = color.glow;
        }
    });
    Picture wide = glow;
    Blur(glow, size, size * 0.010f);
    Blur(wide, size, size * 0.045f);

    FILE* const file = fopen(words[2], "wb");
    if (!file) return 1;
    fprintf(file, "P7\nWIDTH %d\nHEIGHT %d\nDEPTH 4\nMAXVAL 255\nTUPLTYPE RGB_ALPHA\nENDHDR\n", pixels, pixels);
    for (int y = 0; y < size; y += kFine)
        for (int x = 0; x < size; x += kFine) {
            Vec sum{};
            float cover = 0;
            for (int k = 0; k < kFine * kFine; ++k) {
                const int fx = x + k % kFine, fy = y + k / kFine, i = fy * size + fx;
                // Apple's corners begin more softly than a circle.
                constexpr float kCorner = 0.47f, kSoft = 2.35f;
                const float cx = std::max(std::fabs(place(fx)) - 1 + kCorner, 0.0f), cy = std::max(std::fabs(place(fy)) - 1 + kCorner, 0.0f);
                const float edge = std::pow(std::pow(cx, kSoft) + std::pow(cy, kSoft), 1 / kSoft) - kCorner, inside = Clamp(0.5f - edge / step);
                Vec color = picture[i] + glow[i] * 0.55f + wide[i] * 0.75f;
                color = color + Vec{0.55f, 0.6f, 0.72f} * (Bell(edge + 0.006f, 0.007f) * 0.55f * Step(-0.2f, 1, -place(fy)));  // light on the upper edge
                sum = sum + Vec{Film(color.x), Film(color.y), Film(color.z)} * inside;
                cover += inside;
            }
            if (cover > 0) sum = sum * (1 / cover);
            const auto byte = [](float v) { return static_cast<unsigned char>(std::lround(255 * std::pow(Clamp(v), 1 / 2.2f))); };
            const unsigned char pixel[] = {byte(sum.x), byte(sum.y), byte(sum.z), static_cast<unsigned char>(std::lround(255 * cover / (kFine * kFine)))};
            fwrite(pixel, sizeof pixel, 1, file);
        }
    return fclose(file) ? 1 : 0;
}
