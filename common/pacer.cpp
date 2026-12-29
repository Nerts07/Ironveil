#include "pacer.h"

#include <algorithm>
#include <cmath>

namespace ironveil {
namespace {

// Kept free between the end of the work and the moment when the display takes the picture. With less, more pictures come too
// late. With more, the game feels slower.
constexpr double kReserve = 0.0010;
// When a picture comes too late for the display, a little more than what was missing is added to that. After some pictures on
// time, it slowly goes away.
constexpr double kLateReserve = 0.001;
constexpr double kLessReserve = 0.001 / 60;  // for each picture
constexpr int kShortestHold = 600, kLongestHold = 7200;  // pictures
// In a game with several threads, the last one shall wait so long for the next picture. Then it comes at the right moment.
constexpr double kHandoverWait = 0.0008;
// Where pictures are held back in Present, they shall be ready so much earlier than necessary.
constexpr double kHeldEarly = 0.0015;
// How far the thread that looks for input is moved at once.
constexpr double kStep = 0.0001;
// One picture in so many begins earlier, by so much. This shows how long the last thread takes when it need not wait.
constexpr uint64_t kCheckEvery = 48;
constexpr double kCheckEarly = 0.003;
// So many pictures must have been measured before any plan is made.
constexpr size_t kWarmUp = 8;

}  // namespace

template <size_t kSize>
double Pacer::Last<kSize>::Largest(size_t of) const {
    double result = 0;
    for (size_t i = 0; i < std::min(of, Count()); ++i) result = std::max(result, At(i));
    return result;
}

template <size_t kSize>
double Pacer::Last<kSize>::Smallest(size_t of) const {
    double result = Count() ? At(0) : 0;
    for (size_t i = 1; i < std::min(of, Count()); ++i) result = std::min(result, At(i));
    return result;
}

template <size_t kSize>
double Pacer::Last<kSize>::Middle(size_t of) const {
    std::array<double, kSize> sorted;
    const size_t count = std::min(of, Count());
    if (!count) return 0;
    for (size_t i = 0; i < count; ++i) sorted[i] = At(i);
    std::nth_element(sorted.begin(), sorted.begin() + count / 2, sorted.begin() + count);
    return sorted[count / 2];
}

template <size_t kSize>
double Pacer::Last<kSize>::Average(size_t of) const {
    double sum = 0;
    const size_t count = std::min(of, Count());
    for (size_t i = 0; i < count; ++i) sum += At(i);
    return count ? sum / static_cast<double>(count) : 0;
}

template <size_t kSize>
double Pacer::Last<kSize>::SecondLargest() const {
    double first = 0, second = 0;
    for (size_t i = 0; i < Count(); ++i) {
        const double value = At(i);
        if (value > first) second = first, first = value;
        else second = std::max(second, value);
    }
    return second;
}

template <size_t kSize>
double Pacer::Last<kSize>::Change(size_t of) const {
    const size_t count = std::min(of, Count());
    double sum = 0;
    for (size_t i = 0; i + 1 < count; ++i) sum += std::abs(At(i) - At(i + 1));
    return count > 1 ? sum / static_cast<double>(count - 1) : 0;
}

// The fastest picture of the last two seconds was surely ready in time. When the times vary, the usual one takes longer.
double Pacer::Usual() const { return game_.Smallest(128) + std::min(1.6 * game_.Change(32), 0.002); }

Pacer::Record& Pacer::Get(uint64_t picture) {
    Record& record = records_[picture % records_.size()];
    if (record.picture != picture) {
        record = {};
        record.picture = picture;
    }
    return record;
}

const Pacer::Record* Pacer::Find(uint64_t picture) const {
    const Record& record = records_[picture % records_.size()];
    return picture && record.picture == picture ? &record : nullptr;
}

void Pacer::Began(uint64_t picture, double when) { Get(picture).began = when; }

void Pacer::HandedOver(uint64_t picture, double when) {
    Record& record = Get(picture);
    record.handed_over = when;
    held_ = !record.began;
    if (!record.began || when < record.began) return;
    // Some games wait by themselves until the picture before is finished. When that one had to wait for a free image, this is not
    // work, but a sign that the queue is full.
    const Record* before = Find(picture - 1);
    if (before && before->blocked && before->finished > record.began) record.began = std::min(before->finished, when);
    game_.Add(when - record.began);
    if (game_.At(0) - Usual() > kHandoverWait / 2) never_waited_ = 0;
    else ++never_waited_;
}

void Pacer::GotImage(uint64_t picture, double asked, double when) {
    // A free image comes at once. When all of them wait for the display, this takes until the next refresh.
    if (when - asked > 0.0005) Get(picture).blocked = when;
}

void Pacer::MustStay(double duration, double refresh) {
    refresh_ = duration > 0 ? refresh : 0;
    // A duration that is a little longer than a refresh, only because of rounding, still means one.
    refreshes_ = refresh_ > 0 ? std::max(1, static_cast<int>(std::ceil(duration / refresh_ - 0.1))) : 1;
}

void Pacer::Finished(uint64_t picture, double when) {
    Record& record = Get(picture);
    record.finished = when;
    const Record* before = Find(picture - 1);
    if (before && before->finished) steps_.Add(when - before->finished);
    if (!record.handed_over) return;
    const double chip_free = before ? before->finished : 0;
    record.queued = std::max(0.0, chip_free - record.handed_over);
    queued_.Add(record.queued);
    // Only the work counts, not the time in which it waited for the picture before or for a free image. Otherwise a full queue
    // would look like a slow game. The game would then begin even earlier, and the queue would stay full forever.
    const double chip = std::max(0.0, when - std::max({record.handed_over, chip_free, record.blocked}));
    chip_.Add(chip);
    if (!record.began || record.handed_over < record.began) return;
    double game = record.handed_over - record.began;
    // In a game with several threads, a wait for the next picture is not work either.
    if (input_ && when - input_ < 6 * Interval()) game = std::min(game, Usual() + 2 * kHandoverWait);
    work_.Add(game + chip);
}

void Pacer::Shown(uint64_t picture, double when) {
    if (!when) return;
    Record& record = Get(picture);
    record.shown = when;
    last_shown_ = std::max(last_shown_, picture);
    if (record.finished) slack_.Add(when - Lead() - record.finished);
    if (!record.planned || !record.finished || picture < 120) return;  // a game that has just started still loads
    if (when < record.planned + refresh_ / 2) {
        if (only_behind_ > 0 && picture % 32 == 0) --only_behind_;
        if (++on_time_ <= hold_) return;
        reserve_ = std::max(reserve_ - kLessReserve, 0.0);
        if (on_time_ > 4 * hold_) hold_ = kShortestHold;
        return;
    }
    // Pictures behind a late one are late as well. But when it goes on like that, this display takes longer than expected.
    double missing = record.finished + Lead() - record.planned;
    const bool slow_display = missing <= 0;
    if (slow_display && ++only_behind_ < 6) return;
    only_behind_ = 0;
    missing = std::max(missing, 0.0) + kLateReserve;
    if (missing > refresh_ || picture <= last_planned_) return;  // a pause that no reserve can hide, or the plan is an old one
    last_planned_ = newest_planned_;
    // One late picture can happen, and when the work has just become more, the plan knows that by now. More of them in a short
    // time need a reserve, unless `NextStart` leaves room for such pictures already.
    const bool alone = !last_late_ || picture - last_late_ > 2 * kShortestHold;
    const bool known = record.began && work_.SecondLargest() + kReserve + reserve_ > record.finished - record.began;
    last_late_ = picture;
    if (on_time_ > hold_ && reserve_ > 0) hold_ = std::min(2 * hold_, kLongestHold);  // it was enough for a while, so keep it for longer
    on_time_ = 0;
    if (slow_display || (!alone && !known)) reserve_ = std::min(reserve_ + missing, 2 * refresh_);
}

double Pacer::Display(uint64_t picture, double work, double chip) const {
    const Record* shown = Find(last_shown_);
    if (refresh_ <= 0 || !shown || last_shown_ > picture || picture - last_shown_ > 8) return 0;
    // Goes from the last picture that is known to be on the display to this one. Each takes the first refresh that it can
    // reach, but not before the picture ahead of it has been there long enough.
    double display = shown->shown;
    for (uint64_t next = last_shown_ + 1; next <= picture; ++next) {
        const Record* record = Find(next);
        if (!record || !record->handed_over) return 0;
        const double finished = record->finished ? record->finished : std::max(record->began ? record->began + work : 0, record->handed_over + chip);
        const double refreshes = std::ceil((finished + Lead() - display) / refresh_ - 0.05);
        display += refresh_ * std::max<double>(refreshes, refreshes_);
    }
    return display;
}

double Pacer::NextStart(uint64_t picture) {
    if (work_.Count() < kWarmUp) return 0;
    const Record* before = Find(picture - 1);
    const double game = game_.Middle(8), chip = chip_.Middle(8);

    // The graphics chip is the slow part when pictures have to queue for it. Then the next one is needed only when the chip
    // has finished this one, and not before.
    const double fastest = steps_.Smallest(8), spare = std::max(0.002, fastest * 0.15);
    double chip_ready = 0;
    if (queued_.Smallest(6) > 0 && before && before->finished) chip_ready = before->finished + fastest - game_.Largest(8) - spare;

    // The slowest of the last few pictures counts as the work, because the next one is most like them. Of the last seconds,
    // the second slowest counts: slow pictures that come again and again need room, a single one does not.
    const double work = std::max(work_.Largest(12), work_.SecondLargest());
    const double display = Display(picture, work, chip);
    // When the game or the chip cannot keep up with the display, a wait for the display would only cost pictures.
    const Record* record = Find(picture);
    double plan = 0;
    if (display && std::max(game, chip) <= Interval() * 0.97) {
        Get(picture + 1).planned = display + Interval();
        newest_planned_ = picture + 1;
        plan = display + Interval() - Lead() - work - kReserve - reserve_;
    }
    // Some games have a limit of their own, and their wait for it looks like work. But then the pictures are finished too early
    // although there is no time left to wait. So wait a little longer each time, until that shows how long the work really is.
    if (!display || !record || plan > record->handed_over || steps_.Average(8) > 1.05 * Interval()) extra_ = std::max(extra_ - 0.0005, 0.0);
    else extra_ = std::clamp(extra_ + std::clamp((slack_.Smallest(8) - 2 * kReserve - reserve_) * 0.1, -0.002, 0.0005), 0.0, Interval());
    return std::max({chip_ready, plan, record ? record->handed_over + extra_ : 0});
}

double Pacer::NextHandover(uint64_t picture, double now) {
    if (chip_.Count() < kWarmUp) return 0;
    double plan = 0;
    const double chip = chip_.Middle(8), display = Display(picture - 1, 0, chip);
    const Record* two_before = Find(picture - 2);
    if (display && chip <= Interval() * 0.97) {
        Get(picture).planned = display + Interval();
        newest_planned_ = picture;
        plan = display + Interval() - Lead() - chip_.Largest(16) - kReserve - reserve_;
    } else if (queued_.Largest(6) > 0 && two_before && two_before->finished) {
        // The chip is the slow part. It needs this picture when it has finished the one before.
        const double fastest = steps_.Smallest(8);
        plan = two_before->finished + fastest - std::max(0.002, fastest * 0.15);
    }
    if (plan) early_.Add(plan - now);
    return plan;
}

double Pacer::NextInput(double now) {
    // Pictures that queue for the graphics chip come in its rhythm, all others in the one of the display.
    const double interval = queued_.Largest(6) > 0 ? std::max(Interval(), steps_.Average(8)) : Interval();
    if (refresh_ <= 0 || chip_.Count() < kWarmUp || !input_ || now - input_ > 6 * interval) {
        input_ = now;  // the first picture, or the first one after a pause
        never_waited_ = 0;
        return 0;
    }
    // Between this thread and the one that presents, pictures can wait for each other, and nobody can see that from outside.
    ++inputs_;
    if (held_) {
        // Pictures are held back in Present. That shows how much too early they are. A little is left for uneven work.
        input_ += interval + std::clamp((early_.Smallest(8) - kHeldEarly) * 0.1, -20 * kStep, 10 * kStep);
        input_ = std::max(input_, now);
        return input_ > now ? input_ : 0;
    }
    // But it shows when the last thread has to wait for its next picture, because it then takes longer than usual. So this
    // thread begins a little later each time until that happens, and then stays there.
    // It sees what a step has done only three pictures later. So the steps are small, and grow a little while nothing happens.
    const double waited = game_.Average(4) - Usual();
    double step;
    if (never_waited_) step = std::min(kStep + kStep * 0.1 * never_waited_, 5 * kStep);
    else step = std::clamp((kHandoverWait - waited) * 0.2, -10 * kStep, kStep);
    input_ = std::max(input_ + interval + step, now);
    const double begin = inputs_ % kCheckEvery ? input_ : input_ - kCheckEarly;
    return begin > now ? begin : 0;
}

}  // namespace ironveil
