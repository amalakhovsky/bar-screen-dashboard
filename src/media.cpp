#include "media.h"

#include <algorithm>
#include <memory>

#include "config.h"

static const std::string kPrefix = "org.mpris.MediaPlayer2.";
static const char *kPath = "/org/mpris/MediaPlayer2";
static const char *kIface = "org.mpris.MediaPlayer2.Player";

int64_t Track::positionNow() const {
    if (positionUs < 0) return -1;
    double p = double(positionUs);
    if (status == Playing) p += (monotonic() - sampledAt) * 1e6 * rate;
    return std::clamp<int64_t>(int64_t(p), 0, std::max<int64_t>(lengthUs, 0));
}

Media::Media(GDBusConnection *bus) : bus_(bus), cancel_(g_cancellable_new()) {
    nameSub_ = g_dbus_connection_signal_subscribe(bus_, "org.freedesktop.DBus", "org.freedesktop.DBus", "NameOwnerChanged",
        "/org/freedesktop/DBus", "org.mpris.MediaPlayer2", G_DBUS_SIGNAL_FLAGS_MATCH_ARG0_NAMESPACE,
        [](GDBusConnection *, const char *, const char *, const char *, const char *, GVariant *v, gpointer p) {
            const char *name, *from, *to;
            g_variant_get(v, "(&s&s&s)", &name, &from, &to);
            auto *m = static_cast<Media *>(p);
            if (*from) m->remove(name);
            if (*to) m->add(name);
        }, this, nullptr);
    g_dbus_connection_call(bus_, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "ListNames",
        nullptr, G_VARIANT_TYPE("(as)"), G_DBUS_CALL_FLAGS_NONE, 3000, cancel_,
        [](GObject *o, GAsyncResult *r, gpointer p) {
            GVariant *v = g_dbus_connection_call_finish(G_DBUS_CONNECTION(o), r, nullptr);
            if (!v) return;
            GVariantIter *it;
            const char *n;
            g_variant_get(v, "(as)", &it);
            while (g_variant_iter_next(it, "&s", &n)) static_cast<Media *>(p)->add(n);
            g_variant_iter_free(it);
            g_variant_unref(v);
        }, this);
    // Players don't announce position drift; ask now and then while something plays.
    resyncTimer_ = g_timeout_add_seconds(5, [](gpointer p) -> gboolean {
        auto *m = static_cast<Media *>(p);
        if (m->track_.status == Track::Playing) m->askPosition();
        return G_SOURCE_CONTINUE;
    }, this);
}

Media::~Media() {
    g_cancellable_cancel(cancel_);
    g_dbus_connection_signal_unsubscribe(bus_, nameSub_);
    if (updateTimer_) g_source_remove(updateTimer_);
    g_source_remove(resyncTimer_);
    while (!players_.empty()) remove(std::string(players_.begin()->first));
    g_object_unref(cancel_);
}

void Media::add(const std::string &name) {
    if (name.rfind(kPrefix, 0) != 0 || players_.count(name)) return;
    players_[name].name = name;
    struct Ctx { Media *m; std::string name; };
    g_dbus_proxy_new(bus_, GDBusProxyFlags(G_DBUS_PROXY_FLAGS_GET_INVALIDATED_PROPERTIES | G_DBUS_PROXY_FLAGS_DO_NOT_AUTO_START),
        nullptr, name.c_str(), kPath, kIface, cancel_,
        [](GObject *, GAsyncResult *r, gpointer p) {
            std::unique_ptr<Ctx> c(static_cast<Ctx *>(p));
            GError *err = nullptr;
            GDBusProxy *proxy = g_dbus_proxy_new_finish(r, &err);
            if (!proxy) {
                if (!g_error_matches(err, G_IO_ERROR, G_IO_ERROR_CANCELLED)) c->m->players_.erase(c->name);
                g_error_free(err);
                return;
            }
            auto i = c->m->players_.find(c->name);
            if (i == c->m->players_.end() || i->second.proxy) return g_object_unref(proxy);
            i->second.proxy = proxy;
            g_signal_connect(proxy, "g-properties-changed", G_CALLBACK(+[](GDBusProxy *, GVariant *, const char *const *, gpointer q) {
                static_cast<Media *>(q)->queueUpdate(); }), c->m);
            g_signal_connect(proxy, "g-signal", G_CALLBACK(+[](GDBusProxy *, const char *, const char *sig, GVariant *, gpointer q) {
                if (g_str_equal(sig, "Seeked")) static_cast<Media *>(q)->askPosition(); }), c->m);
            c->m->queueUpdate();
        }, new Ctx{this, name});
}

void Media::remove(const std::string &name) {
    auto i = players_.find(name);
    if (i == players_.end()) return;
    if (i->second.proxy) {
        g_signal_handlers_disconnect_by_data(i->second.proxy, this);
        g_object_unref(i->second.proxy);
    }
    players_.erase(i);
    if (!g_cancellable_is_cancelled(cancel_)) queueUpdate();
}

void Media::queueUpdate() {
    if (updateTimer_) return;
    updateTimer_ = g_timeout_add(30, [](gpointer p) -> gboolean {   // players send changes in bursts
        static_cast<Media *>(p)->updateTimer_ = 0;
        static_cast<Media *>(p)->update();
        return G_SOURCE_REMOVE;
    }, this);
}

static std::string str(GVariant *dict, const char *key) {
    const char *s = nullptr;
    return g_variant_lookup(dict, key, "&s", &s) ? s : "";
}
static int64_t number(GVariant *v) {
    if (!v) return -1;
    if (g_variant_is_of_type(v, G_VARIANT_TYPE_INT64)) return g_variant_get_int64(v);
    if (g_variant_is_of_type(v, G_VARIANT_TYPE_UINT64)) return int64_t(g_variant_get_uint64(v));
    if (g_variant_is_of_type(v, G_VARIANT_TYPE_DOUBLE)) return int64_t(g_variant_get_double(v));
    if (g_variant_is_of_type(v, G_VARIANT_TYPE_INT32)) return g_variant_get_int32(v);
    if (g_variant_is_of_type(v, G_VARIANT_TYPE_UINT32)) return g_variant_get_uint32(v);
    return -1;
}

void Media::update() {
    int bestScore = -1;
    Track best;
    std::string bestName;
    for (auto &[name, pl] : players_) {
        if (!pl.proxy) continue;
        GVariant *md = g_dbus_proxy_get_cached_property(pl.proxy, "Metadata");
        if (!md) continue;
        Track t;
        if (g_variant_is_of_type(md, G_VARIANT_TYPE_VARDICT)) {
            t.title = str(md, "xesam:title");
            t.album = str(md, "xesam:album");
            t.art = str(md, "mpris:artUrl");
            if (GVariant *a = g_variant_lookup_value(md, "xesam:artist", nullptr)) {
                if (g_variant_is_of_type(a, G_VARIANT_TYPE_STRING_ARRAY)) {
                    GVariantIter it;
                    const char *s;
                    g_variant_iter_init(&it, a);
                    while (g_variant_iter_next(&it, "&s", &s))
                        if (*s) t.artist += (t.artist.empty() ? "" : ", ") + std::string(s);
                } else if (g_variant_is_of_type(a, G_VARIANT_TYPE_STRING)) {
                    t.artist = g_variant_get_string(a, nullptr);
                }
                g_variant_unref(a);
            }
            if (GVariant *l = g_variant_lookup_value(md, "mpris:length", nullptr)) {
                t.lengthUs = std::max<int64_t>(0, number(l));
                g_variant_unref(l);
            }
        }
        g_variant_unref(md);
        if (t.title.empty()) continue;              // e.g. a Bluetooth headset with nothing to report
        if (GVariant *s = g_dbus_proxy_get_cached_property(pl.proxy, "PlaybackStatus")) {
            const std::string v = g_variant_is_of_type(s, G_VARIANT_TYPE_STRING) ? g_variant_get_string(s, nullptr) : "";
            t.status = v == "Playing" ? Track::Playing : v == "Paused" ? Track::Paused : Track::Stopped;
            g_variant_unref(s);
        }
        if (GVariant *r = g_dbus_proxy_get_cached_property(pl.proxy, "Rate")) {
            if (g_variant_is_of_type(r, G_VARIANT_TYPE_DOUBLE) && g_variant_get_double(r) > 0) t.rate = g_variant_get_double(r);
            g_variant_unref(r);
        }
        t.player = name.substr(kPrefix.size());
        int score = 100 * (1 + int(t.status));
        // Browsers show up twice: Plasma's integration has the cover art, prefer it.
        if (t.player.rfind("plasma-browser-integration", 0) == 0) score += 20;
        if (!t.art.empty()) score += 10;
        if (score > bestScore) {
            bestScore = score;
            best = std::move(t);
            bestName = name;
        }
    }
    if (best.art.rfind("file://", 0) != 0 && best.art.rfind("https://", 0) != 0) best.art.clear();
    // Keep the known position while the same track goes on; the answer below corrects it.
    if (bestName == current_ && best.title == track_.title && best.lengthUs == track_.lengthUs) {
        best.positionUs = track_.positionNow();
        best.sampledAt = monotonic();
    }
    current_ = bestName;
    track_ = std::move(best);
    if (onChange) onChange();
    askPosition();
}

void Media::askPosition() {
    auto i = players_.find(current_);
    if (i == players_.end() || !i->second.proxy) return;
    struct Ctx { Media *m; std::string name, title; };
    g_dbus_connection_call(bus_, current_.c_str(), kPath, "org.freedesktop.DBus.Properties", "Get",
        g_variant_new("(ss)", kIface, "Position"), G_VARIANT_TYPE("(v)"), G_DBUS_CALL_FLAGS_NO_AUTO_START, 1000, cancel_,
        [](GObject *o, GAsyncResult *r, gpointer p) {
            std::unique_ptr<Ctx> c(static_cast<Ctx *>(p));
            GError *err = nullptr;
            GVariant *v = g_dbus_connection_call_finish(G_DBUS_CONNECTION(o), r, &err);
            if (!v) {                               // cancelled = we are being destroyed
                g_error_free(err);
                return;
            }
            GVariant *inner = nullptr;
            g_variant_get(v, "(v)", &inner);
            if (c->name == c->m->current_ && c->title == c->m->track_.title) {
                c->m->track_.positionUs = number(inner);
                c->m->track_.sampledAt = monotonic();
            }
            g_variant_unref(inner);
            g_variant_unref(v);
        }, new Ctx{this, current_, track_.title});
}
