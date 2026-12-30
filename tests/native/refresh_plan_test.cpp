// Plays games against common/refresh_plan.h by calculation only: no window and no waiting.
//
// What counts is what the player sees: from one refresh of the display to the next, how far has the time of the game moved on? When
// these steps differ, turning the camera stutters.
#include "refresh_plan.h"

#include <cstdio>
#include <random>
#include <string>
#include <vector>

namespace {

int failures = 0;

void Expect(bool ok, const std::string& what) {
    printf("%s %s\n", ok ? "PASS" : "FAIL", what.c_str());
    failures += !ok;
}

struct Game {
    double work = 3, noise = 0.3;      // ms for a picture, with the graphics chip
    double spike = 0, every = 1e9;     // ms more in one picture of so many
    double display = 60, most = 60;    // Hz, pictures a second
    double own_limit = 0;              // pictures a second that the game allows itself
    bool paced = true;
    double later = 0;                  // ms of work from the middle of the game on, instead of `work`
};

struct Result {
    double fps = 0;       // pictures that were shown
    double uneven = 0;    // share of the refreshes whose step is not the usual one, by more than 2 ms
    double lag = 0;       // ms from the look at the input until the picture is on the display
};

Result Play(const Game& game) {
    std::mt19937 random(7);
    std::uniform_real_distribution<double> some(-1, 1), chance(0, 1);
    ironveil::RefreshPlan plan;
    const double period = 1 / game.display, first = 0.0042, length = 60;
    std::vector<double> begun, ready;
    double now = 0.001, last = -1;
    while (now < length) {
        if (game.own_limit > 0) now = std::max(now, last + 1 / game.own_limit);
        last = now;
        begun.push_back(now);
        const double usual = game.later > 0 && now > length / 2 ? game.later : game.work;
        now += std::max(0.1, usual + some(random) * game.noise + (chance(random) < 1 / game.every ? game.spike : 0)) / 1000;
        ready.push_back(now);
        if (!game.paced) continue;
        plan.Display(first + std::floor(now / period) * period, period);
        now = std::max(now, plan.Next(now, plan.WantsMeasure(), game.most)) + 0.00005;  // it wakes up a little late
    }
    // At each refresh, the display takes the newest picture that is ready, and shows it one refresh later.
    std::vector<double> steps;
    size_t picture = 0, shown = 0;
    double before = 0, lag = 0;
    int refreshes = 0;
    for (double refresh = first + 5; refresh < length - 1; refresh += period, ++refreshes) {
        const size_t old = picture;
        while (picture + 1 < ready.size() && ready[picture + 1] <= refresh) ++picture;
        if (before > 0) steps.push_back(begun[picture] - before);
        before = begun[picture];
        if (picture == old) continue;
        ++shown;
        lag += refresh + period - begun[picture];
    }
    std::vector<double> sorted = steps;
    std::sort(sorted.begin(), sorted.end());
    const double middle = sorted[sorted.size() / 2];
    const auto uneven = std::count_if(steps.begin(), steps.end(), [&](double step) { return std::abs(step - middle) > 0.002; });
    return {shown / (refreshes * period), static_cast<double>(uneven) / static_cast<double>(steps.size()), lag / static_cast<double>(shown) * 1000};
}

void Check(const std::string& name, const Game& game, double fps, double uneven, double lag) {
    const Result result = Play(game);
    char text[200];
    snprintf(text, sizeof text, "%s: %.1f pictures a second, %.1f%% uneven steps, %.1f ms lag", name.c_str(), result.fps, result.uneven * 100, result.lag);
    Expect(result.fps >= fps - 0.6 && result.uneven <= uneven && result.lag <= lag, text);
}

}  // namespace

int main() {
    // The reason for all this: 100 pictures a second on 60 Hz.
    const Result before = Play({.work = 1.5, .own_limit = 100, .paced = false});
    Expect(before.uneven > 0.3, "Half-Life without a plan is uneven in " + std::to_string(static_cast<int>(before.uneven * 100)) + "% of all steps, lag " + std::to_string(before.lag) + " ms");

    Check("Half-Life", {.work = 1.5, .own_limit = 100}, 60, 0.001, before.lag);
    Check("with a slow picture now and then", {.work = 1.5, .spike = 2, .every = 15, .own_limit = 100}, 60, 0.005, 26);
    Check("with a long pause now and then", {.work = 1.5, .spike = 40, .every = 300, .own_limit = 100}, 58.5, 0.03, 26);
    Check("a harder game", {.work = 9, .noise = 1}, 60, 0.005, 33);
    Check("a game that just keeps up", {.work = 14.5, .noise = 0.4}, 60, 0.02, 45);
    Check("it gets hard, and stays fast enough", {.work = 2, .later = 10}, 60, 0.005, 33);
    Check("it gets easier", {.work = 20, .later = 2}, 54, 1, 40);
    Check("30 pictures a second", {.work = 3, .most = 30}, 30, 1, 30);
    Check("60 pictures a second on 120 Hz", {.work = 3, .display = 120}, 60, 1, 20);
    Check("120 pictures a second on 120 Hz", {.work = 3, .display = 120, .most = 120}, 120, 0.005, 20);

    // A game that is too slow for the display must not lose anything.
    const Result free = Play({.work = 21, .noise = 1, .paced = false}), slow = Play({.work = 21, .noise = 1});
    Expect(slow.fps > free.fps - 0.5, "a slow game stays as fast: " + std::to_string(slow.fps) + " instead of " + std::to_string(free.fps));
    return failures != 0;
}
