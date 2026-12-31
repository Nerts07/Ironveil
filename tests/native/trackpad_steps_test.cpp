// Swipes against common/trackpad_steps.h by calculation only: no trackpad and no window.
#include "trackpad_steps.h"

#include <cstdio>
#include <string>

namespace {

using ironveil::TrackpadSteps;
int failures = 0;

void Expect(bool ok, const std::string& what) {
    printf("%s %s\n", ok ? "PASS" : "FAIL", what.c_str());
    failures += !ok;
}

// The fingers of a player. Each swipe begins slowly, gets fast and slow again, as real ones do.
struct Player {
    TrackpadSteps steps;
    double now = 1;
    int up = 0, down = 0;

    void Move(double y, double x) {
        const int step = steps.Move(y, x, now);
        up += step > 0, down += step < 0;
        now += 1.0 / 120;
    }
    // `points`: how far, as macOS counts it.
    void Swipe(double seconds, double points, double side = 0) {
        steps.Reset();
        const int events = std::max(3, static_cast<int>(seconds * 120));
        double sum = 0;
        for (int i = 0; i < events; ++i) sum += std::sin(M_PI * (i + 0.5) / events);
        for (int i = 0; i < events; ++i) {
            const double part = std::sin(M_PI * (i + 0.5) / events) / sum;
            Move(points * part, side * part);
        }
        now += 0.15;  // the hand goes back
    }
};

std::string Text(const char* what, const Player& player) { return std::string(what) + ": " + std::to_string(player.up) + " up, " + std::to_string(player.down) + " down"; }

}  // namespace

int main() {
    const struct { const char* name; TrackpadSteps::Pace pace; } paces[] = {{"slow", TrackpadSteps::kSlow}, {"normal", TrackpadSteps::kNormal}, {"fast", TrackpadSteps::kFast}};
    for (const auto& [name, pace] : paces) {
        // A short swipe is one step, whether macOS counts 30 points for it or 1500.
        for (const double points : {30.0, 200.0, 1500.0}) {
            Player player;
            player.steps.SetPace(pace);
            for (int i = 0; i < 5; ++i) player.Swipe(0.14, points);
            for (int i = 0; i < 4; ++i) player.Swipe(0.14, -points);
            Expect(player.up == 5 && player.down == 4, Text((std::string(name) + ", 5 short swipes up and 4 down, " + std::to_string(static_cast<int>(points)) + " points each").c_str(), player));
        }
    }
    // A long one goes on at the same pace, however fast the fingers are.
    int counts[2] = {};
    for (int fast : {0, 1}) {
        Player player;
        player.Swipe(1.2, fast ? 6000 : 900);
        counts[fast] = player.up;
        Expect(player.up >= 7 && player.up <= 10 && !player.down, Text(fast ? "a long, fast swipe" : "a long, quiet swipe", player));
    }
    Expect(std::abs(counts[0] - counts[1]) <= 1, "both make nearly the same number of steps");
    {
        Player player;
        for (int i = 0; i < 240; ++i) player.Move(i % 2 ? 3 : -3, i % 3 ? 1 : -2);
        Expect(!player.up && !player.down, Text("fingers that only rest", player));
    }
    {
        Player player;
        player.Swipe(0.14, 0, 200), player.Swipe(0.14, 0, 200), player.Swipe(0.14, 0, -200);
        Expect(player.up == 1 && player.down == 2, Text("two swipes to the right and one to the left", player));
    }
    {
        Player player;
        player.Swipe(0.14, 200, 90);
        Expect(player.up == 1 && !player.down, Text("a swipe that is not quite straight", player));
    }
    {
        Player player;
        for (int i = 0; i < 10; ++i) player.Move(20, 0);
        const double turned = player.now;
        while (!player.down && player.now < turned + 1) player.Move(-6, 0);
        Expect(player.up == 1 && player.down == 1 && player.now - turned < 0.03, Text("back without lifting the fingers, at once", player));
    }
    {
        Player player;
        for (int part = 0; part < 3; ++part, player.now += 0.4)
            for (int i = 0; i < 6; ++i) player.Move(8, 0);
        Expect(player.up == 3, Text("three moves with a rest between them, fingers down", player));
    }
    return failures != 0;
}
