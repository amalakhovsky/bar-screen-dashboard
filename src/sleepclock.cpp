#include "sleepclock.h"

#include <glib.h>
#include <glib/gstdio.h>

#include <algorithm>
#include <fstream>
#include <sstream>

#include "config.h"
#include "dpms.h"
#include "ext-idle-notify-v1.h"
#include "fake-input.h"
#include "kde-output-device-v2.h"
#include "kde-output-management-v2.h"

static std::string statePath() { return std::string(g_get_user_state_dir()) + "/bar-screen-dashboard/sleeping-monitors"; }

template <class... A> static void ignore(void *, A...) {}
static SleepClock *self(void *p) { return static_cast<SleepClock *>(p); }
static SleepClock::Screen *screen(void *p) { return static_cast<SleepClock::Screen *>(p); }
static SleepClock::Power *power(void *p) { return static_cast<SleepClock::Power *>(p); }

static const wl_registry_listener registryListener = {
    [](void *p, wl_registry *r, uint32_t n, const char *i, uint32_t v) { self(p)->addGlobal(r, n, i, v); },
    [](void *p, wl_registry *, uint32_t n) { self(p)->removeGlobal(n); }};

static const wl_output_listener outputListener = {
    .geometry = [](void *p, wl_output *, int, int, int, int, int, const char *, const char *, int t) { power(p)->transform = t; },
    .mode = [](void *p, wl_output *, uint32_t flags, int w, int h, int) {
        if (flags & WL_OUTPUT_MODE_CURRENT) { power(p)->w = w; power(p)->h = h; } },
    .done = ignore, .scale = [](void *p, wl_output *, int n) { power(p)->scale = std::max(n, 1); },
    .name = [](void *p, wl_output *, const char *n) { power(p)->name = n; }, .description = ignore};

static const org_kde_kwin_dpms_listener dpmsListener = {
    .supported = ignore,
    .mode = [](void *p, org_kde_kwin_dpms *, uint32_t m) { power(p)->off = m != ORG_KDE_KWIN_DPMS_MODE_ON; },
    .done = [](void *p, org_kde_kwin_dpms *) { power(p)->owner->powerChanged(); }};

static constexpr int64_t kGuardWake = 10, kGuardUnlock = 5;      // seconds
static constexpr int kMaxFixes = 5;
static constexpr uint32_t kDeviceVersion = 18;     // has `priority`; nothing newer is handled below
static const kde_output_device_v2_listener deviceListener = {
    .geometry = [](void *p, kde_output_device_v2 *, int x, int y, int, int, int, const char *, const char *, int) {
        screen(p)->x = x; screen(p)->y = y; },
    .current_mode = ignore, .mode = ignore,
    .done = [](void *p, kde_output_device_v2 *) { screen(p)->ready = true; screen(p)->owner->screenChanged(); },
    .scale = ignore, .edid = ignore,
    .enabled = [](void *p, kde_output_device_v2 *, int on) { screen(p)->on = on; },
    .uuid = [](void *p, kde_output_device_v2 *, const char *u) { screen(p)->uuid = u; },
    .serial_number = ignore, .eisa_id = ignore, .capabilities = ignore, .overscan = ignore, .vrr_policy = ignore, .rgb_range = ignore,
    .name = [](void *p, kde_output_device_v2 *, const char *n) { screen(p)->name = n; },
    .high_dynamic_range = ignore, .sdr_brightness = ignore, .wide_color_gamut = ignore, .auto_rotate_policy = ignore,
    .icc_profile_path = ignore, .brightness_metadata = ignore, .brightness_overrides = ignore, .sdr_gamut_wideness = ignore,
    .color_profile_source = ignore, .brightness = ignore, .color_power_tradeoff = ignore, .dimming = ignore,
    .replication_source = ignore, .ddc_ci_allowed = ignore, .max_bits_per_color = ignore, .max_bits_per_color_range = ignore,
    .automatic_max_bits_per_color_limit = ignore, .edr_policy = ignore, .sharpness = ignore,
    .priority = [](void *p, kde_output_device_v2 *, uint32_t n) { screen(p)->priority = n; }};

static const kde_output_configuration_v2_listener configListener = {
    .applied = [](void *p, kde_output_configuration_v2 *) { self(p)->applied(true); },
    .failed = [](void *p, kde_output_configuration_v2 *) { self(p)->applied(false); },
    .failure_reason = [](void *, kde_output_configuration_v2 *, const char *why) { logf("sleep clock: %s", why); }};

static const ext_idle_notification_v1_listener idleListener = {
    .idled = ignore,
    .resumed = [](void *p, ext_idle_notification_v1 *) { self(p)->activity(); }};

// ------------------------------------------------------------------ setup -----
SleepClock::SleepClock(wl_display *d) : display_(d) {
    registry_ = wl_display_get_registry(d);
    wl_registry_add_listener(registry_, &registryListener, this);
    wl_display_roundtrip(d);       // globals
    wl_display_roundtrip(d);       // what they say about themselves
    load();
    if (!saved_.empty()) {
        logf("turning monitors back on after an unfinished sleep");
        later(100);
    }
}

SleepClock::~SleepClock() {
    if (timer_) g_source_remove(timer_);
    if (nudgeTimer_) g_source_remove(nudgeTimer_);
    watchActivity(false);
    if (input_) wl_proxy_destroy(reinterpret_cast<wl_proxy *>(input_));
    if (config_) kde_output_configuration_v2_destroy(config_);
    while (!screens_.empty()) removeGlobal(screens_.back()->id);
    while (!powers_.empty()) removeGlobal(powers_.back()->id);
    if (registry_) wl_registry_destroy(registry_);
}

bool SleepClock::supported() const { return dpms_ && management_ && idle_ && seat_ && !screens_.empty(); }

void SleepClock::addGlobal(wl_registry *r, uint32_t id, const char *iface, uint32_t ver) {
    const std::string i = iface;
    auto bind = [&](const wl_interface *w, uint32_t max) { return wl_registry_bind(r, id, w, std::min(ver, max)); };
    if (i == org_kde_kwin_dpms_manager_interface.name) {
        dpms_ = static_cast<org_kde_kwin_dpms_manager *>(bind(&org_kde_kwin_dpms_manager_interface, 1));
    } else if (i == kde_output_management_v2_interface.name) {
        management_ = static_cast<kde_output_management_v2 *>(bind(&kde_output_management_v2_interface, 12));
    } else if (i == ext_idle_notifier_v1_interface.name) {
        idle_ = static_cast<ext_idle_notifier_v1 *>(bind(&ext_idle_notifier_v1_interface, 2));
    } else if (i == org_kde_kwin_fake_input_interface.name) {
        input_ = static_cast<org_kde_kwin_fake_input *>(bind(&org_kde_kwin_fake_input_interface, 3));
        org_kde_kwin_fake_input_authenticate(input_, "bar-screen-dashboard", "move the pointer back to the main screen");
    } else if (i == wl_seat_interface.name && !seat_) {
        seat_ = static_cast<wl_seat *>(bind(&wl_seat_interface, 1));
    } else if (i == kde_output_device_v2_interface.name) {
        auto *s = new Screen{this, id, static_cast<kde_output_device_v2 *>(bind(&kde_output_device_v2_interface, kDeviceVersion))};
        screens_.emplace_back(s);
        kde_output_device_v2_add_listener(s->dev, &deviceListener, s);
    } else if (i == wl_output_interface.name) {
        auto *o = new Power{this, id, static_cast<wl_output *>(bind(&wl_output_interface, 4)), nullptr};
        powers_.emplace_back(o);
        wl_output_add_listener(o->out, &outputListener, o);
    }
    if (dpms_)
        for (auto &o : powers_)
            if (!o->dpms) {
                o->dpms = org_kde_kwin_dpms_manager_get(dpms_, o->out);
                org_kde_kwin_dpms_add_listener(o->dpms, &dpmsListener, o.get());
            }
}

void SleepClock::removeGlobal(uint32_t id) {
    if (auto i = std::find_if(screens_.begin(), screens_.end(), [&](auto &s) { return s->id == id; }); i != screens_.end()) {
        kde_output_device_v2_destroy((*i)->dev);
        screens_.erase(i);
    }
    if (auto i = std::find_if(powers_.begin(), powers_.end(), [&](auto &o) { return o->id == id; }); i != powers_.end()) {
        if ((*i)->dpms) org_kde_kwin_dpms_release((*i)->dpms);
        wl_output_destroy((*i)->out);
        powers_.erase(i);
    }
}

// ----------------------------------------------------- what to restore -----
bool SleepClock::pending() { return g_file_test(statePath().c_str(), G_FILE_TEST_EXISTS); }

void SleepClock::save() {
    if (saved_.empty()) {
        g_unlink(statePath().c_str());
        return;
    }
    std::ostringstream o;
    for (auto &s : saved_) o << s.uuid << ' ' << s.name << ' ' << s.x << ' ' << s.y << ' ' << s.priority << ' ' << s.wasOn << '\n';
    char *dir = g_path_get_dirname(statePath().c_str());
    g_mkdir_with_parents(dir, 0700);
    g_free(dir);
    GError *err = nullptr;
    if (!g_file_set_contents_full(statePath().c_str(), o.str().c_str(), -1,
                                  GFileSetContentsFlags(G_FILE_SET_CONTENTS_CONSISTENT | G_FILE_SET_CONTENTS_DURABLE), 0600, &err)) {
        logf("sleep clock: %s", err->message);
        g_error_free(err);
        saved_.clear();            // can't promise to restore it, so don't start
    }
}

void SleepClock::load() {
    std::ifstream f(statePath());
    for (std::string line; std::getline(f, line);) {
        std::istringstream i(line);
        Saved s;
        if (i >> s.uuid >> s.name >> s.x >> s.y >> s.priority >> s.wasOn) saved_.push_back(s);
    }
}

// ------------------------------------------------------------ falling asleep -----
void SleepClock::later(int ms) {
    if (timer_) g_source_remove(timer_);
    timer_ = g_timeout_add(ms, [](gpointer p) -> gboolean {
        self(p)->timer_ = 0;
        self(p)->check();
        return G_SOURCE_REMOVE;
    }, this);
}

void SleepClock::powerChanged() { if (enabled_) later(400); }        // let all screens finish going dark
void SleepClock::screenChanged() { if (state_ == Awake && (!saved_.empty() || !guarded_.empty())) later(!saved_.empty() ? 400 : 100); }
void SleepClock::barChanged() {
    if (state_ == Night) wake();
    else if (state_ == Awake && !saved_.empty()) later(400);
}

void SleepClock::check() {
    if (config_) return;                                     // waiting for an answer
    if (state_ == Awake && !saved_.empty()) {                // something is left to restore
        if (monitorLeftOff() && restore(saved_)) {
            state_ = Waking;
            return;
        }
    }
    if (state_ == Awake && saved_.empty() && !guarded_.empty()) guard();
    if (config_) return;
    const bool dark = !powers_.empty() && std::all_of(powers_.begin(), powers_.end(), [](auto &o) { return o->off; });
    if (!enabled_ || !dark) return;
    if (state_ == Night) lightBar();                         // put to sleep once more: the bar stays on
    else if (state_ == Awake) sleepOthers();
}

void SleepClock::apply(const std::function<void(kde_output_configuration_v2 *)> &fill) {
    config_ = kde_output_management_v2_create_configuration(management_);
    kde_output_configuration_v2_add_listener(config_, &configListener, this);
    fill(config_);
    kde_output_configuration_v2_apply(config_);
}

void SleepClock::sleepOthers() {
    const std::string bar = barName ? barName() : "";
    if (bar.empty() || !supported()) return;
    saved_.clear();
    bool others = false, barOn = false;
    for (auto &s : screens_) {
        if (!s->on || s->uuid.empty() || s->name.empty()) continue;
        (s->name == bar ? barOn : others) = true;
        Saved v{s->uuid, s->name, s->x, s->y, s->priority, s->name != bar};
        for (auto &o : powers_)
            if (o->name == s->name) {
                v.w = (o->transform & 1 ? o->h : o->w) / o->scale;
                v.h = (o->transform & 1 ? o->w : o->h) / o->scale;
            }
        saved_.push_back(v);
    }
    if (!others || !barOn) return saved_.clear();
    guarded_.clear();
    // The bar screen is never the main one, whatever something made of it since the last time.
    std::stable_sort(saved_.begin(), saved_.end(), [](auto &a, auto &b) {
        return a.wasOn != b.wasOn ? a.wasOn : a.priority < b.priority; });
    for (size_t i = 0; i < saved_.size(); i++) saved_[i].priority = i + 1;
    save();
    if (saved_.empty()) return;
    state_ = Falling;
    apply([&](auto *c) {
        for (auto &s : screens_)
            if (s->on && s->name != bar) kde_output_configuration_v2_enable(c, s->dev, 0);
    });
}

void SleepClock::lightBar() {
    const std::string bar = barName ? barName() : "";
    for (auto &o : powers_)
        if (o->name == bar && o->dpms) org_kde_kwin_dpms_set(o->dpms, ORG_KDE_KWIN_DPMS_MODE_ON);
}

void SleepClock::watchActivity(bool on) {
    if (notification_) ext_idle_notification_v1_destroy(notification_);
    notification_ = nullptr;
    if (!on) return;
    // "input" idleness where there is one: a playing video must not count as somebody being here
    notification_ = ext_idle_notifier_v1_get_version(idle_) >= 2 ? ext_idle_notifier_v1_get_input_idle_notification(idle_, 200, seat_)
                                                                 : ext_idle_notifier_v1_get_idle_notification(idle_, 200, seat_);
    ext_idle_notification_v1_add_listener(notification_, &idleListener, this);
}

// ----------------------------------------------------------------- waking -----
void SleepClock::activity() { if (state_ == Night) wake(); }

void SleepClock::wake() {
    watchActivity(false);
    tries_ = 0;
    state_ = Waking;
    if (!restore(saved_)) {              // no monitor to turn on right now; screenChanged() looks again
        state_ = Awake;
        if (onNight) onNight(false);
    }
}

bool SleepClock::monitorLeftOff() const {
    return std::any_of(saved_.begin(), saved_.end(), [&](auto &v) {
        return v.wasOn && std::any_of(screens_.begin(), screens_.end(), [&](auto &s) { return s->ready && s->uuid == v.uuid && !s->on; }); });
}

bool SleepClock::restore(const std::vector<Saved> &to) {
    if (!management_ || config_) return false;
    std::vector<std::pair<Screen *, const Saved *>> todo;
    for (auto &v : to)
        for (auto &s : screens_)
            if (s->uuid == v.uuid) todo.push_back({s.get(), &v});
    if (std::none_of(todo.begin(), todo.end(), [](auto &t) { return t.second->wasOn; })) return false;
    apply([&](auto *c) {
        for (auto &[s, v] : todo) {
            const uint32_t version = kde_output_configuration_v2_get_version(c);
            if (v->wasOn) kde_output_configuration_v2_enable(c, s->dev, 1);
            // It was dimmed before it went to sleep, and the power manager forgets disabled screens.
            if (v->wasOn && version >= KDE_OUTPUT_CONFIGURATION_V2_SET_DIMMING_SINCE_VERSION) kde_output_configuration_v2_set_dimming(c, s->dev, 10000);
            kde_output_configuration_v2_position(c, s->dev, v->x, v->y);
            if (v->priority && version >= KDE_OUTPUT_CONFIGURATION_V2_SET_PRIORITY_SINCE_VERSION) kde_output_configuration_v2_set_priority(c, s->dev, v->priority);
        }
    });
    return true;
}

void SleepClock::applied(bool ok) {
    kde_output_configuration_v2_destroy(config_);
    config_ = nullptr;
    if (state_ == Falling) {
        if (!ok) {
            logf("sleep clock: could not turn the other monitors off separately");
            saved_.clear();
            save();
            state_ = Awake;
            return;
        }
        logf("monitors asleep; keeping the bar screen on");
        state_ = Night;
        if (onNight) onNight(true);
        lightBar();
        watchActivity(true);
    } else if (state_ == Waking) {
        if (!ok && ++tries_ < 10) {
            state_ = Awake;        // check() sees there is something to restore
            return later(1000);
        }
        // KWin remembers settings per set of connected monitors. Only forget what to restore
        // once it was restored for the whole set, or a monitor could come back disabled.
        const bool all = std::all_of(saved_.begin(), saved_.end(), [&](auto &v) {
            return std::any_of(screens_.begin(), screens_.end(), [&](auto &s) { return s->uuid == v.uuid; }); });
        if (ok && all) {
            guarded_ = std::move(saved_);
            saved_.clear();
            save();
            startGuard();
            pointerToMain();
        }
        logf(ok ? "monitors awake" : "sleep clock: could not turn the monitors on; try: kscreen-doctor output.NAME.enable");
        state_ = Awake;
        if (onNight) onNight(false);
    } else if (ok && monitorWasOff_) {                       // guard() turned it on once more
        monitorWasOff_ = false;
        pointerToMain();
    }
}

// ------------------------------------------------------ after waking up -----
void SleepClock::startGuard() {
    fixes_ = 0;
    guardUntil_ = g_get_monotonic_time() + kGuardWake * G_USEC_PER_SEC;
}

void SleepClock::lockChanged(bool locked) {
    locked_ = locked;
    if (locked || guarded_.empty()) return;
    guardUntil_ = std::max(guardUntil_, g_get_monotonic_time() + kGuardUnlock * G_USEC_PER_SEC);
    if (state_ == Awake) later(100);
}

// Only until shortly after waking up and unlocking: later on, a change is the user's own.
void SleepClock::guard() {
    if (!locked_ && g_get_monotonic_time() > guardUntil_) return guarded_.clear();
    if (fixes_ >= kMaxFixes) {
        logf("sleep clock: something keeps changing the screen layout; leaving it");
        return guarded_.clear();
    }
    uint32_t last = 0;
    bool wrong = false;
    monitorWasOff_ = false;
    for (auto &v : guarded_) {                               // in order of priority
        auto s = std::find_if(screens_.begin(), screens_.end(), [&](auto &s) { return s->uuid == v.uuid; });
        if (s == screens_.end() || !(*s)->ready) return;     // unplugged, or not back yet
        if (!(*s)->on) monitorWasOff_ = true;
        if (!(*s)->on || (*s)->priority <= last || (*s)->x != v.x || (*s)->y != v.y) wrong = true;
        last = (*s)->priority;
    }
    if (!wrong) return;
    fixes_++;
    logf("the screen layout changed while waking up; putting it back");
    restore(guarded_);
}

// KWin moved the pointer to the bar screen when that was the only one.
void SleepClock::pointerToMain() {
    if (!input_ || guarded_.empty() || guarded_.front().w <= 0) return;
    const Saved &main = guarded_.front();
    org_kde_kwin_fake_input_pointer_motion_absolute(input_, wl_fixed_from_int(main.x + main.w / 2), wl_fixed_from_int(main.y + main.h / 2));
    // The lock screen opens its window there a little later, and shows the password field once
    // the pointer moves over it.
    nudges_ = locked_ ? 8 : 0;
    if (nudges_ && !nudgeTimer_)
        nudgeTimer_ = g_timeout_add(250, [](gpointer p) -> gboolean {
            self(p)->nudge();
            return self(p)->nudgeTimer_ ? G_SOURCE_CONTINUE : G_SOURCE_REMOVE;
        }, this);
}

void SleepClock::nudge() {
    if (nudges_-- <= 0 || !locked_ || state_ == Night) {
        nudgeTimer_ = 0;
        return;
    }
    for (int d : {1, -1}) org_kde_kwin_fake_input_pointer_motion(input_, wl_fixed_from_int(d), 0);
}

bool SleepClock::restoreNow() {
    if (saved_.empty()) return true;
    watchActivity(false);
    for (int i = 0; i < 5 && !saved_.empty(); i++) {
        if (config_ && wl_display_roundtrip(display_) < 0) return false;     // an earlier request is under way
        if (saved_.empty()) break;
        if (!config_) {
            state_ = Waking;
            tries_ = 100;                                                    // no timers here
            if (!restore(saved_)) return false;
        }
        if (wl_display_roundtrip(display_) < 0) return false;
        if (!config_ && !saved_.empty()) g_usleep(300000);
    }
    return saved_.empty();
}
