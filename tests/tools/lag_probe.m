// Measures from inside a game how long input takes to reach the screen. For tests only, the app never uses it.
//
// scripts/measure-lag.sh lets macOS load this library into tests/windows/input_lag.cpp. It presses a key at random moments, as
// if macOS had delivered it to Wine's window, and asks macOS when each picture was shown. tests/tools/input_lag.py reads both.
//
//   LAG_PROBE=/path/file      where to write
//   LAG_PROBE_PIXELS=1        also reads the colour of each picture on the screen, which says which picture it is. This proves
//                             that the pictures are counted right. It costs a little, so the measurements leave it out.
//   LAG_PROBE_QUIET=1         sends no keys, only watches the pictures. For real games.
#import <AppKit/AppKit.h>
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>
#include <mach/mach_time.h>
#import <objc/message.h>
#import <objc/runtime.h>
#include <stdatomic.h>

static FILE* report;
static dispatch_queue_t writer;  // everything that writes or reads pixels runs here, one after another
static bool with_pixels, quiet;
static _Atomic uint32_t drawables;
static id<CAMetalDrawable> (*next_drawable)(CAMetalLayer*, SEL);
static void (*set_framebuffer_only)(CAMetalLayer*, SEL, BOOL);
static id<MTLCommandQueue> pixel_queue;
static id<MTLBuffer> pixel;

static double seconds(uint64_t ticks) {
    static mach_timebase_info_data_t base;
    if (!base.denom) mach_timebase_info(&base);
    return (double)ticks * base.numer / base.denom / 1e9;
}
static double now(void) { return seconds(mach_absolute_time()); }

static void read_pixel(id<MTLTexture> texture, int colour[3]) {
    if (!pixel_queue) {
        pixel_queue = [texture.device newCommandQueue];
        pixel = [texture.device newBufferWithLength:16 options:MTLResourceStorageModeShared];
    }
    id<MTLCommandBuffer> commands = [pixel_queue commandBuffer];
    id<MTLBlitCommandEncoder> blit = [commands blitCommandEncoder];
    [blit copyFromTexture:texture sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(texture.width / 2, texture.height / 2, 0)
               sourceSize:MTLSizeMake(1, 1, 1) toBuffer:pixel destinationOffset:0 destinationBytesPerRow:16 destinationBytesPerImage:16];
    [blit endEncoding];
    [commands commit];
    [commands waitUntilCompleted];
    const uint8_t* bytes = pixel.contents;
    const bool blue_first = texture.pixelFormat == MTLPixelFormatBGRA8Unorm || texture.pixelFormat == MTLPixelFormatBGRA8Unorm_sRGB;
    colour[0] = bytes[blue_first ? 2 : 0];
    colour[1] = bytes[1];
    colour[2] = bytes[blue_first ? 0 : 2];
}

static NSWindow* game_window(void) {
    Class type = NSClassFromString(@"WineWindow");
    for (NSWindow* window in NSApp.windows)
        if (type && [window isKindOfClass:type] && window.visible && window.frame.size.width > 300) return window;
    return nil;
}

static void press_keys(void) {
    __block uint32_t count = 0;
    static dispatch_source_t timer;
    timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, DISPATCH_TIMER_STRICT, dispatch_get_global_queue(QOS_CLASS_USER_INTERACTIVE, 0));
    dispatch_source_set_timer(timer, dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC), DISPATCH_TIME_FOREVER, 0);
    dispatch_source_set_event_handler(timer, ^{
        const uint32_t number = ++count;
        const double sent = now();
        dispatch_async(dispatch_get_main_queue(), ^{
            NSWindow* window = game_window();
            if (!window) return;
            const NSEventType type = number % 2 ? NSEventTypeKeyDown : NSEventTypeKeyUp;
            NSEvent* event = [NSEvent keyEventWithType:type location:NSZeroPoint modifierFlags:0 timestamp:sent windowNumber:window.windowNumber
                                               context:nil characters:@"k" charactersIgnoringModifiers:@"k" isARepeat:NO keyCode:0x28];
            // What Wine calls for every key. Sent straight to its window, so that it works while another app is in front.
            ((void (*)(id, SEL, id))objc_msgSend)(window, NSSelectorFromString(@"postKeyEvent:"), event);
        });
        dispatch_async(writer, ^{ fprintf(report, "E %u %.6f\n", number, sent); });
        // Random moments, so that the keys do not fall into step with the pictures.
        const int64_t pause = (int64_t)((0.11 + 0.07 * arc4random_uniform(10000) / 10000.0) * NSEC_PER_SEC);
        dispatch_source_set_timer(timer, dispatch_time(DISPATCH_TIME_NOW, pause), DISPATCH_TIME_FOREVER, 0);
    });
    dispatch_resume(timer);
}

static id<CAMetalDrawable> probe_next_drawable(CAMetalLayer* self, SEL selector) {
    const double before = now();
    id<CAMetalDrawable> drawable = next_drawable(self, selector);
    const double after = now();
    if (!drawable) return drawable;
    const uint32_t number = atomic_fetch_add(&drawables, 1) + 1;
    [drawable addPresentedHandler:^(id<MTLDrawable> shown) {
        const double time = shown.presentedTime;
        id<MTLTexture> texture = with_pixels ? ((id<CAMetalDrawable>)shown).texture : nil;
        dispatch_async(writer, ^{
            int colour[3] = {-1, -1, -1};
            if (texture) read_pixel(texture, colour);
            fprintf(report, "D %u %.6f %.6f %.6f %d %d %d\n", number, before, after, time, colour[0], colour[1], colour[2]);
        });
    }];
    if (number == 60 && !quiet) press_keys();
    return drawable;
}

static void probe_set_framebuffer_only(CAMetalLayer* self, SEL selector, BOOL value) {
    (void)value;
    set_framebuffer_only(self, selector, NO);  // otherwise nobody may read the picture
}

static void open_report(const char* path) {
    report = fopen(path, "w");
    if (!report) abort();
    // macOS has two clocks. This says how to get from the first, which Metal uses, to the second, which Wine uses.
    const uint64_t absolute = mach_absolute_time(), continuous = mach_continuous_time();
    fprintf(report, "CLOCK %.6f %.6f\n", seconds(absolute), seconds(continuous));
    static dispatch_source_t flush;
    flush = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, writer);
    dispatch_source_set_timer(flush, DISPATCH_TIME_NOW, NSEC_PER_SEC / 4, 0);
    dispatch_source_set_event_handler(flush, ^{ fflush(report); });
    dispatch_resume(flush);
}

__attribute__((constructor)) static void start(void) {
    const char* path = getenv("LAG_PROBE");
    if (!path) return;
    with_pixels = getenv("LAG_PROBE_PIXELS") != NULL;
    quiet = getenv("LAG_PROBE_QUIET") != NULL;
    writer = dispatch_queue_create("lag probe", DISPATCH_QUEUE_SERIAL);
    // Every program of Wine loads this library, but only the game asks for something to draw into.
    static dispatch_once_t once;
    NSString* file = @(path);
    Method next = class_getInstanceMethod(CAMetalLayer.class, @selector(nextDrawable));
    next_drawable = (void*)method_getImplementation(next);
    method_setImplementation(next, imp_implementationWithBlock(^id<CAMetalDrawable>(CAMetalLayer* self) {
        dispatch_once(&once, ^{ open_report(file.fileSystemRepresentation); });
        return probe_next_drawable(self, @selector(nextDrawable));
    }));
    if (with_pixels) {
        Method only = class_getInstanceMethod(CAMetalLayer.class, @selector(setFramebufferOnly:));
        set_framebuffer_only = (void*)method_setImplementation(only, (IMP)probe_set_framebuffer_only);
    }
}
