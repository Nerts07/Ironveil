// Draws the performance display of tools/gl_display.mm over a plain picture without a window, and checks that OpenGL is left as
// it was. Takes less than a second. Usage: gl_display_picture <picture.ppm> <old|new> <width> <height> [samples for smooth edges]
#include "../../tools/gl_display.mm"

int main(int count, char** words) {
    if (count < 5) return 2;
    const int samples = count > 5 ? atoi(words[5]) : 0;
    const bool modern = !strcmp(words[2], "new");
    const int width = atoi(words[3]), height = atoi(words[4]);
    const CGLPixelFormatAttribute wishes[] = {
        kCGLPFAOpenGLProfile, static_cast<CGLPixelFormatAttribute>(modern ? kCGLOGLPVersion_3_2_Core : kCGLOGLPVersion_Legacy), kCGLPFAAccelerated, kCGLPFAColorSize,
        static_cast<CGLPixelFormatAttribute>(24), static_cast<CGLPixelFormatAttribute>(0)};
    CGLPixelFormatObj format;
    CGLContextObj context;
    GLint found;
    if (CGLChoosePixelFormat(wishes, &format, &found) || !format || CGLCreateContext(format, nullptr, &context)) return 3;
    CGLSetCurrentContext(context);
    printf("%s\n", reinterpret_cast<const char*>(glGetString(GL_VERSION)));

    // The picture of a game, with settings that would spoil ours.
    GLuint target, buffer, texture;
    glGenFramebuffers(1, &target);
    glGenRenderbuffers(1, &buffer);
    glBindRenderbuffer(GL_RENDERBUFFER, buffer);
    if (samples) glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples, GL_RGBA8, width, height);
    else glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, width, height);
    glBindFramebuffer(GL_FRAMEBUFFER, target);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, buffer);
    glClearColor(0.5f, 0.3f, 0.1f, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 77);
    glPixelStorei(GL_UNPACK_SKIP_ROWS, 3);
    glEnable(GL_SCISSOR_TEST);
    glScissor(1, 2, 3, 4);
    glColorMask(GL_FALSE, GL_TRUE, GL_FALSE, GL_TRUE);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    while (glGetError() != GL_NO_ERROR) {}

    Display display;
    uint64_t now = 1'000'000'000, spent = 0;
    for (int i = 0; i < 200; ++i, now += i % 40 == 0 ? 30'000'000 : 10'000'000) {
        const uint64_t begin = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
        Draw(display, target, width, height, now);
        glFlush();
        spent += clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - begin;
    }

    const auto is = [](GLenum name, GLint value) {
        GLint now = -1;
        glGetIntegerv(name, &now);
        if (now != value) printf("changed: %#x is %d, not %d\n", name, now, value);
        return now == value;
    };
    bool good = !display.failed && glGetError() == GL_NO_ERROR && glIsEnabled(GL_SCISSOR_TEST);
    good = is(GL_UNPACK_ALIGNMENT, 1) && is(GL_UNPACK_ROW_LENGTH, 77) && is(GL_UNPACK_SKIP_ROWS, 3) && is(GL_TEXTURE_BINDING_2D, static_cast<GLint>(texture)) &&
           is(GL_DRAW_FRAMEBUFFER_BINDING, 0) && is(GL_READ_FRAMEBUFFER_BINDING, 0) && is(GL_PIXEL_UNPACK_BUFFER_BINDING, 0) && good;

    std::vector<uint32_t> pixels(static_cast<size_t>(width) * height);
    if (samples) {  // only a plain one can be read
        GLuint plain, storage;
        glDisable(GL_SCISSOR_TEST);
        glGenFramebuffers(1, &plain);
        glGenRenderbuffers(1, &storage);
        glBindRenderbuffer(GL_RENDERBUFFER, storage);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, width, height);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, plain);
        glFramebufferRenderbuffer(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, storage);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, target);
        glBlitFramebuffer(0, 0, width, height, 0, 0, width, height, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        target = plain;
    }
    for (const GLenum name : {GL_PACK_ALIGNMENT, GL_PACK_ROW_LENGTH}) glPixelStorei(name, name == GL_PACK_ALIGNMENT ? 4 : 0);
    glBindFramebuffer(GL_FRAMEBUFFER, target);
    glReadPixels(0, 0, width, height, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, pixels.data());
    for (int y = 0; y < height / 2; ++y) std::swap_ranges(&pixels[y * width], &pixels[y * width] + width, &pixels[(height - 1 - y) * width]);
    if (FILE* const file = fopen(words[1], "wb")) {
        fprintf(file, "P6\n%d %d\n255\n", width, height);
        for (const uint32_t pixel : pixels) {
            const uint8_t bytes[] = {static_cast<uint8_t>(pixel >> 16), static_cast<uint8_t>(pixel >> 8), static_cast<uint8_t>(pixel)};
            fwrite(bytes, 3, 1, file);
        }
        fclose(file);
    }
    printf("%s, %.0f us for each picture\n", good ? "good" : "BAD", static_cast<double>(spent) / 200 / 1000);
    return good ? 0 : 1;
}
