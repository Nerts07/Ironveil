// Shows the frame rate and the frame times in old OpenGL games from Windows, in the upper right corner of their picture.
//
// Apple's own display, the Metal Performance HUD, only knows programs that draw with Metal. Wine gives old games Apple's OpenGL,
// so this draws the same three things there. It is loaded only for a game whose display is on, see gl_display_load.h.
//
// Wine shows each finished picture with -[NSOpenGLContext flushBuffer]. This steps in there and copies a small picture of ours
// into the game's one before it is shown. The small picture is painted without OpenGL, four times a second.
//
// The game must not notice, so everything that is changed in OpenGL is put back. A picture is copied from one framebuffer to
// another, because that depends on very few settings of the game.
#define GL_SILENCE_DEPRECATION
#include <CoreGraphics/CoreGraphics.h>
#include <CoreText/CoreText.h>
#include <Foundation/Foundation.h>
#include <OpenGL/OpenGL.h>
#include <OpenGL/gl3.h>
#include <objc/runtime.h>
#include <time.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <vector>

namespace {

constexpr int kFrames = 120;  // as many as Apple's display looks at
constexpr uint64_t kRepaint = 250'000'000;  // nanoseconds

struct Display {
    CGLContextObj context = nullptr;
    uint64_t last = 0, painted = 0;
    float times[kFrames] = {};  // milliseconds, a ring
    int count = 0, next = 0;
    GLuint texture = 0, framebuffer = 0;
    int width = 0, height = 0;
    bool tried = false, failed = false;
    std::vector<uint32_t> pixels;
};

// Text at the left or the right side of a line.
void Write(CGContextRef context, NSString* text, CTFontRef font, CGFloat y, CGFloat left, CGFloat right) {
    NSDictionary* const style = @{(__bridge id)kCTFontAttributeName : (__bridge id)font, (__bridge id)kCTForegroundColorFromContextAttributeName : @YES};
    const CTLineRef line = CTLineCreateWithAttributedString((__bridge CFAttributedStringRef)[[NSAttributedString alloc] initWithString:text attributes:style]);
    const CGFloat width = CTLineGetTypographicBounds(line, nullptr, nullptr, nullptr);
    CGContextSetTextPosition(context, right > 0 ? right - width : left, y);
    CTLineDraw(line, context);
    CFRelease(line);
}

void Paint(Display& display) {
    const int count = display.count;
    float sum = 0;
    for (int i = 0; i < count; ++i) sum += display.times[i];
    const float middle = count ? sum / count : 0;

    const CGFloat width = display.width, height = display.height, edge = width * 0.03, line = width * 0.068;
    std::fill(display.pixels.begin(), display.pixels.end(), 0);
    const CGColorSpaceRef colors = CGColorSpaceCreateDeviceRGB();
    const CGContextRef context = CGBitmapContextCreate(display.pixels.data(), display.width, display.height, 8, display.width * 4u, colors,
                                                       static_cast<uint32_t>(kCGImageAlphaPremultipliedFirst) | kCGBitmapByteOrder32Little);
    CGColorSpaceRelease(colors);
    if (!context) return;
    CGContextSetRGBFillColor(context, 0.05, 0.05, 0.05, 1);
    CGContextFillRect(context, CGRectMake(0, 0, width, height));

    const CTFontRef font = CTFontCreateWithName(CFSTR("Menlo"), width * 0.056, nullptr);
    CGContextSetRGBFillColor(context, 1, 1, 1, 1);
    const CGFloat first = height - edge - line * 0.8, second = first - line;
    Write(context, @"FPS", font, first, edge, 0);
    Write(context, [NSString stringWithFormat:@"%.2f", middle > 0 ? 1000 / middle : 0], font, first, 0, width - edge);
    Write(context, @"Frame Interval", font, second, edge, 0);
    Write(context, [NSString stringWithFormat:@"%.2fms", middle], font, second, 0, width - edge);
    CFRelease(font);

    // One bar for each picture, the newest at the right. The usual time is a third of the height. Red ones took much longer.
    CGContextSetShouldAntialias(context, false);  // no seams between them
    const CGFloat top = second - line * 0.5 - edge, bar = (width - 2 * edge) / kFrames;
    for (int i = 0; i < count; ++i) {
        const float time = display.times[(display.next - count + i + kFrames) % kFrames];
        if (time > middle * 1.5f) CGContextSetRGBFillColor(context, 1, 0.35, 0.3, 1);
        else CGContextSetRGBFillColor(context, 0.3, 0.65, 1, 1);
        const CGFloat tall = middle > 0 ? std::min(time / (3 * middle), 1.0f) * top : 0;
        CGContextFillRect(context, CGRectMake(edge + (kFrames - count + i) * bar, edge, bar, tall));
    }
    CGContextRelease(context);
}

// Settings of OpenGL that are put back at the end.
class Kept {
public:
    explicit Kept(GLenum name) : name_(name) { glGetIntegerv(name, &value_); }
    GLint value() const { return value_; }
    GLenum name() const { return name_; }

private:
    GLenum name_;
    GLint value_ = 0;
};

class Switch {
public:
    explicit Switch(GLenum name) : name_(name), on_(glIsEnabled(name)) { if (on_) glDisable(name); }
    ~Switch() { if (on_) glEnable(name_); }
    Switch(const Switch&) = delete;

private:
    GLenum name_;
    bool on_;
};

// Brings the painted picture into OpenGL.
void Upload(Display& display) {
    const Kept texture(GL_TEXTURE_BINDING_2D), buffer(GL_PIXEL_UNPACK_BUFFER_BINDING);
    const Kept layout[] = {Kept(GL_UNPACK_ALIGNMENT), Kept(GL_UNPACK_ROW_LENGTH), Kept(GL_UNPACK_SKIP_ROWS), Kept(GL_UNPACK_SKIP_PIXELS), Kept(GL_UNPACK_SWAP_BYTES), Kept(GL_UNPACK_LSB_FIRST)};
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
    for (const Kept& one : layout) glPixelStorei(one.name(), one.name() == GL_UNPACK_ALIGNMENT ? 4 : 0);
    glBindTexture(GL_TEXTURE_2D, display.texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, display.width, display.height, 0, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, display.pixels.data());
    glBindTexture(GL_TEXTURE_2D, texture.value());
    for (const Kept& one : layout) glPixelStorei(one.name(), one.value());
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, buffer.value());
}

// Copies the display into the framebuffer `target`, which is `width` times `height` large. 0 is the one that Wine shows.
void Draw(Display& display, GLuint target, int width, int height, uint64_t now) {
    if (display.last) {
        display.times[display.next] = static_cast<float>(now - display.last) / 1e6f;
        display.next = (display.next + 1) % kFrames;
        display.count = std::min(display.count + 1, kFrames);
    }
    display.last = now;
    if (display.failed) return;

    // A fifth of the picture, as Apple's. Small pictures of old games need more, or nobody could read it.
    const int wide = std::min(std::max(width / 5, 200), width / 2), tall = wide * 9 / 25;
    if (wide < 100 || height < 2 * tall) return;
    const Kept drawn(GL_DRAW_FRAMEBUFFER_BINDING), read(GL_READ_FRAMEBUFFER_BINDING);
    // Another context may have come to the same place in memory, and it does not have our things.
    const bool fresh = !display.framebuffer || !glIsFramebuffer(display.framebuffer) || !glIsTexture(display.texture);
    if (fresh || wide != display.width || now - display.painted > kRepaint) {
        // Errors of the game that it has not asked for would look like ours. Nearly no game asks after its first picture.
        if (fresh) while (glGetError() != GL_NO_ERROR) {}
        if (fresh) {
            GLint profile = 0;
            glGetIntegerv(GL_CONTEXT_PROFILE_MASK, &profile);
            const bool modern = glGetError() == GL_NO_ERROR && profile & GL_CONTEXT_CORE_PROFILE_BIT;
            // Old games number their textures themselves without asking OpenGL, from 1 on. One that OpenGL gave to us could be
            // theirs later. So ours has a number that no game reaches, which old contexts allow.
            display.texture = display.framebuffer = 0x7e1ade5;
            display.tried = false;
            if (modern) {
                glGenTextures(1, &display.texture);
                glGenFramebuffers(1, &display.framebuffer);
            }
        }
        display.width = wide;
        display.height = tall;
        display.pixels.resize(static_cast<size_t>(wide) * tall);
        Paint(display);
        Upload(display);
        display.painted = now;
        if (fresh) {
            glBindFramebuffer(GL_READ_FRAMEBUFFER, display.framebuffer);
            glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, display.texture, 0);
        }
    }
    bool first = false;
    {
        const Switch cut(GL_SCISSOR_TEST), bright(GL_FRAMEBUFFER_SRGB);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, display.framebuffer);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, target);
        const Kept buffer(GL_DRAW_BUFFER);
        if (!target && buffer.value() != GL_BACK) glDrawBuffer(GL_BACK);
        // A window that is just appearing may have no picture yet.
        const bool ready = glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
        first = ready && !display.tried;
        display.tried |= ready;
        const int edge = wide / 20, x = width - wide - edge, y = height - tall - edge;
        if (ready) glBlitFramebuffer(0, tall, wide, 0, x, y, x + wide, y + tall, GL_COLOR_BUFFER_BIT, GL_NEAREST);  // OpenGL counts from below
        if (!target && buffer.value() != GL_BACK) glDrawBuffer(buffer.value());
    }
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, drawn.value());
    glBindFramebuffer(GL_READ_FRAMEBUFFER, read.value());
    if (first)
        if (const GLenum error = glGetError(); error != GL_NO_ERROR) {
            display.failed = true;  // the game goes on without it
            fprintf(stderr, "ironveil: warn: performance display: OpenGL says %#x\n", error);
        }
}

// ---- Wine ----

void (*flush_buffer)(id, SEL);

void FlushBuffer(id self, SEL name) {
    if (const CGLContextObj context = CGLGetCurrentContext()) {
        // Wine always sets this size, because a game may have another one than its window.
        GLint size[2] = {};
        static std::mutex mutex;
        static std::vector<Display> displays;
        if (CGLGetParameter(context, kCGLCPSurfaceBackingSize, size) == kCGLNoError && size[0] > 0 && size[1] > 0) {
            const std::lock_guard lock(mutex);
            auto place = std::find_if(displays.begin(), displays.end(), [&](const Display& one) { return one.context == context; });
            if (place == displays.end()) {
                if (displays.size() >= 8) displays.erase(displays.begin());
                displays.emplace_back().context = context;
                place = displays.end() - 1;
            }
            Draw(*place, 0, size[0], size[1], clock_gettime_nsec_np(CLOCK_UPTIME_RAW));
        }
    }
    flush_buffer(self, name);
}

__attribute__((constructor)) void Start() {
    const Method method = class_getInstanceMethod(objc_getClass("NSOpenGLContext"), sel_registerName("flushBuffer"));
    if (!method) return;
    flush_buffer = reinterpret_cast<void (*)(id, SEL)>(method_getImplementation(method));
    method_setImplementation(method, reinterpret_cast<IMP>(FlushBuffer));
}

}  // namespace
