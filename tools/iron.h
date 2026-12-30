// Shared by the programs that draw Ironveil's pictures of iron: numbers, light and film.
//
// They are no 3D models. Every place has a height, the slope between neighbours tells where the metal faces, and that decides which
// part of an imagined photo studio it mirrors.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <thread>
#include <vector>

struct Vec { float x, y, z; };
inline Vec operator+(Vec a, Vec b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec operator-(Vec a, Vec b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vec operator*(Vec a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline Vec operator*(Vec a, Vec b) { return {a.x * b.x, a.y * b.y, a.z * b.z}; }
inline float Dot(Vec a, Vec b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec Unit(Vec a) { return a * (1 / std::sqrt(Dot(a, a))); }

inline float Clamp(float v, float low = 0, float high = 1) { return std::min(std::max(v, low), high); }
inline float Mix(float a, float b, float t) { return a + (b - a) * t; }
inline Vec Mix(Vec a, Vec b, float t) { return a + (b - a) * t; }
inline float Step(float a, float b, float v) { v = Clamp((v - a) / (b - a)); return v * v * (3 - 2 * v); }
inline float Bell(float v, float width) { return std::exp(-v * v / (width * width)); }

// ---- Light ----

// From dark over red and orange to white hot.
inline Vec Fire(float heat) {
    const Vec dark{0.02f, 0, 0.01f}, red{0.75f, 0.09f, 0.02f}, orange{1.5f, 0.5f, 0.06f}, white{2.2f, 1.7f, 0.95f};
    if (heat < 0.35f) return Mix(dark, red, Clamp(heat / 0.35f));
    if (heat < 0.70f) return Mix(red, orange, (heat - 0.35f) / 0.35f);
    return Mix(orange, white, Clamp((heat - 0.7f) / 0.5f));
}

// What polished iron mirrors: a tall lamp at the left, a thin one at the right, one above, and the fire of the eyes.
inline Vec Mirror(Vec facing, Vec to_fire, float fire) {
    const Vec seen = facing * (2 * facing.z) - Vec{0, 0, 1};
    Vec light = Mix(Vec{0.012f, 0.015f, 0.024f}, Vec{0.13f, 0.155f, 0.22f}, std::pow(Clamp(seen.y * 0.5f + 0.5f), 2.2f));
    light = light + Vec{1.0f, 1.08f, 1.25f} * (1.7f * Bell(seen.x + 0.50f, 0.15f) * Step(-0.3f, 0.5f, seen.y + 0.25f));
    light = light + Vec{0.75f, 0.88f, 1.15f} * (0.55f * Bell(seen.x - 0.72f, 0.13f) * Step(-0.6f, 0.4f, seen.y + 0.3f));
    light = light + Vec{1.0f, 1.05f, 1.15f} * (1.2f * Bell(seen.y - 0.93f, 0.13f));
    const float toward = Clamp(Dot(seen, Unit(to_fire)));
    return light + Vec{1.6f, 0.46f, 0.07f} * (fire * toward * toward);
}

// ---- Picture ----

using Picture = std::vector<Vec>;

inline void ForLines(int count, const std::function<void(int)>& work) {
    std::vector<std::thread> threads;
    for (int k = 0; k < 6; ++k) threads.emplace_back([&, k] { for (int i = k; i < count; i += 6) work(i); });
    for (std::thread& thread : threads) thread.join();
}

inline void Blur(Picture& picture, int size, float width) {
    const int reach = static_cast<int>(std::ceil(width * 2.6f));
    std::vector<float> share(2 * reach + 1);
    float sum = 0;
    for (int i = -reach; i <= reach; ++i) sum += share[i + reach] = std::exp(-i * i / (2 * width * width));
    Picture half(picture.size());
    const auto pass = [&](const Picture& from, Picture& to, bool sideways) {
        ForLines(size, [&](int y) {
            for (int x = 0; x < size; ++x) {
                Vec all{};
                for (int i = -reach; i <= reach; ++i)
                    all = all + from[sideways ? y * size + std::clamp(x + i, 0, size - 1) : std::clamp(y + i, 0, size - 1) * size + x] * (share[i + reach] / sum);
                to[y * size + x] = all;
            }
        });
    };
    pass(picture, half, true);
    pass(half, picture, false);
}

// Bright light turns white slowly, as on film.
inline float Film(float v) { v = std::max(v, 0.0f); return Clamp(v * (2.51f * v + 0.03f) / (v * (2.43f * v + 0.59f) + 0.14f)); }
