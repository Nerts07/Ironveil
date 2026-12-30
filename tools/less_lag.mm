// Makes the mouse, the keyboard and controllers feel faster in Windows games, and in old Mac games with 32Silicon.
//
// Mullion lets a game run up to three pictures ahead, and macOS keeps up to three more in a queue for the display. So a game that
// is faster than the display shows everything about eight refreshes late, which is 130 ms at 60 Hz. This library lets the game
// wait just before it looks for input, and begin each picture as late as possible. common/pacer.h decides when that is.
//
// Ironveil lets macOS load it into Wine's programs (DYLD_INSERT_LIBRARIES), as it does with tools/app_name.c. Nothing in the files
// of Wine or Mullion changes. In memory, it steps between them and macOS at these places:
//
//   the game calls Present         Mullion asks the window's CAMetalLayer for its delegate, on the thread of the game
//   the picture gets an image      nextDrawable, on a thread of Mullion
//   the picture is finished        after presentDrawable: (Metal 3) or signalDrawable: (Metal 4)
//   the picture is shown           addPresentedHandler:
//   the game goes on               the next time its thread reads the clock. Nearly every game does that first, and Wine does it
//                                  whenever a program looks for messages
//
// With Wine for ARM64, the same code is a part of our driver, tools/driver. DXMT draws DirectX 10 and 11 there, and Mullion
// DirectX 12. Both have the same places.
//
// 32Silicon runs old Mac games without Wine and Mullion. It keeps up to three pictures in the queue for the display, too. There, the
// variable IRONVEIL_LESS_LAG=32silicon chooses other places:
//
//   the game shows a picture       nextDrawable, which 32Silicon calls on the thread of the game when the game follows the display
//   the game goes on               the next time it looks for input. 32Silicon then asks macOS how many events wait, with
//                                  GetNumEventsInQueue. It does so for every kind of game, and looks no further when there are none
//
// When one of these is missing, for example with another Mullion, games run as they would without this library. It also gives up
// when waiting does not help, and it never waits longer than a tenth of a second.
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>
#include <dlfcn.h>
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#include <mach-o/nlist.h>
#include <mach/mach.h>
#include <mach/mach_time.h>
#import <objc/message.h>
#import <objc/runtime.h>
#include <pthread.h>
#include <sys/event.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "pacer.h"
#include "replace_import.h"

namespace {

// ---- Time ----

double Seconds(uint64_t ticks) {
    static const mach_timebase_info_data_t base = [] { mach_timebase_info_data_t value; mach_timebase_info(&value); return value; }();
    return static_cast<double>(ticks) * base.numer / base.denom / 1e9;
}
double Now() { return Seconds(mach_absolute_time()); }

// macOS wakes most threads up to a few milliseconds late, to save power. A timer that is marked as critical is on time.
void SleepUntil(double time) {
    struct Queue {
        const int file = kqueue();
        ~Queue() { close(file); }
    };
    static thread_local const Queue queue;
    for (double left = time - Now(); left > 0.00002; left = time - Now()) {
        struct kevent64_s timer, fired;
        EV_SET64(&timer, 1, EVFILT_TIMER, EV_ADD | EV_ONESHOT, NOTE_NSECONDS | NOTE_CRITICAL, static_cast<int64_t>(left * 1e9), 0, 0, 0);
        if (kevent64(queue.file, &timer, 1, &fired, 1, 0, nullptr) < 0 && errno != EINTR) return;  // a signal of Wine is no reason to stop
    }
}

bool talks = false;    // IRONVEIL_LOG=info
bool old_mac = false;  // this is 32Silicon and not Wine
bool compares = false;  // IRONVEIL_LAG_COMPARE=1: waits only in every other ten seconds, to see the difference in one run

bool Rests(double now) { return compares && static_cast<int64_t>(now / 10) % 2; }

}  // namespace

// ---- A window that a game draws into ----

@interface IronveilLagWindow : NSObject {
@public
    pthread_mutex_t lock;  // protects everything below
    pthread_cond_t changed;
    ironveil::Pacer pacer;
    uint64_t handedOver;  // pictures for which the game has called Present
    uint64_t taken;       // those of them that got an image
    uint64_t finished;    // those that the graphics chip has finished
    const void* images[16];  // the image of each picture, by its number
    double lastTaken;     // when the last image arrived, or 0 while Mullion waits for one
    bool waits;           // for the display. Otherwise pictures follow each other as fast as they can
    double refresh;       // seconds, of the display that has the window
    double lookedUp;      // when that was asked for

    const void* place;    // where in Mullion the question comes from that belongs to Present. There is another place, too
    const void* lastPlace;

    double silentUntil;   // no waiting before this time, because the last wait was in vain
    double silence;

    // A game may look for input on a thread of its own, once for each picture.
    pthread_t inputThread;
    double lastInput;

    // For the log
    uint64_t counted, late, lost;
    double lastShown;
    double handedAt[16];  // when the game called Present, by the number of the picture
    double ages[2][600];  // from there until it was shown, with and without waiting
    unsigned aged[2];
}
@end

@implementation IronveilLagWindow
- (instancetype)init {
    if ((self = [super init])) {
        pthread_mutex_init(&lock, nullptr);
        pthread_cond_init(&changed, nullptr);
        silence = 1;
    }
    return self;
}
- (void)dealloc {
    pthread_cond_destroy(&changed);
    pthread_mutex_destroy(&lock);
}
@end

namespace {

struct Lock {
    explicit Lock(IronveilLagWindow* window) : window(window) { pthread_mutex_lock(&window->lock); }
    ~Lock() { pthread_mutex_unlock(&window->lock); }
    IronveilLagWindow* const window;
};

// The window that a picture was last presented to. Threads that look for input belong to this one.
std::atomic<void*> current_window = nullptr;  // an IronveilLagWindow. Never freed, there is one for each window of a game

IronveilLagWindow* WindowOf(CAMetalLayer* layer) {
    static const char key = 0;
    IronveilLagWindow* window = objc_getAssociatedObject(layer, &key);
    if (window) return window;
    static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
    pthread_mutex_lock(&lock);
    window = objc_getAssociatedObject(layer, &key);
    if (!window) {
        window = [IronveilLagWindow new];
        CFBridgingRetain(window);  // other threads may still use it when the layer is gone
        objc_setAssociatedObject(layer, &key, window, OBJC_ASSOCIATION_RETAIN);
    }
    pthread_mutex_unlock(&lock);
    return window;
}

// ---- The thread of the game ----

struct Thread {
    void* window = nullptr;     // it has just presented a picture there, and has not waited yet
    void* last_window = nullptr;
    uint64_t picture = 0;       // which one
    double presented = 0;       // when
    bool several = false;       // it presents to several windows, one after the other

    // Looking for messages
    double looked = 0, begun = 0, waited_for_messages = 0;
    uint64_t begins = 0;        // how often it has begun a picture, since the window had `handed_over` of them
    uint64_t handed_over = 0;
    uint64_t looks = 0;         // how often it has looked for messages since then. Several times in a row count as one
    uint64_t looks_each = 0;    // how often it does that for each picture, or 0 while that is not known
    uint64_t looks_now = 0;     // and in this one
    double banned_until = 0, ban = 5;
};
thread_local Thread this_thread;

// Another thread than the one that presents waits before it looks for input, and still does so.
bool HasInputThread(const IronveilLagWindow* window, double now) {
    return window->inputThread && now - window->lastInput < std::max(0.1, 4 * window->pacer.Interval());
}

// Lets the game wait after Present, or as soon as its thread shows itself again.
void WaitAfterPresent(Thread& thread, bool still_useful) {
    IronveilLagWindow* const window = (__bridge IronveilLagWindow*)thread.window;
    const uint64_t picture = thread.picture;
    thread.window = nullptr;
    double until = 0;
    {
        const Lock lock(window);
        const double start = Now();
        if (start < window->silentUntil || Rests(start)) return;
        // At most one picture may wait for the graphics chip while the game works on the next.
        while (window->finished + 1 < picture) {
            const double left = start + 0.1 - Now();
            timespec time = {0, static_cast<long>(std::max(0.0, left) * 1e9)};
            if (left > 0 && pthread_cond_timedwait_relative_np(&window->changed, &window->lock, &time) != ETIMEDOUT) continue;
            // Nothing was finished. Perhaps nobody can see the window, or the chip waits for the game. Do not get in the way,
            // and for longer each time.
            window->silence = start - window->silentUntil > 10 ? 1 : std::min(window->silence * 2, 60.0);
            window->silentUntil = Now() + window->silence;
            if (talks) fprintf(stderr, "ironveil: info: less lag: heard nothing of picture %llu\n", picture - 1);
            return;
        }
        if (!still_useful) return;
        const double now = Now();
        if (!thread.several) until = window->pacer.NextStart(picture);
        until = until > now ? std::min(until, now + 0.1) : 0;
        window->pacer.Began(picture + 1, until ? until : now);
    }
    if (until) SleepUntil(until);
}

// The game has called Present on this thread. Mullion has not yet taken over the picture.
void HandOver(IronveilLagWindow* window, const void* place) {
    Thread& thread = this_thread;
    void* const raw = (__bridge void*)window;
    double until = 0;
    {
        const Lock lock(window);
        window->lastPlace = place;
        if (window->place != place) return;
    }
    if (thread.window) {
        // It has not read the clock since its last picture. So the only place to wait is here. That is better than a long queue,
        // and in a game with several threads it costs nothing: the thread that looks for input is told how long this was.
        const bool same = thread.window == raw;
        WaitAfterPresent(thread, false);
        const Lock lock(window);
        const double now = Now();
        if (same && !thread.several && now >= window->silentUntil) until = window->pacer.NextHandover(window->handedOver + 1, now);
        if (until <= now) until = 0;
        until = std::min(until, now + 0.1);
    }
    if (until) SleepUntil(until);
    const Lock lock(window);
    const double now = Now();
    // A picture that Mullion has not taken for so long never needed an image, for example because the window was hidden.
    if (window->handedOver > window->taken && window->lastTaken && now - window->lastTaken > 0.05) window->taken = window->finished = window->handedOver;
    window->pacer.HandedOver(++window->handedOver, now);
    window->handedAt[window->handedOver % std::size(window->handedAt)] = now;
    thread.several = thread.last_window && thread.last_window != raw;
    thread.window = thread.last_window = raw;
    thread.picture = window->handedOver;
    thread.presented = now;
    current_window = raw;
}

// Every time this thread reads the clock.
void ReadsClock() {
    if (this_thread.window) WaitAfterPresent(this_thread, true);
}

// A program looks for messages. Input comes with them, so this is the moment to wait on a thread that does not present.
void LooksForMessages() {
    Thread& thread = this_thread;
    if (thread.window) return WaitAfterPresent(thread, true);
    void* const raw = current_window;
    if (!raw) return;
    const double now = Now();
    if (Rests(now)) return;
    IronveilLagWindow* const window = (__bridge IronveilLagWindow*)raw;
    if (raw == thread.last_window && now - thread.presented < 1) return;  // it presents by itself

    // Programs look several times in a row until nothing is left.
    const double gap = now - thread.looked;
    thread.looked = now;
    if (gap < 0.001) return;

    double until = 0;
    {
        const Lock lock(window);
        const double interval = window->pacer.Interval();
        if (interval <= 0) return;
        ++thread.looks;
        ++thread.looks_now;
        // Some games look again later in the same picture. At first, the time tells which look begins a picture, and later the
        // number of looks. By then the thread may work without any pause, and the time says nothing any more.
        if (thread.looks_each ? thread.looks_now < thread.looks_each && now - thread.begun < 2 * interval : now - thread.begun < 0.6 * interval) return;
        const bool pause = now - thread.begun > 0.5;
        thread.begun = now;
        thread.looks_now = 0;
        const bool mine = window->inputThread == pthread_self();
        // Is this the thread that begins each picture? Then it comes once for each, and never sleeps until a message arrives.
        // A thread that only collects messages must not wait here, because it would hold back the input.
        const int64_t pictures = static_cast<int64_t>(window->handedOver - thread.handed_over);
        // Some may be on their way, and a game may leave out a few.
        const int64_t begins = static_cast<int64_t>(thread.begins);
        const bool out_of_step = std::abs(pictures - begins) > 6 + begins / 33;
        if (pause || out_of_step || now - thread.waited_for_messages < 2 || now < window->silentUntil) {
            if (out_of_step && mine) {
                thread.banned_until = now + thread.ban;
                thread.ban *= 2;
            }
            if (mine) window->inputThread = nullptr;
            thread.begins = thread.looks = thread.looks_each = 0;
            thread.handed_over = window->handedOver;
            return;
        }
        if (++thread.begins < 60 || now < thread.banned_until) return;
        if (!thread.looks_each) thread.looks_each = std::max<uint64_t>(1, (thread.looks + thread.begins / 2) / thread.begins);
        if (!mine) {
            if (HasInputThread(window, now)) return;
            window->pacer.RestartInput();
            window->inputThread = pthread_self();
        }
        window->lastInput = now;
        until = window->pacer.NextInput(now);
    }
    if (until > now) {
        SleepUntil(std::min(until, now + 0.1));
        thread.looked = thread.begun = Now();
    }
}

// ---- Mullion's thread, and Metal's ----

void Shown(IronveilLagWindow* window, uint64_t picture, double time) {
    const Lock lock(window);
    window->pacer.Shown(picture, time);
    if (!talks) return;
    ++window->counted;
    if (!time) ++window->lost;
    if (time && window->lastShown && time - window->lastShown > window->pacer.Interval() + window->refresh / 2) ++window->late;
    if (time) window->lastShown = time;
    // The first two seconds after a change still belong to the time before it.
    if (compares && time && picture + std::size(window->handedAt) > window->handedOver && std::fmod(time, 10) > 2) {
        const int kind = Rests(time);
        double (&ages)[600] = window->ages[kind];
        ages[window->aged[kind]++] = time - window->handedAt[picture % std::size(window->handedAt)];
        if (window->aged[kind] == std::size(ages)) window->aged[kind] = 0;
        if (window->aged[kind] % 200 == 0) {
            const unsigned count = window->aged[kind] ? window->aged[kind] : std::size(ages);
            std::sort(ages, ages + count);
            fprintf(stderr, "ironveil: info: less lag: %s, from Present to the display: middle %.1f ms, 90%% within %.1f, of %u pictures\n", kind ? "off" : "on", 1000 * ages[count / 2],
                    1000 * ages[count * 9 / 10], count);
        }
    }
    if (window->counted % 600 == 0) {
        fprintf(stderr, "ironveil: info: less lag: %llu pictures, the last 600 with %llu late and %llu never shown, input on %s\n", window->counted, window->late, window->lost,
                HasInputThread(window, Now()) ? "a thread of its own" : "the thread that presents");
        window->late = window->lost = 0;
    }
}

void Finished(IronveilLagWindow* window, uint64_t picture, double time) {
    const Lock lock(window);
    window->pacer.Finished(picture, time);
    window->finished = std::max(window->finished, picture);
    pthread_cond_broadcast(&window->changed);
}

// The picture that an image was given to, or 0.
uint64_t PictureOf(IronveilLagWindow* window, const void* image) {
    for (uint64_t i = 0; i < std::size(window->images) && i < window->taken; ++i)
        if (window->images[(window->taken - i) % std::size(window->images)] == image) return window->taken - i;
    return 0;
}

// The view that shows a layer, or nil. Mullion puts its views into Wine's windows.
id ViewOf(CAMetalLayer* layer) {
    for (NSObject* window in [[objc_getClass("NSApplication") performSelector:@selector(sharedApplication)] valueForKey:@"windows"])
        for (NSObject* view in [window valueForKeyPath:@"contentView.subviews"])
            if ([view valueForKey:@"layer"] == layer) return view;
    return nil;
}

// Asks how fast the display is that has the window. Windows can move, so ask again every second. Only the main thread may.
void LookUpDisplay(CAMetalLayer* layer, IronveilLagWindow* window, double now) {
    if (now - window->lookedUp < 1) return;
    window->lookedUp = now;
    // Nothing of AppKit is linked here, because most programs of Wine do not need it. So everything is asked for by its name.
    dispatch_async(dispatch_get_main_queue(), ^{
        NSNumber* interval = [ViewOf(layer) valueForKeyPath:@"window.screen.minimumRefreshInterval"];
        if (!interval) interval = [[objc_getClass("NSScreen") performSelector:@selector(mainScreen)] valueForKey:@"minimumRefreshInterval"];
        const Lock lock(window);
        if (interval.doubleValue > 0) window->refresh = interval.doubleValue;
    });
}

// ---- Stepping in ----

// Replaces a method of a class, also when the class only inherits it. `before` gets the old one first, because other threads may
// call the new one at once.
template <typename Function>
void Replace(Class type, SEL name, Function* replacement, Function*& before) {
    const Method method = type ? class_getInstanceMethod(type, name) : nullptr;
    if (!method || before) return;
    before = reinterpret_cast<Function*>(method_getImplementation(method));
    const auto implementation = reinterpret_cast<IMP>(replacement);
    if (!class_addMethod(type, name, implementation, method_getTypeEncoding(method))) method_setImplementation(method, implementation);
}

id (*delegate_of)(CAMetalLayer*, SEL);
id<CAMetalDrawable> (*next_image)(CAMetalLayer*, SEL);
void (*show_after)(id, SEL, CFTimeInterval);
void (*show)(id, SEL);
void (*present3)(id, SEL, id);
void (*present3_after)(id, SEL, id, CFTimeInterval);
void (*signal4)(id, SEL, id);

const char window_key = 0;  // an image knows its window by this

id Delegate(CAMetalLayer* self, SEL name) {
    if (!pthread_main_np()) HandOver(WindowOf(self), __builtin_return_address(0));
    return delegate_of(self, name);
}

// How long a picture has to stay. Also comes from presentDrawable:afterMinimumDuration:, which calls this when it is time.
void ShowAfter(id self, SEL name, CFTimeInterval duration) {
    bool one_refresh = false;
    if (IronveilLagWindow* window = objc_getAssociatedObject(self, &window_key)) {
        const Lock lock(window);
        window->pacer.MustStay(duration, window->refresh);
        window->waits = true;
        one_refresh = duration < window->refresh * 1.02 && ((id<CAMetalDrawable>)self).layer.displaySyncEnabled;
    }
    // When the layer follows the display, each picture stays for a refresh anyway. Asking for that again only makes macOS want
    // the picture about a millisecond earlier. But Mullion lets it follow only in Direct3D 12. In Direct3D 11, the duration is all
    // that keeps two pictures from falling into the same refresh, where nobody would see the first one.
    if (one_refresh && show) return show(self, @selector(present));
    show_after(self, name, duration);
}
void Show(id self, SEL name) {
    if (IronveilLagWindow* window = old_mac ? nil : objc_getAssociatedObject(self, &window_key)) {
        const Lock lock(window);
        window->pacer.MustStay(0, window->refresh);
        window->waits = false;
    }
    show(self, name);
}

void WatchCommands(id<MTLCommandBuffer> commands, id image) {
    IronveilLagWindow* const window = objc_getAssociatedObject(image, &window_key);
    if (!window) return;
    uint64_t picture;
    {
        const Lock lock(window);
        picture = PictureOf(window, (__bridge const void*)image);
    }
    if (picture) [commands addCompletedHandler:^(id<MTLCommandBuffer> done) { Finished(window, picture, done.GPUEndTime > 0 ? done.GPUEndTime : Now()); }];
}
void Present3(id self, SEL name, id image) {
    WatchCommands(self, image);
    present3(self, name, image);
}
void Present3After(id self, SEL name, id image, CFTimeInterval duration) {
    WatchCommands(self, image);
    present3_after(self, name, image, duration);
}

// Metal 4 tells nobody but the owner of the commands when they are finished. An event of our own, right behind them in the same
// queue, says it as well.
API_AVAILABLE(macos(26.0)) void Signal4(id self, SEL name, id image) {
    signal4(self, name, image);
    IronveilLagWindow* const window = objc_getAssociatedObject(image, &window_key);
    if (!window) return;
    static id<MTLSharedEvent> event;
    static id listener;
    static std::atomic<uint64_t> last = 0;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        event = [((id<CAMetalDrawable>)image).layer.device newSharedEvent];
        listener = [[objc_getClass("MTLSharedEventListener") alloc]
            initWithDispatchQueue:dispatch_queue_create("ironveil less lag", dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_USER_INTERACTIVE, 0))];
    });
    uint64_t picture;
    {
        const Lock lock(window);
        picture = PictureOf(window, (__bridge const void*)image);
    }
    if (!event || !listener || !picture) return;
    const uint64_t value = ++last;
    [event notifyListener:listener atValue:value block:^(id<MTLSharedEvent>, uint64_t) { Finished(window, picture, Now()); }];
    reinterpret_cast<void (*)(id, SEL, id, uint64_t)>(objc_msgSend)(self, sel_registerName("signalEvent:value:"), event, value);
}

// The classes behind Metal's interfaces have other names on every Mac, and others again while Metal checks a program. So ask
// objects for them.
void StepIntoMetal(id<MTLDevice> device, id image) {
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        Replace(object_getClass(image), @selector(presentAfterMinimumDuration:), ShowAfter, show_after);
        Replace(object_getClass(image), @selector(present), Show, show);
        @autoreleasepool {
            const Class commands = object_getClass([[device newCommandQueue] commandBuffer]);
            Replace(commands, @selector(presentDrawable:), Present3, present3);
            Replace(commands, @selector(presentDrawable:afterMinimumDuration:), Present3After, present3_after);
            const SEL new_queue = sel_registerName("newMTL4CommandQueue");
            if (@available(macOS 26.0, *))
                if ([device respondsToSelector:new_queue]) {
                    const id queue = CFBridgingRelease(reinterpret_cast<void* (*)(id, SEL)>(objc_msgSend)(device, new_queue));
                    Replace(object_getClass(queue), sel_registerName("signalDrawable:"), Signal4, signal4);
                }
        }
    });
}

std::atomic<uint64_t> images_asked = 0;  // changes with every picture of an old Mac game

id<CAMetalDrawable> NextImage(CAMetalLayer* self, SEL name) {
    IronveilLagWindow* const window = WindowOf(self);
    const bool follows = self.displaySyncEnabled;
    if (old_mac) ++images_asked;
    if (old_mac && follows) HandOver(window, nullptr);
    const double asked = Now();
    uint64_t picture = 0;
    NSUInteger images = 3;
    if (old_mac) {
        const Lock lock(window);
        window->waits = follows;
        window->pacer.MustStay(follows ? window->refresh : 0, window->refresh);
        if (follows) picture = ++window->taken;
        window->lastTaken = 0;
    } else {
        const Lock lock(window);
        // Without waiting for the display, no plan is possible. Then a shorter queue has to do. Here it costs no pictures.
        if (!window->waits && window->taken) images = 2;
        // Mullion asks for an image right after the game has called Present. So the last question before that came from there.
        if (window->lastPlace && !window->place) {
            window->place = window->lastPlace;
        } else if (window->place && window->taken < window->handedOver) {
            picture = ++window->taken;
        }
        window->lastTaken = 0;
    }
    if (!old_mac && self.maximumDrawableCount != images) self.maximumDrawableCount = images;
    id<CAMetalDrawable> const image = next_image(self, name);
    const double got = Now();
    LookUpDisplay(self, window, got);
    {
        const Lock lock(window);
        window->lastTaken = got;
        window->images[picture % std::size(window->images)] = (__bridge const void*)image;
        if (picture) window->pacer.GotImage(picture, asked, got);
    }
    if (!image) return image;
    StepIntoMetal(self.device, image);
    if (!picture) return image;
    objc_setAssociatedObject(image, &window_key, window, OBJC_ASSOCIATION_RETAIN);
    [image addPresentedHandler:^(id<MTLDrawable> shown) { Shown(window, picture, shown.presentedTime); }];
    return image;
}

// ---- The clock, and looking for messages ----

unsigned long (*count_events)(void* queue);
unsigned long CountEvents(void* queue) {
    ReadsClock();
    const unsigned long count = count_events(queue);
    // Without vsync, some games run in circles until it is time for their next picture, and keep a whole core busy with it. When
    // a game asks again and again and makes no picture, it sleeps a little each time. But only in the first half of its pause:
    // the processor and the graphics chip get slow while a game sleeps. With sleep until the end, the lag was 6 ms longer.
    static thread_local struct { uint64_t image = 0; double began = 0, interval = 0; int in_vain = 0; } last;
    const uint64_t image = images_asked;
    if (image != last.image) {
        const double now = Now();
        last = {image, now, std::min(now - last.began, 0.1), 0};
    } else if (!count && ++last.in_vain > 16 && Now() < last.began + last.interval / 2) {
        SleepUntil(Now() + 0.00025);
        return count_events(queue);
    }
    return count;
}

uint64_t (*read_clock)();
uint64_t ReadClock() {
    ReadsClock();
    return read_clock();
}

using Status = int32_t;  // NTSTATUS
Status (*read_counter)(int64_t* counter, int64_t* frequency);
Status ReadCounter(int64_t* counter, int64_t* frequency) {
    LooksForMessages();
    return read_counter(counter, frequency);
}

Status (*wait_for_objects)(uint32_t count, void* const* handles, uint32_t type, uint8_t alertable, const int64_t* timeout);
Status WaitForObjects(uint32_t count, void* const* handles, uint32_t type, uint8_t alertable, const int64_t* timeout) {
    if (!timeout || *timeout) this_thread.waited_for_messages = Now();
    return wait_for_objects(count, handles, type, alertable, timeout);
}

// Steps in once, when a program loads Mullion's graphics. All other programs of Wine stay as they are.
void StepIn(void*) {
    const Class layer = objc_getClass("CAMetalLayer");
    if (!layer) return;
    const mach_header_64 *ntdll = nullptr, *win32u = nullptr;
    intptr_t ntdll_slide = 0, win32u_slide = 0;
    for (uint32_t i = 0; i < _dyld_image_count(); ++i) {
        const char* const path = _dyld_get_image_name(i);
        const char* const name = path ? strrchr(path, '/') : nullptr;
        if (!name) continue;
        const auto* header = reinterpret_cast<const mach_header_64*>(_dyld_get_image_header(i));
        if (!strcmp(name, "/ntdll.so")) ntdll = header, ntdll_slide = _dyld_get_image_vmaddr_slide(i);
        if (!strcmp(name, "/win32u.so")) win32u = header, win32u_slide = _dyld_get_image_vmaddr_slide(i);
    }
    // Without these, a game could not wait at the right moment. So it does not wait at all.
    if (!ntdll || !win32u) return;
    read_counter = reinterpret_cast<decltype(read_counter)>(dlsym(RTLD_DEFAULT, "NtQueryPerformanceCounter"));
    wait_for_objects = reinterpret_cast<decltype(wait_for_objects)>(dlsym(RTLD_DEFAULT, "NtWaitForMultipleObjects"));
    read_clock = mach_continuous_time;
    if (!read_counter || !wait_for_objects) {
        fprintf(stderr, "ironveil: warn: less lag: this Wine is not known\n");
        return;
    }
    const bool clock = ReplaceImport(ntdll, ntdll_slide, "_mach_continuous_time", reinterpret_cast<void*>(ReadClock));
    const bool counter = ReplaceImport(win32u, win32u_slide, "_NtQueryPerformanceCounter", reinterpret_cast<void*>(ReadCounter));
    const bool objects = ReplaceImport(win32u, win32u_slide, "_NtWaitForMultipleObjects", reinterpret_cast<void*>(WaitForObjects));
    if (!clock || !counter || !objects) {
        fprintf(stderr, "ironveil: warn: less lag: this Wine is not known\n");
        return;
    }
    Replace(layer, @selector(nextDrawable), NextImage, next_image);
    Replace(layer, @selector(delegate), Delegate, delegate_of);
    if (talks) fprintf(stderr, "ironveil: info: less lag: ready\n");
}

// 32Silicon looks up most functions of macOS by their names, when it needs them for the first time.
void* (*find_function)(void* library, const char* name);
void* FindFunction(void* library, const char* name) {
    void* const found = find_function(library, name);
    if (!found || !name || strcmp(name, "GetNumEventsInQueue")) return found;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        count_events = reinterpret_cast<decltype(count_events)>(found);
        // Only now is it sure that a game can wait at the right moment.
        Replace(objc_getClass("CAMetalLayer"), @selector(nextDrawable), NextImage, next_image);
        if (talks) fprintf(stderr, "ironveil: info: less lag: ready\n");
    });
    return reinterpret_cast<void*>(CountEvents);
}

// Steps into 32Silicon. Its program does this for all of its parts.
void StepIntoOldMac() {
    find_function = dlsym;
    for (uint32_t i = 0; i < _dyld_image_count(); ++i) {
        const auto* header = reinterpret_cast<const mach_header_64*>(_dyld_get_image_header(i));
        if (header->filetype == MH_EXECUTE && ReplaceImport(header, _dyld_get_image_vmaddr_slide(i), "_dlsym", reinterpret_cast<void*>(FindFunction))) return;
    }
    fprintf(stderr, "ironveil: warn: less lag: this 32Silicon is not known\n");
}

void ImageLoaded(const mach_header* header, intptr_t) {
    Dl_info info;
    if (!dladdr(header, &info) || !info.dli_fname) return;
    const char* const name = strrchr(info.dli_fname, '/');
    static std::atomic<bool> done = false;
    // Not at once: macOS is still busy with loading here.
    if (name && (!strcmp(name, "/winemetal.so") || !strcmp(name, "/mullionmetal.so")) && !done.exchange(true)) dispatch_async_f(dispatch_get_global_queue(QOS_CLASS_USER_INTERACTIVE, 0), nullptr, StepIn);
}

__attribute__((constructor)) void Start(int count, char** words) {
    const char* const log = getenv("IRONVEIL_LOG");
    talks = log && !strcmp(log, "info");
    const char* const compare = getenv("IRONVEIL_LAG_COMPARE");
    compares = talks && compare && !strcmp(compare, "1");
    const char* const kind = getenv("IRONVEIL_LESS_LAG");
    if (kind && !strcmp(kind, "off")) return;
    if (kind && !strcmp(kind, "32silicon")) {
        old_mac = true;
        return StepIntoOldMac();
    }
    // Steam draws its own windows with Direct3D, too. They are no games.
    // The program is the second word, or with Wine 12 the first. Wine 12 moves the words but not their number, so the second
    // one is missing when a game has no options.
    for (int i = 0; i < std::min(count, 2) && words[i]; ++i)
        if (strcasestr(words[i], "steamwebhelper") || strcasestr(words[i], "\\steam.exe")) return;
    _dyld_register_func_for_add_image(ImageLoaded);
}

}  // namespace
