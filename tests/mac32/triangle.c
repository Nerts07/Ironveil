// A 32-bit Mac program from the time before macOS 10.15: draws a triangle with OpenGL and GLUT, and checks its pixels.
// Today's macOS refuses to start it. 32Silicon must run it. scripts/build-mac32-test.sh builds it.
// Usage: triangle [seconds], 0 runs until the window is closed.
#include <GLUT/glut.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/time.h>

static int width = 640, height = 480, frame, resized_at = -1, checks;
static double seconds, start;

static double now(void) {
    struct timeval time;
    gettimeofday(&time, NULL);
    return time.tv_sec + time.tv_usec / 1e6;
}

static int near(const unsigned char* pixel, int red, int green, int blue) {
    return abs(pixel[0] - red) <= 2 && abs(pixel[1] - green) <= 2 && abs(pixel[2] - blue) <= 2;
}

static void check_pixels(void) {
    unsigned char* pixels = malloc(width * height * 4);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
#define AT(x, y) (pixels + ((y) * width + (x)) * 4)
    // OpenGL's first row is the lowest one. Row "height / 5" cuts through the wide base of the triangle.
    const int good = near(AT(width / 2, height / 2), 255, 128, 0) && near(AT(width / 4, height / 5), 255, 128, 0) &&
                     near(AT(4, 4), 51, 102, 153) && near(AT(width - 5, height - 5), 51, 102, 153) &&
                     near(AT(width / 4, height * 4 / 5), 51, 102, 153);
#undef AT
    free(pixels);
    printf("%s pixels %dx%d\n", good ? "PASS" : "FAIL", width, height);
    fflush(stdout);
    if (!good) exit(1);
    ++checks;
}

static void reshape(int new_width, int new_height) {
    if (frame && resized_at < 0) resized_at = frame;
    width = new_width;
    height = new_height;
    glViewport(0, 0, width, height);
}

static void draw(void) {
    glClearColor(51 / 255.0f, 102 / 255.0f, 153 / 255.0f, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glColor3ub(255, 128, 0);
    glBegin(GL_TRIANGLES);
    glVertex2f(0.0f, 0.75f);
    glVertex2f(0.75f, -0.75f);
    glVertex2f(-0.75f, -0.75f);
    glEnd();
    ++frame;
    if (frame == 5 || (resized_at > 0 && frame == resized_at + 10)) check_pixels();
    glutSwapBuffers();
    if (frame == 30) glutReshapeWindow(800, 600);
    const double passed = now() - start;
    if (seconds > 0 && passed >= seconds) {
        printf("frames=%d seconds=%.2f fps=%.1f\nDONE\n", frame, passed, frame / passed);
        fflush(stdout);
        exit(checks == 2 ? 0 : 1);
    }
}

int main(int argc, char** argv) {
    glutInit(&argc, argv);
    if (argc > 1) seconds = atof(argv[1]);
    glutInitDisplayMode(GLUT_RGBA | GLUT_DOUBLE | GLUT_DEPTH);
    glutInitWindowSize(width, height);
    glutCreateWindow("Ironveil 32-bit Mac test");
    printf("pointer %d bytes, OpenGL %s on %s\n", (int)sizeof(void*), glGetString(GL_VERSION), glGetString(GL_RENDERER));
    if (getenv("DYLD_LIBRARY_PATH")) printf("libraries in %s\n", getenv("DYLD_LIBRARY_PATH"));  // a start script sets it
    fflush(stdout);
    glutDisplayFunc(draw);
    glutReshapeFunc(reshape);
    glutIdleFunc(glutPostRedisplay);
    start = now();
    glutMainLoop();
    return 0;
}
