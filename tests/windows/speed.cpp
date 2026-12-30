// Measures how fast a runtime carries out a program's own code, to compare Rosetta with FEX. See docs/DECISIONS.md, 64.
// Build it with -msse2 -mfpmath=sse, or a 32-bit "vectors" measures old floats, too.
// Each kind of work runs three times, and the best counts. Prints millions of steps in a second, so more is better.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <vector>

static double Now() {
    LARGE_INTEGER count, rate;
    QueryPerformanceCounter(&count);
    QueryPerformanceFrequency(&rate);
    return double(count.QuadPart) / double(rate.QuadPart);
}

static volatile uint64_t sink;  // keeps the compiler from leaving the work out

template <typename Work>
static void Measure(const char* name, int steps, Work work) {
    double best = 1e9;
    for (int i = 0; i < 3; ++i) {
        const double start = Now();
        sink = sink + uint64_t(work(steps));
        const double time = Now() - start;
        if (time < best) best = time;
    }
    printf("SPEED %s %.4g\n", name, steps / best / 1e6);
    fflush(stdout);
}

static uint64_t Integers(int steps) {
    uint32_t a = 1, b = 7;
    for (int i = 0; i < steps; ++i) a = a * 1664525 + 1013904223, b ^= a >> (i & 15), b += b << 3;
    return a + b;
}

static uint64_t Branches(int steps) {  // decisions that nobody can foresee, as in a game's logic
    uint32_t state = 1, sum = 0;
    for (int i = 0; i < steps; ++i) {
        state = state * 1664525 + 1013904223;
        switch (state >> 29) {
        case 0: sum += 3; break;
        case 1: sum ^= state; break;
        case 2: sum -= 5; break;
        case 3: sum = sum << 1 | sum >> 31; break;
        default: sum += state & 1;
        }
    }
    return sum;
}

static uint64_t Vectors(int steps) {
    alignas(16) float m[16], v[4] = {1, 2, 3, 1};
    for (int i = 0; i < 16; ++i) m[i] = i % 5 ? 0.1f : 0.7f;
    for (int i = 0; i < steps; ++i) {  // a point times a matrix
        float r[4];
        for (int row = 0; row < 4; ++row) r[row] = m[4 * row] * v[0] + m[4 * row + 1] * v[1] + m[4 * row + 2] * v[2] + m[4 * row + 3] * v[3];
        for (int k = 0; k < 4; ++k) v[k] = r[k] + 0.001f;
    }
    return uint64_t(v[0] * 1000);
}

static uint64_t OldFloats(int steps) {  // x87, which games before about 2005 use for all their numbers
    long double x = 1.5L, y = 0.25L;
    for (int i = 0; i < steps; ++i) x = x * 0.999L + y, y = y * 0.5L + 1.0L / (x + 2.0L);
    return uint64_t(x * 1000);
}

static uint64_t Memory(int steps) {
    static std::vector<uint32_t> data(1 << 20);  // 4 MB
    uint32_t at = 0;
    for (int i = 0; i < steps; ++i) at = (at * 5 + 12345) & (data.size() - 1), data[at] += at;
    return data[77];
}

static uint64_t Locks(int steps) {
    static std::atomic<uint32_t> value{0};
    for (int i = 0; i < steps; ++i) value.fetch_add(1);
    return value;
}

static uint64_t Calls(int steps) {  // into Wine's Mac part and back
    FILETIME times[4];
    for (int i = 0; i < steps; ++i) GetThreadTimes(GetCurrentThread(), &times[0], &times[1], &times[2], &times[3]);
    return times[3].dwLowDateTime;
}

int main() {
    Measure("integers", 100000000, Integers);
    Measure("branches", 50000000, Branches);
    Measure("vectors", 30000000, Vectors);
    Measure("old-floats", 10000000, OldFloats);
    Measure("memory", 50000000, Memory);
    Measure("locks", 20000000, Locks);
    Measure("calls", 200000, Calls);
    printf("PASS speed\nDONE\n");
    return 0;
}
