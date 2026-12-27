// The picture that every triangle test must draw: orange on blue, with corners at (0, 0.75) and (+-0.75, -0.75).
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

namespace expected {

constexpr int kClear[3] = {51, 102, 153};
constexpr int kTriangle[3] = {255, 128, 0};

enum class Order { kRgba, kBgra };
struct Rect { size_t left, top, right, bottom; };

// Works out from the corners alone which pixels must be triangle. Pixels closer than one pixel to an edge may be either.
// `view` is the part of the picture that the triangle is drawn into, and `visible` is the part that is not cut away.
inline bool CheckTriangle(const uint8_t* pixels, size_t pitch, size_t width, size_t height, Order order, Rect view, Rect visible) {
    const double w = static_cast<double>(view.right - view.left), h = static_cast<double>(view.bottom - view.top);
    const double left = static_cast<double>(view.left), top = static_cast<double>(view.top);
    const double x[3] = {left + 0.5 * w, left + 0.875 * w, left + 0.125 * w}, y[3] = {top + 0.125 * h, top + 0.875 * h, top + 0.875 * h};
    size_t wrong = 0, inside = 0, skipped = 0;
    for (size_t row = 0; row < height; ++row) {
        for (size_t column = 0; column < width; ++column) {
            const double px = static_cast<double>(column) + 0.5, py = static_cast<double>(row) + 0.5;
            double nearest = 1e9;  // distance to the closest edge line, positive inside
            for (int i = 0; i < 3; ++i) {
                const int j = (i + 1) % 3;
                const double ex = x[j] - x[i], ey = y[j] - y[i];
                nearest = std::min(nearest, (ex * (py - y[i]) - ey * (px - x[i])) / std::hypot(ex, ey));
            }
            const bool cut = column < visible.left || column >= visible.right || row < visible.top || row >= visible.bottom;
            if (!cut && std::abs(nearest) < 1) { ++skipped; continue; }
            const bool in = nearest > 0 && !cut;
            const int* want = in ? kTriangle : kClear;
            inside += in;
            const uint8_t* pixel = pixels + row * pitch + column * 4;
            const int got[3] = {pixel[order == Order::kRgba ? 0 : 2], pixel[1], pixel[order == Order::kRgba ? 2 : 0]};
            if (std::abs(got[0] - want[0]) <= 1 && std::abs(got[1] - want[1]) <= 1 && std::abs(got[2] - want[2]) <= 1) continue;
            if (!wrong++)
                printf("first wrong pixel at %zu,%zu: got %d,%d,%d expected %d,%d,%d\n", column, row, got[0], got[1], got[2], want[0], want[1], want[2]);
        }
    }
    printf("%s picture %zux%zu: %zu wrong pixels, %zu in the triangle, %zu on its edge\n", wrong || !inside ? "FAIL" : "PASS",
           width, height, wrong, inside, skipped);
    return !wrong && inside;
}

inline bool CheckTriangle(const uint8_t* pixels, size_t pitch, size_t width, size_t height, Order order) {
    return CheckTriangle(pixels, pitch, width, height, order, {0, 0, width, height}, {0, 0, width, height});
}

}  // namespace expected
