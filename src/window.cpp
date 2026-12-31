#include "window.h"

#include <EGL/eglext.h>
#include <glib-unix.h>
#include <glib.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <unistd.h>

#include "viewporter.h"
#define namespace namespace_
#include "wlr-layer-shell-unstable-v1.h"
#undef namespace

// ------------------------------------------------- Wayland in the GLib loop -----
struct WlSource {
    GSource base;
    wl_display *display;
    gpointer tag;
    bool reading;
};
static void connectionLost(wl_display *d) {
    logf("lost the Wayland connection (error %d); exiting", wl_display_get_error(d));
    _exit(1);   // systemd starts us again
}
static gboolean wlPrepare(GSource *s, int *timeout) {
    auto *w = reinterpret_cast<WlSource *>(s);
    *timeout = -1;
    if (w->reading) return FALSE;
    if (wl_display_prepare_read(w->display) != 0) return TRUE;   // events already queued
    w->reading = true;
    if (wl_display_flush(w->display) < 0 && errno != EAGAIN) connectionLost(w->display);
    return FALSE;
}
static gboolean wlCheck(GSource *s) {
    auto *w = reinterpret_cast<WlSource *>(s);
    const auto ev = g_source_query_unix_fd(s, w->tag);
    if (w->reading) {
        w->reading = false;
        if (ev & G_IO_IN) {
            if (wl_display_read_events(w->display) < 0) connectionLost(w->display);
        } else {
            wl_display_cancel_read(w->display);
        }
    }
    if (ev & (G_IO_ERR | G_IO_HUP)) connectionLost(w->display);
    return ev & G_IO_IN;
}
static gboolean wlDispatch(GSource *s, GSourceFunc, gpointer) {
    auto *w = reinterpret_cast<WlSource *>(s);
    if (wl_display_dispatch_pending(w->display) < 0) connectionLost(w->display);
    return G_SOURCE_CONTINUE;
}
static GSourceFuncs wlFuncs = {wlPrepare, wlCheck, wlDispatch, nullptr, nullptr, nullptr};

// -------------------------------------------------------------- listeners -----
template <class... A> static void ignore(void *, A...) {}
static Window *win(void *p) { return static_cast<Window *>(p); }

static const wl_registry_listener registryListener = {
    [](void *p, wl_registry *r, uint32_t n, const char *i, uint32_t v) { win(p)->addGlobal(r, n, i, v); },
    [](void *p, wl_registry *, uint32_t n) { win(p)->removeGlobal(n); }};

struct OutputRef { Window *win; Output *out; };
static Output *outp(void *p) { return static_cast<OutputRef *>(p)->out; }
static const wl_output_listener outputListener = {
    .geometry = [](void *p, wl_output *, int, int, int, int, int, const char *make, const char *model, int transform) {
        auto *o = outp(p);
        o->make = make; o->model = model; o->transform = transform; },
    .mode = [](void *p, wl_output *, uint32_t flags, int w, int h, int) {
        if (flags & WL_OUTPUT_MODE_CURRENT) { outp(p)->modeW = w; outp(p)->modeH = h; } },
    .done = [](void *p, wl_output *) { static_cast<OutputRef *>(p)->win->outputDone(outp(p)); },
    .scale = ignore,
    .name = [](void *p, wl_output *, const char *n) { outp(p)->name = n; },
    .description = [](void *p, wl_output *, const char *d) { outp(p)->description = d; }};

static const zwlr_layer_surface_v1_listener layerListener = {
    [](void *p, zwlr_layer_surface_v1 *, uint32_t serial, uint32_t w, uint32_t h) { win(p)->configured(serial, w, h); },
    [](void *p, zwlr_layer_surface_v1 *) { win(p)->closed(); }};

static const wl_callback_listener frameListener = {
    [](void *p, wl_callback *, uint32_t) { win(p)->frameDone(); }};

static const wl_seat_listener seatListener = {
    [](void *p, wl_seat *s, uint32_t caps) { win(p)->seatCaps(s, caps); }, ignore};

static const wl_pointer_listener pointerListener = {
    .enter = [](void *p, wl_pointer *ptr, uint32_t serial, wl_surface *, wl_fixed_t, wl_fixed_t) { win(p)->pointerEnter(ptr, serial); },
    .leave = ignore, .motion = ignore, .button = ignore, .axis = ignore, .frame = ignore,
    .axis_source = ignore, .axis_stop = ignore, .axis_discrete = ignore, .axis_value120 = ignore,
    .axis_relative_direction = ignore};

// ------------------------------------------------------------- connection -----
bool Window::connect() {
    display_ = wl_display_connect(nullptr);
    if (!display_) {
        logf("no Wayland session found (WAYLAND_DISPLAY)");
        return false;
    }
    registry_ = wl_display_get_registry(display_);
    wl_registry_add_listener(registry_, &registryListener, this);
    wl_display_roundtrip(display_);
    if (!compositor_ || !shell_) {
        logf("this compositor has no wlr-layer-shell (KDE Plasma, Sway, Hyprland and others do; GNOME doesn't)");
        return false;
    }
    auto *src = reinterpret_cast<WlSource *>(g_source_new(&wlFuncs, sizeof(WlSource)));
    src->display = display_;
    src->reading = false;
    src->tag = g_source_add_unix_fd(&src->base, wl_display_get_fd(display_), GIOCondition(G_IO_IN | G_IO_ERR | G_IO_HUP));
    g_source_set_can_recurse(&src->base, TRUE);
    g_source_attach(&src->base, nullptr);
    wl_display_roundtrip(display_);
    if (!on_) logf("bar screen not connected; waiting for it");
    return true;
}

Window::~Window() {
    close();
    if (display_) wl_display_flush(display_);
}

void Window::addGlobal(wl_registry *r, uint32_t id, const char *iface, uint32_t ver) {
    const std::string i = iface;
    if (i == wl_compositor_interface.name)
        compositor_ = static_cast<wl_compositor *>(wl_registry_bind(r, id, &wl_compositor_interface, std::min(ver, 4u)));
    else if (i == zwlr_layer_shell_v1_interface.name)
        shell_ = static_cast<zwlr_layer_shell_v1 *>(wl_registry_bind(r, id, &zwlr_layer_shell_v1_interface, std::min(ver, 4u)));
    else if (i == wp_viewporter_interface.name)
        viewporter_ = static_cast<wp_viewporter *>(wl_registry_bind(r, id, &wp_viewporter_interface, 1));
    else if (i == wl_seat_interface.name && !seat_) {
        seat_ = static_cast<wl_seat *>(wl_registry_bind(r, id, &wl_seat_interface, std::min(ver, 5u)));
        wl_seat_add_listener(seat_, &seatListener, this);
    } else if (i == wl_output_interface.name) {
        auto o = std::make_unique<Output>();
        o->id = id;
        o->out = static_cast<wl_output *>(wl_registry_bind(r, id, &wl_output_interface, std::min(ver, 4u)));
        wl_output_add_listener(o->out, &outputListener, new OutputRef{this, o.get()});
        outputs_.push_back(std::move(o));
    }
}

void Window::removeGlobal(uint32_t id) {
    auto i = std::find_if(outputs_.begin(), outputs_.end(), [&](auto &o) { return o->id == id; });
    if (i == outputs_.end()) return;
    if (on_ == i->get()) {
        logf("bar screen disconnected");
        close();
    }
    delete static_cast<OutputRef *>(wl_output_get_user_data((*i)->out));
    wl_output_destroy((*i)->out);
    outputs_.erase(i);
    choose();
}

void Window::seatCaps(wl_seat *s, uint32_t caps) {
    const bool has = caps & WL_SEAT_CAPABILITY_POINTER;
    if (has && !pointer_) {
        pointer_ = wl_seat_get_pointer(s);
        wl_pointer_add_listener(pointer_, &pointerListener, this);
    } else if (!has && pointer_) {
        wl_pointer_destroy(pointer_);
        pointer_ = nullptr;
    }
}
void Window::pointerEnter(wl_pointer *p, uint32_t serial) { wl_pointer_set_cursor(p, serial, nullptr, 0, 0); }

// ----------------------------------------------------------------- screen -----
bool Window::matches(const Output &o) const {
    if (!o.ready || o.w() <= 0 || o.h() <= 0) return false;
    if (cfg_.screen == "auto") return double(o.w()) / o.h() >= cfg_.minRatio;
    if (cfg_.screen == o.name) return true;
    auto lower = [](std::string s) { std::transform(s.begin(), s.end(), s.begin(), ::tolower); return s; };
    return lower(o.make + " " + o.model + " " + o.description).find(lower(cfg_.screen)) != std::string::npos;
}

void Window::outputDone(Output *o) {
    o->ready = true;
    if (o == on_ && !matches(*o)) close();
    choose();
}

void Window::choose() {
    if (on_) return;
    for (auto &o : outputs_)
        if (matches(*o)) return openOn(o.get());
}

void Window::openOn(Output *o) {
    on_ = o;
    surface_ = wl_compositor_create_surface(compositor_);
    layer_ = zwlr_layer_shell_v1_get_layer_surface(shell_, surface_, o->out,
        cfg_.layer == "top" ? ZWLR_LAYER_SHELL_V1_LAYER_TOP : ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM, "bar-screen-dashboard");
    zwlr_layer_surface_v1_add_listener(layer_, &layerListener, this);
    zwlr_layer_surface_v1_set_anchor(layer_, ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
                                                 ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
    zwlr_layer_surface_v1_set_exclusive_zone(layer_, -1);
    zwlr_layer_surface_v1_set_keyboard_interactivity(layer_, 0);
    if (viewporter_) viewport_ = wp_viewporter_get_viewport(viewporter_, surface_);
    wl_surface_commit(surface_);
    logf("opening on %s (%s), %dx%d", o->name.c_str(), o->description.c_str(), o->w(), o->h());
}

void Window::setOnTop(bool top, bool keyboard) {
    if (!layer_ || !eglWindow_) return;
    zwlr_layer_surface_v1_set_layer(layer_, top ? ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY : cfg_.layer == "top" ? ZWLR_LAYER_SHELL_V1_LAYER_TOP
                                                                                                         : ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM);
    zwlr_layer_surface_v1_set_keyboard_interactivity(layer_, keyboard ? ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE
                                                                      : ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
    wl_surface_commit(surface_);
}

void Window::configured(uint32_t serial, uint32_t w, uint32_t h) {
    zwlr_layer_surface_v1_ack_configure(layer_, serial);
    if (!w || !h) return;
    // Draw at the panel's own pixels and let the compositor map that to its logical size, so
    // display scaling doesn't blur anything.
    int pw = w, ph = h;
    if (viewport_ && on_) {
        pw = on_->w();
        ph = on_->h();
        wp_viewport_set_destination(viewport_, w, h);
    }
    wl_region *r = wl_compositor_create_region(compositor_);
    wl_region_add(r, 0, 0, w, h);
    wl_surface_set_opaque_region(surface_, r);
    wl_region_destroy(r);

    if (eglWindow_ && pw == pxW_ && ph == pxH_) return;
    if (eglWindow_) {                       // resolution changed: start over at the new size
        if (onClose) onClose();
        wl_egl_window_resize(eglWindow_, pw, ph, 0, 0);
    } else if (!startGl(pw, ph)) {
        logf("OpenGL setup failed (0x%x)", eglGetError());
        _exit(1);
    }
    pxW_ = pw;
    pxH_ = ph;
    if (onOpen) onOpen(pw, ph);
    if (!frame_) schedule(0);
}

bool Window::startGl(int w, int h) {
    if (egl_ == EGL_NO_DISPLAY) {
        egl_ = eglGetPlatformDisplay(EGL_PLATFORM_WAYLAND_KHR, display_, nullptr);
        if (egl_ == EGL_NO_DISPLAY || !eglInitialize(egl_, nullptr, nullptr) || !eglBindAPI(EGL_OPENGL_API)) return false;
        const EGLint attrs[] = {EGL_SURFACE_TYPE, EGL_WINDOW_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT,
                                EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_NONE};
        EGLint n = 0;
        if (!eglChooseConfig(egl_, attrs, &eglConfig_, 1, &n) || n < 1) return false;
    }
    const EGLint ctx[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 3,
                          EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
    context_ = eglCreateContext(egl_, eglConfig_, EGL_NO_CONTEXT, ctx);
    eglWindow_ = wl_egl_window_create(surface_, w, h);
    eglSurface_ = eglCreatePlatformWindowSurface(egl_, eglConfig_, eglWindow_, nullptr);
    if (context_ == EGL_NO_CONTEXT || eglSurface_ == EGL_NO_SURFACE) return false;
    if (!eglMakeCurrent(egl_, eglSurface_, eglSurface_, context_)) return false;
    eglSwapInterval(egl_, 0);               // paced by frame callbacks, never block in swap
    return true;
}

void Window::closed() {
    logf("closed by the compositor");
    close();
    // The output may stay (e.g. mode change); look again once things settle.
    g_timeout_add(500, [](gpointer p) -> gboolean { win(p)->choose(); return G_SOURCE_REMOVE; }, this);
}

void Window::close() {
    if (timer_) g_source_remove(timer_);
    if (stallTimer_) g_source_remove(stallTimer_);
    timer_ = stallTimer_ = 0;
    if (frame_) wl_callback_destroy(frame_);
    frame_ = nullptr;
    if (eglWindow_) {
        if (onClose) onClose();
        eglMakeCurrent(egl_, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (eglSurface_ != EGL_NO_SURFACE) eglDestroySurface(egl_, eglSurface_);
        if (context_ != EGL_NO_CONTEXT) eglDestroyContext(egl_, context_);
        wl_egl_window_destroy(eglWindow_);
        eglWindow_ = nullptr;
        eglSurface_ = EGL_NO_SURFACE;
        context_ = EGL_NO_CONTEXT;
    }
    if (viewport_) wp_viewport_destroy(viewport_);
    if (layer_) zwlr_layer_surface_v1_destroy(layer_);
    if (surface_) wl_surface_destroy(surface_);
    viewport_ = nullptr;
    layer_ = nullptr;
    surface_ = nullptr;
    on_ = nullptr;
    pxW_ = pxH_ = 0;
    stalled_ = false;
}

// ---------------------------------------------------------------- drawing -----
// One frame callback is always outstanding after a frame. The compositor only answers it
// while the surface is on screen, so a sleeping monitor stops the drawing by itself.
void Window::schedule(double seconds) {
    if (timer_ || !eglWindow_ || paused_) return;
    timer_ = g_timeout_add_full(G_PRIORITY_DEFAULT, std::max(0, int(seconds * 1000)), [](gpointer p) -> gboolean {
        win(p)->timer_ = 0;
        win(p)->draw();
        return G_SOURCE_REMOVE;
    }, this, nullptr);
}

void Window::draw() {
    if (!eglWindow_ || paused_ || frame_) return;
    lastDraw_ = monotonic();
    if (onDraw && !onDraw()) return schedule(0.5);
    frame_ = wl_surface_frame(surface_);
    wl_callback_add_listener(frame_, &frameListener, this);
    eglSwapBuffers(egl_, eglSurface_);
    if (stallTimer_) g_source_remove(stallTimer_);
    stallTimer_ = g_timeout_add(2000, [](gpointer p) -> gboolean {
        auto *w = win(p);
        w->stallTimer_ = 0;
        w->stalled_ = true;
        logf("screen not showing; paused");
        if (w->onVisible) w->onVisible(false);
        return G_SOURCE_REMOVE;
    }, this);
}

void Window::frameDone() {
    wl_callback_destroy(frame_);
    frame_ = nullptr;
    if (stallTimer_) g_source_remove(stallTimer_);
    stallTimer_ = 0;
    if (stalled_) {
        stalled_ = false;
        logf("screen showing again");
        if (onVisible) onVisible(true);
    }
    // Leave a few ms so the frame is ready for the refresh it is meant for.
    schedule(lastDraw_ + 1 / fps_ - 0.004 - monotonic());
}

void Window::setPaused(bool p) {
    if (p == paused_) return;
    paused_ = p;
    if (p && timer_) {
        g_source_remove(timer_);
        timer_ = 0;
    }
    if (!p && !frame_) schedule(0);
}
