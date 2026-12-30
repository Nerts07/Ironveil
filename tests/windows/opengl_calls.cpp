// Draws the same picture twice: with the calls that tools/bundle_gl.cpp collects, and with others that do the same and are not
// collected. Every pixel and every answer of OpenGL has to be equal. The collected calls are also mixed with questions, lists,
// matrices, more corners than fit at once, and a second thread, because their order must never change.
#include "test_window.h"
#include <GL/gl.h>
#include <cmath>

using Active = void(WINAPI*)(GLenum);
using Coordinate = void(WINAPI*)(GLenum, GLfloat, GLfloat);
using Coordinates = void(WINAPI*)(GLenum, const GLfloat*);
static Active active;
static Coordinate multi;
static Coordinates multi_v;
constexpr GLenum kUnit = 0x84C0;  // GL_TEXTURE0
constexpr int kSize = 256;

template <typename Function>
static Function Load(const char* name) { return reinterpret_cast<Function>(reinterpret_cast<void*>(wglGetProcAddress(name))); }

static HGLRC MakeContext(HDC dc) {
    PIXELFORMATDESCRIPTOR format = {};
    format.nSize = sizeof format, format.nVersion = 1, format.cColorBits = 32, format.cDepthBits = 24;
    format.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    if (!GetPixelFormat(dc)) SetPixelFormat(dc, ChoosePixelFormat(dc, &format), &format);
    const HGLRC context = wglCreateContext(dc);
    if (!context || !wglMakeCurrent(dc, context)) Fail("OpenGL context", E_FAIL);
    return context;
}

static GLuint MakeTexture(int kind) {
    uint8_t pixels[16 * 16 * 4];
    for (int i = 0; i < 256; ++i) pixels[4 * i] = uint8_t(i * (kind + 3)), pixels[4 * i + 1] = uint8_t(i / 16 * 16), pixels[4 * i + 2] = uint8_t(255 - i), pixels[4 * i + 3] = uint8_t(i % 7 * 40);
    GLuint texture;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 16, 16, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    return texture;
}

// One corner, in the way that is collected or in the other one. `turn` changes between all kinds of calls.
static void Corner(bool collected, int turn, float x, float y, float s, float t, const float* colour) {
    if (!collected) {
        glColor4d(colour[0], colour[1], colour[2], turn % 5 == 0 || turn % 5 == 2 ? 1.0 : colour[3]);
        glTexCoord2d(s, t);
        glNormal3d(0, 0, 1);
        glVertex4d(x, y, 0.25, 1);
        return;
    }
    const float place[4] = {x, y, 0.25f, 1}, where[2] = {s, t}, normal[3] = {0, 0, 1};
    switch (turn % 5) {
    case 0: glColor3f(colour[0], colour[1], colour[2]); break;
    case 1: glColor4f(colour[0], colour[1], colour[2], colour[3]); break;
    case 2: glColor3fv(colour); break;
    case 3: glColor4fv(colour); break;
    default: glColor4f(0, 0, 0, 0), glColor4fv(colour);
    }
    turn & 1 ? glTexCoord2f(s, t) : glTexCoord2fv(where);
    turn & 2 ? glNormal3f(0, 0, 1) : glNormal3fv(normal);
    switch (turn % 3) {
    case 0: glVertex3f(x, y, 0.25f); break;
    case 1: glVertex3fv(place); break;
    default: glVertex4fv(place);
    }
}

struct Answers {
    std::vector<uint8_t> pixels;
    std::vector<float> values;
    std::vector<GLenum> errors;
    bool operator==(const Answers&) const = default;
};

static Answers Draw(bool collected, const GLuint* textures) {
    Answers answers;
    const auto ask = [&] {
        float matrix[16], colour[4];
        glGetFloatv(GL_MODELVIEW_MATRIX, matrix), glGetFloatv(GL_CURRENT_COLOR, colour);
        answers.values.insert(answers.values.end(), matrix, matrix + 16);
        answers.values.insert(answers.values.end(), colour, colour + 4);
        answers.errors.push_back(glGetError());
    };
    const float colours[4][4] = {{1, 0.5f, 0.25f, 0.5f}, {0.25f, 1, 0.5f, 0.75f}, {0.5f, 0.25f, 1, 1}, {1, 1, 0.5f, 0.25f}};
    glViewport(0, 0, kSize, kSize);
    glColor4d(1, 1, 1, 1);
    glClearColor(0.125f, 0.25f, 0.375f, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glMatrixMode(GL_MODELVIEW);
    if (collected) glLoadIdentity(); else { const double one[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}; glLoadMatrixd(one); }
    glEnable(GL_TEXTURE_2D), glEnable(GL_BLEND);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
    // Turned and moved squares with two textures and changing blending
    for (int i = 0; i < 40; ++i) {
        const float x = i % 8 * 0.25f - 0.875f, y = i / 8 * 0.4f - 0.8f;
        glBindTexture(GL_TEXTURE_2D, textures[i & 1]);
        i & 4 ? glBlendFunc(GL_ONE, GL_ONE) : glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glPushMatrix();
        if (collected) glTranslatef(x, y, 0), glRotatef(9.0f * i, 0, 0, 1), glScalef(0.5f, 0.75f, 1);
        else glTranslated(x, y, 0), glRotated(9.0f * i, 0, 0, 1), glScaled(0.5, 0.75, 1);
        if (i % 10 == 0) ask();
        glBegin(GL_QUADS);
        for (int k = 0; k < 4; ++k) Corner(collected, i + k, k == 1 || k == 2 ? 0.2f : -0.2f, k > 1 ? 0.2f : -0.2f, k == 1 || k == 2, k > 1, colours[(i + k) % 4]);
        glEnd();
        glPopMatrix();
    }
    ask();
    // Whole matrices, in a list that OpenGL itself keeps
    const GLuint list = glGenLists(1);
    glNewList(list, GL_COMPILE);
    const float matrix[16] = {0.5f, 0.1f, 0, 0, -0.1f, 0.5f, 0, 0, 0, 0, 1, 0, 0.3f, 0.3f, 0, 1};
    double wide[16];
    for (int i = 0; i < 16; ++i) wide[i] = matrix[i];
    if (collected) glLoadMatrixf(matrix), glMultMatrixf(matrix); else glLoadMatrixd(wide), glMultMatrixd(wide);
    glBegin(GL_TRIANGLES);
    for (int k = 0; k < 3; ++k) Corner(collected, k, k == 1 ? 1.0f : -1.0f, k == 2 ? 1.0f : -1.0f, k == 1, k == 2, colours[k]);
    glEnd();
    glEndList();
    glCallList(list);
    ask();
    glDeleteLists(list, 1);
    // An error has to be known at the next question, and not before or after
    glBegin(GL_POINTS), glEnd();
    answers.errors.push_back(glGetError());
    glMatrixMode(0x1234);
    answers.errors.push_back(glGetError());
    answers.errors.push_back(glGetError());
    // Two textures at once
    glMatrixMode(GL_MODELVIEW), glLoadIdentity();
    if (active && multi && multi_v) {
        active(kUnit + 1), glEnable(GL_TEXTURE_2D), glBindTexture(GL_TEXTURE_2D, textures[1]);
        glBegin(GL_TRIANGLE_STRIP);
        for (int k = 0; k < 4; ++k) {
            const float where[2] = {float(k & 1), float(k >> 1)};
            glColor4ub(255, uint8_t(60 * k), 255, 255);
            if (collected) multi(kUnit, where[0], where[1]), multi_v(kUnit + 1, where); else glTexCoord2d(where[0], where[1]), multi(kUnit + 1, where[0], where[1]);
            collected ? glVertex2f(where[0], where[1] - 1) : glVertex2d(where[0], where[1] - 1);
        }
        glEnd();
        glDisable(GL_TEXTURE_2D), active(kUnit);
    }
    // More corners than fit into one crossing
    glDisable(GL_TEXTURE_2D), glDisable(GL_BLEND);
    glBegin(GL_POINTS);
    for (int i = 0; i < 60000; ++i) {
        const float x = -1 + (i % 250 + 0.5f) / 128, y = 0.9f + i / 250 / 2400.0f;
        const uint8_t bytes[4] = {uint8_t(i), uint8_t(i >> 8), 128, 255};
        i & 1 ? glColor4ubv(bytes) : glColor3ub(bytes[0], bytes[1], bytes[2]);
        collected ? glVertex2f(x, y) : glVertex2d(x, y);
    }
    glEnd();
    ask();
    answers.pixels.resize(kSize * kSize * 4);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, kSize, kSize, GL_RGBA, GL_UNSIGNED_BYTE, answers.pixels.data());
    return answers;
}

static bool Compare(HDC dc, const char* name) {
    const HGLRC context = MakeContext(dc);
    active = Load<Active>("glActiveTextureARB"), multi = Load<Coordinate>("glMultiTexCoord2fARB"), multi_v = Load<Coordinates>("glMultiTexCoord2fvARB");
    const GLuint textures[2] = {MakeTexture(0), MakeTexture(1)};
    bool good = true;
    for (int round = 0; round < 20 && good; ++round) {
        const Answers one = Draw(true, textures), other = Draw(false, textures);
        size_t different = 0;
        for (size_t i = 0; i < one.pixels.size(); ++i) different += abs(one.pixels[i] - other.pixels[i]) > 1;
        float apart = 0;
        for (size_t i = 0; i < one.values.size(); ++i) apart = std::max(apart, std::fabs(one.values[i] - other.values[i]));
        bool empty = true;
        for (size_t i = 4; i < one.pixels.size() && empty; ++i) empty = one.pixels[i] == one.pixels[i % 4];
        good = !different && apart < 1e-5f && one.errors == other.errors && one.errors[one.errors.size() - 3] == GL_INVALID_ENUM && !empty;
        if (!good) Log("%s, round %d: %u bytes differ, answers by %g, errors %s, last error %x, empty %d", name, round, unsigned(different), apart, one.errors == other.errors ? "equal" : "differ", one.errors[one.errors.size() - 3], empty);
        SwapBuffers(dc);
    }
    wglMakeCurrent(nullptr, nullptr);
    wglDeleteContext(context);
    return good;
}

static DWORD WINAPI Second(void* window) { return Compare(GetDC(static_cast<HWND>(window)), "second thread"); }

int main() {
    TestWindow first, second;
    OpenTestWindow(first, L"Ironveil OpenGL calls");
    second.hwnd = CreateWindowExW(0, L"IronveilTest", L"Ironveil OpenGL calls 2", WS_OVERLAPPEDWINDOW, 700, 100, 400, 400, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    ShowWindow(second.hwnd, SW_SHOW);
    if (!Compare(GetDC(first.hwnd), "alone")) Fail("one thread", E_FAIL);
    const HANDLE thread = CreateThread(nullptr, 0, Second, second.hwnd, 0, nullptr);
    const bool good = Compare(GetDC(first.hwnd), "beside another");
    while (MsgWaitForMultipleObjects(1, &thread, FALSE, INFINITE, QS_ALLINPUT) != WAIT_OBJECT_0) PumpMessages();
    DWORD other = 0;
    GetExitCodeThread(thread, &other);
    if (!good || !other) Fail("two threads", E_FAIL);
    Log("PASS equal pictures and answers\nDONE");
    return 0;
}
