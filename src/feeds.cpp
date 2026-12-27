#include "feeds.h"

#include <curl/curl.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <glib/gstdio.h>

#include <algorithm>
#include <cmath>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <nlohmann/json.hpp>
#include <regex>
#include <set>

using nlohmann::json;
namespace fs = std::filesystem;

void inBackground(std::function<void()> work, std::function<void()> done) {
    struct Job { std::function<void()> work, done; };
    GTask *t = g_task_new(nullptr, nullptr, [](GObject *, GAsyncResult *r, gpointer) {
        static_cast<Job *>(g_task_get_task_data(G_TASK(r)))->done(); }, nullptr);
    g_task_set_task_data(t, new Job{std::move(work), std::move(done)}, [](gpointer p) { delete static_cast<Job *>(p); });
    g_task_run_in_thread(t, [](GTask *task, gpointer, gpointer d, GCancellable *) {
        static_cast<Job *>(d)->work();
        g_task_return_boolean(task, TRUE);
    });
    g_object_unref(t);
}

static bool httpGet(const std::string &url, std::string &out, size_t limit, std::string *error = nullptr) {
    struct Sink { std::string *out; size_t limit; } sink{&out, limit};
    CURL *c = curl_easy_init();
    if (!c) return false;
    curl_easy_setopt(c, CURLOPT_URL, url.c_str());
    curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR, "https");
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(c, CURLOPT_MAXREDIRS, 4L);
    curl_easy_setopt(c, CURLOPT_FAILONERROR, 1L);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, 15L);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_USERAGENT, "bar-screen-dashboard");
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &sink);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, +[](char *d, size_t s, size_t n, void *p) -> size_t {
        auto *k = static_cast<Sink *>(p);
        if (k->out->size() + s * n > k->limit) return 0;
        k->out->append(d, s * n);
        return s * n;
    });
    const CURLcode rc = curl_easy_perform(c);
    curl_easy_cleanup(c);
    if (rc != CURLE_OK && error) *error = curl_easy_strerror(rc);
    return rc == CURLE_OK;
}

// ---------------------------------------------------------------- weather -----
// Location: BAR_LAT/BAR_LON if set, otherwise the one saved by the Weather Glance panel
// widget, so both show the same number. No location = no temperature.
static std::map<std::string, std::string> weatherGlance() {
    std::ifstream f(configHome() + "/plasma-org.kde.plasma.desktop-appletsrc");
    static const std::regex applet(R"(\[Containments\]\[\d+\]\[Applets\]\[(\d+)\])");
    static const std::regex config(R"(\[Containments\]\[\d+\]\[Applets\]\[(\d+)\]\[Configuration\]\[General\])");
    std::set<std::string> ids;
    std::map<std::string, std::map<std::string, std::string>> conf;
    std::string id, cid;
    for (std::string ln; std::getline(f, ln);) {
        if (!ln.empty() && ln[0] == '[') {
            std::smatch m;
            id = std::regex_match(ln, m, applet) ? m[1].str() : "";
            cid = std::regex_match(ln, m, config) ? m[1].str() : "";
            continue;
        }
        const auto eq = ln.find('=');
        if (eq == std::string::npos) continue;
        const std::string k = ln.substr(0, eq), v = ln.substr(eq + 1);
        if (!id.empty() && k == "plugin" && v == "org.kde.plasma.weatherglance") ids.insert(id);
        if (!cid.empty()) conf[cid][k] = v;
    }
    for (auto &i : ids) {
        auto &c = conf[i];
        if (c["ghost"] != "true" && !c["lat"].empty() && !c["lon"].empty()) return c;
    }
    return {};
}

static bool localeFahrenheit() {
    for (const char *k : {"LC_ALL", "LC_MEASUREMENT", "LANG"})
        if (const char *v = g_getenv(k); v && *v) {
            const std::string s = v;
            return s.find("_US") != s.npos || s.find("_LR") != s.npos || s.find("_MM") != s.npos;
        }
    return false;
}

Weather::Weather(const Config &cfg) : cfg_(cfg) { read(); }
Weather::~Weather() {
    temp_.reset();
    writeLockInfo();
}

void Weather::next(int seconds) {
    writeLockInfo();
    g_timeout_add_seconds(seconds, [](gpointer p) -> gboolean { static_cast<Weather *>(p)->read(); return G_SOURCE_REMOVE; }, this);
}

void Weather::read() {
    auto wg = weatherGlance();
    std::string lat = cfg_.lat, lon = cfg_.lon, units = cfg_.units;
    if (lat.empty() || lon.empty()) { lat = wg["lat"]; lon = wg["lon"]; }
    const double la = g_ascii_strtod(lat.c_str(), nullptr), lo = g_ascii_strtod(lon.c_str(), nullptr);
    if (lat.empty() || lon.empty() || (la == 0 && lo == 0)) {
        temp_.reset();
        return next(120);
    }
    if (units == "auto" && !wg["tempUnit"].empty()) units = wg["tempUnit"];
    const bool f = units == "fahrenheit" || (units != "celsius" && localeFahrenheit());
    char a[G_ASCII_DTOSTR_BUF_SIZE], b[G_ASCII_DTOSTR_BUF_SIZE];
    const std::string url = std::string("https://api.open-meteo.com/v1/forecast?latitude=") + g_ascii_formatd(a, sizeof a, "%.3f", la) +
        "&longitude=" + g_ascii_formatd(b, sizeof b, "%.3f", lo) + "&current=temperature_2m&timezone=auto" +
        (f ? "&temperature_unit=fahrenheit" : "");
    struct Res { std::optional<double> t; std::string err; };
    auto res = std::make_shared<Res>();
    inBackground([url, res] {
        std::string body;
        if (!httpGet(url, body, 1 << 20, &res->err)) return;
        try { res->t = json::parse(body).at("current").at("temperature_2m").get<double>(); }
        catch (const std::exception &e) { res->err = e.what(); }
    }, [this, res] {
        if (res->t) {
            temp_ = res->t;
            at_ = monotonic();
        } else {
            logf("weather: %s", res->err.c_str());
        }
        next(res->t ? 15 * 60 : 120);
    });
}

std::optional<int> Weather::temperature() const {
    if (!temp_ || monotonic() - at_ > 90 * 60) return {};   // too old to show
    return int(std::lround(*temp_));
}

// The lock screen can't make network requests, so the temperature is handed to it as a file
// name ("temp_16") in a folder its wallpaper plugin watches.
void Weather::writeLockInfo() {
    const auto t = temperature();
    const std::string want = t ? "temp_" + std::to_string(*t) : "";
    if (want == lockInfo_) return;
    lockInfo_ = want;
    std::error_code ec;
    const fs::path dir = cacheHome() + "/bar-screen-dashboard/lockinfo";
    fs::create_directories(dir, ec);
    for (auto &e : fs::directory_iterator(dir, ec))
        if (e.path().filename().string().rfind("temp_", 0) == 0 && e.path().filename() != want) fs::remove(e.path(), ec);
    if (!want.empty()) std::ofstream(dir / want).flush();
}

// ----------------------------------------------------------------- events -----
Events::Events(bool on) {
    if (!on) return;
    path_ = cacheHome() + "/next-event/today.json";
    GFile *f = g_file_new_for_path(path_.c_str());
    monitor_ = g_file_monitor_file(f, G_FILE_MONITOR_WATCH_MOVES, nullptr, nullptr);
    g_object_unref(f);
    if (monitor_)
        g_signal_connect(monitor_, "changed", G_CALLBACK(+[](GFileMonitor *, GFile *, GFile *, GFileMonitorEvent, gpointer p) {
            auto *e = static_cast<Events *>(p);
            if (!e->timer_) e->timer_ = g_timeout_add(200, [](gpointer q) -> gboolean {
                static_cast<Events *>(q)->timer_ = 0;
                static_cast<Events *>(q)->read();
                return G_SOURCE_REMOVE;
            }, e);
        }), this);
    read();
}

void Events::read() {
    try {
        std::ifstream f(path_);
        if (!f) return events_.clear();
        const json d = json::parse(f);
        std::vector<Event> out;
        for (auto &e : d.value("events", json::array())) {
            auto num = [&](const char *k) -> int64_t { auto i = e.find(k); return i != e.end() && i->is_number() ? i->get<int64_t>() : 0; };
            auto s = [&](const char *k) { auto i = e.find(k); return i != e.end() && i->is_string() ? i->get<std::string>() : std::string(); };
            out.push_back({s("id"), s("title"), num("start"), num("end"), num("remindAt")});
        }
        date_ = d.value("date", "");
        events_ = std::move(out);
    } catch (const std::exception &) { /* half-written; the next change brings the rest */ }
}

const std::vector<Event> &Events::list() {
    const time_t now = time(nullptr);
    tm t;
    char day[16];
    localtime_r(&now, &t);
    strftime(day, sizeof day, "%Y-%m-%d", &t);
    return date_ == day ? events_ : none_;
}

// ------------------------------------------------------------------- lock -----
LockState::LockState(GDBusConnection *bus, std::function<void(bool)> changed) {
    static const char *kName = "org.freedesktop.ScreenSaver", *kPath = "/org/freedesktop/ScreenSaver";
    auto *fn = new std::function<void(bool)>(std::move(changed));       // lives as long as the program
    g_dbus_connection_signal_subscribe(bus, kName, kName, "ActiveChanged", kPath, nullptr, G_DBUS_SIGNAL_FLAGS_NONE,
        [](GDBusConnection *, const char *, const char *, const char *, const char *, GVariant *v, gpointer p) {
            gboolean on = FALSE;
            if (g_variant_is_of_type(v, G_VARIANT_TYPE("(b)"))) g_variant_get(v, "(b)", &on);
            (*static_cast<std::function<void(bool)> *>(p))(on);
        }, fn, nullptr);
    g_dbus_connection_call(bus, kName, kPath, kName, "GetActive", nullptr, G_VARIANT_TYPE("(b)"), G_DBUS_CALL_FLAGS_NONE, 2000, nullptr,
        [](GObject *o, GAsyncResult *r, gpointer p) {
            GVariant *v = g_dbus_connection_call_finish(G_DBUS_CONNECTION(o), r, nullptr);
            if (!v) return;
            gboolean on = FALSE;
            g_variant_get(v, "(b)", &on);
            g_variant_unref(v);
            if (on) (*static_cast<std::function<void(bool)> *>(p))(true);
        }, fn);
}

// -------------------------------------------------------------- cover art -----
static cairo_surface_t *toSurface(GdkPixbuf *pb) {
    const int w = gdk_pixbuf_get_width(pb), h = gdk_pixbuf_get_height(pb), n = gdk_pixbuf_get_n_channels(pb);
    const int ss = gdk_pixbuf_get_rowstride(pb);
    const guint8 *src = gdk_pixbuf_read_pixels(pb);
    cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
    uint8_t *dst = cairo_image_surface_get_data(s);
    const int ds = cairo_image_surface_get_stride(s);
    for (int y = 0; y < h; y++) {
        auto *d = reinterpret_cast<uint32_t *>(dst + y * ds);
        const guint8 *p = src + y * ss;
        for (int x = 0; x < w; x++, p += n) {
            const uint32_t a = n == 4 ? p[3] : 255;
            d[x] = a << 24 | (p[0] * a / 255) << 16 | (p[1] * a / 255) << 8 | (p[2] * a / 255);
        }
    }
    cairo_surface_mark_dirty(s);
    return s;
}

void loadArt(const std::string &url, int size, std::function<void(cairo_surface_t *)> done) {
    auto res = std::make_shared<cairo_surface_t *>(nullptr);
    inBackground([url, size, res] {
        constexpr size_t kMax = 25u << 20;
        std::string data;
        if (url.rfind("file://", 0) == 0) {
            char *path = g_filename_from_uri(url.c_str(), nullptr, nullptr);
            if (!path) return;
            std::error_code ec;
            if (fs::is_regular_file(path, ec) && fs::file_size(path, ec) <= kMax) {
                std::ifstream f(path, std::ios::binary);
                data.assign(std::istreambuf_iterator<char>(f), {});
            }
            g_free(path);
        } else {
            std::string err;
            if (!httpGet(url, data, kMax, &err)) logf("cover art: %s", err.c_str());
        }
        if (data.empty()) return;
        GBytes *bytes = g_bytes_new(data.data(), data.size());
        GInputStream *in = g_memory_input_stream_new_from_bytes(bytes);
        GError *err = nullptr;
        if (GdkPixbuf *pb = gdk_pixbuf_new_from_stream_at_scale(in, size, size, TRUE, nullptr, &err)) {
            *res = toSurface(pb);
            g_object_unref(pb);
        } else {
            logf("cover art: %s", err->message);
            g_error_free(err);
        }
        g_object_unref(in);
        g_bytes_unref(bytes);
    }, [res, done] { done(*res); });
}
