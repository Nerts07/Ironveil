// All changes to a window's CAMetalLayer are made here.
//
// Core Animation, which puts layers on the screen, collects changes and applies them when they are committed. On the main
// thread that happens by itself. A game draws on a thread of its own, where nothing would ever commit them, and the
// window would stay empty. So every change is wrapped in a transaction that is committed at once.
#include "backend.h"

#import <AppKit/AppKit.h>
#import <QuartzCore/CAMetalLayer.h>
#import <QuartzCore/CATransaction.h>

namespace ironveil::metal {
namespace {

template <typename Change>
void Commit(Change change) {
    [CATransaction begin];
    [CATransaction setDisableActions:YES];  // no animations
    change();
    [CATransaction commit];
    [CATransaction flush];  // also what this thread changed before, outside of a transaction
}

}  // namespace

void PrepareLayer(CA::MetalLayer* layer, MTL::Device* device) {
    CAMetalLayer* target = (__bridge CAMetalLayer*)layer;
    Commit([&] {
        target.device = (__bridge id<MTLDevice>)device;
        target.framebufferOnly = YES;
        // Direct3D programs give plain sRGB colours. Without this, wide-colour displays show them too bright.
        CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        target.colorspace = space;
        CGColorSpaceRelease(space);
        target.backgroundColor = CGColorGetConstantColor(kCGColorBlack);  // around a picture that is not stretched
    });
}

void UpdateLayer(CA::MetalLayer* layer, MTL::PixelFormat format, size_t width, size_t height, bool wait_for_display, bool stretch) {
    CAMetalLayer* target = (__bridge CAMetalLayer*)layer;
    const CGSize size = CGSizeMake(static_cast<CGFloat>(width), static_cast<CGFloat>(height));
    const bool same_size = CGSizeEqualToSize(target.drawableSize, size), same_format = target.pixelFormat == static_cast<MTLPixelFormat>(format);
    // Without stretching, one pixel of the program takes one point of the window. That is also how Wine and our own test
    // windows count the size of a window, so a picture as large as the window fills it.
    CALayerContentsGravity const gravity = stretch ? kCAGravityResize : kCAGravityTopLeft;
    const bool same_place = [target.contentsGravity isEqual:gravity] && (stretch || target.contentsScale == 1);
    if (same_size && same_format && same_place && target.displaySyncEnabled == wait_for_display) return;
    Commit([&] {
        if (!same_size) target.drawableSize = size;
        if (!same_format) target.pixelFormat = static_cast<MTLPixelFormat>(format);
        target.displaySyncEnabled = wait_for_display;
        target.contentsGravity = gravity;
        if (!stretch) target.contentsScale = 1;
    });
}

void LookUpDisplay(CA::MetalLayer* layer, std::shared_ptr<std::atomic<double>> interval) {
    CAMetalLayer* target = (__bridge CAMetalLayer*)layer;
    dispatch_async(dispatch_get_main_queue(), ^{
        // The view that a layer belongs to is its delegate. A window that is not on any display has no screen. Then the last
        // answer stays, and without one the main display counts.
        const id owner = target.delegate;
        NSScreen* screen = [owner isKindOfClass:NSView.class] ? ((NSView*)owner).window.screen : nil;
        if (!screen && *interval == 0) screen = NSScreen.screens.firstObject;
        if (screen && screen.minimumRefreshInterval > 0) *interval = screen.minimumRefreshInterval;
    });
}

}  // namespace ironveil::metal
