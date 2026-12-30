// Shows the backgrounds like a film: how one gives way to the next, and what then moves in front of it. Projector.swift hands this
// text to Metal.
//
// Colours are used as they are stored, without turning them into light, so that a still picture looks as SwiftUI would draw it.
#include <metal_stdlib>
using namespace metal;

struct Wish {
    float4 tint;     // the brightest colour of the new picture
    float2 size;     // of the window, in pixels
    float2 sway;     // the camera
    float2 mouse;
    float ratio;     // width through height of the new picture
    float zoom;
    float time;      // since the window opened, in seconds. It stands still while nobody looks
    float progress;  // of the change, from 0 to 1
    float life;      // how strong the air is, from 0 to 1
    float seed;
    float focus;     // 0 is sharp, 1 is out of focus
    float blend;     // how far the second weather has taken the place of the first
    float intro;     // seconds since the name appeared, or below 0
    int air;
    int coming;      // the second weather
    int kind;        // 0: a picture that fills the window. 1: artwork, sharp above and soft below. 2: Steam's engine
    int scrim;       // whether it gets dark where the texts stand
};

struct Point { float4 position [[position]]; float2 uv; };

vertex Point cinema_vertex(uint id [[vertex_id]]) {
    const float2 uv = float2((id << 1) & 2, id & 2);
    return {float4(uv * float2(2, -2) + float2(-1, 1), 0, 1), uv};
}

constant float3 kNight = float3(0.035f, 0.033f, 0.038f);
constant float3 kHot = float3(1.0f, 0.52f, 0.16f);
constexpr sampler smooth_sampler(filter::linear, mip_filter::linear, address::clamp_to_edge);
constexpr sampler tiles(filter::linear, mip_filter::linear, address::mirrored_repeat);

// ---- Chance ----

static float chance(float2 p) { p = fract(p * float2(0.1031f, 0.1030f)); p += dot(p, p.yx + 33.33f); return fract((p.x + p.y) * p.x); }
static float noise(float2 p) {
    const float2 i = floor(p), f = fract(p), u = f * f * (3 - 2 * f);
    return mix(mix(chance(i), chance(i + float2(1, 0)), u.x), mix(chance(i + float2(0, 1)), chance(i + 1), u.x), u.y);
}
static float bell(float v, float width) { return exp(-v * v / (width * width)); }

// ---- The two pictures ----

struct Film {
    texture2d<float> before, next, soft, mist, haze, word;
    constant Wish& w;

    float aspect() const { return w.size.x / w.size.y; }

    // The part of a picture that fills a frame.
    static float2 filled(float2 uv, float frame, float picture) {
        return picture > frame ? float2((uv.x - 0.5f) * frame / picture + 0.5f, uv.y) : float2(uv.x, (uv.y - 0.5f) * picture / frame + 0.5f);
    }

    float3 a(float2 uv) const { return before.sample(smooth_sampler, uv, level(0)).rgb; }

    static float bright(float3 c) { return dot(c, float3(0.30f, 0.59f, 0.11f)); }

    // Where the light is now. It wanders on a way that never closes, at the right, away from the texts.
    float2 lamp() const { return float2(0.68f + 0.26f * sin(w.time * 0.23f + w.seed), 0.30f + 0.22f * sin(w.time * 0.31f + w.seed * 1.7f)); }

    // The picture as if it were a relief: bright parts are nearer, so they move further with the camera, and a light passes over it.
    float3 relief(float2 at, float2 uv, float frame) const {
        const float2 here = filled(at, frame, w.ratio);
        const float near = bright(next.sample(smooth_sampler, here, level(5)).rgb) - 0.3f;
        const float2 there = here + w.sway * near * 0.9f;
        float3 c = next.sample(smooth_sampler, there).rgb;
        const float e = 0.0022f;
        const float2 slope = float2(
            bright(next.sample(smooth_sampler, there + float2(e, 0), level(1.5f)).rgb) - bright(next.sample(smooth_sampler, there - float2(e, 0), level(1.5f)).rgb),
            bright(next.sample(smooth_sampler, there + float2(0, e * w.ratio), level(1.5f)).rgb) - bright(next.sample(smooth_sampler, there - float2(0, e * w.ratio), level(1.5f)).rgb));
        const float2 way = (lamp() - uv) * float2(aspect(), 1);
        const float close = exp(-dot(way, way) * 3.2f), lit = dot(slope, normalize(way + 1e-4f));
        c *= 1 + (0.22f * close + clamp(lit * 2.6f, -0.45f, 0.9f) * close) * w.life;
        return c + mix(w.tint.rgb, float3(1.0f), 0.35f) * pow(saturate(lit * 2.2f), 1.5f) * close * 0.35f * w.life;
    }

    float3 b(float2 uv) const {
        const float2 at = (uv - 0.5f) / w.zoom + 0.5f + w.sway + w.mouse;
        const float3 far = soft.sample(smooth_sampler, filled(at, aspect(), w.ratio)).rgb;
        float3 c;
        if (w.kind == 1) {
            const float top = 0.74f;
            const float3 below = mix(kNight, far, 0.42f);
            c = mix(below, mix(relief(float2(at.x, at.y / top), uv, aspect() / top), far, w.focus), 1 - smoothstep(0.37f, 0.74f, uv.y));
        } else if (w.kind == 2) {  // the engine has its own light. Steam blows over it without an end
            c = mix(next.sample(smooth_sampler, filled(at, aspect(), w.ratio)).rgb, far, w.focus);
            const float3 s = 0.50f * mist.sample(tiles, (at - 0.5f) / 1.15f + 0.5f + float2(-0.021f, 0.008f) * w.time).rgb
                + 0.42f * haze.sample(tiles, (at - 0.5f) / 1.35f + 0.5f + float2(0.030f, 0.011f) * w.time + w.sway).rgb;
            c = 1 - (1 - c) * (1 - s * (0.8f + 0.2f * sin(w.time * 0.5f)));
        } else {
            c = mix(relief(at, uv, aspect()), far, w.focus);
        }
        // What shines sends rays through the air, away from the wandering light.
        const float2 step = (lamp() - uv) / 12;
        float3 rays = 0;
        for (int i = 1; i <= 10; ++i) {
            const float3 s = soft.sample(smooth_sampler, filled(at + step * float(i), aspect(), w.ratio)).rgb;
            rays += s * saturate(bright(s) * 2.4f - 0.55f) * (1 - float(i) / 11);
        }
        return 1 - (1 - saturate(c)) * (1 - saturate(rays * 0.075f * w.life));
    }
};

// ---- The weather in front of it ----

// Glowing grains in a few depths. `drift` is their way in a second.
static float3 grains(constant Wish& w, float2 at, float2 drift, float cells, float size, float3 colour) {
    float3 sum = 0;
    for (int k = 0; k < 3; ++k) {
        const float deep = 1 + 0.55f * float(k);
        const float2 g = (at - drift * w.time / deep + w.mouse * 3 / deep) * cells * deep + float(k) * 17.3f + w.seed, cell = floor(g);
        const float luck = chance(cell);
        if (luck < 0.55f) continue;
        const float2 middle = 0.5f + 0.32f * float2(sin(w.time * (0.5f + luck) + luck * 40), cos(w.time * (0.4f + luck * 0.6f) + luck * 70));
        const float blink = 0.55f + 0.45f * sin(w.time * (2 + 5 * luck) + luck * 90), near = length(fract(g) - middle) / (size * (0.5f + luck));
        sum += colour * blink * (exp(-near * near * 3) + 0.22f * exp(-near * 1.4f)) / deep;
    }
    return sum;
}

static float3 air(thread const Film& f, constant Wish& w, float2 uv, int kind) {
    const float2 at = uv * float2(f.aspect(), 1);
    const float right = smoothstep(0.05f, 0.75f, uv.x);  // the texts stand at the left
    float3 c = 0;
    switch (kind) {
    case 0: c = grains(w, at, float2(0.05f, -0.16f), 4.4f, 0.062f, mix(kHot, w.tint.rgb, 0.25f)) * 1.8f; break;        // embers rise
    case 1: c = grains(w, at, float2(0.03f, 0.02f), 2.6f, 0.17f, w.tint.rgb * 0.30f + 0.05f) * 0.55f; break;           // light out of focus
    case 2: {                                                                                                          // shafts of light
        const float2 d = at - float2(f.aspect() * (0.55f + 0.5f * fract(w.seed)), -0.35f);
        const float a = atan2(d.x, d.y);
        const float rays = pow(noise(float2(a * 7 + w.time * 0.10f, w.seed)), 2.0f) * noise(float2(a * 19 - w.time * 0.16f, w.seed + 5));
        c = (w.tint.rgb * 0.75f + 0.12f) * rays * 2.2f * exp(-length(d) * 0.55f);
        break;
    }
    case 3: {                                                                                                          // smoke drifts by
        const float s = f.mist.sample(tiles, uv * 0.8f + float2(0.018f, 0.006f) * w.time + 0.15f * fract(w.seed)).g * f.haze.sample(tiles, uv * 0.9f - float2(0.013f, 0.0f) * w.time).g;
        c = (w.tint.rgb * 0.6f + 0.25f) * sqrt(s) * 0.8f;
        break;
    }
    default: c = grains(w, at, float2(0.05f, 0.09f), 4.2f, 0.042f, float3(0.75f, 0.77f, 0.82f)) * 0.8f; break;          // ash falls
    }
    return c * right;
}

// ---- The intro ----

// The letters are windows: the background already lives behind them. Then the camera flies through.
static float3 title(thread const Film& f, constant Wish& w, float2 uv, float3 behind) {
    const float t = w.intro, fly = max(0.0f, t - 1.5f), open = smoothstep(0.12f, 0.62f, fly);
    const float near = 1 + 0.035f * t + 2.2f * fly * fly + 9 * fly * fly * fly;
    const float2 q = (uv - 0.5f) * float2(f.aspect(), 1) / near, size = float2(0.74f, 0.74f * float(f.word.get_height()) / float(f.word.get_width())) * f.aspect(), at = q / size + 0.5f;
    const bool out = any(at < 0) || any(at > 1);
    const float inside = out ? 0 : f.word.sample(smooth_sampler, at).r;
    // The light goes along the letters and leaves them burning.
    const float pass = mix(-0.75f, 1.35f, smoothstep(0.0f, 1.45f, t)), x = q.x / f.aspect() * 2;
    const float lit = smoothstep(0.32f, -0.10f, x - pass), gleam = bell(x - pass, 0.16f);
    const float rim = out ? 0 : inside * saturate(1 - f.word.sample(smooth_sampler, at + float2(0, -0.012f), level(2)).r) * 1.6f;  // a fine edge of light above
    const float3 window = (behind * 1.35f + 0.035f) * lit + (float3(1.0f, 0.90f, 0.76f) * gleam * 0.55f + rim * 0.30f * lit) * (1 - open);
    return mix(window * inside, behind, open);
}

fragment float4 cinema(Point in [[stage_in]], constant Wish& w [[buffer(0)]], texture2d<float> before [[texture(0)]], texture2d<float> next [[texture(1)]],
                       texture2d<float> soft [[texture(2)]], texture2d<float> mist [[texture(3)]], texture2d<float> haze [[texture(4)]], texture2d<float> word [[texture(5)]]) {
    const Film f = {before, next, soft, mist, haze, word, w};
    const float2 uv = in.uv;
    // In the intro, the letters show the brightest part of the picture, which moves to its place as the camera comes closer.
    const float wide = w.intro < 0 ? 1 : smoothstep(1.35f, 2.35f, w.intro);
    const float2 look = wide < 1 ? mix(float2(0.72f, 0.40f) + (uv - 0.5f) * float2(0.56f, 0.80f), uv, wide) : uv;
    float3 c = f.b(look);
    if (w.progress < 1) c = mix(f.a(uv), c, w.progress * w.progress * (3 - 2 * w.progress));  // one picture fades into the other
    if (w.life > 0) {
        float3 weather = 0;
        if (w.blend < 1) weather += air(f, w, uv, w.air) * (1 - w.blend);
        if (w.blend > 0) weather += air(f, w, uv, w.coming) * w.blend;
        c = 1 - (1 - saturate(c)) * (1 - saturate(weather * w.life));
    }
    const float3 clear = c;
    if (w.scrim) {  // dark behind the name, the shelf and the buttons
        const float2 way = float2(0.62f, -0.1f);
        c = mix(c, kNight, 0.78f * (1 - saturate(dot(uv - float2(0, 0.5f), way) / dot(way, way))));
        c = mix(c, kNight, 0.88f * saturate((uv.y - 0.35f) / 0.65f));
        c = mix(c, kNight, 0.55f * (1 - saturate(uv.y / 0.16f)));
    }
    if (w.intro >= 0) c = title(f, w, uv, mix(clear, c, smoothstep(1.7f, 2.4f, w.intro)));
    c += (chance(in.position.xy) - 0.5f) * 1.5f / 255;  // or the dark parts would show steps
    return float4(c, 1);
}
