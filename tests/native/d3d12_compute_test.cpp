// Checks compute shaders, resources that shaders write, commands that lie in a buffer, and queries. Everything ends as
// numbers in a buffer. The test calculates each of them on the CPU and compares every one.
#include "d3d12_lab.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <map>
#include <memory>
#include <thread>

namespace {

// ---- Compute shaders ----

void TestSystemValues(Lab& lab) {
    const uint32_t groups[3] = {3, 2, 2}, size[3] = {4, 3, 2}, all[3] = {12, 6, 4};
    const auto places = lab.Buffer(288 * 40);
    const UINT view = lab.Take();
    lab.WriteItems(view, places.Get(), 40, 0, 288);
    lab.Do([&] { lab.Dispatch("places_cs", {.numbers = {12, 6, 4}, .writes = view}, groups[0], groups[1], groups[2]); });
    Numbers want;
    for (uint32_t z = 0; z < all[2]; ++z)
        for (uint32_t y = 0; y < all[1]; ++y)
            for (uint32_t x = 0; x < all[0]; ++x) {
                const uint32_t local[3] = {x % size[0], y % size[1], z % size[2]};
                want.insert(want.end(), {x / size[0], y / size[1], z / size[2], local[0], local[1], local[2], x, y, z, local[0] + size[0] * (local[1] + size[1] * local[2])});
            }
    ExpectSame(lab.Get(places.Get(), 2880), want, "288 threads know their group and place");
}

Numbers Sums(const Numbers& numbers) {
    Numbers want = numbers;
    for (size_t i = 0; i < want.size(); ++i)
        if (i % 64) want[i] += want[i - 1];
    return want;
}

void TestGroupMemory(Lab& lab) {
    const Numbers numbers = Noise(64 * 100);
    const auto from = lab.Buffer(numbers), to = lab.Buffer(numbers.size() * 4);
    const UINT views = lab.Take(8);
    lab.ReadItems(views, from.Get(), 4, 0, static_cast<UINT>(numbers.size()));
    lab.WriteBytes(views + 4, to.Get(), 0, static_cast<UINT>(numbers.size() * 4));
    lab.Do([&] { lab.Dispatch("sums_cs", {.reads = views, .writes = views + 4}, 100); });
    ExpectSame(lab.Get(to.Get(), numbers.size()), Sums(numbers), "threads of a group add up 6400 numbers together");

    const auto large = lab.Buffer(3 * 4096);
    const UINT view = lab.Take();
    lab.WriteBytes(view, large.Get(), 0, 3 * 4096);
    lab.Do([&] { lab.Dispatch("largest_cs", {.writes = view}, 3); });
    Numbers want(3 * 1024);
    for (uint32_t i = 0; i < want.size(); ++i)
        for (uint32_t k = 0; k < 8; ++k) want[i] += (i % 1024 * 5 + k * 1031) % 8192 * 2654435761u + i / 1024;
    ExpectSame(lab.Get(large.Get(), want.size()), want, "the largest group: 1024 threads that share 32 KB");

    // The most groups in one direction, and an address that is only a multiple of 4.
    const auto tally = lab.Buffer(32);
    const uint32_t one[4] = {1, 1, 1, 1};
    lab.Do([&] {
        const auto ones = lab.Upload(one, 16);
        lab.Dispatch("tally_cs", {.numbers = {0, 1}, .factors = ones, .source = ones, .target = tally->GetGPUVirtualAddress() + 4}, 65535);
    });
    ExpectSame(lab.Get(tally.Get(), 6), {0, 131070, static_cast<uint32_t>(65535ull * 65536 / 2 * 2), 131070, 131070, 0}, "65535 groups in one direction");
}

void TestRaw(Lab& lab) {
    const Numbers numbers = Noise(128, 7);
    Numbers start(16 + 64 * 10);
    start[1] = start[3] = 0xffffffff;
    const auto from = lab.Buffer(numbers), to = lab.Buffer(start);
    const UINT views = lab.Take(8);
    lab.ReadBytes(views, from.Get(), 16, 448);  // from the fifth number on
    lab.WriteBytes(views + 4, to.Get(), 0, static_cast<UINT>(start.size() * 4));
    lab.Do([&] { lab.Dispatch("raw_cs", {.reads = views, .writes = views + 4}, 4); });
    const Numbers got = lab.Get(to.Get(), start.size());
    Numbers want = start;
    uint32_t mixed = 0;
    for (uint32_t i = 0; i < 64; ++i) mixed ^= i * 2654435761u;
    want[0] = 64 * 65 / 2;
    want[1] = 3;
    want[2] = 63 * 7 + 3;
    want[3] = 0;
    want[4] = 0x7fffffff;
    want[5] = mixed;
    want[6] = got[6];  // whichever thread was last. The next line checks that no exchange was lost
    want[7] = 64 * 63 / 2 + 6400 - got[6];
    want[8] = 64 * 63 / 2;
    // One, two, three and four numbers, each group beginning one place later. The view starts at the fifth number.
    for (uint32_t i = 0; i < 64; ++i)
        for (size_t k = 0; k < 10; ++k) want[16 + i * 10 + k] = numbers[4 + i + std::array<uint32_t, 10>{0, 1, 2, 2, 3, 4, 3, 4, 5, 6}[k]];
    Expect(got[6] >= 100 && got[6] < 164, "an exchange leaves the number of one thread");
    ExpectSame(got, want, "loads, stores and nine kinds of atomic operations on plain bytes");
}

void TestTyped(Lab& lab) {
    constexpr UINT kCount = 37, kFirstRead = 4, kFirstWrite = 8, kAll = 64;
    // Real numbers in the format, because the GPU converts them to floats and back.
    const auto content = [](DXGI_FORMAT format) {
        Numbers words;
        const Numbers noise = Noise(kAll * 4, static_cast<uint32_t>(format));
        const UINT size = Lab::PixelSize(format) / 4;
        for (size_t i = 0; i < kAll * size; ++i) {
            const float number = static_cast<float>(static_cast<int32_t>(noise[i]) >> 12) / 64.0f;
            uint32_t word = noise[i];
            if (format == DXGI_FORMAT_R16G16B16A16_FLOAT) word = (noise[i] & 0x83ff83ffu) | 0x3c004000u;  // halves between 1 and 4, of both signs
            else if (format != DXGI_FORMAT_R8G8B8A8_UNORM) memcpy(&word, &number, 4);
            words.push_back(word);
        }
        return words;
    };
    const struct { DXGI_FORMAT format; const char* name; } formats[] = {{DXGI_FORMAT_R8G8B8A8_UNORM, "RGBA, 8 bits"}, {DXGI_FORMAT_R32_FLOAT, "R, float"}, {DXGI_FORMAT_R16G16B16A16_FLOAT, "RGBA, half"}, {DXGI_FORMAT_R32G32B32A32_FLOAT, "RGBA, float"}};
    for (const auto& [format, name] : formats) {
        const Numbers words = content(format);
        const UINT size = Lab::PixelSize(format) / 4, views = lab.Take(8);
        const Numbers empty(words.size(), 0xcdcdcdcd);
        const auto from = lab.Buffer(words), to = lab.Buffer(empty);
        lab.ReadValues(views, from.Get(), format, kFirstRead, kCount);
        lab.WriteValues(views + 4, to.Get(), format, kFirstWrite, kCount);
        lab.Do([&] { lab.Dispatch("typed_float_cs", {.numbers = {kCount}, .reads = views, .writes = views + 4}, 5); });
        Numbers want = empty;
        for (UINT i = 0; i < kCount; ++i)
            for (UINT k = 0; k < size; ++k) want[(kFirstWrite + kCount - 1 - i) * size + k] = words[(kFirstRead + i) * size + k];
        ExpectSame(lab.Get(to.Get(), want.size()), want, std::string("a buffer of values, ") + name);
    }
    for (const auto& [format, name] : formats) {
        if (format == DXGI_FORMAT_R32_FLOAT) continue;  // it has only one colour to swap
        const Numbers words = content(format);
        const UINT size = Lab::PixelSize(format), views = lab.Take();
        const auto both = lab.Buffer(words);
        lab.WriteValues(views, both.Get(), format, kFirstWrite, kCount);
        lab.Do([&] { lab.Dispatch("typed_reload_cs", {.numbers = {kCount}, .writes = views}, 5); });
        Numbers want = words;
        auto* bytes = reinterpret_cast<uint8_t*>(want.data());
        for (UINT i = kFirstWrite; i < kFirstWrite + kCount; ++i)
            for (UINT k = 0; k < 2; ++k) std::swap_ranges(bytes + i * size + k * size / 4, bytes + i * size + (k + 1) * size / 4, bytes + i * size + (3 - k) * size / 4);
        ExpectSame(lab.Get(both.Get(), want.size()), want, std::string("a buffer that is read and written, ") + name);
    }

    const Numbers words = Noise(kAll, 3);
    for (const bool is_signed : {false, true}) {
        const DXGI_FORMAT format = is_signed ? DXGI_FORMAT_R32_SINT : DXGI_FORMAT_R32_UINT;
        const auto from = lab.Buffer(words), to = lab.Buffer(kAll * 4);
        const UINT views = lab.Take(8);
        lab.ReadValues(views, from.Get(), format, kFirstRead, kCount);
        lab.WriteValues(views + 4, to.Get(), format, kFirstWrite, kCount + 1);
        lab.Do([&] { lab.Dispatch(is_signed ? "typed_int_cs" : "typed_uint_cs", {.numbers = {kCount, 12345}, .reads = views, .writes = views + 4}, 5); });
        Numbers want(kAll);
        for (UINT i = 0; i < kCount; ++i) want[kFirstWrite + kCount - 1 - i] = is_signed ? words[kFirstRead + i] - 12345 : words[kFirstRead + i] + 12345;
        want[kFirstWrite + kCount] = is_signed ? static_cast<uint32_t>(-39) : 820;  // the lowest of 0 to -39, and the sum of 1 to 40
        ExpectSame(lab.Get(to.Get(), kAll), want, is_signed ? "a buffer of signed integers, with atomic operations" : "a buffer of integers, with atomic operations");
    }

    // A gap of ours: Apple's converter cannot use a view that starts between two multiples of 16 bytes. It must not do
    // anything wrong then. Other engines write here.
    const auto from = lab.Buffer(words), to = lab.Buffer(kAll * 4);
    const UINT views = lab.Take(8);
    lab.ReadValues(views, from.Get(), DXGI_FORMAT_R32_UINT, 0, kAll);
    lab.WriteValues(views + 4, to.Get(), DXGI_FORMAT_R32_UINT, 5, kCount + 1);
    lab.Do([&] { lab.Dispatch("typed_uint_cs", {.numbers = {kCount}, .reads = views, .writes = views + 4}, 5); });
    ExpectSame(lab.Get(to.Get(), kAll), Numbers(kAll), "a view with a format that starts at an odd place writes nothing");
}

void TestTextures(Lab& lab) {
    // Make three mip levels, each from the one above. All values are multiples of 64, so no level has fractions.
    Numbers level(64 * 32);
    const Numbers noise = Noise(level.size(), 11);
    for (size_t i = 0; i < level.size(); ++i) level[i] = noise[i] & 0xc0c0c0c0;
    const auto texture = lab.Texture(DXGI_FORMAT_R8G8B8A8_UNORM, 64, 32, 7);
    lab.SetPicture(texture.Get(), 0, level);
    const UINT views = lab.Take(24);
    for (UINT i = 0; i < 3; ++i) {
        lab.ReadTexture(views + i * 8, texture.Get(), i);
        lab.WriteTexture(views + i * 8 + 4, texture.Get(), i + 1);
    }
    lab.Do([&] {
        for (UINT i = 0; i < 3; ++i) {
            lab.Transition(texture.Get(), kWritten, kRead, i);
            lab.Dispatch("shrink_cs", {.reads = views + i * 8, .writes = views + i * 8 + 4}, (32 >> i) / 8 ? (32 >> i) / 8 : 1, (16 >> i) / 8 ? (16 >> i) / 8 : 1);
            lab.Wait(texture.Get());
        }
        for (UINT i = 0; i < 3; ++i) lab.Transition(texture.Get(), kRead, kWritten, i);
    });
    bool good = true;
    for (UINT i = 1; i <= 3; ++i) {
        const UINT width = 64 >> i, height = 32 >> i;
        Numbers want(width * height);
        for (UINT y = 0; y < height; ++y)
            for (UINT x = 0; x < width; ++x)
                for (UINT shift = 0; shift < 32; shift += 8) {
                    uint32_t sum = 0;
                    for (UINT k = 0; k < 4; ++k) sum += level[(y * 2 + k / 2) * width * 2 + x * 2 + k % 2] >> shift & 255;
                    want[y * width + x] |= sum / 4 << shift;
                }
        good &= lab.GetPicture(texture.Get(), i) == want;
        level = want;
    }
    Expect(good, "a compute shader makes three mip levels, each from the one before");

    // The same with one level in every other format, with whole numbers as floats.
    const struct { DXGI_FORMAT format; const char* name; UINT channels; } formats[] = {{DXGI_FORMAT_R32G32B32A32_FLOAT, "RGBA, float", 4}, {DXGI_FORMAT_R16G16B16A16_FLOAT, "RGBA, half", 4}, {DXGI_FORMAT_R32_FLOAT, "R, float", 1}};
    for (const auto& [format, name, channels] : formats) {
        const bool half = format == DXGI_FORMAT_R16G16B16A16_FLOAT;
        const auto pack = [&](const std::vector<float>& values) {
            Numbers words;
            for (size_t i = 0; i < values.size(); i += half ? 2 : 1) {
                uint32_t word[2] = {};
                for (size_t k = 0; k < (half ? 2 : 1); ++k) {
                    memcpy(&word[k], &values[i + k], 4);
                    if (half) word[k] = values[i + k] == 0 ? 0 : (word[k] >> 13) - (112 << 10);  // these numbers have few digits, so this is exact
                }
                words.push_back(half ? word[0] | word[1] << 16 : word[0]);
            }
            return words;
        };
        std::vector<float> all(16 * 16 * channels), quarter(8 * 8 * channels);
        for (size_t i = 0; i < all.size(); ++i) all[i] = static_cast<float>(noise[i] % 200);
        for (size_t y = 0; y < 8; ++y)
            for (size_t x = 0; x < 8; ++x)
                for (size_t c = 0; c < channels; ++c)
                    for (size_t k = 0; k < 4; ++k) quarter[(y * 8 + x) * channels + c] += all[((y * 2 + k / 2) * 16 + x * 2 + k % 2) * channels + c] * 0.25f;
        const auto one = lab.Texture(format, 16, 16, 2);
        lab.SetPicture(one.Get(), 0, pack(all));
        const UINT view = lab.Take(8);
        lab.ReadTexture(view, one.Get(), 0);
        lab.WriteTexture(view + 4, one.Get(), 1);
        lab.Do([&] {
            lab.Transition(one.Get(), kWritten, kRead, 0);
            lab.Dispatch("shrink_cs", {.reads = view, .writes = view + 4}, 1);
            lab.Transition(one.Get(), kRead, kWritten, 0);
        });
        ExpectSame(lab.GetPicture(one.Get(), 1), pack(quarter), std::string("a texture that is read, and one that is written, ") + name);
    }

    const Numbers picture = Noise(24 * 16, 5);
    const auto swapped = lab.Texture(DXGI_FORMAT_R8G8B8A8_UNORM, 24, 16, 1);
    lab.SetPicture(swapped.Get(), 0, picture);
    const UINT swap = lab.Take();
    lab.WriteTexture(swap, swapped.Get());
    lab.Do([&] { lab.Dispatch("swap_cs", {.writes = swap}, 3, 2); });
    Numbers want;
    for (const uint32_t p : picture) want.push_back((p & 0xff00ff00) | (p & 255) << 16 | (p >> 16 & 255));
    ExpectSame(lab.GetPicture(swapped.Get()), want, "a texture that is read and written");

    // Integers. Each thread also reads a second texture.
    for (const bool is_signed : {false, true}) {
        const DXGI_FORMAT format = is_signed ? DXGI_FORMAT_R32_SINT : DXGI_FORMAT_R32_UINT;
        const auto votes = lab.Texture(format, 8, 8, 1), weights = lab.Texture(format, 8, 8, 1);
        Numbers weight(64);
        for (uint32_t i = 0; i < 64; ++i) weight[i] = is_signed ? static_cast<uint32_t>(-3 * static_cast<int32_t>(i)) : i * 3;
        lab.SetPicture(votes.Get(), 0, Numbers(64, 5));
        lab.SetPicture(weights.Get(), 0, weight);
        const UINT vote = lab.Take(8);
        lab.ReadTexture(vote, weights.Get());
        lab.WriteTexture(vote + 4, votes.Get());
        lab.Do([&] {
            lab.Transition(weights.Get(), kWritten, kRead);
            lab.Dispatch(is_signed ? "lowest_cs" : "votes_cs", {.numbers = {8, 8}, .reads = vote, .writes = vote + 4}, 5, 5);
            lab.Transition(weights.Get(), kRead, kWritten);
        });
        want.assign(64, 5);
        for (uint32_t y = 0; y < 40; ++y)
            for (uint32_t x = 0; x < 40; ++x) {
                uint32_t& pixel = want[y % 8 * 8 + x % 8];
                const uint32_t w = weight[y % 8 * 8 + x % 8];
                pixel = is_signed ? static_cast<uint32_t>(std::min(static_cast<int32_t>(pixel), static_cast<int32_t>(w) - static_cast<int32_t>(x * 1000 + y))) : pixel + x * 1000 + y + w;
            }
        ExpectSame(lab.GetPicture(votes.Get()), want, is_signed ? "1600 threads look for the lowest number for each pixel" : "1600 threads add to the pixels of a texture");
    }

    // Both samplers, on the second level of a texture, in every format that can be mixed.
    const float expected[8][4] = {{0, 0, 0, 1}, {0.5f, 0, 0, 1}, {1, 0, 0, 1}, {0.5f, 0.5f, 0, 1}, {0, 1, 0, 1}, {0.5f, 1, 0.5f, 0.5f}, {1, 1, 1, 0}, {1, 1, 1, 0}};
    constexpr uint32_t kOne = 0x3f800000;
    const struct { DXGI_FORMAT format; const char* name; Numbers words; } samples[] = {
        {DXGI_FORMAT_R8G8B8A8_UNORM, "RGBA, 8 bits", {0xff000000, 0xff0000ff, 0xff00ff00, 0x00ffffff}},
        {DXGI_FORMAT_R16G16B16A16_FLOAT, "RGBA, half", {0, 0x3c000000, 0x3c00, 0x3c000000, 0x3c000000, 0x3c000000, 0x3c003c00, 0x3c00}},
        {DXGI_FORMAT_R32G32B32A32_FLOAT, "RGBA, float", {0, 0, 0, kOne, kOne, 0, 0, kOne, 0, kOne, 0, kOne, kOne, kOne, kOne, 0}},
        {DXGI_FORMAT_R32_FLOAT, "R, float", {0, kOne, 0, kOne}},
    };
    for (const auto& [format, name, words] : samples) {
        const auto sampled = lab.Texture(format, 8, 2, 2);
        lab.SetPicture(sampled.Get(), 1, words);
        const auto colors = lab.Buffer(8 * 16);
        const UINT sample = lab.Take(8);
        lab.ReadTexture(sample, sampled.Get(), 0, 2);
        lab.WriteItems(sample + 4, colors.Get(), 16, 0, 8);
        lab.Do([&] {
            lab.Transition(sampled.Get(), kWritten, kRead);
            lab.Dispatch("sample_cs", {.numbers = {4, 1}, .reads = sample, .writes = sample + 4}, 1);
            lab.Transition(sampled.Get(), kRead, kWritten);
        });
        const auto got = lab.Get<float>(colors.Get(), 32);
        good = true;
        for (size_t i = 0; i < 32; ++i) {
            const float want_color = format == DXGI_FORMAT_R32_FLOAT && i % 4 ? static_cast<float>(i % 4 == 3) : expected[i / 4][i % 4];  // missing colours are 0, 0 and 1
            good &= std::abs(got[i] - want_color) <= (i / 4 % 2 ? 1.0f / 255 : 0);  // mixing may round
        }
        Expect(good, std::string("a compute shader uses both kinds of samplers and picks a mip level, ") + name);
    }
}

void TestLists(Lab& lab) {
    constexpr UINT kItems = 100;
    Numbers items;
    for (uint32_t i = 0; i < kItems; ++i) items.insert(items.end(), {i, i * i});
    const auto waiting = lab.Buffer(items), kept = lab.Buffer(kItems * 8 + 80), tickets = lab.Buffer(kItems * 4), counters = lab.Buffer(3 * 4096);
    const uint32_t start = kItems, five = 5;
    lab.Fill(counters.Get(), 4096, 4, &start);  // each counter has a place of its own
    lab.Fill(counters.Get(), 8192, 4, &five);
    const UINT views = lab.Take();
    lab.WriteItems(views, waiting.Get(), 8, 0, kItems, counters.Get(), 4096);
    lab.WriteItems(views + 1, kept.Get(), 8, 2, kItems, counters.Get(), 8192);
    lab.WriteItems(views + 2, tickets.Get(), 4, 0, kItems, counters.Get(), 0);
    lab.Do([&] { lab.Dispatch("sort_cs", {.numbers = {kItems}, .writes = views}, 7); });
    const Numbers count = lab.Get(counters.Get(), 3 * 1024);
    Expect(count[0] == 100 && count[1024] == 0 && count[2048] == 5 + 34, "100 items are taken, 34 are kept, and the counters know it");
    auto got = lab.Get<uint64_t>(kept.Get(), 2 + 5 + 34 + 1);  // the view starts at item 2, and the counter at 5
    Expect(!got[0] && !got[6] && !got[41], "nothing is written before the start or after the end");
    std::vector<uint64_t> want;
    for (uint64_t i = 0; i < kItems; i += 3) want.push_back(i | i * i * 2 << 32);
    got = {got.begin() + 7, got.begin() + 41};
    std::sort(got.begin(), got.end(), [](uint64_t a, uint64_t b) { return static_cast<uint32_t>(a) < static_cast<uint32_t>(b); });
    ExpectSame(got, want, "every kept item is there once");
    Numbers numbers = lab.Get(tickets.Get(), kItems), all;
    std::sort(numbers.begin(), numbers.end());
    for (uint32_t i = 0; i < kItems; ++i) all.push_back(i);
    ExpectSame(numbers, all, "every item was taken once");
}

void TestSizes(Lab& lab) {
    const auto buffer = lab.Buffer(4096), answers = lab.Buffer(64);
    const auto texture = lab.Texture(DXGI_FORMAT_R8G8B8A8_UNORM, 64, 32, 7);
    const UINT views = lab.Take(8);
    lab.ReadItems(views, buffer.Get(), 28, 2, 11);
    lab.ReadBytes(views + 1, buffer.Get(), 32, 160);
    lab.ReadValues(views + 2, buffer.Get(), DXGI_FORMAT_R8G8B8A8_UNORM, 4, 21);
    lab.ReadTexture(views + 3, texture.Get(), 1, 3);
    lab.WriteItems(views + 4, answers.Get(), 4, 0, 16);
    lab.WriteBytes(views + 5, buffer.Get(), 1024, 96);
    lab.WriteValues(views + 6, buffer.Get(), DXGI_FORMAT_R32_UINT, 516, 13);
    lab.WriteTexture(views + 7, texture.Get(), 2);
    lab.Do([&] { lab.Dispatch("sizes_cs", {.reads = views, .writes = views + 4}, 1); });
    ExpectSame(lab.Get(answers.Get(), 13), {11, 28, 160, 21, 32, 16, 3, 96, 13, 16, 8, 16, 4}, "shaders can ask how large each kind of view is");
}

void TestBounds(Lab& lab) {
    constexpr UINT kSmall = 10;
    const Numbers sevens(4096, 7);
    const auto from = lab.Buffer(sevens), to = lab.Buffer(sevens), answers = lab.Buffer(128);
    const auto texture = lab.Texture(DXGI_FORMAT_R8G8B8A8_UNORM, kSmall, 1, 1);
    lab.SetPicture(texture.Get(), 0, Numbers(kSmall, 0xffffffff));
    const UINT views = lab.Take(8);
    lab.ReadItems(views, from.Get(), 4, 100, kSmall);
    lab.ReadBytes(views + 1, from.Get(), 800, kSmall * 4);
    lab.ReadValues(views + 2, from.Get(), DXGI_FORMAT_R32_UINT, 304, kSmall);
    lab.ReadTexture(views + 3, texture.Get());
    lab.WriteItems(views + 4, answers.Get(), 4, 0, 32);
    lab.WriteItems(views + 5, to.Get(), 4, 100, kSmall);
    lab.WriteBytes(views + 6, to.Get(), 800, kSmall * 4);
    lab.WriteValues(views + 7, to.Get(), DXGI_FORMAT_R32_UINT, 304, kSmall);
    // The buffers go on behind the end of the views, so a shader that is not stopped finds sevens there.
    lab.Do([&] {
        lab.Transition(texture.Get(), kWritten, kRead);
        lab.Dispatch("bounds_cs", {.numbers = {kSmall, 1000}, .reads = views, .writes = views + 4}, 1);
        lab.Transition(texture.Get(), kRead, kWritten);
    });
    Numbers want(32);
    for (size_t i = 7; i < want.size(); i += 8) want[i] = 21;
    ExpectSame(lab.Get(answers.Get(), 32), want, "reading beyond the end of seven kinds of views gives 0");
    ExpectSame(lab.Get(to.Get(), 4096), sevens, "writing beyond the end changes nothing");

    // Views without a resource, which programs use for places that they do not need.
    const UINT empty = lab.Take(8);
    lab.ReadItems(empty, nullptr, 4, 0, kSmall);
    lab.Read(empty + 1, nullptr, Lab::ReadDesc(DXGI_FORMAT_R32_TYPELESS, 0, kSmall, 0, D3D12_BUFFER_SRV_FLAG_RAW));
    lab.ReadValues(empty + 2, nullptr, DXGI_FORMAT_R32_UINT, 0, kSmall);
    D3D12_SHADER_RESOURCE_VIEW_DESC no_texture = {};
    no_texture.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    no_texture.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    no_texture.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    no_texture.Texture2D.MipLevels = 1;
    lab.Read(empty + 3, nullptr, no_texture);
    lab.WriteItems(empty + 4, answers.Get(), 4, 0, 32);
    lab.WriteItems(empty + 5, nullptr, 4, 0, kSmall);
    lab.Write(empty + 6, nullptr, Lab::WriteDesc(DXGI_FORMAT_R32_TYPELESS, 0, kSmall, 0, 0, D3D12_BUFFER_UAV_FLAG_RAW));
    lab.WriteValues(empty + 7, nullptr, DXGI_FORMAT_R32_UINT, 0, kSmall);
    lab.Fill(answers.Get(), 0, 128, sevens.data());
    lab.Do([&] { lab.Dispatch("bounds_cs", {.numbers = {1, 1}, .reads = empty, .writes = empty + 4}, 1); });
    ExpectSame(lab.Get(answers.Get(), 32), Numbers(32), "empty views of seven kinds read as 0 and swallow what is written");
}

// ---- The order of work ----

Numbers Chain(Numbers halves, uint32_t steps, uint32_t work, uint32_t first = 0) {
    for (uint32_t step = first; step < first + steps; ++step) {
        const uint32_t from = step % 2 * 64, to = 64 - from;
        Numbers next(64);
        for (uint32_t t = 0; t < 64; ++t) {
            uint32_t value = halves[from + (t + 1) % 64];
            for (uint32_t i = 0; i < t * work; ++i) value = value * 1664525u + 1013904223u;
            next[t] = value ^ step * 977;
        }
        std::copy(next.begin(), next.end(), halves.begin() + to);
    }
    return halves;
}

// What "resource binding tier 2" promises: a table of all 1000000 textures and buffers in a heap, all 2048 samplers, 14
// constant buffers and 64 writable views. Most places are empty, and the shader uses some from the start to the end.
void TestManyDescriptors(Lab& lab) {
    D3D12_FEATURE_DATA_D3D12_OPTIONS options = {};
    Need(lab.device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS, &options, sizeof options), "the options");
    Expect(options.ResourceBindingTier >= D3D12_RESOURCE_BINDING_TIER_2, "resource binding tier 2");
    constexpr UINT kAll = 1000000, kSamplers = 2048, kOthers = 500001, kThreads = 64;
    const D3D12_DESCRIPTOR_RANGE reads = {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, UINT_MAX, 0, 1, 0}, samplers = {D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER, kSamplers, 0, 1, 0};
    const D3D12_DESCRIPTOR_RANGE others[] = {{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 2, 0}, {D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 64, 0, 1, 1}, {D3D12_DESCRIPTOR_RANGE_TYPE_CBV, 14, 0, 1, 65}};
    D3D12_ROOT_PARAMETER parameters[3] = {};
    const D3D12_ROOT_DESCRIPTOR_TABLE tables[] = {{1, &reads}, {3, others}, {1, &samplers}};
    for (int i = 0; i < 3; ++i) parameters[i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE, parameters[i].DescriptorTable = tables[i];
    const D3D12_ROOT_SIGNATURE_DESC desc = {3, parameters, 0, nullptr, D3D12_ROOT_SIGNATURE_FLAG_NONE};
    ComPtr<ID3DBlob> blob;
    ComPtr<ID3D12RootSignature> root;
    Need(D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, nullptr), "D3D12SerializeRootSignature");
    Need(lab.device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&root)), "a root signature with very large tables");
    const Bytes code = Load("compute.many_cs.dxil");
    D3D12_COMPUTE_PIPELINE_STATE_DESC pipeline_desc = {};
    pipeline_desc.pRootSignature = root.Get();
    pipeline_desc.CS = {code.data(), code.size()};
    ComPtr<ID3D12PipelineState> pipeline;
    Need(lab.device->CreateComputePipelineState(&pipeline_desc, IID_PPV_ARGS(&pipeline)), "a pipeline with very large tables");
    ComPtr<ID3D12DescriptorHeap> views, many;
    const D3D12_DESCRIPTOR_HEAP_DESC views_desc = {kViews, kAll, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0}, many_desc = {D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER, kSamplers, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0};
    Need(lab.device->CreateDescriptorHeap(&views_desc, IID_PPV_ARGS(&views)), "a heap for 1000000 views");
    Need(lab.device->CreateDescriptorHeap(&many_desc, IID_PPV_ARGS(&many)), "a heap for 2048 samplers");
    const SIZE_T step = lab.device->GetDescriptorHandleIncrementSize(kViews), sampler_step = lab.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
    const auto at = [&](UINT place) { return D3D12_CPU_DESCRIPTOR_HANDLE{views->GetCPUDescriptorHandleForHeapStart().ptr + place * step}; };

    const Numbers numbers = Noise(kThreads * 4, 91), constants = Noise(14 * 64, 92);
    const auto from = lab.Buffer(numbers), factors = lab.Buffer(constants), to = lab.Buffer(kThreads * 16);
    for (UINT i = 0; i < kThreads; ++i) {
        const auto read = Lab::ReadDesc(DXGI_FORMAT_R32_TYPELESS, i * 4, 4, 0, D3D12_BUFFER_SRV_FLAG_RAW);
        const auto write = Lab::WriteDesc(DXGI_FORMAT_R32_TYPELESS, i * 4, 4, 0, 0, D3D12_BUFFER_UAV_FLAG_RAW);
        lab.device->CreateShaderResourceView(from.Get(), &read, at(i * 15872));
        lab.device->CreateUnorderedAccessView(to.Get(), nullptr, &write, at(kOthers + 1 + i));
    }
    for (UINT i = 0; i < 14; ++i) {
        const D3D12_CONSTANT_BUFFER_VIEW_DESC view = {factors->GetGPUVirtualAddress() + i * 256, 256};
        lab.device->CreateConstantBufferView(&view, at(kOthers + 65 + i));
    }
    const auto picture = Make(lab.device, D3D12_HEAP_TYPE_DEFAULT, TargetDesc(), kCommon);
    lab.device->CreateShaderResourceView(picture.Get(), nullptr, at(kOthers));
    for (UINT i = 0; i < kSamplers; ++i) {  // 900 different ones, because an M2 has room for 1024. Outside of the picture, every other one is white
        D3D12_SAMPLER_DESC sampler = {};
        sampler.Filter = D3D12_FILTER_MIN_MAG_MIP_POINT;
        sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_BORDER;
        for (float& c : sampler.BorderColor) c = i % 2 ? 1.0f : 0.0f;
        sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
        sampler.MaxLOD = static_cast<float>(i % 900);
        lab.device->CreateSampler(&sampler, {many->GetCPUDescriptorHandleForHeapStart().ptr + i * sampler_step});
    }
    lab.Do([&] {
        ID3D12DescriptorHeap* heaps[] = {views.Get(), many.Get()};
        lab.list->SetDescriptorHeaps(2, heaps);
        lab.list->SetComputeRootSignature(root.Get());
        lab.list->SetPipelineState(pipeline.Get());
        const auto start = views->GetGPUDescriptorHandleForHeapStart();
        lab.list->SetComputeRootDescriptorTable(0, start);
        lab.list->SetComputeRootDescriptorTable(1, {start.ptr + kOthers * step});
        lab.list->SetComputeRootDescriptorTable(2, many->GetGPUDescriptorHandleForHeapStart());
        lab.list->Dispatch(1, 1, 1);
    });
    const Numbers got = lab.Get(to.Get(), kThreads * 4);
    int right = 0, white = 0;
    for (UINT i = 0; i < kThreads; ++i) {
        right += got[i * 4] == numbers[i * 4] + constants[i % 14 * 64];
        white += got[i * 4 + 1] == (i * 32 + i % 31) % 2 * 2;
    }
    Expect(right == static_cast<int>(kThreads), "a shader reaches views at 64 places of a heap for 1000000, " + std::to_string(right) + " right");
    Expect(white == static_cast<int>(kThreads), "and 2048 samplers, " + std::to_string(white) + " right");
}

void TestOrder(Lab& lab) {
    const Numbers start = Noise(128, 21);
    const auto chain = lab.Buffer(start);
    const auto step = [&](uint32_t i) { lab.Dispatch("chain_cs", {.numbers = {i % 2, i * 977, 16}, .target = chain->GetGPUVirtualAddress()}, 1); lab.Wait(chain.Get()); };
    lab.Do([&] { for (uint32_t i = 0; i < 300; ++i) step(i); });
    ExpectSame(lab.Get(chain.Get(), 128), Chain(start, 300, 16), "300 calculations in one list, each with the result of the one before");

    // Calculations and copies take turns. Each needs what the other has just written.
    lab.Fill(chain.Get(), 0, 512, start.data());
    const auto other = lab.Buffer(512);
    lab.Do([&] {
        for (uint32_t i = 0; i < 60; ++i) {
            step(i);
            const UINT64 half = (1 - i % 2) * 256;
            lab.Transition(chain.Get(), kWritten, kFrom);
            lab.Transition(other.Get(), i ? kFrom : kCommon, kTo);
            lab.list->CopyBufferRegion(other.Get(), 0, chain.Get(), half, 256);
            lab.Transition(chain.Get(), kFrom, kTo);
            lab.Transition(other.Get(), kTo, kFrom);
            lab.list->CopyBufferRegion(chain.Get(), half + 4, other.Get(), 0, 252);  // moves the numbers by one place
            lab.Transition(chain.Get(), kTo, kWritten);
        }
    });
    Numbers want = start;
    for (uint32_t i = 0; i < 60; ++i) {
        want = Chain(want, 1, 16, i);
        const uint32_t half = 64 - i % 2 * 64;
        std::copy_backward(want.begin() + half, want.begin() + half + 63, want.begin() + half + 64);
    }
    ExpectSame(lab.Get(chain.Get(), 128), want, "calculations and copies wait for each other 60 times");
}

// ---- Clears ----

void TestClears(Lab& lab) {
    const auto clear = [&](UINT view, ID3D12Resource* resource, const std::array<uint32_t, 4>& values) { lab.list->ClearUnorderedAccessViewUint(lab.GpuAt(view), lab.At(lab.hidden, view), resource, values.data(), 0, nullptr); };
    const auto clear_float = [&](UINT view, ID3D12Resource* resource, const std::array<float, 4>& values) { lab.list->ClearUnorderedAccessViewFloat(lab.GpuAt(view), lab.At(lab.hidden, view), resource, values.data(), 0, nullptr); };
    const auto bits = [](float f) { uint32_t word; memcpy(&word, &f, 4); return word; };

    // A part of a buffer. Everything around it must stay.
    const auto part = [&](const char* what, DXGI_FORMAT format, bool raw, const std::function<void(UINT, ID3D12Resource*)>& record, const Numbers& value) {
        const Numbers sevens(512, 7);
        const auto buffer = lab.Buffer(sevens);
        const UINT view = lab.Take(1), size = static_cast<UINT>(value.size());
        if (raw) lab.WriteBytes(view, buffer.Get(), 32, 400);
        else lab.WriteValues(view, buffer.Get(), format, 8, 50);
        lab.Do([&] { record(view, buffer.Get()); });
        Numbers want = sevens;
        for (UINT i = 0; i < (raw ? 100 : 50 * size); ++i) want[(raw ? 8 : 8 * size) + i] = value[i % size];
        ExpectSame(lab.Get(buffer.Get(), 512), want, std::string("clearing ") + what);
    };
    part("plain bytes", DXGI_FORMAT_UNKNOWN, true, [&](UINT v, auto* b) { clear(v, b, {0x12345678, 1, 2, 3}); }, {0x12345678});
    part("integers", DXGI_FORMAT_R32_UINT, false, [&](UINT v, auto* b) { clear(v, b, {0xfffffffe, 1, 2, 3}); }, {0xfffffffe});
    part("signed integers", DXGI_FORMAT_R32_SINT, false, [&](UINT v, auto* b) { clear(v, b, {0xfffffffe, 1, 2, 3}); }, {0xfffffffe});
    part("colours with floats", DXGI_FORMAT_R8G8B8A8_UNORM, false, [&](UINT v, auto* b) { clear_float(v, b, {0.2f, 0.4f, 2, -1}); }, {0x00ff6633});
    part("colours with their bits", DXGI_FORMAT_R8G8B8A8_UNORM, false, [&](UINT v, auto* b) { clear(v, b, {1, 2, 3, 0x1fe}); }, {0xfe030201});
    part("four floats", DXGI_FORMAT_R32G32B32A32_FLOAT, false, [&](UINT v, auto* b) { clear_float(v, b, {1.5f, -2, 1e30f, 0.1f}); }, {bits(1.5f), bits(-2), bits(1e30f), bits(0.1f)});
    part("four floats with their bits", DXGI_FORMAT_R32G32B32A32_FLOAT, false, [&](UINT v, auto* b) { clear(v, b, {bits(0.25f), bits(-7), 0, bits(3)}); }, {bits(0.25f), bits(-7), 0, bits(3)});
    part("one float with its bits", DXGI_FORMAT_R32_FLOAT, false, [&](UINT v, auto* b) { clear(v, b, {bits(0.3f), 1, 1, 1}); }, {bits(0.3f)});
    part("half floats", DXGI_FORMAT_R16G16B16A16_FLOAT, false, [&](UINT v, auto* b) { clear_float(v, b, {1, -2, 0.5f, 65504}); }, {0xc0003c00, 0x7bff3800});
    part("half floats with their bits", DXGI_FORMAT_R16G16B16A16_FLOAT, false, [&](UINT v, auto* b) { clear(v, b, {0x3c00, 0x4c000, 0x3800, 0x4400}); }, {0xc0003c00, 0x44003800});

    // One level of a texture.
    const Numbers nines(64 * 64, 0x09090909);
    const auto texture = lab.Texture(DXGI_FORMAT_R8G8B8A8_UNORM, 64, 64, 4);
    for (UINT level = 0; level < 4; ++level) lab.SetPicture(texture.Get(), level, nines);
    const UINT view = lab.Take(2);
    lab.WriteTexture(view, texture.Get(), 2);
    lab.Do([&] { clear_float(view, texture.Get(), {1, 0.2f, 0, 0.4f}); });
    bool good = true;
    for (UINT level = 0; level < 4; ++level) good &= lab.GetPicture(texture.Get(), level) == Numbers((64u >> level) * (64u >> level), level == 2 ? 0x660033ff : 0x09090909);
    Expect(good, "clearing one level of a texture leaves the others alone");
    const auto numbers = lab.Texture(DXGI_FORMAT_R32_UINT, 20, 10, 1);
    lab.WriteTexture(view + 1, numbers.Get());
    lab.Do([&] { clear(view + 1, numbers.Get(), {0xdeadbeef, 0, 0, 0}); });
    ExpectSame(lab.GetPicture(numbers.Get()), Numbers(200, 0xdeadbeef), "clearing a texture of integers");

    // In order with the calculations around it.
    const Numbers start = Noise(128, 22);
    const auto chain = lab.Buffer(start);
    const UINT half = lab.Take(1);
    lab.WriteBytes(half, chain.Get(), 256, 256);
    lab.Do([&] {
        for (uint32_t i = 0; i < 20; ++i) {
            lab.Dispatch("chain_cs", {.numbers = {i % 2, i * 977, 16}, .target = chain->GetGPUVirtualAddress()}, 1);
            lab.Wait(chain.Get());
            if (i % 4 != 2) continue;  // these steps write to the second half
            clear(half, chain.Get(), {i, 0, 0, 0});
            lab.Wait(chain.Get());
        }
    });
    Numbers want = start;
    for (uint32_t i = 0; i < 20; ++i) {
        want = Chain(want, 1, 16, i);
        if (i % 4 == 2) std::fill(want.begin() + 64, want.end(), i);
    }
    ExpectSame(lab.Get(chain.Get(), 128), want, "clears and calculations wait for each other");
}

// ---- Drawing ----

uint32_t Area(const Rectangle& r) { return static_cast<uint32_t>((r.right - r.left) * (r.bottom - r.top)); }
std::vector<Rectangle> Rectangles(size_t count) {  // different sizes and places, none larger than 60 pixels
    std::vector<Rectangle> result;
    const Numbers noise = Noise(count * 4, 77);
    for (size_t i = 0; i < count; ++i) {
        const uint32_t* n = &noise[i * 4];
        const float x = static_cast<float>(n[0] % 260), y = static_cast<float>(n[1] % 140);
        result.push_back({x, y, x + static_cast<float>(1 + n[2] % 60), y + static_cast<float>(1 + n[3] % 60)});
    }
    return result;
}

void TestPixelWrites(Lab& lab, Stage& stage) {
    // The second rectangle is behind the first, which hides 20 x 50 of its pixels.
    const std::vector<Rectangle> two = {{10, 10, 60, 90}, {40, 40, 140, 100}};
    const auto rectangles = lab.Buffer(two), counts = lab.Buffer(64);
    const auto draw = [&](const char* pixel) {
        lab.Fill(counts.Get(), 0, 64, nullptr);
        lab.Do([&] {
            stage.Clear();
            stage.Start("rect_vs", pixel, rectangles->GetGPUVirtualAddress(), counts->GetGPUVirtualAddress());
            stage.Draw(0, 0.3f);
            stage.Draw(1, 0.6f);
        });
        return lab.Get(counts.Get(), 3);
    };
    ExpectSame(draw("count_ps"), {4000, 6000, 0}, "a pixel shader that writes runs for hidden pixels, too");
    ExpectSame(draw("early_ps"), {4000, 5000, 0}, "and not when it asks for the depth test first");

    // Drawing and calculating in one list. The copy must see all pixels, and the second drawing must see the copy.
    const auto copies = lab.Buffer(1024);
    lab.Fill(counts.Get(), 0, 64, nullptr);
    lab.Do([&] {
        lab.Transition(copies.Get(), kCommon, kWritten);
        for (uint32_t i = 0; i < 20; ++i) {
            if (i) lab.Transition(counts.Get(), kRead, kWritten);
            stage.Clear();
            stage.Start("rect_vs", "count_ps", rectangles->GetGPUVirtualAddress(), counts->GetGPUVirtualAddress());
            stage.Draw(0, 0.5f, 2);
            lab.Transition(counts.Get(), kWritten, kRead);
            lab.Dispatch("copy_cs", {.numbers = {2}, .source = counts->GetGPUVirtualAddress(), .target = copies->GetGPUVirtualAddress() + i * 16}, 1);
        }
    });
    Numbers want(80);
    for (uint32_t i = 0; i < 20; ++i) want[i * 4] = 4000 * (i + 1), want[i * 4 + 1] = 6000 * (i + 1);
    ExpectSame(lab.Get(copies.Get(), 80), want, "drawing and calculating take turns 20 times");

    // Draws in one pass, each with the numbers that the one before has written. Only the barrier keeps them in order.
    const std::vector<Rectangle> row = {{0, 0, 64, 1}};
    const Numbers start = Noise(128, 41);
    const auto row_buffer = lab.Buffer(row), chain = lab.Buffer(start);
    lab.Do([&] {
        stage.Clear();
        stage.Start("rect_vs", "chain_ps", row_buffer->GetGPUVirtualAddress(), chain->GetGPUVirtualAddress());
        lab.list->SetGraphicsRoot32BitConstant(0, 40, 1);
        for (uint32_t i = 0; i < 60; ++i) {
            lab.list->SetGraphicsRoot32BitConstant(0, i % 2, 6);
            lab.list->SetGraphicsRoot32BitConstant(0, i * 977, 7);
            lab.list->DrawInstanced(6, 1, 0, 0);
            lab.Wait(chain.Get());
        }
    });
    ExpectSame(lab.Get(chain.Get(), 128), Chain(start, 60, 40), "60 drawings to one target, each with the numbers of the one before");

    // Drawing goes on after a calculation without being told everything again.
    lab.Fill(counts.Get(), 0, 64, nullptr);
    lab.Fill(copies.Get(), 0, 64, nullptr);
    lab.Do([&] {
        stage.Clear();
        stage.Start("rect_vs", "count_ps", rectangles->GetGPUVirtualAddress(), counts->GetGPUVirtualAddress());
        stage.Draw(0);
        lab.Dispatch("copy_cs", {.numbers = {4}, .source = rectangles->GetGPUVirtualAddress(), .target = copies->GetGPUVirtualAddress()}, 1);
        lab.list->SetPipelineState(stage.Pipeline("rect_vs", "count_ps"));
        lab.list->DrawInstanced(6, 1, 0, 0);
        lab.list->SetPipelineState(lab.Compute("copy_cs"));
        lab.list->SetComputeRootUnorderedAccessView(5, copies->GetGPUVirtualAddress() + 32);
        lab.list->Dispatch(1, 1, 1);
    });
    ExpectSame(lab.Get(counts.Get(), 2), {8000, 0}, "drawing keeps its arguments over a calculation");
    Numbers twice(12);
    memcpy(&twice[0], &two[0], 16);
    memcpy(&twice[8], &two[0], 16);
    ExpectSame(lab.Get(copies.Get(), 12), twice, "and the other way round");

    // A target that is only cleared, and then read by a calculation.
    auto target_desc = TargetDesc();
    target_desc.Width = target_desc.Height = 16;
    const auto target = Make(lab.device, D3D12_HEAP_TYPE_DEFAULT, target_desc, D3D12_RESOURCE_STATE_RENDER_TARGET);
    ComPtr<ID3D12DescriptorHeap> heap;
    const D3D12_DESCRIPTOR_HEAP_DESC heap_desc = {D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
    Need(lab.device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&heap)), "CreateDescriptorHeap");
    const auto view = heap->GetCPUDescriptorHandleForHeapStart();
    lab.device->CreateRenderTargetView(target.Get(), nullptr, view);
    const auto smaller = lab.Texture(DXGI_FORMAT_R8G8B8A8_UNORM, 8, 8, 1);
    const UINT views = lab.Take(8);
    lab.ReadTexture(views, target.Get());
    lab.WriteTexture(views + 4, smaller.Get());
    lab.Do([&] {
        for (const float blue : {0.0f, 1.0f}) {
            const float color[4] = {1, 0.2f, blue, 0.4f};
            lab.list->ClearRenderTargetView(view, color, 0, nullptr);
            lab.Transition(target.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, kRead);
            lab.Dispatch("shrink_cs", {.reads = views, .writes = views + 4}, 1);
            lab.Wait(smaller.Get());
            lab.Transition(target.Get(), kRead, D3D12_RESOURCE_STATE_RENDER_TARGET);
        }
    });
    ExpectSame(lab.GetPicture(smaller.Get()), Numbers(64, 0x66ff33ff), "a calculation reads a target that was only cleared");

    const auto notes = lab.Buffer(256);
    lab.Do([&] {
        stage.Clear();
        stage.Start("noting_vs", "plain_ps", rectangles->GetGPUVirtualAddress(), notes->GetGPUVirtualAddress(), 0, 0.5f, 10);
        lab.list->DrawInstanced(6, 1, 12, 0);
    });
    want.assign(64, 0);
    for (uint32_t i = 0; i < 6; ++i) want[10 + i] = i * 3 + 1;
    ExpectSame(lab.Get(notes.Get(), 64), want, "a vertex shader that writes, and counts from 0 also in a later part of the vertices");
}

// ---- Commands in a buffer ----

D3D12_INDIRECT_ARGUMENT_DESC Argument(D3D12_INDIRECT_ARGUMENT_TYPE type) {
    D3D12_INDIRECT_ARGUMENT_DESC desc = {};
    desc.Type = type;
    return desc;
}
D3D12_INDIRECT_ARGUMENT_DESC ConstantArgument(UINT parameter, UINT offset, UINT count) {
    auto desc = Argument(D3D12_INDIRECT_ARGUMENT_TYPE_CONSTANT);
    desc.Constant = {parameter, offset, count};
    return desc;
}
D3D12_INDIRECT_ARGUMENT_DESC AddressArgument(D3D12_INDIRECT_ARGUMENT_TYPE type, UINT parameter) {
    auto desc = Argument(type);
    desc.ConstantBufferView.RootParameterIndex = parameter;  // the same place for all three kinds
    return desc;
}
HRESULT TrySignature(Lab& lab, UINT stride, const std::vector<D3D12_INDIRECT_ARGUMENT_DESC>& arguments, bool with_root, ComPtr<ID3D12CommandSignature>& result) {
    const D3D12_COMMAND_SIGNATURE_DESC desc = {stride, static_cast<UINT>(arguments.size()), arguments.data(), 0};
    return lab.device->CreateCommandSignature(&desc, with_root ? lab.root.Get() : nullptr, IID_PPV_ARGS(result.ReleaseAndGetAddressOf()));
}
ComPtr<ID3D12CommandSignature> Signature(Lab& lab, UINT stride, const std::vector<D3D12_INDIRECT_ARGUMENT_DESC>& arguments) {
    ComPtr<ID3D12CommandSignature> result;
    Need(TrySignature(lab, stride, arguments, arguments.size() > 1, result), "CreateCommandSignature");
    return result;
}

// What tally_cs adds up for one command.
void Tally(Numbers& tallies, uint32_t which, const std::array<uint32_t, 3>& groups, uint32_t weight, uint32_t factor, uint32_t source) {
    const uint32_t threads = groups[0] * groups[1] * groups[2] * 2;
    const auto sum = [](uint32_t n) { return n * (n + 1) / 2; };
    tallies[which * 4] += threads;
    tallies[which * 4 + 1] += sum(groups[0]) * sum(groups[1]) * sum(groups[2]) * 2 * weight;
    tallies[which * 4 + 2] += threads * factor;
    tallies[which * 4 + 3] += threads * source;
}

void TestIndirectDispatch(Lab& lab) {
    const std::vector<std::array<uint32_t, 3>> groups = {{2, 1, 1}, {0, 5, 1}, {3, 2, 1}, {1, 1, 4}};
    const uint32_t factors[4] = {3}, sources[4] = {50, 60, 70, 80};
    Numbers words(4 + 4 * 5, 0xffffffff);
    for (size_t i = 0; i < 4; ++i) std::copy(groups[i].begin(), groups[i].end(), words.begin() + 4 + static_cast<ptrdiff_t>(i * 5));
    const auto commands = lab.Buffer(words), tallies = lab.Buffer(64), factor = lab.Buffer(16, factors), source = lab.Buffer(16, sources);
    const Numbers count_words = {77, 0, 1, 3, 9};
    const auto counts = lab.Buffer(count_words);
    const auto simple = Signature(lab, 20, {Argument(D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH)});
    const Inputs in = {.numbers = {0, 10, 0, 0, 1}, .factors = factor->GetGPUVirtualAddress(), .source = source->GetGPUVirtualAddress(), .target = tallies->GetGPUVirtualAddress()};
    const auto run = [&](const char* what, UINT count_place, uint32_t used) {
        lab.Fill(tallies.Get(), 0, 64, nullptr);
        lab.Do([&] {
            lab.list->SetPipelineState(lab.Compute("tally_cs"));
            lab.Arguments(in);
            lab.list->ExecuteIndirect(simple.Get(), 4, commands.Get(), 16, count_place ? counts.Get() : nullptr, count_place * 4);
        });
        Numbers want(4);
        for (uint32_t i = 0; i < used; ++i) Tally(want, 0, groups[i], 10, 3, 60);
        ExpectSame(lab.Get(tallies.Get(), 4), want, what);
    };
    run("four calculations whose sizes lie in a buffer", 0, 4);
    run("their number lies in a buffer, too: none", 1, 0);
    run("one of them", 2, 1);
    run("three of them", 3, 3);
    run("and never more than the program allows", 4, 4);

    // Every command changes all it can. The addresses start at places that are no multiple of 8.
    constexpr uint32_t kCommands = 30;
    const auto rich = Signature(lab, 60, {ConstantArgument(0, 0, 2), ConstantArgument(0, 4, 1), AddressArgument(D3D12_INDIRECT_ARGUMENT_TYPE_CONSTANT_BUFFER_VIEW, 1), AddressArgument(D3D12_INDIRECT_ARGUMENT_TYPE_SHADER_RESOURCE_VIEW, 4),
                                          AddressArgument(D3D12_INDIRECT_ARGUMENT_TYPE_UNORDERED_ACCESS_VIEW, 5), Argument(D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH)});
    Numbers many_factors(kCommands * 64), many_sources(kCommands * 4), stream;
    for (uint32_t i = 0; i < kCommands; ++i) many_factors[i * 64] = i + 5;
    for (uint32_t i = 0; i < many_sources.size(); ++i) many_sources[i] = 1000 + i * 3;
    const auto factor_buffer = lab.Buffer(many_factors), source_buffer = lab.Buffer(many_sources), first = lab.Buffer(kCommands * 16), second = lab.Buffer(kCommands * 16);
    const auto address = [&](D3D12_GPU_VIRTUAL_ADDRESS a) { stream.insert(stream.end(), {static_cast<uint32_t>(a), static_cast<uint32_t>(a >> 32)}); };
    Numbers want_first(kCommands * 4), want_second(kCommands * 4);
    for (uint32_t i = 0; i < kCommands; ++i) {
        const std::array<uint32_t, 3> size = {1 + i % 3, 1 + i % 2, 1 + i % 4};
        stream.insert(stream.end(), {i, i + 1, i % 4});
        address(factor_buffer->GetGPUVirtualAddress() + i * 256);
        address(source_buffer->GetGPUVirtualAddress() + i * 16);
        address((i % 2 ? second : first)->GetGPUVirtualAddress());
        stream.insert(stream.end(), {size[0], size[1], size[2], 0xffffffff, 0xffffffff, 0xffffffff});
        if (i < 25) Tally(i % 2 ? want_second : want_first, i, size, i + 1, i + 5, 1000 + (i * 4 + i % 4) * 3);
    }
    const auto stream_buffer = lab.Buffer(stream);
    const auto stream_count = lab.Buffer(Numbers{25});
    Numbers after(4);
    lab.Fill(tallies.Get(), 0, 64, nullptr);
    lab.Do([&] {
        lab.list->SetPipelineState(lab.Compute("tally_cs"));
        lab.Arguments(in);
        lab.list->Dispatch(1, 1, 1);
        lab.list->ExecuteIndirect(rich.Get(), kCommands, stream_buffer.Get(), 0, stream_count.Get(), 0);
        lab.Arguments(in);  // the program sets the same as before, and they must count again
        lab.list->Dispatch(1, 1, 1);
    });
    ExpectSame(lab.Get(first.Get(), want_first.size()), want_first, "25 of 30 commands, each with its own constants and addresses");
    ExpectSame(lab.Get(second.Get(), want_second.size()), want_second, "and half of them write to another buffer");
    for (int i = 0; i < 2; ++i) Tally(after, 0, {1, 1, 1}, 10, 3, 60);
    ExpectSame(lab.Get(tallies.Get(), 4), after, "afterwards the program's own arguments count again");

    // The GPU writes the sizes itself, just before it needs them.
    constexpr uint32_t kRounds = 40;
    Numbers sizes;
    for (uint32_t i = 0; i < kRounds; ++i) sizes.insert(sizes.end(), {1 + i % 5, 1 + i % 3, 1 + i % 2, 0});
    const auto size_buffer = lab.Buffer(sizes), arguments = lab.Buffer(256), results = lab.Buffer(kRounds * 16);
    const auto tight = Signature(lab, 12, {Argument(D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH)});
    lab.Do([&] {
        for (uint32_t i = 0; i < kRounds; ++i) {
            if (i) lab.Transition(arguments.Get(), kArguments, kWritten);
            lab.Dispatch("copy_cs", {.numbers = {3, 30000}, .source = size_buffer->GetGPUVirtualAddress() + i * 16, .target = arguments->GetGPUVirtualAddress()}, 1);
            lab.Transition(arguments.Get(), kWritten, kArguments);
            Inputs round = in;
            round.numbers[0] = i;
            round.target = results->GetGPUVirtualAddress();
            lab.list->SetPipelineState(lab.Compute("tally_cs"));
            lab.Arguments(round);
            lab.list->ExecuteIndirect(tight.Get(), 1, arguments.Get(), 0, nullptr, 0);
        }
    });
    Numbers want(kRounds * 4);
    for (uint32_t i = 0; i < kRounds; ++i) Tally(want, i, {sizes[i * 4], sizes[i * 4 + 1], sizes[i * 4 + 2]}, 10, 3, 60);
    ExpectSame(lab.Get(results.Get(), want.size()), want, "the GPU decides 40 times how much it calculates next");
}

void TestIndirectDraws(Lab& lab, Stage& stage) {
    constexpr uint32_t kCount = 60;
    const auto shapes = Rectangles(kCount);
    const auto rectangles = lab.Buffer(shapes), counts = lab.Buffer(kCount * 4);
    const auto start = [&](const char* vertex, const char* pixel = "count_ps", uint32_t first = 0) {
        stage.Clear();
        stage.Start(vertex, pixel, rectangles->GetGPUVirtualAddress(), counts->GetGPUVirtualAddress(), first);
    };
    const auto check = [&](const std::string& what, const std::function<uint32_t(uint32_t)>& times) {
        Numbers want;
        for (uint32_t i = 0; i < kCount; ++i) want.push_back(Area(shapes[i]) * times(i));
        ExpectSame(lab.Get(counts.Get(), kCount), want, what);
        lab.Fill(counts.Get(), 0, kCount * 4, nullptr);
    };

    // How many vertices and instances, and where they start.
    const auto draws = lab.Buffer(Numbers{6, 3, 0, 0, 6, 7, 6, 5, 0, 5, 0, 0, 6, 0, 0, 0, 12, 1, 0, 0});
    const auto simple = Signature(lab, 16, {Argument(D3D12_INDIRECT_ARGUMENT_TYPE_DRAW)});
    lab.Do([&] { start("rect_vs", "count_ps", 2); lab.list->ExecuteIndirect(simple.Get(), 5, draws.Get(), 0, nullptr, 0); });
    check("five drawings whose sizes lie in a buffer", [](uint32_t i) { return i < 2 ? 0 : (i < 5) + (i < 9) + (i == 2) * 2; });

    const auto notes = lab.Buffer(256);
    lab.Do([&] {
        stage.Clear();
        stage.Start("noting_vs", "plain_ps", rectangles->GetGPUVirtualAddress(), notes->GetGPUVirtualAddress(), 0, 0.5f, 20);
        lab.list->ExecuteIndirect(simple.Get(), 1, draws.Get(), 16, nullptr, 0);
    });
    Numbers want(64);
    for (uint32_t i = 0; i < 6; ++i) want[20 + i] = i * 3 + 1;
    ExpectSame(lab.Get(notes.Get(), 64), want, "their vertices are counted from 0, too");

    // With indices: corners of the first two rectangles, and a base vertex that Direct3D hides from the shader.
    Numbers index_words;
    for (uint32_t i = 0; i < kCount; ++i) for (const uint32_t c : {0, 1, 2, 2, 1, 3}) index_words.push_back(i * 4 + c);
    const auto indices = lab.Buffer(index_words);
    const auto indexed_draws = lab.Buffer(Numbers{99, 6, 1, 0, 0, 0, 99, 12, 1, 6, 100, 0, 99, 6, 2, 30, 0xffffffff, 9, 99, 6, 1, 354, 0, 0});
    const auto indexed = Signature(lab, 24, {Argument(D3D12_INDIRECT_ARGUMENT_TYPE_DRAW_INDEXED)});
    const D3D12_INDEX_BUFFER_VIEW index_view = {indices->GetGPUVirtualAddress(), static_cast<UINT>(index_words.size() * 4), DXGI_FORMAT_R32_UINT};
    lab.Do([&] { start("indexed_vs"); lab.list->IASetIndexBuffer(&index_view); lab.list->ExecuteIndirect(indexed.Get(), 4, indexed_draws.Get(), 4, nullptr, 0); });
    check("four drawings with indices", [](uint32_t i) { return i <= 2 || i == 5 || i == 6 || i == 59 ? 1 : 0; });
    lab.Do([&] {
        start("indexed_vs");
        lab.list->IASetIndexBuffer(&index_view);
        lab.list->ExecuteIndirect(indexed.Get(), 4, indexed_draws.Get(), 4, indexed_draws.Get(), 8);  // that number is a 1
    });
    check("and only the first one, when the buffer says so", [](uint32_t i) { return i == 0 ? 1 : 0; });

    // The GPU decides which objects are visible, writes a command for each, and draws them.
    const auto commands = lab.Buffer(kCount * 20), counter = lab.Buffer(16);
    const UINT views = lab.Take();
    lab.WriteItems(views + 1, commands.Get(), 20, 0, kCount, counter.Get(), 0);
    const auto culled = Signature(lab, 20, {ConstantArgument(0, 0, 1), Argument(D3D12_INDIRECT_ARGUMENT_TYPE_DRAW)});
    lab.Do([&] {
        lab.Dispatch("cull_cs", {.numbers = {kCount}, .writes = views}, 4);
        lab.Transition(commands.Get(), kWritten, kArguments);
        lab.Transition(counter.Get(), kWritten, kArguments);
        start("rect_vs");
        stage.Draw(3);  // a normal drawing before and after it in the same pass
        lab.list->ExecuteIndirect(culled.Get(), kCount, commands.Get(), 0, counter.Get(), 0);
        stage.Draw(4);
    });
    check("the GPU chooses 40 of 60 objects and draws them", [](uint32_t i) { return (i % 3 != 1 ? 1 : 0) + (i == 3 || i == 4 ? 1 : 0); });

    // New commands for every drawing, written just before.
    Numbers sources;
    for (uint32_t i = 0; i < kCount; ++i) sources.insert(sources.end(), {i, 6, 1, 0, 0, 0, 0, 0});
    const auto source = lab.Buffer(sources), written = lab.Buffer(64);
    lab.Do([&] {
        stage.Clear();
        for (uint32_t i = 0; i < kCount; ++i) {
            if (i) lab.Transition(written.Get(), kArguments, kWritten);
            lab.Dispatch("copy_cs", {.numbers = {5, 30000}, .source = source->GetGPUVirtualAddress() + i * 32, .target = written->GetGPUVirtualAddress()}, 1);
            lab.Transition(written.Get(), kWritten, kArguments);
            stage.Start("rect_vs", "count_ps", rectangles->GetGPUVirtualAddress(), counts->GetGPUVirtualAddress());
            lab.list->ExecuteIndirect(culled.Get(), 1, written.Get(), 0, nullptr, 0);
        }
    });
    check("a drawing waits for the command that the GPU writes, 60 times", [](uint32_t) { return 1; });
}

// ---- Queries ----

ComPtr<ID3D12QueryHeap> Queries(Lab& lab, D3D12_QUERY_HEAP_TYPE type, UINT count) {
    const D3D12_QUERY_HEAP_DESC desc = {type, count, 0};
    ComPtr<ID3D12QueryHeap> heap;
    Need(lab.device->CreateQueryHeap(&desc, IID_PPV_ARGS(&heap)), "CreateQueryHeap");
    return heap;
}

void TestOcclusion(Lab& lab, Stage& stage) {
    constexpr auto kExact = D3D12_QUERY_TYPE_OCCLUSION, kBinary = D3D12_QUERY_TYPE_BINARY_OCCLUSION;
    ID3D12GraphicsCommandList* list = lab.list.Get();
    const std::vector<Rectangle> shapes = {{10, 10, 60, 90}, {40, 40, 140, 100}, {200, 0, 320, 200}, {41, 41, 59, 59}};  // 4000, 6000 (5000 visible), 24000, and 324 all hidden
    const auto rectangles = lab.Buffer(shapes), counts = lab.Buffer(64), results = lab.Buffer(20000 * 8);
    const auto heap = Queries(lab, D3D12_QUERY_HEAP_TYPE_OCCLUSION, 16);
    const auto start = [&] { stage.Start("rect_vs", "plain_ps", rectangles->GetGPUVirtualAddress(), counts->GetGPUVirtualAddress()); };
    const auto query = [&](UINT index, D3D12_QUERY_TYPE type, const std::function<void()>& draw) {
        list->BeginQuery(heap.Get(), type, index);
        draw();
        list->EndQuery(heap.Get(), type, index);
    };
    lab.Do([&] {
        stage.Clear();
        start();
        query(0, kExact, [&] { stage.Draw(0, 0.3f); });
        query(1, kExact, [&] { stage.Draw(1, 0.6f); });
        stage.Draw(2);  // not asked for
        query(2, kExact, [&] { stage.Draw(3, 0.9f); });
        query(3, kExact, [&] {});
        query(4, kExact, [&] { stage.Draw(2, 0.4f); stage.Draw(2, 0.3f); });
        query(5, kBinary, [&] { stage.Draw(0, 0.2f); });
        query(6, kBinary, [&] { stage.Draw(3, 0.9f); });
        query(7, kBinary, [&] {});
        list->ResolveQueryData(heap.Get(), kExact, 0, 5, results.Get(), 16);
        list->ResolveQueryData(heap.Get(), kBinary, 5, 3, results.Get(), 72);
    });
    ExpectSame(lab.Get<uint64_t>(results.Get(), 13), {0, 0, 4000, 5000, 0, 0, 48000, 0, 0, 1, 0, 0, 0}, "how many pixels are visible: all, a part, none, no drawing, and two drawings; then only yes or no");

    // Two questions at once, and one that goes on while other work ends the pass. The first draw comes before any question.
    lab.Do([&] {
        stage.Clear();
        start();
        stage.Draw(3, 0.9f);
        list->BeginQuery(heap.Get(), kExact, 8);
        stage.Draw(0, 0.3f);
        list->BeginQuery(heap.Get(), kExact, 9);
        stage.Draw(1, 0.6f);
        list->EndQuery(heap.Get(), kExact, 8);
        stage.Draw(2);
        list->EndQuery(heap.Get(), kExact, 9);
        list->BeginQuery(heap.Get(), kExact, 10);
        stage.Draw(0, 0.2f);
        list->CopyBufferRegion(counts.Get(), 0, rectangles.Get(), 0, 16);
        stage.Draw(1, 0.5f);
        lab.Transition(counts.Get(), kTo, kWritten);
        lab.Dispatch("copy_cs", {.numbers = {1}, .source = rectangles->GetGPUVirtualAddress(), .target = counts->GetGPUVirtualAddress()}, 1);
        start();
        stage.Draw(2, 0.4f);
        list->EndQuery(heap.Get(), kExact, 10);
        list->BeginQuery(heap.Get(), kExact, 11);  // the same place twice: the second answer counts
        stage.Draw(2, 0.3f);
        list->EndQuery(heap.Get(), kExact, 11);
        list->BeginQuery(heap.Get(), kExact, 11);
        stage.Draw(0, 0.1f);
        list->EndQuery(heap.Get(), kExact, 11);
        list->ResolveQueryData(heap.Get(), kExact, 8, 4, results.Get(), 0);
    });
    ExpectSame(lab.Get<uint64_t>(results.Get(), 4), {9000, 29000, 33000, 4000}, "questions that overlap, go on over copies and calculations, or are asked again");

    // Drawings that the GPU has chosen itself count as well.
    const auto draws = lab.Buffer(Numbers{6, 1, 0, 0, 6, 1, 0, 0});
    const auto one = lab.Buffer(Numbers{1});
    const auto simple = Signature(lab, 16, {Argument(D3D12_INDIRECT_ARGUMENT_TYPE_DRAW)});
    lab.Do([&] {
        stage.Clear();
        start();
        query(12, kExact, [&] {
            stage.Draw(2, 0.9f);
            list->ExecuteIndirect(simple.Get(), 2, draws.Get(), 0, one.Get(), 0);  // the same rectangle again, once
        });
        list->ResolveQueryData(heap.Get(), kExact, 12, 1, results.Get(), 0);
    });
    ExpectSame(lab.Get<uint64_t>(results.Get(), 1), {48000}, "visible pixels of drawings from a buffer");

    // An answer from an earlier list, and more questions in one list than fit into one buffer of the engine.
    lab.Do([&] { list->ResolveQueryData(heap.Get(), kExact, 9, 1, results.Get(), 0); });
    ExpectSame(lab.Get<uint64_t>(results.Get(), 1), {29000}, "an answer stays for later lists");
    constexpr UINT kMany = 10000;
    std::vector<Rectangle> sizes;
    std::vector<uint64_t> want;
    for (UINT i = 0; i < kMany; ++i) {
        sizes.push_back({0, 0, static_cast<float>(1 + i % 320), static_cast<float>(1 + i % 7)});
        want.push_back(Area(sizes.back()));
    }
    const auto many_sizes = lab.Buffer(sizes);
    const auto many = Queries(lab, D3D12_QUERY_HEAP_TYPE_OCCLUSION, kMany);
    lab.Do([&] {
        stage.Clear();
        stage.Start("rect_vs", "plain_ps", many_sizes->GetGPUVirtualAddress(), counts->GetGPUVirtualAddress());
        for (UINT i = 0; i < kMany; ++i) {
            list->BeginQuery(many.Get(), kExact, i);
            stage.Draw(i);
            list->EndQuery(many.Get(), kExact, i);
        }
        list->ResolveQueryData(many.Get(), kExact, 0, kMany, results.Get(), 0);
    });
    ExpectSame(lab.Get<uint64_t>(results.Get(), kMany), want, "10000 questions in one list");
}

double CpuSeconds() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

void TestTimestamps(Lab& lab, const char* where) {
    UINT64 frequency = 0, gpu[2] = {}, cpu[2] = {};
    Need(lab.queue->GetTimestampFrequency(&frequency), "GetTimestampFrequency");
    const auto heap = Queries(lab, D3D12_QUERY_HEAP_TYPE_TIMESTAMP, 6000);
    const auto chain = lab.Buffer(Noise(128)), results = lab.Buffer(6000 * 8);
    const auto stamp = [&](UINT index) { lab.list->EndQuery(heap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, index); };
    const auto work = [&](uint32_t steps) {
        for (uint32_t i = 0; i < steps; ++i) {
            lab.Dispatch("chain_cs", {.numbers = {i % 2, i, 2000}, .target = chain->GetGPUVirtualAddress()}, 1);
            lab.Wait(chain.Get());
        }
    };
    const auto record = [&] {
        stamp(3);
        work(4);
        stamp(4);
        stamp(5);
        work(40);
        stamp(6);
        lab.list->ResolveQueryData(heap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 3, 4, results.Get(), 8);
    };
    const double before = CpuSeconds();
    Need(lab.queue->GetClockCalibration(&gpu[0], &cpu[0]), "GetClockCalibration");
    lab.Do(record);
    Need(lab.queue->GetClockCalibration(&gpu[1], &cpu[1]), "GetClockCalibration");
    const double seconds = CpuSeconds() - before;
    const auto t = lab.Get<uint64_t>(results.Get(), 6);
    const bool up = !t[0] && !t[5] && t[1] < t[2] && t[2] <= t[3] && t[3] < t[4];
    if (!up) for (const uint64_t time : t) printf("  %llu, %.3f ms after the first\n", static_cast<unsigned long long>(time), static_cast<double>(static_cast<int64_t>(time - t[1])) * 1e3 / static_cast<double>(frequency));
    Expect(up, std::string("times of the GPU go up, ") + where);
    const auto length = [&](uint64_t from, uint64_t to) { return static_cast<double>(to - from) / static_cast<double>(frequency); };
    double brief = length(t[1], t[2]), full = length(t[3], t[4]);
    // Another program can hold up the GPU in the middle of the short part. So measure again when the times do not fit. Wrong
    // times from the engine would not fit any time.
    for (int again = 0; again < 4 && full <= 3 * brief; ++again) {
        printf("  short %.3f ms, long %.3f ms, so measure again\n", brief * 1e3, full * 1e3);
        lab.Do(record);
        const auto next = lab.Get<uint64_t>(results.Get(), 6);
        brief = length(next[1], next[2]), full = length(next[3], next[4]);
    }
    Expect(full > 3 * brief && length(t[1], t[4]) < seconds, "ten times the work takes longer, and not longer than the CPU has waited");
    const double between = length(gpu[0], gpu[1]);
    Expect(gpu[0] <= t[1] && t[4] <= gpu[1] && between <= seconds && between > length(t[1], t[4]) && cpu[1] > cpu[0], "the clock of the GPU can be compared with that of the CPU");
#ifdef _WIN32
    LARGE_INTEGER steps;
    QueryPerformanceFrequency(&steps);
    const double cpu_between = static_cast<double>(cpu[1] - cpu[0]) / static_cast<double>(steps.QuadPart);
#else
    const double cpu_between = static_cast<double>(cpu[1] - cpu[0]) / 1e9;
#endif
    Expect(std::abs(cpu_between - between) < 0.002, "both clocks measure the same time");

    // More of them than one of Metal's buffers can hold.
    if (lab.type != D3D12_COMMAND_LIST_TYPE_DIRECT) return;
    lab.Do([&] {
        for (UINT i = 0; i < 6000; ++i) stamp(i);
        lab.list->ResolveQueryData(heap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 0, 6000, results.Get(), 0);
    });
    const auto many = lab.Get<uint64_t>(results.Get(), 6000);
    Expect(many[0] > t[4] && std::is_sorted(many.begin(), many.end()), "6000 times in one list");
}

// Many small lists with times that are still running, as a game has them. Metal has few buffers for times.
void TestManyLists(Lab& lab) {
    constexpr UINT kLists = 100;
    const auto heap = Queries(lab, D3D12_QUERY_HEAP_TYPE_TIMESTAMP, kLists * 2);
    const auto results = lab.Buffer(kLists * 16);
    ComPtr<ID3D12CommandAllocator> allocator;
    Need(lab.device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator)), "CreateCommandAllocator");
    std::vector<ComPtr<ID3D12GraphicsCommandList>> lists(kLists);
    ComPtr<ID3D12Fence> gate;  // holds the GPU back until all lists are there
    Need(lab.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&gate)), "CreateFence");
    Need(lab.queue->Wait(gate.Get(), 1), "Wait");
    for (UINT i = 0; i < kLists; ++i) {
        Need(lab.device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr, IID_PPV_ARGS(&lists[i])), "CreateCommandList");
        for (UINT k = 0; k < 2; ++k) lists[i]->EndQuery(heap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, i * 2 + k);
        Need(lists[i]->Close(), "Close");
        ID3D12CommandList* one[] = {lists[i].Get()};
        lab.queue->ExecuteCommandLists(1, one);
    }
    Need(gate->Signal(1), "Signal");
    lab.Do([&] { lab.list->ResolveQueryData(heap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 0, kLists * 2, results.Get(), 0); });
    const auto times = lab.Get<uint64_t>(results.Get(), kLists * 2);
    Expect(times[0] > 1000 && std::is_sorted(times.begin(), times.end()) && times.back() < UINT64_MAX, "times from 100 lists that wait at once");
}

// ---- A queue only for calculations ----

void TestComputeQueue(Lab& lab) {
    Lab async(lab.setup, D3D12_COMMAND_LIST_TYPE_COMPUTE);
    Expect(async.queue->GetDesc().Type == D3D12_COMMAND_LIST_TYPE_COMPUTE && async.list->GetType() == D3D12_COMMAND_LIST_TYPE_COMPUTE, "a compute queue and its lists know their kind");
    const Numbers numbers = Noise(6400, 9);
    const auto from = async.Buffer(numbers), to = async.Buffer(numbers.size() * 4);
    const UINT views = async.Take(8);
    async.ReadItems(views, from.Get(), 4, 0, 6400);
    async.WriteBytes(views + 4, to.Get(), 0, 25600);
    async.Do([&] { async.Dispatch("sums_cs", {.reads = views, .writes = views + 4}, 100); });
    ExpectSame(async.Get(to.Get(), numbers.size()), Sums(numbers), "a compute queue calculates");
    TestTimestamps(async, "on a compute queue");

    // Both queues work on one row of numbers and take turns. Only the fence keeps them in order.
    const Numbers start = Noise(128, 31);
    const auto chain = lab.Buffer(start);
    ComPtr<ID3D12Fence> turns;
    Need(lab.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&turns)), "CreateFence");
    std::vector<ComPtr<ID3D12CommandAllocator>> allocators(40);
    std::vector<ComPtr<ID3D12GraphicsCommandList>> lists(40);
    for (uint32_t i = 0; i < 40; ++i) {
        Lab& mine = i % 2 ? async : lab;
        Need(lab.device->CreateCommandAllocator(mine.type, IID_PPV_ARGS(&allocators[i])), "CreateCommandAllocator");
        Need(lab.device->CreateCommandList(0, mine.type, allocators[i].Get(), nullptr, IID_PPV_ARGS(&lists[i])), "CreateCommandList");
        std::swap(mine.list, lists[i]);
        ID3D12DescriptorHeap* heaps[] = {mine.views.Get(), mine.samplers.Get()};
        mine.list->SetDescriptorHeaps(2, heaps);
        mine.Dispatch("chain_cs", {.numbers = {i % 2, i * 977, 500}, .target = chain->GetGPUVirtualAddress()}, 1);
        std::swap(mine.list, lists[i]);
        Need(lists[i]->Close(), "Close");
        if (i) Need(mine.queue->Wait(turns.Get(), i), "Wait");
        ID3D12CommandList* one[] = {lists[i].Get()};
        mine.queue->ExecuteCommandLists(1, one);
        Need(mine.queue->Signal(turns.Get(), i + 1), "Signal");
    }
    Need(turns->SetEventOnCompletion(40, nullptr), "wait for the GPU");
    ExpectSame(lab.Get(chain.Get(), 128), Chain(start, 40, 500), "two queues take turns 40 times");

    // What such a list may not do.
    const auto wrong = [&](const char* what, HRESULT want, const std::function<void(ID3D12GraphicsCommandList*)>& record) {
        Need(async.allocator->Reset(), "reset the allocator");
        Need(async.list->Reset(async.allocator.Get(), nullptr), "reset the list");
        record(async.list.Get());
        Expect(async.list->Close() == want, what);
    };
    const auto occlusion = Queries(lab, D3D12_QUERY_HEAP_TYPE_OCCLUSION, 1);
    wrong("a compute list with a drawing", E_INVALIDARG, [&](auto* list) { list->SetGraphicsRootSignature(async.root.Get()); list->DrawInstanced(3, 1, 0, 0); });
    wrong("a compute list with a render target", E_INVALIDARG, [&](auto* list) { list->OMSetRenderTargets(0, nullptr, FALSE, nullptr); });
    wrong("a compute list that asks for visible pixels", E_INVALIDARG, [&](auto* list) { list->BeginQuery(occlusion.Get(), D3D12_QUERY_TYPE_OCCLUSION, 0); });
    ComPtr<ID3D12GraphicsCommandList> none;
    Expect(lab.device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, async.allocator.Get(), nullptr, IID_PPV_ARGS(&none)) == E_INVALIDARG && !none, "a list and an allocator of different kinds");
}

// ---- Threads, mistakes and refusals ----

void TestThreads(Setup& setup) {
    std::vector<int> good(4, 0);
    std::vector<std::thread> threads;
    for (size_t t = 0; t < good.size(); ++t)
        threads.emplace_back([&, t] {
            // Each thread has its own lists and pipelines. They share the device, and half of them the queue.
            Lab lab(setup, t % 2 ? D3D12_COMMAND_LIST_TYPE_COMPUTE : D3D12_COMMAND_LIST_TYPE_DIRECT, 1u << 20);
            for (uint32_t round = 0; round < 15; ++round) {
                const Numbers numbers = Noise(640, static_cast<uint32_t>(t) * 100 + round);
                const auto from = lab.Buffer(numbers), to = lab.Buffer(2560);
                const UINT views = lab.Take(8);
                lab.ReadValues(views, from.Get(), DXGI_FORMAT_R32_UINT, 0, 640);  // a view of its own for each buffer
                lab.ReadItems(views, from.Get(), 4, 0, 640);
                lab.WriteBytes(views + 4, to.Get(), 0, 2560);
                lab.pipelines.clear();
                lab.Do([&] { lab.Dispatch("sums_cs", {.reads = views, .writes = views + 4}, 10); });
                good[t] += lab.Get(to.Get(), 640) == Sums(numbers);
            }
        });
    for (auto& thread : threads) thread.join();
    int total = 0;
    for (const int count : good) total += count;
    Expect(total == 60, "four threads on three queues calculate at once, " + std::to_string(total) + " of 60 correct");
}

// Metal looks through all resources whenever a queue gets work. Other queues release some at the same moment.
void TestReleases(Setup& setup) {
    std::vector<std::thread> threads;
    for (int t = 0; t < 8; ++t)
        threads.emplace_back([&] {
            const D3D12_COMMAND_QUEUE_DESC desc = {};
            ComPtr<ID3D12CommandQueue> queue;
            ComPtr<ID3D12CommandAllocator> allocator;
            ComPtr<ID3D12GraphicsCommandList> list;
            ComPtr<ID3D12Fence> fence;
            Need(setup.device->CreateCommandQueue(&desc, IID_PPV_ARGS(&queue)), "CreateCommandQueue");
            Need(setup.device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator)), "CreateCommandAllocator");
            Need(setup.device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr, IID_PPV_ARGS(&list)), "CreateCommandList");
            Need(setup.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)), "CreateFence");
            Need(list->Close(), "Close");
            ID3D12CommandList* lists[] = {list.Get()};
            std::array<ComPtr<ID3D12Resource>, 8> buffers;  // each one stays for a few submissions
            for (UINT64 i = 1; i <= 1000; ++i) {
                buffers[i % buffers.size()] = Make(setup.device.Get(), D3D12_HEAP_TYPE_DEFAULT, BufferDesc(256), kCommon);
                queue->ExecuteCommandLists(1, lists);
                Need(queue->Signal(fence.Get(), i), "Signal");
                if (i % 50 == 0) Need(fence->SetEventOnCompletion(i, nullptr), "wait for the GPU");
            }
        });
    for (auto& thread : threads) thread.join();
    Expect(setup.device->GetDeviceRemovedReason() == S_OK, "eight queues get work 8000 times while buffers come and go");
}

void TestMistakes(Lab& lab, Stage& stage) {
    ID3D12GraphicsCommandList* list = lab.list.Get();
    const auto buffer = lab.Buffer(4096);
    const auto occlusion = Queries(lab, D3D12_QUERY_HEAP_TYPE_OCCLUSION, 4), times = Queries(lab, D3D12_QUERY_HEAP_TYPE_TIMESTAMP, 4);
    const auto dispatch = Signature(lab, 12, {Argument(D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH)}), draw = Signature(lab, 16, {Argument(D3D12_INDIRECT_ARGUMENT_TYPE_DRAW)});
    ComPtr<ID3D12RootSignature> other;
    Need(lab.MakeRoot(other, [](auto& p) { p[0].Constants.Num32BitValues = 9; }), "another root signature");
    const D3D12_INDIRECT_ARGUMENT_DESC rich[] = {ConstantArgument(0, 0, 1), Argument(D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH)};
    const D3D12_COMMAND_SIGNATURE_DESC rich_desc = {16, 2, rich, 0};
    ComPtr<ID3D12CommandSignature> foreign;  // for the other root signature
    Need(lab.device->CreateCommandSignature(&rich_desc, other.Get(), IID_PPV_ARGS(&foreign)), "CreateCommandSignature");
    const Inputs in = {.target = buffer->GetGPUVirtualAddress()};
    const auto wrong = [&](const char* what, HRESULT want, const std::function<void()>& record) {
        Need(lab.allocator->Reset(), "reset the allocator");
        Need(list->Reset(lab.allocator.Get(), nullptr), "reset the list");
        list->SetPipelineState(lab.Compute("chain_cs"));
        lab.Arguments(in);
        record();
        Expect(list->Close() == want, what);
    };
    constexpr auto kExact = D3D12_QUERY_TYPE_OCCLUSION, kTime = D3D12_QUERY_TYPE_TIMESTAMP;
    wrong("a correct list closes", S_OK, [&] { list->Dispatch(1, 1, 1); list->Dispatch(0, 5, 5); });
    wrong("a calculation without a root signature", E_INVALIDARG, [&] { list->SetComputeRootSignature(nullptr); list->Dispatch(1, 1, 1); });
    wrong("a calculation with a drawing pipeline", E_INVALIDARG, [&] { list->SetPipelineState(stage.Pipeline("rect_vs", "plain_ps")); list->Dispatch(1, 1, 1); });
    wrong("a drawing with a compute pipeline", E_INVALIDARG, [&] { stage.Start("rect_vs", "plain_ps", 0, 0); list->SetPipelineState(lab.Compute("chain_cs")); list->DrawInstanced(6, 1, 0, 0); });
    wrong("a calculation with the root signature of another pipeline", E_INVALIDARG, [&] { list->SetComputeRootSignature(other.Get()); list->Dispatch(1, 1, 1); });
    wrong("too many groups", E_INVALIDARG, [&] { list->Dispatch(65536, 1, 1); });
    wrong("an address for a parameter that has numbers", E_INVALIDARG, [&] { list->SetComputeRootUnorderedAccessView(0, in.target); });
    wrong("an address for reading where one for writing belongs", E_INVALIDARG, [&] { list->SetComputeRootShaderResourceView(5, in.target); });
    wrong("an address between two numbers", E_INVALIDARG, [&] { list->SetComputeRootUnorderedAccessView(5, in.target + 2); });
    wrong("commands beyond the end of their buffer", E_INVALIDARG, [&] { list->ExecuteIndirect(dispatch.Get(), 2, buffer.Get(), 4096 - 20, nullptr, 0); });
    wrong("a number of commands beyond the end", E_INVALIDARG, [&] { list->ExecuteIndirect(dispatch.Get(), 1, buffer.Get(), 0, buffer.Get(), 4096); });
    wrong("commands between two numbers", E_INVALIDARG, [&] { list->ExecuteIndirect(dispatch.Get(), 1, buffer.Get(), 2, nullptr, 0); });
    wrong("indirect drawings with a compute pipeline", E_INVALIDARG, [&] { stage.Start("rect_vs", "plain_ps", 0, 0); list->SetPipelineState(lab.Compute("chain_cs")); list->ExecuteIndirect(draw.Get(), 1, buffer.Get(), 0, nullptr, 0); });
    wrong("commands that change another root signature", E_INVALIDARG, [&] { list->ExecuteIndirect(foreign.Get(), 1, buffer.Get(), 0, nullptr, 0); });
    wrong("the start of a time", E_INVALIDARG, [&] { list->BeginQuery(times.Get(), kTime, 0); });
    wrong("a query of the wrong kind", E_INVALIDARG, [&] { list->EndQuery(times.Get(), kExact, 0); });
    wrong("a query beyond the end of its heap", E_INVALIDARG, [&] { list->EndQuery(times.Get(), kTime, 4); });
    wrong("the end of a query that never began", E_INVALIDARG, [&] { list->EndQuery(occlusion.Get(), kExact, 0); });
    wrong("a query that begins twice", E_INVALIDARG, [&] { list->BeginQuery(occlusion.Get(), kExact, 0); list->BeginQuery(occlusion.Get(), kExact, 0); });
    wrong("a query that is still open at the end", E_INVALIDARG, [&] { list->BeginQuery(occlusion.Get(), kExact, 0); });
    wrong("answers beyond the end of a buffer", E_INVALIDARG, [&] { list->ResolveQueryData(times.Get(), kTime, 0, 2, buffer.Get(), 4088); });
    wrong("answers to a place that is no multiple of 8", E_INVALIDARG, [&] { list->ResolveQueryData(times.Get(), kTime, 0, 1, buffer.Get(), 4); });
    wrong("predication at a place that is no multiple of 8", E_INVALIDARG, [&] { list->SetPredication(buffer.Get(), 4, D3D12_PREDICATION_OP_EQUAL_ZERO); });
    wrong("predication beyond the end of a buffer", E_INVALIDARG, [&] { list->SetPredication(buffer.Get(), 4096, D3D12_PREDICATION_OP_EQUAL_ZERO); });

    // Command signatures.
    const auto refuse = [&](const char* what, HRESULT want, UINT stride, const std::vector<D3D12_INDIRECT_ARGUMENT_DESC>& arguments, bool with_root) {
        ComPtr<ID3D12CommandSignature> none;
        Expect(TrySignature(lab, stride, arguments, with_root, none) == want && !none, std::string("a command signature ") + what + " is refused");
    };
    refuse("without a drawing or calculation", E_INVALIDARG, 16, {ConstantArgument(0, 0, 1)}, true);
    refuse("whose drawing is not the last", E_INVALIDARG, 32, {Argument(D3D12_INDIRECT_ARGUMENT_TYPE_DRAW), ConstantArgument(0, 0, 1)}, true);
    refuse("with too small steps", E_INVALIDARG, 12, {Argument(D3D12_INDIRECT_ARGUMENT_TYPE_DRAW)}, false);
    refuse("that changes arguments without a root signature", E_INVALIDARG, 16, {ConstantArgument(0, 0, 1), Argument(D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH)}, false);
    refuse("with more constants than the parameter has", E_INVALIDARG, 32, {ConstantArgument(0, 7, 2), Argument(D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH)}, true);
    refuse("with an address for a table", E_INVALIDARG, 32, {AddressArgument(D3D12_INDIRECT_ARGUMENT_TYPE_CONSTANT_BUFFER_VIEW, 2), Argument(D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH)}, true);
    refuse("that changes vertex buffers", E_NOTIMPL, 32, {Argument(D3D12_INDIRECT_ARGUMENT_TYPE_VERTEX_BUFFER_VIEW), Argument(D3D12_INDIRECT_ARGUMENT_TYPE_DRAW)}, false);
    refuse("for rays", E_NOTIMPL, 256, {Argument(D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH_RAYS)}, false);

    // Other objects.
    const D3D12_QUERY_HEAP_DESC statistics = {D3D12_QUERY_HEAP_TYPE_PIPELINE_STATISTICS, 1, 0}, empty = {D3D12_QUERY_HEAP_TYPE_OCCLUSION, 0, 0};
    ComPtr<ID3D12QueryHeap> no_heap;
    Expect(lab.device->CreateQueryHeap(&statistics, IID_PPV_ARGS(&no_heap)) == E_NOTIMPL && !no_heap, "statistics of a pipeline say they are missing");
    Expect(lab.device->CreateQueryHeap(&empty, IID_PPV_ARGS(&no_heap)) == E_INVALIDARG && !no_heap, "a query heap without queries");
    const auto pipeline = [&](const char* what, HRESULT want, const char* shader, ID3D12RootSignature* root) {
        const Bytes code = shader ? Load(shader) : Bytes();
        D3D12_COMPUTE_PIPELINE_STATE_DESC desc = {};
        desc.pRootSignature = root;
        desc.CS = {code.data(), code.size()};
        ComPtr<ID3D12PipelineState> none;
        Expect(lab.device->CreateComputePipelineState(&desc, IID_PPV_ARGS(&none)) == want && !none, std::string("a compute pipeline ") + what + " is refused");
    };
    pipeline("without a shader", E_INVALIDARG, nullptr, lab.root.Get());
    pipeline("with a pixel shader", E_NOTIMPL, "compute.plain_ps.dxil", lab.root.Get());
    pipeline("whose root signature lacks what the shader uses", E_NOTIMPL, "compute.chain_cs.dxil", lab.setup.root.Get());
    D3D12_HEAP_PROPERTIES upload = {};
    upload.Type = D3D12_HEAP_TYPE_UPLOAD;
    auto desc = BufferDesc(256);
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    ComPtr<ID3D12Resource> no_buffer;
    Expect(lab.device->CreateCommittedResource(&upload, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&no_buffer)) == E_INVALIDARG && !no_buffer, "upload memory that shaders write");
}

}  // namespace

int main(int argc, char** argv) {
    Setup setup;
    const ULONG references = Count(setup.device.Get());
    if (argc > 1 && !strcmp(argv[1], "--threads")) {  // only these two, many times, to look for rare failures
        for (int i = 0; i < 20; ++i) {
            TestThreads(setup);
            TestReleases(setup);
        }
        return failures ? 1 : 0;
    }
    {
        const auto lab = std::make_unique<Lab>(setup);
        TestSystemValues(*lab);
        TestGroupMemory(*lab);
        TestRaw(*lab);
        TestTyped(*lab);
        TestTextures(*lab);
        TestLists(*lab);
        TestSizes(*lab);
        TestBounds(*lab);
        TestManyDescriptors(*lab);
        TestOrder(*lab);
        TestClears(*lab);
        {
            const auto stage = std::make_unique<Stage>(*lab);
            TestPixelWrites(*lab, *stage);
            printf("the same with the newer barriers\n");
            lab->newer_barriers = true;
            TestPixelWrites(*lab, *stage);
            TestOrder(*lab);
            lab->newer_barriers = false;
            TestIndirectDispatch(*lab);
            TestIndirectDraws(*lab, *stage);
            TestOcclusion(*lab, *stage);
        }
        TestTimestamps(*lab, "on the main queue");
        TestManyLists(*lab);
        TestComputeQueue(*lab);
        TestThreads(setup);
        TestReleases(setup);
        const auto stage = std::make_unique<Stage>(*lab);
        for (int i = 0; i < 1500; ++i) {  // more different ones than Metal has room for. They must fail one by one, and not end the program
            D3D12_SAMPLER_DESC sampler = {};
            sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
            sampler.MaxLOD = 2000.0f + static_cast<float>(i);
            setup.device->CreateSampler(&sampler, lab->samplers->GetCPUDescriptorHandleForHeapStart());
        }
        Expect(setup.device->GetDeviceRemovedReason() == S_OK, "more different samplers than the GPU allows do no harm");
        TestMistakes(*lab, *stage);  // last, because other engines do not get over them
    }
    setup.Finish();
    Expect(setup.device->GetDeviceRemovedReason() == S_OK, "the device is still well");
    Expect(Count(setup.device.Get()) == references, "every object let go of the device");
    printf(failures ? "FAILED %d\n" : "DONE, %d failures\n", failures);
    return failures ? 1 : 0;
}
