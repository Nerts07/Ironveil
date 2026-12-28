// A Mac window that Metal can draw into. The Objective-C part stays in window.mm, so that C++ code can use this.
#pragma once
#include <memory>

namespace CA { class MetalLayer; }

class Window {
public:
    enum class Start { kInFront, kInBackground };  // background: tests must not take the keyboard from the user

    // The size is in points. On a Retina display the layer has twice as many pixels in each direction.
    Window(const char* title, int width, int height, Start start);
    ~Window();
    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;

    // Handles mouse, keyboard and window events. Waits up to `seconds` for the first one.
    // Returns false once the user has closed the window.
    bool PumpEvents(double seconds);

    // False when the window is minimized or completely covered, so there is no reason to draw.
    bool Visible() const;
    // The colour that the window really shows at a place, as 0xRRGGBB, or -1. From the top left, in points.
    int ShownAt(int x, int y) const;
    bool WaitsForDisplay() const;  // whether pictures appear only together with a refresh of the display (vsync)

    // The size of the content, in points.
    void Size(int& width, int& height) const;
    void Resize(int width, int height);
    double DisplayRate() const;  // how often the display can show a new picture in a second
    void Hide(bool hide);  // takes the window off the screen, or puts it back

    // Owned by the window. Its drawableSize follows the window's size.
    CA::MetalLayer* Layer() const;

private:
    struct State;
    std::unique_ptr<State> state_;
};
