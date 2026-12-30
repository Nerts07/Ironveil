// The backgrounds of games without artwork. Scenery.swift hands this text to Metal when the first one is needed.
//
// All scenes are one world: dark metal, two dim lamps, and coloured light from behind at the right. The left stays dark, because
// the name of the game stands there. Most scenes only say how high a place is and how far it is open. The slope then tells
// where the metal faces, and that what it mirrors. Every number comes from the seed, so each seed is another picture.
#include <metal_stdlib>
using namespace metal;

struct Wish {
    float4 view;    // the part of the picture to draw: left, top, width, height, from 0 to 1
    float4 light;   // the coloured light
    float4 hot;     // where it is brightest
    float4 lamp;    // the lamps on the metal
    float aspect;   // width through height of the whole picture
    int scene;
    float seed;
};

// ---- Chance ----

static float chance(float n) { return fract(sin(n * 127.1f + 11.7f) * 43758.5453f); }
static float chance(float2 p) { return fract(sin(dot(p, float2(127.1f, 311.7f))) * 43758.5453f); }
static float2 chance2(float2 p) { return float2(chance(p), chance(p + 71.3f)); }
// Number k of this seed, from low to high.
static float pick(constant Wish& w, int k, float low, float high) { return mix(low, high, chance(w.seed * 1.37f + float(k) * 17.23f)); }

static float bell(float v, float width) { return exp(-v * v / (width * width)); }

static float noise(float2 p) {
    const float2 i = floor(p), f = fract(p), u = f * f * f * (f * (f * 6 - 15) + 10);
    return mix(mix(chance(i), chance(i + float2(1, 0)), u.x), mix(chance(i + float2(0, 1)), chance(i + 1), u.x), u.y);
}
static float layers(float2 p, int count) {
    float sum = 0, share = 0.5f;
    for (int i = 0; i < count; ++i, share *= 0.5f, p = float2x2(1.6f, 1.2f, -1.2f, 1.6f) * p + 3.1f) sum += share * noise(p);
    return sum;
}

// ---- Scenes made of metal ----

// x: height. y: how far a place is open to the light behind, from 0 to 1.
static float2 form(constant Wish& w, float2 p) {
    switch (w.scene) {
    case 0: {  // a veil in pleats
        const float s = pick(w, 1, 0, 6), count = pick(w, 2, 6.5f, 10);
        const float x = p.x * 0.62f + p.y * pick(w, 3, -0.10f, 0.10f) + 0.022f * sin(p.y * 2.1f + p.x + s) + 0.010f * sin(p.y * 5.3f + p.x * 2.5f + s) * p.y;
        const float n = x * count + 0.75f * sin(x * 3.7f + s) + 0.30f * sin(x * 8.9f + s * 2), a = abs(n - round(n));
        return float2(0.95f / count * sqrt(1 - 4 * a * a * 0.88f) + 0.03f * sin(x * 2.3f + s), smoothstep(0.33f, 0.5f, a));
    }
    case 1: {  // silk, thrown over something
        const float turn = pick(w, 1, 0.35f, 1.0f), s = pick(w, 2, 0, 40);
        float2 q = float2x2(cos(turn), sin(turn), -sin(turn), cos(turn)) * p * 0.8f;
        q += 0.34f * float2(sin(q.y * 1.7f + s), cos(q.x * 1.4f + s * 1.3f));
        q += 0.15f * float2(sin(q.y * 3.3f + s * 2), sin(q.x * 2.9f + s));
        const float n = q.x * pick(w, 3, 2.4f, 3.6f) + 0.5f * sin(q.y * 1.3f + s), a = abs(n - round(n));
        const float fold = 0.5f + 0.5f * cos(n * 6.2832f);
        return float2(0.15f * pow(fold, 1.4f) + 0.035f * sin(n * 12.566f + q.y * 2.0f), smoothstep(0.40f, 0.5f, a) * 0.8f);
    }
    case 2: {  // scales of an armour
        const float size = pick(w, 1, 0.24f, 0.36f);
        const float2 q = float2x2(0.985f, 0.174f, -0.174f, 0.985f) * p / size + float2(pick(w, 2, 0, 3), 0);
        // Each row lies over the next one below, so the highest one that reaches here is the one we see.
        const float first = ceil((q.y - 0.56f) / 0.5f);
        float leak = 0;
        for (int k = 0; k < 4; ++k) {
            const float row = first + float(k), odd = 0.5f * fmod(abs(row), 2.0f);
            const float2 d = q - float2(round(q.x - odd) + odd, row * 0.5f);
            const float edge = d.y > 0 ? 0.56f - length(d) : 0.56f - abs(d.x);
            if (edge <= 0) {
                leak = max(leak, exp(edge * 17));  // light comes out from under the scale above
                continue;
            }
            const float height = 0.36f * d.y + 0.16f * (1 - 3.0f * d.x * d.x) + 0.05f * smoothstep(0.0f, 0.06f, edge) + 0.030f * bell(d.x, 0.045f);
            return float2(height * size * 0.75f, leak);
        }
        return float2(0, 1);
    }
    case 3: {  // a turned disc with grooves
        const float2 d = p - float2(pick(w, 1, 0.75f, 1.35f), pick(w, 2, -0.35f, 0.35f));
        const float r = length(d), n = r * pick(w, 3, 5.5f, 8.5f) + 0.6f * sin(r * 5.1f + pick(w, 4, 0, 6)), ring = floor(n), f = n - ring, a = min(f, 1 - f);
        const float wide = 0.05f + 0.16f * step(0.72f, chance(ring + w.seed));
        const float fine = 0.0016f * sin(r * 210) * step(0.55f, chance(ring * 3.1f + w.seed));
        return float2(0.028f * smoothstep(0, 0.22f, a) * (0.5f + chance(ring * 1.7f + w.seed)) + fine, 1 - smoothstep(wide * 0.3f, wide, a));
    }
    case 4: {  // broken plates
        const float size = pick(w, 1, 0.34f, 0.52f);
        const float2 q = p / size + pick(w, 2, 3, 9), cell = floor(q), f = fract(q);
        float2 nearest = 0, to = 0;
        float best = 9;
        for (int y = -1; y <= 1; ++y)
            for (int x = -1; x <= 1; ++x) {
                const float2 g = float2(x, y), at = g + chance2(cell + g) - f;
                if (dot(at, at) < best) { best = dot(at, at); nearest = g; to = at; }
            }
        float edge = 9;
        for (int y = -2; y <= 2; ++y)
            for (int x = -2; x <= 2; ++x) {
                const float2 g = nearest + float2(x, y), at = g + chance2(cell + g) - f;
                if (dot(at - to, at - to) > 0.0001f) edge = min(edge, dot(0.5f * (to + at), normalize(at - to)));
            }
        const float2 tilt = (chance2(cell + nearest + 5.5f) - 0.5f) * 0.95f;
        return float2((dot(tilt, -to) * 0.62f + 0.07f * smoothstep(0, 0.09f, edge) - 0.10f * dot(to, to)) * size, 1 - smoothstep(0.006f, 0.040f, edge));
    }
    case 5: {  // rings running over still metal
        // One place where they begin, and a slow swell that bends them.
        const float2 from = float2(pick(w, 10, 0.7f, 1.5f), pick(w, 20, -0.7f, 0.7f)), s = float2(pick(w, 12, 0, 6), pick(w, 13, 0, 6));
        const float2 q = p + 0.10f * float2(sin(p.y * 2.3f + s.x), sin(p.x * 1.9f + s.y));
        const float r = length((q - from) * float2(0.80f, 1.0f)), wave = pick(w, 30, 19, 30), turn = r * wave + 1.1f * sin(r * 2.6f + s.x);
        const float height = (sin(turn) + 0.22f * sin(turn * 2 + 0.7f)) / wave * mix(0.62f, 0.22f, smoothstep(0.0f, 2.4f, r)) * smoothstep(0.0f, 0.12f, r);
        return float2(height, smoothstep(0.35f, 1.0f, -sin(turn)) * 0.75f);
    }
    case 6: {  // rings of mail
        const float size = pick(w, 1, 0.115f, 0.16f);
        const float2 q = float2x2(0.985f, 0.174f, -0.174f, 0.985f) * p / size;
        float height = -0.5f;
        for (int k = 0; k < 2; ++k)
            for (int y = -1; y <= 1; ++y)
                for (int x = -1; x <= 1; ++x) {
                    const float2 shift = float(k) * float2(0.5f, 0.5f), middle = floor(q - shift) + shift + float2(x, y) + 0.5f, d = q - middle;
                    const float r = length(d), wire = 1 - pow((r - 0.56f) / 0.105f, 2);
                    // Every ring goes over its neighbours on one side and under them on the other.
                    if (wire > 0) height = max(height, sqrt(wire) * 0.105f + (k ? 0.12f : -0.12f) * d.x);
                }
        return float2(height * size, height < -0.4f ? 0.85f : 0);
    }
    default: {  // blades around a core
        const float2 d = p - float2(pick(w, 1, 0.85f, 1.35f), pick(w, 2, -0.20f, 0.20f));
        const float r = length(d), count = floor(pick(w, 3, 17, 30)), twist = pick(w, 4, 0.7f, 1.5f) * (chance(w.seed) > 0.5f ? 1 : -1);
        const float n = (atan2(d.y, d.x) / 6.2832f + 0.5f) * count + twist * log(r + 0.12f) * 2.2f, f = n - floor(n);
        const float grow = smoothstep(0.10f, 0.42f, r);
        return float2(r * 0.42f / count * 6.0f * (pow(f, 0.8f) * 0.55f) * grow, mix(1.0f, smoothstep(0.90f, 1.0f, f) + (1 - smoothstep(0, 0.05f, f)), grow));
    }
    }
}

// The plates are so flat that differences of heights show the limits of the numbers. They get a wider step.
static float reach_of(int scene) { return scene == 4 ? 0.006f : 0.002f; }

static float3 metal_scene(constant Wish& w, float2 p, float2 fire) {
    const float e = reach_of(w.scene);
    const float2 here = form(w, p);
    const float dx = (form(w, p + float2(e, 0)).x - form(w, p - float2(e, 0)).x) / (2 * e), dy = (form(w, p + float2(0, e)).x - form(w, p - float2(0, e)).x) / (2 * e);
    const float3 n = normalize(float3(-dx, dy, 1));
    const float2 m = 2 * n.z * n.xy;  // where the metal mirrors to, y upwards

    float3 c = float3(0.010f, 0.011f, 0.015f) * (1 + 0.8f * n.y);
    c += w.lamp.rgb * (0.50f * bell(m.x + 0.55f, 0.17f) + 0.16f * bell(m.x - 0.80f, 0.12f) + 0.30f * bell(m.y - 0.70f, 0.16f));
    c *= (0.35f + 0.75f * smoothstep(1.0f, -0.6f, p.y)) * (0.45f + 0.55f * smoothstep(-1.5f, 0.3f, p.x));

    const float2 d = p - fire;
    const float close = exp(-(d.x * d.x * 0.58f + d.y * d.y * 1.1f) / 0.55f);
    const float2 way = -d / (length(d) + 0.05f);
    const float toward = saturate(dot(m, float2(way.x, -way.y)));
    c += w.light.rgb * close * (0.80f * here.y * here.y + 0.42f * toward * toward + 0.03f);
    c += w.hot.rgb * close * close * (0.60f * pow(here.y, 4.0f) + 0.16f * pow(toward, 6.0f));
    return c;
}

// ---- Scenes made of air ----

static float3 ridges(constant Wish& w, float2 p, float2 fire) {
    const float2 d = p - float2(fire.x, -0.18f);
    const float sun = length(d);
    float3 c = w.light.rgb * (0.50f * bell(sun, 0.95f) + 0.05f) + w.hot.rgb * (0.95f * smoothstep(0.215f, 0.205f, sun) + 0.35f * bell(sun, 0.33f));
    c *= smoothstep(-1.5f, 0.1f, p.y);
    for (int k = 0; k < 7; ++k) {
        const float far = 1 - float(k) / 6, s = pick(w, 50 + k, 0, 90), rough = mix(1.1f, 2.3f, far);
        const float line = mix(0.92f, -0.06f, pow(far, 0.8f)) - (layers(float2(p.x * 0.62f * rough + s, s), 5) - 0.45f) * mix(0.62f, 0.40f, far);
        const float below = p.y - line;
        if (below < 0) continue;
        const float reach = bell(p.x - fire.x, 1.5f);
        // Mist lies between the chains, and the light catches their edges.
        c = mix(w.light.rgb * 0.34f * reach * far * far, float3(0.004f, 0.004f, 0.006f), smoothstep(0.0f, 0.42f, below) * mix(1.0f, 0.75f, far) + 0.15f);
        c += (w.light.rgb * 0.75f + w.hot.rgb * 0.3f) * exp(-below * 85) * reach * reach * (0.25f + 0.75f * far);
        c += w.lamp.rgb * 0.10f * exp(-below * 60) * smoothstep(0.4f, -1.2f, p.x) * far;
    }
    return c;
}

static float3 smoke(constant Wish& w, float2 p, float2 fire) {
    const float s = pick(w, 1, 0, 40);
    const float2 q = p * float2(0.62f, 0.85f) * pick(w, 2, 0.9f, 1.25f) + s;
    const float2 a = float2(layers(q, 4), layers(q + 5.2f, 4)), b = float2(layers(q + 2.1f * a + 1.7f, 4), layers(q + 2.1f * a + 9.2f, 4));
    const float2 at = q + 2.0f * b, d = p - fire;
    const float v = layers(at, 5), e = 0.05f;
    const float2 way = -d / (length(d) + 0.1f);
    const float lit = (v - layers(at + way * e, 5)) / e;  // the side towards the light
    const float close = exp(-dot(d * float2(0.70f, 0.95f), d * float2(0.70f, 0.95f)));
    const float thick = smoothstep(0.30f, 0.62f, v), veins = exp(-abs(v - 0.46f) * 38);
    float3 c = w.lamp.rgb * 0.11f * thick * saturate(0.55f + 0.35f * lit) * smoothstep(-1.7f, 0.2f, p.x) + float3(0.005f, 0.005f, 0.008f);
    c += w.light.rgb * close * (0.70f * thick * saturate(0.35f + 0.55f * lit) + 0.30f * veins + 0.10f);
    c += w.hot.rgb * close * close * (0.55f * thick * pow(saturate(0.2f + 0.6f * lit), 2.0f) + 0.40f * veins * veins);
    return max(c, 0);
}

// Bright light turns white slowly, as on film.
static float3 film(float3 v) { return saturate(v * (2.51f * v + 0.03f) / (v * (2.43f * v + 0.59f) + 0.14f)); }

kernel void draw(texture2d<float, access::write> picture [[texture(0)]], constant Wish& w [[buffer(0)]], uint2 at [[thread_position_in_grid]]) {
    const float2 size = float2(picture.get_width(), picture.get_height()), fire = float2(pick(w, 90, 0.75f, 1.30f), pick(w, 91, -0.15f, 0.25f));
    float3 sum = 0;
    for (int i = 0; i < 16; ++i) {
        const float2 part = w.view.xy + w.view.zw * (float2(at) + (float2(i % 4, i / 4) + 0.5f) / 4) / size;
        const float2 p = float2((part.x * 2 - 1) * w.aspect, part.y * 2 - 1);
        float3 c = w.scene == 8 ? ridges(w, p, fire) : w.scene == 9 ? smoke(w, p, fire) : metal_scene(w, p, fire);
        if (w.scene != 8) c *= 1 - 0.55f * smoothstep(0.55f, 1.0f, abs(p.y));
        sum += film(c) / 16;
    }
    // A little noise, or the dark parts would show steps.
    const float grain = (chance(float2(at) * 0.731f + w.seed) - 0.5f) * 1.7f / 255;
    picture.write(float4(pow(sum, 1 / 2.2f) + grain, 1), at);
}
