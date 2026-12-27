#include "shader_checksum.h"

#include <bit>
#include <cstring>

namespace ironveil {
namespace {

constexpr size_t kDigestOffset = 4, kDigestSize = 16;
constexpr size_t kDataOffset = kDigestOffset + kDigestSize;  // everything after the digest is covered by it
constexpr size_t kBlock = 64;

using State = std::array<uint32_t, 4>;
using Block = std::array<uint32_t, 16>;

// One step of MD5 (RFC 1321): mixes 64 bytes into the state.
void Mix(State& state, const uint8_t* bytes) {
    static constexpr std::array<uint32_t, 64> kSines = {
        0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
        0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
        0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
        0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
        0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
        0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
        0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
        0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391};
    static constexpr int kTurns[4][4] = {{7, 12, 17, 22}, {5, 9, 14, 20}, {4, 11, 16, 23}, {6, 10, 15, 21}};

    Block words;
    memcpy(words.data(), bytes, kBlock);  // both sides are little-endian
    auto [a, b, c, d] = state;
    for (uint32_t i = 0; i < 64; ++i) {
        uint32_t mixed, word;
        switch (i / 16) {
        case 0: mixed = (b & c) | (~b & d); word = i; break;
        case 1: mixed = (d & b) | (~d & c); word = (5 * i + 1) % 16; break;
        case 2: mixed = b ^ c ^ d; word = (3 * i + 5) % 16; break;
        default: mixed = c ^ (b | ~d); word = (7 * i) % 16; break;
        }
        const uint32_t sum = a + mixed + kSines[i] + words[word];
        a = d;
        d = c;
        c = b;
        b += std::rotl(sum, kTurns[i / 16][i % 4]);
    }
    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
}

}  // namespace

std::array<uint8_t, 16> ComputeShaderChecksum(std::span<const uint8_t> container) {
    std::array<uint8_t, kDigestSize> digest = {};
    if (container.size() <= kDataOffset) return digest;
    const auto data = container.subspan(kDataOffset);
    State state = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476};

    size_t done = 0;
    for (; data.size() - done >= kBlock; done += kBlock) Mix(state, data.data() + done);

    // Here Direct3D differs from MD5. The last block starts with the length in bits and ends with a second number made
    // from it. MD5 has the length only at the end. In between are the remaining bytes and the usual 0x80 marker.
    const size_t rest = data.size() - done;
    const uint32_t bits = static_cast<uint32_t>(data.size()) * 8, tail = static_cast<uint32_t>(data.size()) * 2 | 1;
    std::array<uint8_t, kBlock> last = {};
    if (rest >= 56) {  // the marker does not fit beside both numbers, so the rest gets a block of its own
        memcpy(last.data(), data.data() + done, rest);
        last[rest] = 0x80;
        Mix(state, last.data());
        last = {};
    } else {
        if (rest) memcpy(last.data() + 4, data.data() + done, rest);
        last[4 + rest] = 0x80;
    }
    memcpy(last.data(), &bits, 4);
    memcpy(last.data() + 60, &tail, 4);
    Mix(state, last.data());
    memcpy(digest.data(), state.data(), kDigestSize);
    return digest;
}

bool ShaderChecksumMatches(std::span<const uint8_t> container) {
    if (container.size() <= kDataOffset) return false;
    return memcmp(ComputeShaderChecksum(container).data(), container.data() + kDigestOffset, kDigestSize) == 0;
}

}  // namespace ironveil
