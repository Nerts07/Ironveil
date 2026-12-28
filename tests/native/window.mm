#include "window.h"

#include <dlfcn.h>

#import <AppKit/AppKit.h>
#import <QuartzCore/CAMetalLayer.h>

// A view whose content is a CAMetalLayer: a queue of images that Metal draws and the window shows.
@interface IronveilMetalView : NSView
@end

@implementation IronveilMetalView
- (instancetype)initWithFrame:(NSRect)frame {
    if ((self = [super initWithFrame:frame])) {
        self.wantsLayer = YES;
        self.layerContentsRedrawPolicy = NSViewLayerContentsRedrawNever;
    }
    return self;
}

- (CALayer*)makeBackingLayer {
    CAMetalLayer* layer = [CAMetalLayer layer];
    // Without this, wide-colour displays would show our plain RGB values too bright.
    CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    layer.colorspace = space;
    CGColorSpaceRelease(space);
    return layer;
}

- (void)updateDrawableSize {
    CAMetalLayer* layer = (CAMetalLayer*)self.layer;
    const CGFloat scale = self.window ? self.window.backingScaleFactor : 1;
    const NSSize size = self.bounds.size;
    if (size.width < 1 || size.height < 1) return;
    layer.contentsScale = scale;
    layer.drawableSize = CGSizeMake(round(size.width * scale), round(size.height * scale));
}

- (void)setFrameSize:(NSSize)size {
    [super setFrameSize:size];
    [self updateDrawableSize];
}

// The window moved to a display with another scale.
- (void)viewDidChangeBackingProperties {
    [super viewDidChangeBackingProperties];
    [self updateDrawableSize];
}
@end

@interface IronveilWindowDelegate : NSObject <NSWindowDelegate>
@property(nonatomic) BOOL closed;
@end

@implementation IronveilWindowDelegate
- (void)windowWillClose:(NSNotification*)notification {
    (void)notification;
    self.closed = YES;
}
@end

struct Window::State {
    NSWindow* window;
    IronveilMetalView* view;
    IronveilWindowDelegate* delegate;
};

static void AddQuitMenu() {
    NSMenu* bar = [[NSMenu alloc] init];
    NSMenuItem* item = [bar addItemWithTitle:@"" action:nil keyEquivalent:@""];
    item.submenu = [[NSMenu alloc] init];
    // Closes the window instead of ending the process, so that the program can clean up.
    [item.submenu addItemWithTitle:@"Quit" action:@selector(performClose:) keyEquivalent:@"q"];
    NSApp.mainMenu = bar;
}

Window::Window(const char* title, int width, int height, Start start) : state_(std::make_unique<State>()) {
    @autoreleasepool {
        [NSApplication sharedApplication];
        const bool front = start == Start::kInFront;
        NSApp.activationPolicy = front ? NSApplicationActivationPolicyRegular : NSApplicationActivationPolicyAccessory;
        AddQuitMenu();
        [NSApp finishLaunching];

        const NSRect frame = NSMakeRect(0, 0, width, height);
        state_->window = [[NSWindow alloc]
            initWithContentRect:frame
                      styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable |
                                NSWindowStyleMaskResizable
                        backing:NSBackingStoreBuffered
                          defer:NO];
        state_->window.releasedWhenClosed = NO;  // our strong reference owns it
        state_->window.title = @(title);
        state_->window.contentMinSize = NSMakeSize(160, 120);
        state_->delegate = [[IronveilWindowDelegate alloc] init];
        state_->window.delegate = state_->delegate;
        state_->view = [[IronveilMetalView alloc] initWithFrame:frame];
        state_->window.contentView = state_->view;
        [state_->view updateDrawableSize];
        [state_->window center];
        // macOS may refuse to activate a program started from a terminal, so the window is raised in any case.
        [state_->window orderFrontRegardless];
        if (front) {
            [state_->window makeKeyWindow];
            [NSApp activate];
        }
    }
}

Window::~Window() {
    @autoreleasepool {
        state_->window.delegate = nil;
        [state_->window close];
    }
}

bool Window::PumpEvents(double seconds) {
    @autoreleasepool {
        NSDate* until = seconds > 0 ? [NSDate dateWithTimeIntervalSinceNow:seconds] : NSDate.distantPast;
        while (NSEvent* event = [NSApp nextEventMatchingMask:NSEventMaskAny
                                                   untilDate:until
                                                      inMode:NSDefaultRunLoopMode
                                                     dequeue:YES]) {
            [NSApp sendEvent:event];
            until = NSDate.distantPast;
        }
    }
    return !state_->delegate.closed;
}

bool Window::Visible() const { return (state_->window.occlusionState & NSWindowOcclusionStateVisible) != 0; }

int Window::ShownAt(int x, int y) const {
    // A program may always take a picture of its own windows. The function is looked up by name, because new SDKs hide it.
    using Capture = CGImageRef (*)(CGRect, uint32_t, CGWindowID, uint32_t);
    const auto capture = reinterpret_cast<Capture>(dlsym(RTLD_DEFAULT, "CGWindowListCreateImage"));
    CGImageRef image = capture ? capture(CGRectNull, 1 << 3, static_cast<CGWindowID>(state_->window.windowNumber), 1 << 0) : nullptr;
    if (!image) return -1;
    const NSSize frame = state_->window.frame.size, content = state_->view.bounds.size;
    const double scale = static_cast<double>(CGImageGetWidth(image)) / frame.width;
    uint8_t pixel[4] = {};
    CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef one = CGBitmapContextCreate(pixel, 1, 1, 8, 4, space, static_cast<uint32_t>(kCGImageAlphaPremultipliedLast));
    const double left = x * scale, top = (frame.height - content.height + y) * scale, height = static_cast<double>(CGImageGetHeight(image));
    CGContextDrawImage(one, CGRectMake(-left, top - height + 1, static_cast<double>(CGImageGetWidth(image)), height), image);
    CGContextRelease(one);
    CGColorSpaceRelease(space);
    CGImageRelease(image);
    return pixel[0] << 16 | pixel[1] << 8 | pixel[2];
}

bool Window::WaitsForDisplay() const { return static_cast<CAMetalLayer*>(state_->view.layer).displaySyncEnabled; }

void Window::Size(int& width, int& height) const {
    const NSSize size = state_->view.bounds.size;
    width = static_cast<int>(size.width);
    height = static_cast<int>(size.height);
}

void Window::Resize(int width, int height) { [state_->window setContentSize:NSMakeSize(width, height)]; }

double Window::DisplayRate() const {
    NSScreen* const own = state_->window.screen;
    NSScreen* const screen = own ? own : NSScreen.screens.firstObject;
    return screen && screen.minimumRefreshInterval > 0 ? 1 / screen.minimumRefreshInterval : 0;
}

void Window::Hide(bool hide) {
    if (hide) [state_->window orderOut:nil];
    else [state_->window orderFrontRegardless];
}

CA::MetalLayer* Window::Layer() const { return (__bridge CA::MetalLayer*)state_->view.layer; }
