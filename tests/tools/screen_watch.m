// Watches one spot of the screen and writes down its colour for every refresh of the display. For tests only.
//
// Usage: screen_watch FILE X Y SECONDS    X and Y are points from the top left of the main display
//
// It is the second opinion about input lag: tests/tools/lag_probe.m asks Metal when a picture was shown, and this looks at what
// the display really got. macOS lets a program do that only with the permission to record the screen. It takes nothing but
// a few pixels around the spot, and keeps only one colour of them.
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#import <Foundation/Foundation.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>
#include <mach/mach_time.h>

static double seconds(uint64_t ticks) {
    static mach_timebase_info_data_t base;
    if (!base.denom) mach_timebase_info(&base);
    return (double)ticks * base.numer / base.denom / 1e9;
}

@interface Watcher : NSObject <SCStreamOutput>
@property(nonatomic) FILE* file;
@end

@implementation Watcher
- (void)stream:(SCStream*)stream didOutputSampleBuffer:(CMSampleBufferRef)sample ofType:(SCStreamOutputType)type {
    (void)stream;
    if (type != SCStreamOutputTypeScreen || !CMSampleBufferIsValid(sample)) return;
    NSArray* all = (__bridge NSArray*)CMSampleBufferGetSampleAttachmentsArray(sample, NO);
    NSDictionary* about = all.firstObject;
    if ([about[SCStreamFrameInfoStatus] integerValue] != SCFrameStatusComplete) return;  // nothing has changed
    CVPixelBufferRef pixels = CMSampleBufferGetImageBuffer(sample);
    if (!pixels || CVPixelBufferLockBaseAddress(pixels, kCVPixelBufferLock_ReadOnly)) return;
    const size_t row = CVPixelBufferGetBytesPerRow(pixels), width = CVPixelBufferGetWidth(pixels), height = CVPixelBufferGetHeight(pixels);
    const uint8_t* bytes = (const uint8_t*)CVPixelBufferGetBaseAddress(pixels) + height / 2 * row + width / 2 * 4;
    fprintf(self.file, "S %.6f %u %u %u\n", seconds([about[SCStreamFrameInfoDisplayTime] unsignedLongLongValue]), bytes[2], bytes[1], bytes[0]);
    CVPixelBufferUnlockBaseAddress(pixels, kCVPixelBufferLock_ReadOnly);
}
@end

int main(int argc, char** argv) {
    if (argc != 5) return 2;
    if (!CGPreflightScreenCaptureAccess()) {
        fprintf(stderr, "macOS does not allow this program to record the screen\n");
        return 3;
    }
    const double x = atof(argv[2]), y = atof(argv[3]), length = atof(argv[4]);
    Watcher* watcher = [Watcher new];
    watcher.file = fopen(argv[1], "w");
    if (!watcher.file) return 1;
    const uint64_t absolute = mach_absolute_time(), continuous = mach_continuous_time();
    fprintf(watcher.file, "CLOCK %.6f %.6f\n", seconds(absolute), seconds(continuous));

    __block int status = 1;
    __block SCStream* stream;
    dispatch_semaphore_t started = dispatch_semaphore_create(0);
    [SCShareableContent getShareableContentWithCompletionHandler:^(SCShareableContent* content, NSError* problem) {
        SCDisplay* display = nil;
        for (SCDisplay* one in content.displays)
            if (one.displayID == CGMainDisplayID()) display = one;
        if (!display) {
            fprintf(stderr, "no display: %s\n", problem.localizedDescription.UTF8String);
            dispatch_semaphore_signal(started);
            return;
        }
        SCContentFilter* filter = [[SCContentFilter alloc] initWithDisplay:display excludingWindows:@[]];
        SCStreamConfiguration* wish = [SCStreamConfiguration new];
        wish.sourceRect = CGRectMake(x - 8, y - 8, 16, 16);
        wish.width = wish.height = 16;
        wish.minimumFrameInterval = CMTimeMake(1, 240);  // every refresh
        wish.queueDepth = 8;
        wish.pixelFormat = kCVPixelFormatType_32BGRA;
        wish.colorSpaceName = kCGColorSpaceSRGB;
        wish.showsCursor = NO;
        stream = [[SCStream alloc] initWithFilter:filter configuration:wish delegate:nil];
        NSError* wrong = nil;
        [stream addStreamOutput:watcher type:SCStreamOutputTypeScreen sampleHandlerQueue:dispatch_queue_create("watch", DISPATCH_QUEUE_SERIAL) error:&wrong];
        [stream startCaptureWithCompletionHandler:^(NSError* error) {
            if (error) fprintf(stderr, "cannot watch the screen: %s\n", error.localizedDescription.UTF8String);
            else status = 0;
            dispatch_semaphore_signal(started);
        }];
    }];
    dispatch_semaphore_wait(started, dispatch_time(DISPATCH_TIME_NOW, 10 * NSEC_PER_SEC));
    if (status == 0) {
        [NSThread sleepForTimeInterval:length];
        dispatch_semaphore_t stopped = dispatch_semaphore_create(0);
        [stream stopCaptureWithCompletionHandler:^(NSError* error) { (void)error; dispatch_semaphore_signal(stopped); }];
        dispatch_semaphore_wait(stopped, dispatch_time(DISPATCH_TIME_NOW, 3 * NSEC_PER_SEC));
    }
    fclose(watcher.file);
    return status;
}
