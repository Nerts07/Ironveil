// Plays games against common/pacer.h by calculation only: no window, no Metal and no waiting.
//
// Each picture goes through the same steps as in a real game: the threads of the game, a free image of the window, the graphics
// chip and the refreshes of the display. The numbers of the display were measured on macOS 27. The pacer hears of each step
// only after it has happened, a little late, as from Metal.
#include "pacer.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <map>
#include <random>
#include <string>
#include <vector>

using ironveil::Pacer;

namespace {

int failures = 0;

void Expect(bool ok, const std::string& what) {
    printf("%s %s\n", ok ? "PASS" : "FAIL", what.c_str());
    failures += !ok;
}

struct Load {
    double game = 3, chip = 1;       // ms for a picture, on the processor and on the graphics chip
    double noise = 0.1;              // ms, up to so much more or less, on each
    double spike = 0, every = 1e9;   // ms more in one picture of so many, on the processor, at random
    std::function<void(int, Load&)> change = nullptr;  // called before each picture
};

struct Game {
    Load load;
    int threads = 1;         // 1 or 3
    double display = 60;     // Hz
    double cap = 60;         // pictures a second
    double lead = -0.7;      // ms more than a refresh from the finished picture to the display. The measured value
    int pictures = 1800;
    int skip = 300;          // do not count these
    bool paced = true;
    bool silent = false;     // the thread that presents does not read the clock, so it can wait only in Present
    bool limited = false;    // has a limit of 60 pictures a second itself, and looks for input after waiting for it
    bool careful = false;    // waits by itself until its last picture is finished
};

struct Result {
    double age = 0, age90 = 0;  // ms from the look at the input until the picture was on the display
    double fps = 0;
    double late = 0;            // pictures that came at least one refresh too late, of 1000
};

double Share(std::vector<double> values, double share) {
    std::sort(values.begin(), values.end());
    return values[std::min(values.size() - 1, static_cast<size_t>(static_cast<double>(values.size()) * share))];
}

Result Play(const Game& game) {
    Pacer pacer;
    std::mt19937 random(7);
    std::multimap<double, std::function<void()>> news;  // what the pacer will hear, and when
    const auto until = [&](double now) {
        while (!news.empty() && news.begin()->first <= now) {
            news.begin()->second();
            news.erase(news.begin());
        }
    };
    const auto between = [&](double low, double high) { return std::uniform_real_distribution<double>(low, high)(random); };

    const double refresh = 1 / game.display, stay = 1 / game.cap;
    const double interval = refresh * std::max(1.0, std::ceil(stay / refresh - 0.1));
    const double lead = refresh + game.lead / 1000;
    const int count = game.pictures;
    std::vector<double> looked(count + 1), handed(count + 1), got(count + 1), finished(count + 1), shown(count + 1);
    std::vector<double> render_took(count + 1), present_took(count + 1);
    Load load = game.load;
    double next = 0.0123, present_free = 0;

    for (int n = 1; n <= count; ++n) {
        if (load.change) load.change(n, load);
        double work = std::max(0.05, load.game + between(-load.noise, load.noise)) / 1000;
        if (between(0, load.every) < 1) work += load.spike / 1000;
        const double chip = std::max(0.05, load.chip + between(-load.noise, load.noise)) / 1000;

        // The game, on one thread or on three that hand each picture on.
        if (game.threads == 1) {
            looked[n] = game.careful ? std::max(next, finished[n - 1] + 0.0002) : next;
            if (game.limited) looked[n] = std::max(looked[n], looked[n - 1] + 1 / 60.02);
            handed[n] = looked[n] + work;
        } else {
            double begin = n > 1 ? render_took[n - 1] : next;  // goes on when the next thread has taken the last picture
            until(begin);
            // It takes a while until it is sure that this thread begins every picture.
            if (game.paced && n > 100) begin = std::max(begin, pacer.NextInput(begin));
            looked[n] = begin;
            render_took[n] = std::max(begin + work / 3, n > 1 ? present_took[n - 1] : 0);
            present_took[n] = std::max(render_took[n] + work / 3, present_free);
            handed[n] = present_took[n] + work / 3;
        }
        until(handed[n]);
        if (game.silent && game.paced) {
            if (n > 2) handed[n] = std::max(handed[n], finished[n - 2] + 0.0002);
            until(handed[n]);
            handed[n] = std::max(handed[n], pacer.NextHandover(n, handed[n]));
            until(handed[n]);
        }
        pacer.HandedOver(n, handed[n]);

        // There are three images. macOS copies each into the picture of the whole screen, and gives it back when that is shown.
        const double asked = std::max(handed[n], got[n - 1]) + 0.0001;
        got[n] = std::max(asked + 0.0001, n > 3 ? shown[n - 3] + 0.0003 : 0);
        news.emplace(got[n], [&pacer, n, asked, time = got[n], stay, refresh] {
            pacer.GotImage(n, asked, time);
            pacer.MustStay(stay, refresh);
        });
        finished[n] = std::max(got[n] + 0.0002, finished[n - 1]) + chip;
        news.emplace(finished[n] + 0.0002, [&pacer, n, time = finished[n]] { pacer.Finished(n, time); });
        double time = std::ceil((finished[n] + lead) / refresh) * refresh;
        if (n > 1) time = std::max(time, shown[n - 1] + interval);
        shown[n] = time;
        news.emplace(time + 0.001, [&pacer, n, time] { pacer.Shown(n, time); });

        // The wait before the next picture.
        double wait = handed[n] + 0.00005;
        if (!game.paced) {
            if (n > 3) wait = std::max(wait, finished[n - 3] + 0.0002);  // three pictures ahead, as in DXGI
        } else if (!game.silent) {
            wait = std::max(wait, finished[n - 1] + 0.0002);
            until(wait);
            wait = std::max(wait, pacer.NextStart(n)) + between(0, 0.0001);
            pacer.Began(n + 1, wait);
        }
        until(wait);
        next = present_free = wait;
    }

    std::vector<double> ages;
    int late = 0;
    for (int n = game.skip; n <= count; ++n) {
        ages.push_back((shown[n] - looked[n]) * 1000);
        late += shown[n] - shown[n - 1] > interval + refresh * 0.5;
    }
    Result result;
    result.age = Share(ages, 0.5);
    result.age90 = Share(ages, 0.9);
    result.fps = (count - game.skip) / (shown[count] - shown[game.skip]);
    result.late = 1000.0 * late / (count - game.skip);
    return result;
}

struct Case {
    const char* name;
    Game game;
    double age;   // ms that the median may have at most
    double late;  // pictures of 1000 that may come too late, on top of those without the pacer
};

void Compare(const Case& one) {
    Game plain = one.game;
    plain.paced = false;
    const Result before = Play(plain), after = Play(one.game);
    const bool ok = after.age <= one.age && after.late <= before.late + one.late && after.fps >= before.fps * 0.985;
    char text[200];
    snprintf(text, sizeof text, "%-36s age %6.1f -> %5.1f ms (90%%: %5.1f)   fps %5.1f -> %5.1f   late %5.1f -> %5.1f", one.name, before.age, after.age,
             after.age90, before.fps, after.fps, before.late, after.late);
    Expect(ok, text);
}

Load Step(double before, double after, int at) {
    Load load;
    load.game = before;
    load.change = [=](int n, Load& now) { now.game = n < at ? before : after; };
    return load;
}

}  // namespace

int main() {
    const Case cases[] = {
        // One thread
        {"small game", {.load = {3, 1}}, 23, 1},
        {"tiny game", {.load = {0.5, 0.3}}, 20, 1},
        {"half of the time is work", {.load = {5, 4}}, 28, 1},
        {"processor and chip overlap", {.load = {10, 10}}, 40, 1},
        {"nearly at the limit", {.load = {4, 15.5}}, 40, 3},
        {"uneven work", {.load = {.game = 5, .chip = 3, .noise = 1.5}}, 30, 3},
        {"a slow picture now and then", {.load = {.game = 4, .chip = 2, .spike = 8, .every = 60}}, 36, 8},
        {"the chip is too slow", {.load = {4, 21}}, 75, 1000},
        {"the chip is slow and uneven", {.load = {.game = 5, .chip = 24, .noise = 4}}, 75, 1000},
        {"the processor is too slow", {.load = {22, 3}}, 60, 1000},
        {"suddenly more work", {.load = Step(3, 11, 900)}, 35, 2},
        {"suddenly less work", {.load = Step(12, 3, 600)}, 24, 2},
        {"30 pictures a second", {.load = {3, 1}, .cap = 30}, 23, 1},
        {"60 on a display with 120 Hz", {.load = {3, 1}, .display = 120}, 15, 1},
        {"120 on a display with 120 Hz", {.load = {3, 1}, .display = 120, .cap = 120}, 15, 1},
        {"a display that takes longer", {.load = {3, 1}, .lead = 5}, 32, 6},
        {"a game that waits by itself", {.load = {3, 1}, .careful = true}, 23, 1},
        {"a chip that changes its speed", {.load = {.game = 4, .chip = 11, .noise = 3.5, .spike = 0}, .pictures = 3600}, 50, 4},
        {"a slow second every 20 seconds", {.load = {.change = [](int n, Load& now) { now.chip = n % 1200 > 1140 ? 9 : 2; }}, .pictures = 12000}, 32, 1},
        {"one bad second, then calm", {.load = {.change = [](int n, Load& now) { now.game = n > 400 && n < 460 && n % 9 == 0 ? 14 : 3; }}, .pictures = 3600, .skip = 1500}, 23, 1},
        {"a limit of its own", {.load = {3, 1}, .limited = true}, 24, 1},
        {"a limit of its own, and pauses", {.load = {.game = 2, .chip = 4, .change = [](int n, Load& now) { now.game = n % 300 == 299 ? 45 : 2; }}, .limited = true}, 28, 7},
        {"long pauses", {.load = {.game = 2, .chip = 4, .change = [](int n, Load& now) { now.game = n % 300 == 299 ? 45 : 2; }}}, 28, 7},  // no reserve hides them
        {"never reads the clock", {.load = {3, 1}, .silent = true}, 37, 1},
        // Three threads
        {"three threads, small game", {.load = {3, 1}, .threads = 3}, 26, 1},
        {"three threads, as Unreal Engine", {.load = {10, 5}, .threads = 3}, 37, 1},
        {"three threads, uneven", {.load = {.game = 10, .chip = 5, .noise = 1.5}, .threads = 3}, 42, 4},
        {"three threads, very uneven", {.load = {.game = 8, .chip = 3, .noise = 3}, .threads = 3}, 48, 6},
        {"three threads, longer than a refresh", {.load = {22, 8}, .threads = 3}, 60, 2},
        {"three threads, the chip is too slow", {.load = {10, 21}, .threads = 3}, 80, 1000},
        {"three threads, far too slow", {.load = {12, 36}, .threads = 3}, 110, 1000},
        {"three threads, slow and uneven", {.load = {.game = 10, .chip = 24, .noise = 4}, .threads = 3}, 100, 1000},
        {"three threads, the chip gets free", {.load = {.game = 8, .chip = 30, .change = [](int n, Load& now) { now.chip = n < 700 ? 30 : 4; }}, .threads = 3}, 40, 1000},
        {"three threads, suddenly more work", {.load = Step(6, 15, 900), .threads = 3}, 42, 3},
        {"three threads, a slow one now and then", {.load = {.game = 9, .chip = 3, .spike = 8, .every = 60}, .threads = 3}, 48, 8},
        {"silent threads, small game", {.load = {3, 1}, .threads = 3, .silent = true}, 26, 1},
        {"silent threads, as Unreal Engine", {.load = {10, 5}, .threads = 3, .silent = true}, 38, 1},
        {"silent threads, uneven", {.load = {.game = 10, .chip = 5, .noise = 1.5}, .threads = 3, .silent = true}, 42, 2},
        {"silent threads, the chip is too slow", {.load = {10, 21}, .threads = 3, .silent = true}, 110, 1000},
        {"silent threads, suddenly more work", {.load = Step(6, 15, 900), .threads = 3, .silent = true}, 45, 4},
        {"silent threads, a slow one now and then", {.load = {.game = 9, .chip = 3, .spike = 8, .every = 60}, .threads = 3, .silent = true}, 50, 8},
    };
    for (const Case& one : cases) Compare(one);
    printf("%d of %zu failed\n", failures, std::size(cases));
    return failures ? 1 : 0;
}
