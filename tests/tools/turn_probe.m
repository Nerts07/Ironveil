// Measures from inside an old Mac game how long the mouse takes to reach the screen. For tests only, the app never uses it.
//
// scripts/measure-oldmac-lag.py lets macOS load this library into 32Silicon. It turns the camera far to one side and back, at
// random moments, with events as macOS makes them for a mouse. The level must stand still. Then the first picture that differs
// much from the one before is the first that knows of the mouse, and macOS says when it was shown.
//
//   TURN_PROBE=/path/file     where to write
//   TURN_PROBE_AFTER=5        seconds from the first picture to the first turn
//   TURN_PROBE_BY=1300        how far, in steps of the mouse
//   TURN_PROBE_BLIND=1        does not look at the pictures. This proves that looking does not change the times
#import <AppKit/AppKit.h>
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>
#include <mach/mach_time.h>
#import <objc/runtime.h>
#include <stdatomic.h>

enum { kSide = 48, kPlaces = 5 };

static FILE* report;
static bool blind;
static dispatch_queue_t writer;  // the file, and reading pixels
static _Atomic uint32_t count;
static id<CAMetalDrawable> (*next_drawable)(CAMetalLayer*, SEL);
static void (*present)(id, SEL, id);
static const char number_key = 0;

static double now(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1e9; }

// How much a picture differs from the one before it, 0 to 255. Looks at a few places only.
static double difference(id<MTLTexture> texture) {
    static id<MTLCommandQueue> queue;
    static id<MTLBuffer> buffer;
    static uint8_t before[kSide * kSide * 4 * kPlaces];
    if (!queue) {
        queue = [texture.device newCommandQueue];
        buffer = [texture.device newBufferWithLength:sizeof before options:MTLResourceStorageModeShared];
    }
    id<MTLCommandBuffer> commands = [queue commandBuffer];
    id<MTLBlitCommandEncoder> blit = [commands blitCommandEncoder];
    for (int i = 0; i < kPlaces; ++i)
        [blit copyFromTexture:texture sourceSlice:0 sourceLevel:0
                 sourceOrigin:MTLOriginMake(texture.width * (i + 1) / (kPlaces + 1) - kSide / 2, texture.height * (i % 2 ? 2 : 1) / 3 - kSide / 2, 0)
                   sourceSize:MTLSizeMake(kSide, kSide, 1) toBuffer:buffer destinationOffset:kSide * kSide * 4 * i
       destinationBytesPerRow:kSide * 4 destinationBytesPerImage:kSide * kSide * 4];
    [blit endEncoding];
    [commands commit];
    [commands waitUntilCompleted];
    const uint8_t* pixels = buffer.contents;
    uint64_t sum = 0;
    for (size_t i = 0; i < sizeof before; ++i) sum += abs(pixels[i] - before[i]);
    memcpy(before, pixels, sizeof before);
    return (double)sum / sizeof before;
}

static void turn(int steps) {
    const CGEventRef raw = CGEventCreate(NULL);
    const CGPoint place = CGEventGetLocation(raw);
    CFRelease(raw);
    const CGEventRef event = CGEventCreateMouseEvent(NULL, kCGEventMouseMoved, place, kCGMouseButtonLeft);
    CGEventSetIntegerValueField(event, kCGMouseEventDeltaX, steps);
    [NSApp postEvent:[NSEvent eventWithCGEvent:event] atStart:NO];
    CFRelease(event);
}

static void turn_at_random(void) {
    const char* after = getenv("TURN_PROBE_AFTER");
    const char* by = getenv("TURN_PROBE_BY");
    const int steps = by ? atoi(by) : 1300;
    static dispatch_source_t timer;
    static int done;
    timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, DISPATCH_TIMER_STRICT, dispatch_get_global_queue(QOS_CLASS_USER_INTERACTIVE, 0));
    dispatch_source_set_timer(timer, dispatch_time(DISPATCH_TIME_NOW, (int64_t)((after ? atof(after) : 5) * NSEC_PER_SEC)), DISPATCH_TIME_FOREVER, 0);
    dispatch_source_set_event_handler(timer, ^{
        const int number = ++done;
        const double sent = now();
        turn(number % 2 ? steps : -steps);
        dispatch_async(writer, ^{ fprintf(report, "E %d %.6f\n", number, sent); });
        const int64_t pause = (int64_t)((0.2 + 0.1 * arc4random_uniform(10000) / 10000.0) * NSEC_PER_SEC);
        dispatch_source_set_timer(timer, dispatch_time(DISPATCH_TIME_NOW, pause), DISPATCH_TIME_FOREVER, 0);
    });
    dispatch_resume(timer);
}

static void watch_present(id self, SEL selector, id drawable) {
    const NSNumber* number = objc_getAssociatedObject(drawable, &number_key);
    id<MTLTexture> texture = ((id<CAMetalDrawable>)drawable).texture;
    if (number) [self addCompletedHandler:^(id<MTLCommandBuffer> commands) {
        const double finished = commands.GPUEndTime;
        dispatch_async(writer, ^{ fprintf(report, "P %u %.6f %.2f\n", number.unsignedIntValue, finished, blind ? 0 : difference(texture)); });
    }];
    present(self, selector, drawable);
}

static id<CAMetalDrawable> watch_next(CAMetalLayer* self, SEL selector) {
    if (!blind && self.framebufferOnly) self.framebufferOnly = NO;  // otherwise nobody may read the picture
    const double before = now();
    id<CAMetalDrawable> drawable = next_drawable(self, selector);
    const double after = now();
    if (!drawable) return drawable;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        const Class type = object_getClass([[self.device newCommandQueue] commandBuffer]);
        const Method method = class_getInstanceMethod(type, @selector(presentDrawable:));
        present = (void*)method_getImplementation(method);
        if (!class_addMethod(type, @selector(presentDrawable:), (IMP)watch_present, method_getTypeEncoding(method))) method_setImplementation(method, (IMP)watch_present);
        turn_at_random();
    });
    const uint32_t number = atomic_fetch_add(&count, 1) + 1;
    objc_setAssociatedObject(drawable, &number_key, @(number), OBJC_ASSOCIATION_RETAIN);
    [drawable addPresentedHandler:^(id<MTLDrawable> shown) {
        const double time = shown.presentedTime;
        dispatch_async(writer, ^{ fprintf(report, "D %u %.6f %.6f %.6f\n", number, before, after, time); });
    }];
    return drawable;
}

__attribute__((constructor)) static void start(void) {
    const char* path = getenv("TURN_PROBE");
    if (!path || !(report = fopen(path, "w"))) return;
    blind = getenv("TURN_PROBE_BLIND") != NULL;
    setvbuf(report, NULL, _IOLBF, 0);
    writer = dispatch_queue_create("turn probe", dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_USER_INITIATED, 0));
    const Method method = class_getInstanceMethod(CAMetalLayer.class, @selector(nextDrawable));
    next_drawable = (void*)method_setImplementation(method, (IMP)watch_next);
}
