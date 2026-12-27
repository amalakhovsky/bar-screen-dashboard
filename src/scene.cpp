#include "scene.h"

#include <gdk-pixbuf/gdk-pixbuf.h>
#include <langinfo.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <ctime>

static constexpr double kArtX = 48, kArtY = 48, kArt = 384, kTextX = kArtX + kArt + 40, kTextW = 576;
static constexpr double kPausedToIdle = 5 * 60;
static constexpr int kBars = 56;
static constexpr double kBarMinHz = 40, kBarMaxHz = 15000, kBarHeight = 0.5, kBarX = kArtX + kArt + 20;
static constexpr double kEventNow = 15 * 60;           // an event counts as "Now" this long
static constexpr double kBlink = 1.1 * 4;

// ---------------------------------------------------------------- shaders -----
// Positions are in design units (top left origin); colours are premultiplied.
static const char *kVs = R"(#version 330 core
uniform vec4 rect; uniform vec2 screen; out vec2 uv; out vec2 pos;
void main() {
  uv = vec2(gl_VertexID & 1, gl_VertexID >> 1);
  pos = rect.xy + uv * rect.zw;
  gl_Position = vec4(pos / screen * vec2(2, -2) + vec2(-1, 1), 0, 1);
})";
static const char *kTexFs = R"(#version 330 core
in vec2 uv; out vec4 c; uniform sampler2D tex; uniform float alpha, tint;
void main() {
  c = texture(tex, uv);
  float l = max(c.r, max(c.g, c.b));                       // text yes, its dark shadow no
  c.rgb = mix(c.rgb, vec3(0.941, 0.706, 0.353) * l, tint);
  c *= alpha;
})";
static const char *kRectFs = R"(#version 330 core
in vec2 pos; out vec4 c; uniform vec4 rect, color; uniform float radius;
void main() {
  vec2 h = rect.zw * 0.5, q = abs(pos - rect.xy - h) - h + radius;
  float d = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - radius;
  c = color * clamp(0.5 - d / fwidth(pos.x), 0.0, 1.0);
})";
static const char *kVizFs = R"(#version 330 core
in vec2 uv; out vec4 c; uniform sampler2D a, b; uniform float mixv, bright, alpha;
void main() {
  vec2 t = vec2(uv.x, 1.0 - uv.y);
  vec3 v = mix(texture(b, t).rgb, texture(a, t).rgb, mixv) * bright;
  float l = dot(v, vec3(0.213, 0.715, 0.072));
  c = vec4(mix(vec3(l), v, 0.9), 1) * alpha;
})";
static const char *kBarVs = R"(#version 330 core
uniform vec2 screen; uniform float vals[112]; uniform float x0, slot, bw, maxH;
out vec2 pos; flat out vec4 r; flat out int cap;
void main() {
  int i = gl_InstanceID % 56; cap = gl_InstanceID / 56;
  float v = vals[gl_InstanceID] * maxH, x = x0 + float(i) * slot + (slot - bw) * 0.5;
  r = cap == 0 ? vec4(x, screen.y - v, bw, v) : vec4(x, screen.y - v - 9.0, bw, 4);
  if (cap == 0 ? v < 1.0 : vals[gl_InstanceID] < 0.02) r = vec4(0);
  pos = r.xy + vec2(gl_VertexID & 1, gl_VertexID >> 1) * r.zw;
  gl_Position = vec4(pos / screen * vec2(2, -2) + vec2(-1, 1), 0, 1);
})";
static const char *kBarFs = R"(#version 330 core
in vec2 pos; flat in vec4 r; flat in int cap; out vec4 c; uniform vec2 screen; uniform float maxH, alpha;
void main() {
  if (cap == 1) { c = vec4(0.882, 0.922, 1, 1) * 0.9 * alpha; return; }
  float t = (screen.y - pos.y) / maxH;                     // azure at the base, paler on top
  vec4 lo = vec4(0.239, 0.561, 0.878, 0.95), mi = vec4(0.431, 0.667, 0.941, 0.75), hi = vec4(0.745, 0.843, 1, 0.65);
  vec4 k = t < 0.6 ? mix(lo, mi, t / 0.6) : mix(mi, hi, (t - 0.6) / 0.4);
  vec2 q = vec2(abs(pos.x - r.x - r.z * 0.5) - r.z * 0.5 + 4.0, r.y + 4.0 - pos.y);
  float d = length(max(q, 0.0)) - 4.0;
  c = vec4(k.rgb, 1) * k.a * alpha * clamp(0.5 - d / fwidth(pos.x), 0.0, 1.0);
})";
static const char *kIdleFs = R"(#version 330 core
in vec2 uv; out vec4 c; uniform float t;                   // slow drifting bands in the wallpaper's blues
float hash(vec2 p) { return fract(sin(dot(p, vec2(12.9898, 78.233))) * 43758.5453); }
vec3 band(vec3 col, float amp, float y, float sp, float f, float a) {
  float e = y + sin(uv.x * 3.14159 * f + t * sp * 6.0) * amp / 240.0
              + sin(uv.x * 3.14159 * f * 2.3 - t * sp * 4.0) * amp * 0.4 / 240.0;
  float g = uv.y < y ? uv.y / y : (1.0 - uv.y) / (1.0 - y);
  return col * g * a * smoothstep(-0.004, 0.004, uv.y - e);
}
void main() {
  vec3 v = vec3(10, 12, 22) / 255.0;
  v += band(vec3(0.15, 0.442, 0.85), 38.0, 0.55, 0.05, 1.6, 0.16);
  v += band(vec3(0.15, 0.29, 0.85), 46.0, 0.45, 0.035, 1.1, 0.14);
  v += band(vec3(0.15, 0.617, 0.85), 30.0, 0.65, 0.06, 2.2, 0.10);
  c = vec4(v + (hash(gl_FragCoord.xy) - 0.5) / 255.0, 1);
})";
static const char *kShadeFs = R"(#version 330 core
in vec2 uv; out vec4 c;                                    // darkens the left side so the text reads
void main() {
  float x = uv.x, a = x < 0.34 ? mix(0.94, 0.82, x / 0.34) : x < 0.58 ? mix(0.82, 0.35, (x - 0.34) / 0.24)
                                 : x < 0.75 ? mix(0.35, 0.0, (x - 0.58) / 0.17) : 0.0;
  a *= uv.y < 0.72 ? 1.0 : mix(1.0, 0.5, (uv.y - 0.72) / 0.28);   // lighter at the bottom: bass bars stay visible
  c = vec4(vec3(8, 10, 20) / 255.0 * a, a);
})";

// ------------------------------------------------------------------ setup -----
Scene::Scene(const Config &cfg, Audio &audio, Media &media, Weather &weather, Events &events)
    : cfg_(cfg), audio_(audio), media_(media), weather_(weather), events_(events) {
    const std::string f = nl_langinfo(T_FMT);
    clock24_ = cfg.clock == "24" || (cfg.clock != "12" && f.find("%I") == f.npos && f.find("%r") == f.npos && f.find("%l") == f.npos && f.find("%p") == f.npos);
    bar_.assign(kBars, 0);
    peak_.assign(kBars, 0);
    hold_.assign(kBars, 0);
    const double hz = double(Audio::kRate) / Audio::kFft;
    for (int i = 0; i < kBars; i++) {
        const double lo = kBarMinHz * std::pow(kBarMaxHz / kBarMinHz, double(i) / kBars);
        const double hi = kBarMinHz * std::pow(kBarMaxHz / kBarMinHz, double(i + 1) / kBars);
        const int a = int(lo / hz);
        bins_.push_back({a, std::max(a, int(std::ceil(hi / hz)) - 1)});
    }
}
Scene::~Scene() { if (art_) cairo_surface_destroy(art_); }

void Scene::open(int w, int h) {
    pxW_ = w;
    pxH_ = h;
    scale_ = h / H;
    W_ = w / scale_;
    glGenVertexArrays(1, &vao_);
    texProg_ = makeProgram(kVs, kTexFs);
    rectProg_ = makeProgram(kVs, kRectFs);
    vizProg_ = makeProgram(kVs, kVizFs);
    barProg_ = makeProgram(kBarVs, kBarFs);
    idleProg_ = makeProgram(kVs, kIdleFs);
    shadeProg_ = makeProgram(kVs, kShadeFs);
    start_ = last_ = monotonic();
    open_ = true;
}

void Scene::close() {
    if (!open_) return;
    viz_.reset();
    for (auto *l : {&info_, &times_, &clock_, &idleClock_, &evSmall_, &evIdle_, &debug_}) l->destroy();
    for (GLuint p : {texProg_, rectProg_, vizProg_, barProg_, idleProg_, shadeProg_}) glDeleteProgram(p);
    glDeleteVertexArrays(1, &vao_);
    open_ = false;
}

bool Scene::save(const std::string &png) { savePath_ = png; return open_; }

// ------------------------------------------------------------------ state -----
void Scene::trackChanged() { updateState(monotonic()); }

void Scene::updateState(double now) {
    Track t = media_.track();
    if (cfg_.has("demo")) {
        t = Track{Track::Playing, "spotify", "Track Title", "Artist Name", "", "demo", 245000000, 92000000, 1, start_};
    } else if (cfg_.opt("force") == "playing" && !t.title.empty()) {
        t.status = Track::Playing;
    }
    const bool has = !t.title.empty();
    playing_ = has && t.status == Track::Playing;
    if (playing_ || !has) pausedSince_ = 0;
    else if (!pausedSince_) pausedSince_ = now;
    nothing_ = !has || t.status == Track::Stopped || (pausedSince_ && now - pausedSince_ > kPausedToIdle);
    if (playing_) lastPlaying_ = now;
    vizFade_.on = playing_;
    infoFade_.on = smallFade_.on = !nothing_;
    idleFade_.on = nothing_;
    if (nothing_) return;                              // keep the old text while it fades out
    track_ = t;
    if (t.art == artUrl_) return;
    artUrl_ = t.art;
    auto set = [this, url = t.art](cairo_surface_t *s) {
        if (url != artUrl_) {                          // the track changed again meanwhile
            if (s) cairo_surface_destroy(s);
            return;
        }
        if (art_) cairo_surface_destroy(art_);
        art_ = s;
        artSerial_++;
    };
    if (t.art == "demo") {
        Canvas c(100, 100, 7.68);
        auto *g = cairo_pattern_create_linear(0, 0, 100, 100);
        cairo_pattern_add_color_stop_rgb(g, 0, 0.106, 0.165, 0.42);
        cairo_pattern_add_color_stop_rgb(g, 1, 0.478, 0.247, 0.627);
        cairo_set_source(c.cr(), g);
        cairo_paint(c.cr());
        cairo_pattern_destroy(g);
        cairo_set_source_rgba(c.cr(), 0.949, 0.651, 0.353, 0.85);
        cairo_arc(c.cr(), 62, 40, 22, 0, 2 * M_PI);
        cairo_fill(c.cr());
        cairo_set_source_rgba(c.cr(), 0.051, 0.071, 0.212, 0.9);
        cairo_move_to(c.cr(), 0, 72);
        cairo_curve_to(c.cr(), 20, 60, 35, 62, 50, 70);
        cairo_curve_to(c.cr(), 65, 78, 85, 74, 100, 66);
        cairo_line_to(c.cr(), 100, 100);
        cairo_line_to(c.cr(), 0, 100);
        cairo_fill(c.cr());
        set(cairo_surface_reference(c.surface()));
    } else if (t.art.empty()) {
        set(nullptr);
    } else {
        loadArt(t.art, int(kArt * std::max(1.0, scale_)), set);
    }
}

// ------------------------------------------------------------------- text -----
std::string Scene::clockText(time_t t) const {
    tm l;
    char b[32];
    localtime_r(&t, &l);
    strftime(b, sizeof b, clock24_ ? "%H:%M" : "%-I:%M %p", &l);
    return b;
}

static std::string duration(int64_t us) {
    const int64_t s = std::max<int64_t>(0, us) / 1000000;
    char b[32];
    if (s >= 3600) snprintf(b, sizeof b, "%d:%02d:%02d", int(s / 3600), int(s / 60 % 60), int(s % 60));
    else snprintf(b, sizeof b, "%d:%02d", int(s / 60), int(s % 60));
    return b;
}

static std::string playerLabel(const std::string &p) {
    auto starts = [&](const char *s) { return p.rfind(s, 0) == 0; };
    if (starts("plasma-browser-integration") || starts("chromium") || starts("chrome")) return "Browser";
    if (starts("firefox")) return "Firefox";
    if (starts("spotify")) return "Spotify";
    std::string s = p.substr(0, p.find('.'));
    std::replace(s.begin(), s.end(), '_', ' ');
    return s;
}

void Scene::paintInfo() {
    const std::string key = std::to_string(track_.status) + "\n" + track_.player + "\n" + track_.title + "\n" + track_.artist + "\n" +
                            track_.album + "\n" + std::to_string(artSerial_);
    if (key == info_.key) return;
    const double w = kTextX + kTextW + 10;
    Canvas c(w, H, scale_);
    auto *cr = c.cr();
    // cover art: rounded, with a soft shadow; a blurred copy fills the sides if it isn't square
    c.roundRect(kArtX, kArtY, kArt, kArt, 14);
    cairo_set_source_rgb(cr, 0, 0, 0);
    cairo_fill(cr);
    c.shadow(10, 20, 0.55);
    cairo_save(cr);
    c.roundRect(kArtX, kArtY, kArt, kArt, 14);
    cairo_set_source_rgb(cr, 21 / 255., 26 / 255., 44 / 255.);
    cairo_fill_preserve(cr);
    cairo_clip(cr);
    if (art_) {
        const double iw = cairo_image_surface_get_width(art_), ih = cairo_image_surface_get_height(art_);
        auto place = [&](cairo_surface_t *s, double sw, double sh, double k) {
            cairo_save(cr);
            cairo_translate(cr, kArtX + (kArt - sw * k) / 2, kArtY + (kArt - sh * k) / 2);
            cairo_scale(cr, k, k);
            cairo_set_source_surface(cr, s, 0, 0);
            cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
            cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
            cairo_rectangle(cr, 0, 0, sw, sh);
            cairo_fill(cr);
            cairo_restore(cr);
        };
        if (std::abs(iw - ih) > 2) {
            const double k = 12 / std::min(iw, ih);
            const int tw = std::max(1, int(iw * k)), th = std::max(1, int(ih * k));
            auto *tiny = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, tw, th);
            auto *tc = cairo_create(tiny);
            cairo_scale(tc, tw / iw, th / ih);
            cairo_set_source_surface(tc, art_, 0, 0);
            cairo_pattern_set_filter(cairo_get_source(tc), CAIRO_FILTER_BEST);
            cairo_paint(tc);
            cairo_destroy(tc);
            place(tiny, tw, th, std::max(kArt / tw, kArt / th) * 1.1);
            cairo_surface_destroy(tiny);
            cairo_set_source_rgba(cr, 0, 0, 0, 0.45);
            cairo_paint(cr);
        }
        place(art_, iw, ih, std::min(kArt / iw, kArt / ih));
    }
    cairo_restore(cr);

    // player, title, artist, progress: a column centred on the art
    char *up = g_utf8_strup((playerLabel(track_.player) + (track_.status == Track::Playing ? "" : "  ·  paused")).c_str(), -1);
    const std::string player = up;
    g_free(up);
    const Style sp{18, 400, kDim, 18 * 0.08}, st{44, 700}, sa{28, 400, kDim}, sm{18, 400, kDim, 0, true};
    const std::string &who = track_.artist.empty() ? track_.album : track_.artist;
    const double hp = c.measure(player, sp).h, ht = c.paragraph(0, 0, track_.title, st, kTextW, 3, 44 * 1.15, false);
    const double ha = who.empty() ? 0 : c.measure(who, sa).h, hm = c.measure("0", sm).h;
    double y = kArtY + (kArt - (hp + 14 + ht + 14 + ha + 14 + 10 + 6 + 8 + hm)) / 2;
    c.text(kTextX, y, player, sp, kTextW);
    y += hp + 14;
    c.paragraph(kTextX, y, track_.title, st, kTextW, 3, 44 * 1.15, true);
    y += ht + 14;
    if (!who.empty()) c.text(kTextX, y, who, sa, kTextW);
    progressY_ = y + ha + 14 + 10;
    info_.upload(c, 0, 0, w, H);
    info_.key = key;
}

void Scene::updateText(double now) {
    const time_t t = time(nullptr);
    const std::string clock = clockText(t);
    const auto temp = weather_.temperature();
    const std::string deg = temp ? std::to_string(*temp) + "°" : "";

    if (!nothing_) {
        paintInfo();
        const std::string a = duration(track_.positionNow()), b = duration(track_.lengthUs);
        if (times_.key != a + b) {
            Canvas c(kTextW, 26, scale_);
            const Style s{18, 400, kDim, 0, true};
            c.text(0, 0, a, s);
            c.text(kTextW - c.measure(b, s).w, 0, b, s);
            times_.upload(c, kTextX, 0, kTextW, 26);
            times_.key = a + b;
        }
    }
    if (clock_.key != clock + deg) {
        const double w = 360, h = 80;
        Canvas c(w, h, scale_);
        const Style sc{34, 700, {kText.r, kText.g, kText.b, 0.85}, 0, true}, sd{34, 400, {kText.r, kText.g, kText.b, 0.7}, 0, true};
        double x = w - 36;
        if (!deg.empty()) {
            x -= c.measure(deg, sd).w;
            c.text(x, 22, deg, sd);
            x -= 22;
        }
        c.text(x - c.measure(clock, sc).w, 22, clock, sc);
        c.shadow(2, 5, 0.7);
        clock_.upload(c, W_ - w, 0, w, h);
        clock_.key = clock + deg;
    }
    tm l;
    char date[96];
    localtime_r(&t, &l);
    strftime(date, sizeof date, "%A, %-d %B", &l);
    const std::string line = deg.empty() ? date : std::string(date) + "  ·  " + deg;
    const std::string ik = clock + line + (ev_.any ? "e" : "");
    if (idleClock_.key != ik) {
        const double w = 1000;
        Canvas c(w, H, scale_);
        const Style big{150, 200, {kText.r, kText.g, kText.b, 0.85}, 3, true}, small{30, 400, kDim};
        const auto sb = c.measure(clock, big), ss = c.measure(line, small);
        const double evH = ev_.any ? 12 + 27 * 1.362 + 6 : 0;
        double y = (H - (sb.h + ss.h - 6 + evH)) / 2;
        c.text((w - sb.w) / 2, y, clock, big);
        y += sb.h - 6;
        c.text((w - ss.w) / 2, y, line, small);
        idleClock_.upload(c, (W_ - w) / 2, 0, w, H);
        idleClock_.key = ik;
        evIdle_.y = y + ss.h + 12;
    }
    if (cfg_.has("debug")) {
        char b[400];
        snprintf(b, sizeof b, "%s | level %.3f | luma %.2f dim %.2f | %.0f fps | %s", viz_ ? viz_->preset().c_str() : "-", audio_.level(),
                 viz_ ? viz_->luma() : 0, viz_ ? viz_->brightness() : 0, fps_, audio_.sink().c_str());
        Canvas c(1200, 24, scale_);
        const Style s{14, 400, {0.6, 1, 0.73}};
        c.text(1188 - c.measure(b, s).w, 0, b, s);
        c.shadow(1, 1.5, 1);
        debug_.upload(c, W_ - 1200, H - 28, 1200, 24);
    }
}

// Same rules as the panel widget: the next event, or one that started under 15 minutes ago
// ("Now"); four pulses at its last reminder, in step with the panel.
void Scene::updateEvent() {
    const double now = g_get_real_time() / 1e6, mono = monotonic();
    static const std::vector<Event> demo = {{"demo", "Dentist", int64_t(now) + 25 * 60, int64_t(now) + 70 * 60, 0}};
    const auto &list = cfg_.has("demo") ? demo : events_.list();
    const Event *e = nullptr;
    for (auto &x : list) {
        const std::string key = x.id + ":" + std::to_string(x.remindAt);
        if (x.remindAt && now >= x.remindAt && now - x.remindAt < 90 && key != firedKey_) {
            firedKey_ = key;
            focus_ = x;
            blinkStart_ = mono;
        }
        if (!e && now < x.end && now - x.start < kEventNow) e = &x;
    }
    if (mono - blinkStart_ < kBlink) e = &focus_;
    Ev v;
    if (e) {
        v.any = true;
        v.title = e->title;
        v.now = now >= e->start;
        if (v.now) {
            v.when = "Now";
            v.until = "· until " + clockText(e->end);
        } else {
            const int m = int(std::ceil((e->start - now) / 60));
            const time_t a = time_t(now), b = e->start;
            tm ta, tb;
            localtime_r(&a, &ta);
            localtime_r(&b, &tb);
            v.when = (m > 60 && ta.tm_yday != tb.tm_yday ? "Tomorrow " : "") + clockText(b);
            if (m <= 60) v.until = "· in " + std::to_string(m) + " min";
        }
    }
    ev_ = v;
    paintEvent(evSmall_, v.when + "\n" + v.title, false);
    paintEvent(evIdle_, v.when + "\n" + v.title + "\n" + v.until, true);
}

void Scene::paintEvent(Layer &l, const std::string &key, bool idle) {
    if (l.key == key) return;
    l.key = key;
    if (!ev_.any) {
        l.w = 0;
        return;
    }
    const double px = idle ? 27 : 21, maxW = idle ? 900 : 520, pad = 14, gap = 12, icon = px * 0.95;
    Canvas c(maxW, 60, scale_);
    const Style sb{px, 600, ev_.now ? Color{0.624, 0.831, 0.702} : kText, 0, true}, st{px, 400, kDim};
    const auto when = c.measure(ev_.when, sb);
    const double untilW = idle && !ev_.until.empty() ? c.measure(ev_.until, st).w + gap : 0;
    const double room = maxW - 2 * pad - icon - gap - when.w - gap - untilW;
    const double titleW = std::min(room, std::ceil(c.measure(ev_.title, st).w) + 1);
    const double h = when.h + 6;
    double x = pad;
    c.calendarIcon(x, (h - icon) / 2, icon, kDim);
    c.text(x += icon + gap, 3, ev_.when, sb);
    c.text(x += when.w + gap, 3, ev_.title, st, titleW);
    if (untilW) c.text(x += titleW + gap, 3, ev_.until, st);
    const double w = pad + icon + gap + when.w + gap + titleW + untilW + pad;
    if (!idle) c.shadow(2, 5, 0.7);
    const double y = idle ? l.y : 76;
    l.upload(c, idle ? (W_ - w) / 2 : W_ - 22 - w, y, maxW, 60);
    l.w = maxW;
    // remember the visible box for the reminder pulse
    (idle ? evIdleW_ : evSmallW_) = w;
    (idle ? evIdleH_ : evSmallH_) = h;
}

// ---------------------------------------------------------------- drawing -----
void Scene::drawLayer(const Layer &l, double alpha, double tint) {
    if (!l.tex || alpha <= 0 || l.w <= 0) return;
    glUseProgram(texProg_);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, l.tex);
    // whole pixels, so text stays crisp
    const double x = std::round(l.x * scale_) / scale_, y = std::round(l.y * scale_) / scale_;
    glUniform4f(loc(texProg_, "rect"), float(x), float(y), float(std::ceil(l.w * scale_) / scale_), float(std::ceil(l.h * scale_) / scale_));
    glUniform2f(loc(texProg_, "screen"), float(W_), float(H));
    glUniform1f(loc(texProg_, "alpha"), float(alpha));
    glUniform1f(loc(texProg_, "tint"), float(tint));
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

void Scene::drawRect(double x, double y, double w, double h, double r, const Color &c, double alpha) {
    if (w <= 0 || h <= 0) return;
    const double a = c.a * alpha;
    glUseProgram(rectProg_);
    glUniform4f(loc(rectProg_, "rect"), float(x), float(y), float(w), float(h));
    glUniform2f(loc(rectProg_, "screen"), float(W_), float(H));
    glUniform4f(loc(rectProg_, "color"), float(c.r * a), float(c.g * a), float(c.b * a), float(a));
    glUniform1f(loc(rectProg_, "radius"), float(std::min({r, w / 2, h / 2})));
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

// Log-spaced bands, fast rise, smooth fall, small peak caps that drift down.
void Scene::drawBars(double dt, double alpha) {
    if (playing_) {
        const auto &sp = audio_.spectrum();
        for (int i = 0; i < kBars; i++) {
            float m = 0;
            for (int k = bins_[i].first; k <= bins_[i].second; k++) m = std::max(m, sp[k]);
            // Music has less energy up high; tilt so the right side isn't always flat. Squared
            // to keep quiet passages low and peaks punchy.
            const float t = std::min(1.f, m * (0.92f + 0.22f * i / kBars)), v = t * t;
            bar_[i] = v > bar_[i] ? bar_[i] + (v - bar_[i]) * 0.7f : std::max(v, bar_[i] - 1.6f * float(dt));
            if (bar_[i] >= peak_[i]) {
                peak_[i] = bar_[i];
                hold_[i] = 0.35f;
            } else if ((hold_[i] -= float(dt)) < 0) {
                peak_[i] = std::max(bar_[i], peak_[i] - 0.5f * float(dt));
            }
        }
    }
    float vals[2 * kBars];
    std::copy(bar_.begin(), bar_.end(), vals);
    std::copy(peak_.begin(), peak_.end(), vals + kBars);
    const double slot = (W_ - kBarX - 12) / kBars;
    glUseProgram(barProg_);
    glUniform2f(loc(barProg_, "screen"), float(W_), float(H));
    glUniform1fv(loc(barProg_, "vals"), 2 * kBars, vals);
    glUniform1f(loc(barProg_, "x0"), float(kBarX));
    glUniform1f(loc(barProg_, "slot"), float(slot));
    glUniform1f(loc(barProg_, "bw"), float(std::max(2.0, slot * 0.72)));
    glUniform1f(loc(barProg_, "maxH"), float(H * kBarHeight));
    glUniform1f(loc(barProg_, "alpha"), float(0.55 * alpha));
    glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, 2 * kBars);
}

void Scene::draw() {
    const double now = monotonic(), dt = std::clamp(now - last_, 0.0, 0.25);
    last_ = now;
    updateState(now);
    bool moving = false;
    for (auto *f : {&vizFade_, &infoFade_, &smallFade_, &idleFade_}) moving |= f->step(dt);
    if (now - lastText_ >= 0.2) {
        lastText_ = now;
        updateEvent();
        updateText(now);
    }

    // The engine exists only around music: it is the big user of video memory.
    if (playing_ && !viz_) viz_ = std::make_unique<Visualizer>(int(pxW_ * 2 / 3), int(pxH_ * 2 / 3), 30, g_ascii_strtod(cfg_.opt("cycle").c_str(), nullptr));
    else if (viz_ && !playing_ && vizFade_.v <= 0 && now - lastPlaying_ > 60) viz_.reset();
    if (viz_ && playing_) viz_->render(dt);

    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, pxW_, pxH_);
    glBindVertexArray(vao_);
    glEnable(GL_BLEND);
    glBlendEquation(GL_FUNC_ADD);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    auto full = [&](GLuint p) {
        glUseProgram(p);
        glUniform4f(loc(p, "rect"), 0, 0, float(W_), float(H));
        glUniform2f(loc(p, "screen"), float(W_), float(H));
    };

    const double va = viz_ ? vizFade_() : 0;
    if (va < 1) {
        full(idleProg_);
        glUniform1f(loc(idleProg_, "t"), float(now - start_));
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    }
    if (va > 0) {
        full(vizProg_);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, viz_->back());
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, viz_->front());
        glUniform1i(loc(vizProg_, "a"), 0);
        glUniform1i(loc(vizProg_, "b"), 1);
        glUniform1f(loc(vizProg_, "mixv"), float(viz_->mix()));
        glUniform1f(loc(vizProg_, "bright"), float(viz_->brightness()));
        glUniform1f(loc(vizProg_, "alpha"), float(va));
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        if (cfg_.bars()) drawBars(dt, va);
    }
    full(shadeProg_);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

    const double ia = infoFade_();
    if (ia > 0) {
        drawLayer(info_, ia);
        if (track_.lengthUs > 0 && track_.positionUs >= 0) {
            const double k = double(track_.positionNow()) / double(track_.lengthUs);
            drawRect(kTextX, progressY_, kTextW, 6, 3, {1, 1, 1, 0.12}, ia);
            drawRect(kTextX, progressY_, std::max(6.0, kTextW * k), 6, 3, track_.status == Track::Playing ? Color{0.239, 0.561, 0.878} : kDim, ia);
            times_.y = progressY_ + 14;
            drawLayer(times_, ia);
        }
    }
    const double bt = (now - blinkStart_) / 1.1;
    double pulse = 0;
    if (bt < 4) {
        const double f = bt - std::floor(bt), u = f < 0.45 ? f / 0.45 : (1 - f) / 0.55;
        pulse = u * u * (3 - 2 * u);
        moving = true;
    }
    auto event = [&](const Layer &l, double w, double h, double a) {
        if (!ev_.any) return;
        if (pulse > 0) drawRect(l.x, l.y, w, h, 10, {0.941, 0.706, 0.353, 0.24 * pulse}, a);
        drawLayer(l, a, pulse);
    };
    drawLayer(clock_, smallFade_());
    event(evSmall_, evSmallW_, evSmallH_, smallFade_());
    drawLayer(idleClock_, idleFade_());
    event(evIdle_, evIdleW_, evIdleH_, idleFade_());
    if (cfg_.has("debug")) drawLayer(debug_, 1);

    // The idle background drifts so slowly that a few frames a second are plenty.
    fps_ = playing_ || moving ? 30 : 12;

    if (!savePath_.empty()) {
        std::vector<uint8_t> p(size_t(pxW_) * pxH_ * 4), q(size_t(pxW_) * pxH_ * 3);
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glReadPixels(0, 0, pxW_, pxH_, GL_RGBA, GL_UNSIGNED_BYTE, p.data());
        for (int y = 0; y < pxH_; y++)
            for (int x = 0; x < pxW_; x++) memcpy(&q[(size_t(y) * pxW_ + x) * 3], &p[(size_t(pxH_ - 1 - y) * pxW_ + x) * 4], 3);
        GdkPixbuf *pb = gdk_pixbuf_new_from_data(q.data(), GDK_COLORSPACE_RGB, FALSE, 8, pxW_, pxH_, pxW_ * 3, nullptr, nullptr);
        GError *err = nullptr;
        gdk_pixbuf_save(pb, savePath_.c_str(), "png", &err, nullptr);
        logf("screenshot: %s", err ? err->message : savePath_.c_str());
        g_clear_error(&err);
        g_object_unref(pb);
        savePath_.clear();
    }
}
