// Is the mouse as fast upwards as sideways? A window that counts what macOS gives to games, in the two ways that they use:
//
//   raw       Apple's GameController. Wine for ARM64 takes the movement of raw input from there, so Half-Life and Unity games get this
//   pointer   what the pointer of macOS moves by, with the tracking speed
//
// The same way of the hand has to give the same number in both directions. If it does here, but not in a game, then the game or Wine
// is to blame. scripts/build-mouse-check.sh makes an app of it. The result also goes into mouse-check.txt beside the app, or into the
// file that it is started with.
#import <AppKit/AppKit.h>
#import <GameController/GameController.h>

#include <algorithm>

namespace {

// How far something went from one end to the other. Going back and forth along the same paper changes nothing.
struct Span {
    double now = 0, least = 0, most = 0;
    void Add(double way) { now += way, least = std::min(least, now), most = std::max(most, now); }
    double Length() const { return most - least; }
};

struct Way {
    Span raw_x, raw_y, pointer_x, pointer_y;
    int raw_events = 0;
    double first = 0, last = 0;
};

constexpr int kSteps = 4;
constexpr double kEnough = 1000;  // steps of the mouse. The long side of a sheet has more, even with a very slow mouse
Way ways[kSteps];                 // sideways and up, twice
int step = -1;                    // -1 before the start, kSteps at the end. Everything is on the main thread
NSTextField* text;

void Show();

double Now() { return NSProcessInfo.processInfo.systemUptime; }

// The trackpad is a mouse for macOS, too. A hand on it would spoil the numbers.
bool IsMouse(GCMouse* mouse) { return ![mouse.vendorName localizedCaseInsensitiveContainsString:@"trackpad"]; }
NSArray<GCMouse*>* Mice() {
    return [GCMouse.mice filteredArrayUsingPredicate:[NSPredicate predicateWithBlock:^BOOL(GCMouse* mouse, NSDictionary*) { return IsMouse(mouse); }]];
}

void Count(float x, float y) {
    if (step < 0 || step >= kSteps) return;
    Way& way = ways[step];
    way.raw_x.Add(x), way.raw_y.Add(y);
    way.last = Now();
    if (!way.raw_events++) way.first = way.last;
    Show();
}

// The longer one, so that a mouse with a fault does not get stuck here.
double Reached(int number) { return std::max(ways[number].raw_x.Length(), ways[number].raw_y.Length()); }

NSString* Result() {
    NSMutableString* const all = [NSMutableString string];
    for (int i = 0; i < kSteps; i += 2) {
        const Way &side = ways[i], &up = ways[i + 1];
        const double raw_side = side.raw_x.Length(), raw_up = up.raw_y.Length(), pointer_side = side.pointer_x.Length(), pointer_up = up.pointer_y.Length();
        const auto rate = [](const Way& way) { return way.last > way.first ? (way.raw_events - 1) / (way.last - way.first) : 0; };
        [all appendFormat:@"%d. raw: %.0f sideways, %.0f up, up is %.0f%% of sideways\n    pointer: %.0f sideways, %.0f up, up is %.0f%% of sideways\n"
                          @"    drift: %.0f up or down while sideways, %.0f sideways while up. Reports a second: %.0f and %.0f\n",
                          i / 2 + 1, raw_side, raw_up, raw_side ? 100 * raw_up / raw_side : 0, pointer_side, pointer_up, pointer_side ? 100 * pointer_up / pointer_side : 0,
                          side.raw_y.Length(), up.raw_x.Length(), rate(side), rate(up)];
    }
    [all appendFormat:@"mice: %@", [[Mice() valueForKey:@"vendorName"] componentsJoinedByString:@", "]];
    return all;
}

void Show() {
    if (step < 0) {
        text.stringValue = Mice().count ? @"Lay a sheet of paper beside your mouse, with its LONG side from left to right.\n\nPress Space to begin."
                                        : @"Connect your mouse.\n\nThe trackpad does not count here.";
    } else if (step < kSteps) {
        const double way = Reached(step);
        NSString* const what = step % 2 ? @"Turn the paper, so that its LONG side points away from you.\nPush the mouse along the WHOLE side, away from you."
                                        : @"Lay the paper with its LONG side from left to right.\nMove the mouse along the WHOLE side, to the right.";
        text.stringValue = [NSString stringWithFormat:@"%d of %d\n\n%@\nBack and forth is fine, but do not lift it.\n\nSteps: %.0f\n%@", step + 1, kSteps, what, way,
                                                      way < kEnough ? @"Not far enough yet." : @"At the end of the paper, press Space."];
    } else {
        text.stringValue = [@"Done, thank you. You can close this window.\n\n" stringByAppendingString:Result()];
    }
}

void Listen(GCMouse* mouse) {
    if (IsMouse(mouse)) mouse.mouseInput.mouseMovedHandler = ^(GCMouseInput*, float x, float y) { Count(x, y); };
}

}  // namespace

int main(int, char** words) {
    @autoreleasepool {
        NSApplication* const app = [NSApplication sharedApplication];
        app.activationPolicy = NSApplicationActivationPolicyRegular;
        NSWindow* const window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 700, 380) styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable
                                                               backing:NSBackingStoreBuffered defer:NO];
        window.title = @"Mouse Check";
        window.acceptsMouseMovedEvents = YES;
        text = [NSTextField wrappingLabelWithString:@""];
        text.font = [NSFont systemFontOfSize:15];
        text.frame = NSMakeRect(30, 20, 640, 330);
        [window.contentView addSubview:text];
        [window center];
        [window makeKeyAndOrderFront:nil];
        [app activate];

        for (GCMouse* mouse in GCMouse.mice) Listen(mouse);
        NSNotificationCenter* const center = NSNotificationCenter.defaultCenter;
        [center addObserverForName:GCMouseDidConnectNotification object:nil queue:NSOperationQueue.mainQueue usingBlock:^(NSNotification* note) {
            Listen(note.object);
            Show();
        }];
        [center addObserverForName:GCMouseDidDisconnectNotification object:nil queue:NSOperationQueue.mainQueue usingBlock:^(NSNotification*) { Show(); }];
        [center addObserverForName:NSWindowWillCloseNotification object:window queue:nil usingBlock:^(NSNotification*) { [app terminate:nil]; }];
        NSString* const beside = [NSBundle.mainBundle.bundlePath.stringByDeletingLastPathComponent stringByAppendingPathComponent:@"mouse-check.txt"];
        NSString* const file = words[1] ? @(words[1]) : beside;
        [NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskMouseMoved | NSEventMaskLeftMouseDragged | NSEventMaskKeyDown handler:^NSEvent*(NSEvent* event) {
            if (event.type != NSEventTypeKeyDown) {
                if (step >= 0 && step < kSteps && event.subtype != NSEventSubtypeTouch) ways[step].pointer_x.Add(event.deltaX), ways[step].pointer_y.Add(event.deltaY);
                return event;
            }
            if (event.keyCode != 49 || event.isARepeat || step >= kSteps) return event;  // 49 is Space
            if (step < 0 ? !Mice().count : Reached(step) < kEnough) return nil;
            if (++step == kSteps) [Result() writeToFile:file atomically:YES encoding:NSUTF8StringEncoding error:nil];
            Show();
            return nil;
        }];
        Show();
        [app run];
    }
}
