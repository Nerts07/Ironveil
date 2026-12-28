// Finds the Mac window behind a Windows one and puts a Metal view into it.
//
// Wine 11.23 does not export functions for this. But every window that its Mac driver makes is an Objective-C object of
// the class WineWindow, with a property `hwnd` that holds the number of the Windows window. These two names are all we
// rely on. They are internal to Wine, so check them when the pinned Wine version changes (docs/ENVIRONMENT.md).
//
// Only the main thread may touch windows, and Wine's main thread sometimes waits for a thread of the program. So
// nothing here ever waits for the main thread. The layer exists at once and can be drawn into. It appears on the screen
// as soon as the main thread has put it there.
#include "backend.h"

#import <AppKit/AppKit.h>
#import <ImageIO/ImageIO.h>
#import <QuartzCore/CAMetalLayer.h>
#include <dlfcn.h>
#import <objc/message.h>

@interface IronveilWineView : NSView
- (instancetype)initWithFrame:(NSRect)frame metalLayer:(CAMetalLayer*)layer;
@end

@implementation IronveilWineView {
    CAMetalLayer* _metalLayer;
}
- (instancetype)initWithFrame:(NSRect)frame metalLayer:(CAMetalLayer*)layer {
    if ((self = [super initWithFrame:frame])) {
        _metalLayer = layer;
        self.wantsLayer = YES;
        self.layerContentsRedrawPolicy = NSViewLayerContentsRedrawNever;
        self.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    }
    return self;
}
- (CALayer*)makeBackingLayer {
    return _metalLayer;
}
// Mouse events must reach Wine's own view, which passes them on to the program.
- (NSView*)hitTest:(NSPoint)point {
    (void)point;
    return nil;
}
@end

// One swap chain's place in a window. Its methods run on the main thread only, except `attachSoon` and `detachSoon`.
@interface IronveilWineSurface : NSObject
@property(nonatomic, readonly) CAMetalLayer* layer;
- (instancetype)initWithWindow:(uint64_t)hwnd;
- (void)attachSoon;
- (void)detachSoon;
@end

@implementation IronveilWineSurface {
    uint32_t _hwnd;
    IronveilWineView* _view;
    BOOL _detached;
    NSString* _snapshotPath;
    int _presents, _snapshotAt;
}

- (instancetype)initWithWindow:(uint64_t)hwnd {
    if ((self = [super init])) {
        _hwnd = (uint32_t)hwnd;  // Windows gives every window a number of 32 bits, also in 64-bit programs
        _layer = [CAMetalLayer layer];
        const char* snapshot = getenv("IRONVEIL_SNAPSHOT");
        if (snapshot) _snapshotPath = @(snapshot);
        const char* frame = getenv("IRONVEIL_SNAPSHOT_FRAME");
        _snapshotAt = frame ? atoi(frame) : 60;
    }
    return self;
}

- (NSWindow*)findWindow {
    Class type = NSClassFromString(@"WineWindow");
    const SEL hwnd = NSSelectorFromString(@"hwnd");
    for (NSWindow* window in NSApp.windows) {
        if (!type || ![window isKindOfClass:type] || ![window respondsToSelector:hwnd]) continue;
        const void* number = reinterpret_cast<void* (*)(id, SEL)>(objc_msgSend)(window, hwnd);
        if ((uint32_t)(uintptr_t)number == _hwnd) return window;
    }
    return nil;
}

// Does nothing when all is well. Wine can make the Mac window later than the program made its swap chain, or replace it.
- (void)attach {
    if (_detached || (_view.window && _view.window == [self findWindow])) return;
    NSWindow* window = [self findWindow];
    NSView* content = window.contentView;
    if (!content) return;
    [_view removeFromSuperview];
    _view = [[IronveilWineView alloc] initWithFrame:content.bounds metalLayer:_layer];
    content.autoresizesSubviews = YES;
    [content addSubview:_view];
    // Wine keeps a new window invisible until something is drawn into it.
    const SEL drawn = NSSelectorFromString(@"windowDidDrawContent");
    if ([window respondsToSelector:drawn]) reinterpret_cast<void (*)(id, SEL)>(objc_msgSend)(window, drawn);
}

- (void)attachSoon {
    ++_presents;
    // Looking is cheap but not free, so after the first frames only do it twice a second.
    if (_presents <= 10 || _presents % 30 == 0) dispatch_async(dispatch_get_main_queue(), ^{ [self attach]; });
    if (_snapshotPath && _presents == _snapshotAt) dispatch_async(dispatch_get_main_queue(), ^{ [self saveSnapshot]; });
}

- (void)detachSoon {
    dispatch_async(dispatch_get_main_queue(), ^{
        self->_detached = YES;
        [self->_view removeFromSuperview];
        self->_view = nil;
    });
}

// For tests: IRONVEIL_SNAPSHOT=/path/file.png saves what the window really shows after 60 frames,
// or after as many as IRONVEIL_SNAPSHOT_FRAME says. A program may always
// take a picture of its own windows. The function is looked up by name, because new SDKs hide it.
- (void)saveSnapshot {
    using Capture = CGImageRef (*)(CGRect, uint32_t, CGWindowID, uint32_t);
    const auto capture = reinterpret_cast<Capture>(dlsym(RTLD_DEFAULT, "CGWindowListCreateImage"));
    constexpr uint32_t kIncludingWindow = 1 << 3, kIgnoreFraming = 1 << 0;
    CGImageRef image = capture && _view.window ? capture(CGRectNull, kIncludingWindow, (CGWindowID)_view.window.windowNumber, kIgnoreFraming) : nullptr;
    if (!image) {
        fprintf(stderr, "ironveil: error: no snapshot: %s\n", !capture ? "macOS has no such function" : !_view.window ? "the view is in no window" : "macOS refused");
        return;
    }
    NSURL* url = [NSURL fileURLWithPath:_snapshotPath];
    CGImageDestinationRef file = CGImageDestinationCreateWithURL((__bridge CFURLRef)url, CFSTR("public.png"), 1, nullptr);
    if (file) {
        CGImageDestinationAddImage(file, image, nullptr);
        if (CGImageDestinationFinalize(file)) fprintf(stderr, "ironveil: info: saved a snapshot of the window\n");
        CFRelease(file);
    }
    CGImageRelease(image);
}
@end

namespace ironveil::metal {
namespace {

class WineSurface final : public WindowSurface {
public:
    explicit WineSurface(uint64_t window) : surface_([[IronveilWineSurface alloc] initWithWindow:window]) { [surface_ attachSoon]; }
    ~WineSurface() override { [surface_ detachSoon]; }
    CA::MetalLayer* Layer() override { return (__bridge CA::MetalLayer*)surface_.layer; }
    void BeforePresent() override { [surface_ attachSoon]; }

private:
    IronveilWineSurface* surface_;
};

}  // namespace

std::unique_ptr<WindowSurface> OpenWindowSurface(uint64_t window) {
    return window ? std::make_unique<WineSurface>(window) : nullptr;
}

}  // namespace ironveil::metal
