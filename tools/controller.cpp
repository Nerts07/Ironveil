// Draws the controller of the controller page, in the iron of the icon. Usage: controller pad|stick <width> <picture.pam>
// scripts/build-controller.sh makes the pictures in app/ with it. PadView.swift knows where each button is, in the same coordinates:
// x from -1.12 to 1.12, y upwards from -0.80 to 0.78.
#include "iron.h"

namespace {

constexpr float kLeft = -1.12f, kRight = 1.12f, kBottom = -0.80f, kTop = 0.78f;

struct Point { float x, y; };
float Away(float x, float y, Point p) { return std::hypot(x - p.x, y - p.y); }

// Distances to the edge of a form, below 0 inside.
float Box(float x, float y, Point middle, Point half, float round) {
    const float dx = std::fabs(x - middle.x) - half.x + round, dy = std::fabs(y - middle.y) - half.y + round;
    return std::hypot(std::max(dx, 0.0f), std::max(dy, 0.0f)) + std::min(std::max(dx, dy), 0.0f) - round;
}
// Round at both ends, and narrower at one of them.
float Limb(float x, float y, Point a, Point b, float from, float to) {
    const float bx = b.x - a.x, by = b.y - a.y, length = std::hypot(bx, by);
    const float along = ((x - a.x) * bx + (y - a.y) * by) / length, beside = std::fabs((x - a.x) * by - (y - a.y) * bx) / length;
    const float narrow = (from - to) / length, straight = std::sqrt(1 - narrow * narrow), where = along * straight - beside * narrow;
    if (where < 0) return std::hypot(beside, along) - from;
    if (where > straight * length) return std::hypot(beside, along - length) - to;
    return beside * straight + along * narrow - from;
}
// Two forms that melt into each other.
float Melt(float a, float b, float soft) {
    const float t = Clamp(0.5f + 0.5f * (b - a) / soft);
    return Mix(b, a, t) - soft * t * (1 - t);
}
// How high a rounded edge is at this distance inside.
float Round(float inside, float width) { const float t = Clamp(inside / width); return std::sqrt(1 - (1 - t) * (1 - t)); }

float Body(float x, float y) {
    const float side = std::fabs(x), core = Box(side, y, {0, 0.085f}, {0.74f, 0.385f}, 0.32f), grip = Limb(side, y, {0.60f, 0.07f}, {0.800f, -0.555f}, 0.355f, 0.165f);
    return Melt(core, grip, 0.26f);
}

constexpr Point kLeftStick{-0.555f, 0.215f}, kRightStick{0.285f, -0.090f}, kCross{-0.285f, -0.090f}, kFace{0.555f, 0.215f};

struct Place { float height, inside; };

Place Pad(float x, float y) {
    const float side = std::fabs(x), body = Body(x, y);
    // Triggers and shoulder buttons look out behind the body.
    float height = -0.4f, outline = body;
    const float trigger = Limb(side, y, {0.500f, 0.545f}, {0.665f, 0.505f}, 0.115f, 0.115f), shoulder = Limb(side, y, {0.365f, 0.455f}, {0.760f, 0.360f}, 0.080f, 0.085f);
    if (trigger < 0) height = -0.10f + 0.10f * Round(-trigger, 0.12f);
    if (shoulder < 0) height = 0.02f + 0.07f * Round(-shoulder, 0.07f);
    outline = std::min({body, trigger, shoulder});
    if (body < 0) {
        height = 0.10f + 0.25f * Round(-body, 0.24f) + 0.03f * Round(-body, 0.03f);
        // The pleats of the veil on the grips.
        const float grip = Step(-0.16f, -0.40f, y) * Step(0.03f, 0.10f, -body);
        const float pleat = (side * 0.96f + y * 0.28f) / 0.046f, across = pleat - std::round(pleat);
        height += grip * 0.016f * (std::sqrt(1 - 4 * across * across * 0.85f) - 0.6f);
        // Wells for the sticks, and a plate for the cross.
        for (const Point p : {kLeftStick, kRightStick}) {
            const float r = Away(x, y, p);
            height += 0.022f * Bell(r - 0.178f, 0.020f) - 0.12f * Step(0.170f, 0.135f, r);
        }
        const float plate = Away(x, y, kCross);
        height -= 0.028f * Step(0.165f, 0.140f, plate);
        const float cx = std::fabs(x - kCross.x), cy = std::fabs(y - kCross.y);
        const float cross = std::min(std::max(cx - 0.043f, cy - 0.125f), std::max(cy - 0.043f, cx - 0.125f));
        if (cross < 0) height += 0.050f * Round(-cross, 0.016f) - 0.020f * Bell(std::hypot(cx, cy), 0.05f);
        for (const Point way : {Point{0, 1}, {0, -1}, {1, 0}, {-1, 0}}) {
            const float r = Away(x, y, {kFace.x + way.x * 0.125f, kFace.y + way.y * 0.125f});
            height -= 0.020f * Step(0.074f, 0.066f, r);
            if (r < 0.060f) height += 0.055f * Round(0.060f - r, 0.045f);
        }
        for (const float place : {-0.125f, 0.125f}) {
            const float small = Box(x, y, {place, 0.225f}, {0.042f, 0.022f}, 0.021f);
            height -= 0.014f * Step(0.010f, 0, small);
            if (small < 0) height += 0.026f * Round(-small, 0.016f);
        }
        height -= 0.030f * Step(0.004f, -0.004f, std::fabs(Away(x, y, {0, 0.345f}) - 0.052f) - 0.007f);  // the ring that glows
    }
    return {height, Step(0.004f, -0.004f, outline)};
}

// The cap of a stick, in a picture of its own, because it moves. Here the coordinates go from -1 to 1.
Place Stick(float x, float y) {
    const float r = std::hypot(x, y);
    float height = 0.30f * Round(0.94f - r, 0.20f) - 0.22f * Step(0.74f, 0.52f, r);
    const float turn = std::atan2(y, x) / 6.2832f * 44, across = turn - std::round(turn);
    height += 0.022f * Step(0.72f, 0.78f, r) * Step(0.93f, 0.86f, r) * (std::fabs(across) < 0.28f ? 1 : 0);
    return {height, Step(0.945f, 0.925f, r)};
}

}  // namespace

int main(int count, char** words) {
    if (count != 4) return 2;
    const bool stick = words[1][0] == 's';
    constexpr int kFine = 3;
    const int width = atoi(words[2]), height = stick ? width : static_cast<int>(std::lround(width * (kTop - kBottom) / (kRight - kLeft)));
    const int fw = width * kFine, fh = height * kFine, size = std::max(fw, fh);  // Blur() wants a square
    const float step = (stick ? 2.0f : kRight - kLeft) / fw;
    const auto px = [&](int x) { return (stick ? -1.0f : kLeft) + (x + 0.5f) * step; };
    const auto py = [&](int y) { return (stick ? 1.0f : kTop) - (y + 0.5f) * step; };

    Picture form(size * size, Vec{-0.4f, 0, 0}), picture(size * size);
    ForLines(fh, [&](int y) {
        for (int x = 0; x < fw; ++x) {
            const Place here = stick ? Stick(px(x), py(y)) : Pad(px(x), py(y));
            form[y * size + x] = {here.height, here.inside, 0};
        }
    });
    Picture smooth = form, near = form, far = form;
    Blur(smooth, size, size * 0.0010f);
    Blur(near, size, size * 0.010f);
    Blur(far, size, size * 0.030f);
    const float unit = stick ? 0.45f : 1;  // the stick is a small part of the pad, so its heights are, too
    ForLines(fh, [&](int y) {
        for (int x = 0; x < fw; ++x) {
            const int i = y * size + x;
            const auto at = [&](int dx, int dy) { return smooth[std::clamp(y + dy, 0, fh - 1) * size + std::clamp(x + dx, 0, fw - 1)].x; };
            const Vec facing = Unit({-(at(1, 0) - at(-1, 0)) / (2 * step), (at(0, 1) - at(0, -1)) / (2 * step), 1});
            const float deep = (4.0f * std::max(near[i].x - form[i].x, 0.0f) + 2.2f * std::max(far[i].x - form[i].x, 0.0f)) * unit;
            Vec iron = Mirror(facing, {0, 1, 0.3f}, 0) * Vec{0.42f, 0.44f, 0.50f} + Vec{0.0045f, 0.0048f, 0.0060f};
            iron = iron * Clamp(1 - deep, 0.10f);
            // Fire from below, on everything that faces it, as on the icon's outline.
            iron = iron + Vec{1.6f, 0.42f, 0.05f} * (std::pow(Clamp(-facing.y), 2.0f) * std::pow(Clamp(1 - facing.z), 1.3f) * (stick ? 0.35f : 0.85f));
            picture[i] = iron;
        }
    });

    FILE* const file = fopen(words[3], "wb");
    if (!file) return 1;
    fprintf(file, "P7\nWIDTH %d\nHEIGHT %d\nDEPTH 4\nMAXVAL 255\nTUPLTYPE RGB_ALPHA\nENDHDR\n", width, height);
    for (int y = 0; y < fh; y += kFine)
        for (int x = 0; x < fw; x += kFine) {
            Vec sum{};
            float cover = 0;
            for (int k = 0; k < kFine * kFine; ++k) {
                const int i = (y + k / kFine) * size + x + k % kFine;
                const Vec color = picture[i];
                sum = sum + Vec{Film(color.x), Film(color.y), Film(color.z)} * form[i].y;
                cover += form[i].y;
            }
            if (cover > 0) sum = sum * (1 / cover);
            const auto byte = [](float v) { return static_cast<unsigned char>(std::lround(255 * std::pow(Clamp(v), 1 / 2.2f))); };
            const unsigned char pixel[] = {byte(sum.x), byte(sum.y), byte(sum.z), static_cast<unsigned char>(std::lround(255 * cover / (kFine * kFine)))};
            fwrite(pixel, sizeof pixel, 1, file);
        }
    return fclose(file) ? 1 : 0;
}
