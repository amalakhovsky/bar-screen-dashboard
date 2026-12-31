// The dashboard's place on the bar screen: a wlr-layer-shell surface on one output.
// It sits between the wallpaper and normal windows, never takes focus, and exists only
// while the screen is connected.
#pragma once
#include <EGL/egl.h>
#include <wayland-client.h>
#include <wayland-egl.h>

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "config.h"

struct zwlr_layer_shell_v1;
struct zwlr_layer_surface_v1;
struct wp_viewporter;
struct wp_viewport;

struct Output {
    wl_output *out = nullptr;
    uint32_t id = 0;
    std::string name, description, make, model;
    int modeW = 0, modeH = 0, transform = 0;
    bool ready = false;
    int w() const { return transform & 1 ? modeH : modeW; }
    int h() const { return transform & 1 ? modeW : modeH; }
};

class Window {
public:
    explicit Window(const Config &cfg) : cfg_(cfg) {}
    ~Window();
    bool connect();                              // false: no Wayland, or no layer shell

    std::function<void(int w, int h)> onOpen;    // GL context is current; physical pixels
    std::function<void()> onClose;               // GL context is still current
    std::function<bool()> onDraw;                // draw a frame; false = nothing drawn
    std::function<void(bool)> onVisible;         // the compositor stopped/resumed showing us

    void setPaused(bool p);                      // stop drawing (session locked)
    void setFps(double fps) { fps_ = fps; }
    // The only screen that is on: stay above windows that KWin moved here, and take the key press
    // that wakes the others, so it doesn't end up in a document.
    void setOnTop(bool top, bool keyboard);
    wl_display *display() const { return display_; }
    std::string outputName() const { return on_ ? on_->name : ""; }
    bool open() const { return eglWindow_ != nullptr; }

    // Wayland event entry points (public for the C listener tables)
    void addGlobal(wl_registry *, uint32_t name, const char *iface, uint32_t ver);
    void removeGlobal(uint32_t name);
    void outputDone(Output *);
    void configured(uint32_t serial, uint32_t w, uint32_t h);
    void closed();
    void frameDone();
    void pointerEnter(wl_pointer *, uint32_t serial);
    void seatCaps(wl_seat *, uint32_t caps);

private:
    bool matches(const Output &) const;
    void choose();
    void openOn(Output *);
    void close();
    bool startGl(int w, int h);
    void draw();
    void schedule(double seconds);

    Config cfg_;
    wl_display *display_ = nullptr;
    wl_registry *registry_ = nullptr;
    wl_compositor *compositor_ = nullptr;
    zwlr_layer_shell_v1 *shell_ = nullptr;
    wp_viewporter *viewporter_ = nullptr;
    wl_seat *seat_ = nullptr;
    wl_pointer *pointer_ = nullptr;
    std::vector<std::unique_ptr<Output>> outputs_;

    Output *on_ = nullptr;
    wl_surface *surface_ = nullptr;
    zwlr_layer_surface_v1 *layer_ = nullptr;
    wp_viewport *viewport_ = nullptr;
    wl_egl_window *eglWindow_ = nullptr;
    wl_callback *frame_ = nullptr;
    EGLDisplay egl_ = EGL_NO_DISPLAY;
    EGLConfig eglConfig_ = nullptr;
    EGLContext context_ = EGL_NO_CONTEXT;
    EGLSurface eglSurface_ = EGL_NO_SURFACE;
    int pxW_ = 0, pxH_ = 0;

    unsigned timer_ = 0, stallTimer_ = 0;
    double fps_ = 30, lastDraw_ = 0;
    bool paused_ = false, stalled_ = false;
};
