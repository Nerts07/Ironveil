#include "backend.h"

#import <QuartzCore/CAMetalLayer.h>

namespace ironveil::metal {

void PrepareLayer(CA::MetalLayer* layer) {
    CAMetalLayer* target = (__bridge CAMetalLayer*)layer;
    // Direct3D programs give plain sRGB colours. Without this, wide-colour displays show them too bright.
    CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    target.colorspace = space;
    CGColorSpaceRelease(space);
}

void SetLayerWaitsForDisplay(CA::MetalLayer* layer, bool wait) {
    CAMetalLayer* target = (__bridge CAMetalLayer*)layer;
    if (target.displaySyncEnabled != wait) target.displaySyncEnabled = wait;
}

}  // namespace ironveil::metal
