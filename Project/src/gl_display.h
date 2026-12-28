#ifndef GL_DISPLAY_H
#define GL_DISPLAY_H
//==============================================================================================
// GLFW WINDOW THAT SHOWS AN RGB IMAGE (used by animation.cc and interactive.cc)
//
// Uses legacy fixed-function OpenGL: the image is uploaded as a texture and drawn on one quad
// that fills the window (keeping the aspect ratio). Input is forwarded through the on_key,
// on_scroll and on_mouse_drag callbacks, so each program decides what the keys do.
// The window can also cover the whole primary monitor (open(..., fullscreen = true) or
// toggle_fullscreen()); the image is then stretched to the screen, keeping its aspect ratio.
//==============================================================================================

#define GL_SILENCE_DEPRECATION
#include <GLFW/glfw3.h>

#include <algorithm>
#include <functional>
#include <iostream>
#include <string>

#include "make_dirs.h"   // make_dirs(): folders for the PNG files

#ifndef GL_CLAMP_TO_EDGE
#define GL_CLAMP_TO_EDGE 0x812F   // missing from the OpenGL 1.1 header on Windows
#endif


class gl_display {
  public:
    // Called on key press and key repeat with the GLFW key code.
    std::function<void(int key)> on_key;
    // Called on mouse wheel / trackpad scroll with the vertical offset.
    std::function<void(double dy)> on_scroll;
    // Called while the left mouse button is held and the mouse moves (dx, dy in window units).
    std::function<void(double dx, double dy)> on_mouse_drag;
    // Called on every mouse move (dx, dy in window units), held button or not. With
    // capture_mouse(true) the cursor is hidden and the motion is not limited by the screen.
    std::function<void(double dx, double dy)> on_mouse_move;
    // Called when a mouse button is pressed, with the GLFW button code.
    std::function<void(int button)> on_mouse_button;

    // Size of the primary monitor's current video mode, in screen coordinates (on a Retina
    // display that is half of the physical pixels, e.g. 1512 x 982). Initializes GLFW.
    static bool screen_size(int& w, int& h) {
        if (!glfwInit()) return false;
        GLFWmonitor* monitor = glfwGetPrimaryMonitor();
        const GLFWvidmode* mode = monitor ? glfwGetVideoMode(monitor) : nullptr;
        if (!mode) return false;
        w = mode->width;
        h = mode->height;
        return true;
    }

    // vsync = true limits redraws to the screen refresh rate (good for playback); the
    // interactive viewer turns it off so showing the image never slows down rendering.
    // fullscreen = true covers the primary monitor (in its current video mode).
    bool open(int w, int h, const std::string& title, bool vsync = true, bool fullscreen = false) {
        img_w = w; img_h = h;
        if (!glfwInit()) {
            std::cerr << "ERROR: glfwInit failed.\n";
            return false;
        }

        // Show small images bigger so they are comfortable to look at.
        int scale = std::max(1, 640 / std::max(w, h));
        windowed_w = w * scale;
        windowed_h = h * scale;
        GLFWmonitor* monitor = fullscreen ? glfwGetPrimaryMonitor() : nullptr;
        const GLFWvidmode* mode = monitor ? glfwGetVideoMode(monitor) : nullptr;
        if (mode) {
            // "Windowed full screen": the same video mode as now, so the screen does not switch.
            glfwWindowHint(GLFW_RED_BITS, mode->redBits);
            glfwWindowHint(GLFW_GREEN_BITS, mode->greenBits);
            glfwWindowHint(GLFW_BLUE_BITS, mode->blueBits);
            glfwWindowHint(GLFW_REFRESH_RATE, mode->refreshRate);
            window = glfwCreateWindow(mode->width, mode->height, title.c_str(), monitor, nullptr);
        } else {
            window = glfwCreateWindow(windowed_w, windowed_h, title.c_str(), nullptr, nullptr);
        }
        if (!window) {
            std::cerr << "ERROR: could not create GLFW window.\n";
            glfwTerminate();
            return false;
        }
        glfwMakeContextCurrent(window);
        glfwSwapInterval(vsync ? 1 : 0);
        glfwSetWindowUserPointer(window, this);
        glfwSetKeyCallback(window, key_callback);
        glfwSetScrollCallback(window, scroll_callback);
        glfwSetCursorPosCallback(window, cursor_callback);
        glfwSetMouseButtonCallback(window, button_callback);

        glGenTextures(1, &texture);
        glBindTexture(GL_TEXTURE_2D, texture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, w, h, 0, GL_RGB, GL_UNSIGNED_BYTE, nullptr);
        return true;
    }

    // Transparent RGBA image (top row first) drawn over the picture on every show(), e.g. a
    // HUD with text; nullptr removes it. The data is copied, so it can change afterwards.
    void set_overlay(const unsigned char* rgba, int w, int h) {
        if (!rgba) { has_overlay = false; return; }
        if (!overlay_tex) {
            glGenTextures(1, &overlay_tex);
            glBindTexture(GL_TEXTURE_2D, overlay_tex);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        }
        glBindTexture(GL_TEXTURE_2D, overlay_tex);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        if (w != overlay_w || h != overlay_h) {
            overlay_w = w; overlay_h = h;
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
        } else {
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
        }
        has_overlay = true;
    }

    void close() {
        if (!window) return;
        if (overlay_tex) glDeleteTextures(1, &overlay_tex);
        overlay_tex = 0;
        glDeleteTextures(1, &texture);
        glfwDestroyWindow(window);
        glfwTerminate();
        window = nullptr;
    }

    bool should_close() const { return glfwWindowShouldClose(window) != 0; }

    void request_close() { glfwSetWindowShouldClose(window, GLFW_TRUE); }

    bool is_fullscreen() const { return glfwGetWindowMonitor(window) != nullptr; }

    // True while the key is held down (for smooth movement, read every frame).
    bool key_down(int key) const { return glfwGetKey(window, key) == GLFW_PRESS; }

    // Hides the cursor and reports unlimited mouse motion (mouse look, like in games), or
    // gives the cursor back.
    void capture_mouse(bool on) {
        glfwSetInputMode(window, GLFW_CURSOR, on ? GLFW_CURSOR_DISABLED : GLFW_CURSOR_NORMAL);
        if (on && glfwRawMouseMotionSupported())
            glfwSetInputMode(window, GLFW_RAW_MOUSE_MOTION, GLFW_TRUE);
        captured = on;
        have_last = false;
    }
    bool mouse_captured() const { return captured; }

    // Switches between a normal window and covering the primary monitor.
    void toggle_fullscreen() {
        if (is_fullscreen()) {
            glfwSetWindowMonitor(window, nullptr, windowed_x, windowed_y, windowed_w, windowed_h, 0);
        } else {
            GLFWmonitor* monitor = glfwGetPrimaryMonitor();
            const GLFWvidmode* mode = monitor ? glfwGetVideoMode(monitor) : nullptr;
            if (!mode) return;
            glfwGetWindowPos(window, &windowed_x, &windowed_y);
            glfwGetWindowSize(window, &windowed_w, &windowed_h);
            glfwSetWindowMonitor(window, monitor, 0, 0, mode->width, mode->height, mode->refreshRate);
        }
        have_last = false;   // the cursor jumps: no drag step from the old position
    }

    void set_title(const std::string& title) {
        if (title == last_title) return;   // avoid needless window-system calls every frame
        last_title = title;
        glfwSetWindowTitle(window, title.c_str());
    }

    // Uploads an RGB image of another size (top row first) and draws it.
    void show(const unsigned char* rgb, int w, int h) {
        if (w != img_w || h != img_h) {
            img_w = w; img_h = h;
            glBindTexture(GL_TEXTURE_2D, texture);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, w, h, 0, GL_RGB, GL_UNSIGNED_BYTE, nullptr);
        }
        show(rgb);
    }

    // Uploads an RGB image (top row first) and draws it, keeping the aspect ratio.
    void show(const unsigned char* rgb) {
        int fb_w, fb_h;
        glfwGetFramebufferSize(window, &fb_w, &fb_h);   // differs from window size on Retina

        glViewport(0, 0, fb_w, fb_h);
        glClearColor(0.08f, 0.08f, 0.08f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);

        glBindTexture(GL_TEXTURE_2D, texture);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, img_w, img_h, GL_RGB, GL_UNSIGNED_BYTE, rgb);

        // Fit the image into the window (letterbox).
        double sx = 1.0, sy = 1.0;
        double win_aspect = double(fb_w) / std::max(fb_h, 1);
        double img_aspect = double(img_w) / img_h;
        if (win_aspect > img_aspect) sx = img_aspect / win_aspect;
        else                         sy = win_aspect / img_aspect;

        glMatrixMode(GL_PROJECTION); glLoadIdentity();
        glMatrixMode(GL_MODELVIEW);  glLoadIdentity();
        glEnable(GL_TEXTURE_2D);
        glColor3f(1, 1, 1);
        glBegin(GL_QUADS);   // texture row 0 is the top image row, so v is flipped
            glTexCoord2f(0, 1); glVertex2d(-sx, -sy);
            glTexCoord2f(1, 1); glVertex2d( sx, -sy);
            glTexCoord2f(1, 0); glVertex2d( sx,  sy);
            glTexCoord2f(0, 0); glVertex2d(-sx,  sy);
        glEnd();
        if (has_overlay) {
            glEnable(GL_BLEND);
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            glBindTexture(GL_TEXTURE_2D, overlay_tex);
            glBegin(GL_QUADS);
                glTexCoord2f(0, 1); glVertex2d(-sx, -sy);
                glTexCoord2f(1, 1); glVertex2d( sx, -sy);
                glTexCoord2f(1, 0); glVertex2d( sx,  sy);
                glTexCoord2f(0, 0); glVertex2d(-sx,  sy);
            glEnd();
            glDisable(GL_BLEND);
        }
        glDisable(GL_TEXTURE_2D);

        glfwSwapBuffers(window);
    }

  private:
    GLFWwindow* window  = nullptr;
    GLuint      texture = 0;
    int         img_w = 0, img_h = 0;
    int         windowed_x = 100, windowed_y = 100, windowed_w = 640, windowed_h = 640;
    std::string last_title;
    double      last_x = 0, last_y = 0;
    bool        have_last = false;
    bool        captured = false;
    GLuint      overlay_tex = 0;
    int         overlay_w = 0, overlay_h = 0;
    bool        has_overlay = false;

    static gl_display* self(GLFWwindow* w) {
        return static_cast<gl_display*>(glfwGetWindowUserPointer(w));
    }

    static void key_callback(GLFWwindow* w, int key, int, int action, int) {
        if (action != GLFW_PRESS && action != GLFW_REPEAT) return;
        auto* d = self(w);
        if (d->on_key) d->on_key(key);
    }

    static void scroll_callback(GLFWwindow* w, double, double dy) {
        auto* d = self(w);
        if (d->on_scroll) d->on_scroll(dy);
    }

    static void cursor_callback(GLFWwindow* w, double x, double y) {
        auto* d = self(w);
        bool dragging = glfwGetMouseButton(w, GLFW_MOUSE_BUTTON_LEFT) == GLFW_PRESS;
        if (dragging && d->have_last && d->on_mouse_drag)
            d->on_mouse_drag(x - d->last_x, y - d->last_y);
        if (d->have_last && d->on_mouse_move)
            d->on_mouse_move(x - d->last_x, y - d->last_y);
        d->last_x = x; d->last_y = y;
        d->have_last = true;
    }

    static void button_callback(GLFWwindow* w, int button, int action, int) {
        if (action != GLFW_PRESS) return;
        auto* d = self(w);
        if (d->on_mouse_button) d->on_mouse_button(button);
    }
};


#endif
