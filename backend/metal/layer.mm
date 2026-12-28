// All changes to a window's CAMetalLayer are made here.
//
// Core Animation, which puts layers on the screen, collects changes and applies them when they are committed. On the main
// thread that happens by itself. A game draws on a thread of its own, where nothing would ever commit them, and the
// window would stay empty. So every change is wrapped in a transaction that is committed at once.
#include "backend.h"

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
    });
}

void UpdateLayer(CA::MetalLayer* layer, MTL::PixelFormat format, size_t width, size_t height, bool wait_for_display) {
    CAMetalLayer* target = (__bridge CAMetalLayer*)layer;
    const CGSize size = CGSizeMake(static_cast<CGFloat>(width), static_cast<CGFloat>(height));
    const bool same_size = CGSizeEqualToSize(target.drawableSize, size), same_format = target.pixelFormat == static_cast<MTLPixelFormat>(format);
    if (same_size && same_format && target.displaySyncEnabled == wait_for_display) return;
    Commit([&] {
        if (!same_size) target.drawableSize = size;
        if (!same_format) target.pixelFormat = static_cast<MTLPixelFormat>(format);
        target.displaySyncEnabled = wait_for_display;
    });
}

}  // namespace ironveil::metal
