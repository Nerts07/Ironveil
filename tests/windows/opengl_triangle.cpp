// Draws a triangle with OpenGL 1.1, as many old games did, and checks the result by reading the back buffer.
#include "test_window.h"
#include <GL/gl.h>

static void CheckBackBuffer(UINT width, UINT height) {
    const size_t pitch = size_t{width} * 4;
    std::vector<uint8_t> pixels(pitch * height), rows(pitch * height);
    glReadBuffer(GL_BACK);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, static_cast<GLsizei>(width), static_cast<GLsizei>(height), GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    if (const GLenum error = glGetError()) Fail("glReadPixels", static_cast<HRESULT>(error));
    // OpenGL's first row is the lowest one.
    for (UINT y = 0; y < height; ++y) memcpy(&rows[y * pitch], &pixels[(height - 1 - y) * pitch], pitch);
    CheckPixels(rows.data(), pitch, width, height);
}

int main(int argc, char** argv) {
    const Options options = ParseOptions(argc, argv);
    TestWindow window;
    OpenTestWindow(window, L"Ironveil OpenGL test");

    const HDC dc = GetDC(window.hwnd);
    PIXELFORMATDESCRIPTOR format = {};
    format.nSize = sizeof format;
    format.nVersion = 1;
    format.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    format.iPixelType = PFD_TYPE_RGBA;
    format.cColorBits = 32;
    format.cDepthBits = 24;
    const auto check = [](bool ok, const char* what) {
        if (!ok) Fail(what, HRESULT_FROM_WIN32(GetLastError()));
    };
    check(SetPixelFormat(dc, ChoosePixelFormat(dc, &format), &format), "SetPixelFormat");
    const HGLRC context = wglCreateContext(dc);
    check(context, "wglCreateContext");
    check(wglMakeCurrent(dc, context), "wglMakeCurrent");
    Log("OpenGL %s on %s", glGetString(GL_VERSION), glGetString(GL_RENDERER));
    using SwapInterval = BOOL(WINAPI*)(int);
    if (const auto interval = reinterpret_cast<SwapInterval>(reinterpret_cast<void*>(wglGetProcAddress("wglSwapIntervalEXT"))))
        interval(options.vsync ? 1 : 0);

    FrameClock clock(options);
    while (window.open) {
        PumpMessages();
        if (!window.open) break;
        glViewport(0, 0, static_cast<GLsizei>(window.width), static_cast<GLsizei>(window.height));
        glClearColor(kClear[0], kClear[1], kClear[2], kClear[3]);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        glColor3ub(kTriangleBytes[0], kTriangleBytes[1], kTriangleBytes[2]);
        glBegin(GL_TRIANGLES);
        glVertex2f(0.0f, 0.75f);
        glVertex2f(0.75f, -0.75f);
        glVertex2f(-0.75f, -0.75f);
        glEnd();
        if (clock.ShouldCheck()) CheckBackBuffer(window.width, window.height);
        check(SwapBuffers(dc), "SwapBuffers");
        clock.EndFrame(window);
    }
    clock.Report();
    Log("DONE");
    return 0;
}
