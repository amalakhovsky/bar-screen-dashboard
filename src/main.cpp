// Bar screen dashboard: now playing + Milkdrop visualizer for a small wide secondary screen.
#include <curl/curl.h>
#include <fcntl.h>
#include <glib-unix.h>
#include <sys/file.h>

#include <clocale>
#include <cstring>
#include <filesystem>

#include "audio.h"
#include "config.h"
#include "feeds.h"
#include "media.h"
#include "scene.h"
#include "window.h"

int main(int argc, char **argv) {
    if (argc > 1) {
        const bool help = !strcmp(argv[1], "--help") || !strcmp(argv[1], "-h");
        printf("Usage: bar-screen-dashboard\n"
               "Shows the dashboard on the bar screen (Wayland). Settings: ~/.config/bar-screen-dashboard/config.env\n"
               "Signal USR1 saves a screenshot to ~/.cache/bar-screen-dashboard/screenshot.png\n");
        return help ? 0 : 2;
    }
    g_setenv("GIO_USE_VFS", "local", TRUE);      // plain files only; no need for the gvfs helpers
    setlocale(LC_ALL, "");
    setlocale(LC_NUMERIC, "C");
    // one per Wayland session
    const char *wl = g_getenv("WAYLAND_DISPLAY");
    const std::string lock = std::string(g_get_user_runtime_dir()) + "/bar-screen-dashboard-" +
                             std::filesystem::path(wl && *wl ? wl : "wayland-0").filename().string() + ".lock";
    const int fd = open(lock.c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600);
    if (fd >= 0 && flock(fd, LOCK_EX | LOCK_NB) != 0) {
        logf("already running");
        return 0;
    }
    curl_global_init(CURL_GLOBAL_DEFAULT);
    const Config cfg = Config::load();
    GError *err = nullptr;
    GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, &err);
    if (!bus) {
        logf("no session bus: %s", err->message);
        return 1;
    }
    GMainLoop *loop = g_main_loop_new(nullptr, FALSE);
    {
        Audio audio;
        Media media(bus);
        Weather weather(cfg);
        Events events(cfg.events);
        Scene scene(cfg, audio, media, weather, events);
        Window window(cfg);
        bool locked = false, showing = true;

        auto update = [&] { audio.setActive(scene.wantsAudio() && window.open() && showing && !locked); };
        audio.onSamples = [&](const float *s, int n) { scene.feed(s, n); };
        media.onChange = [&] { scene.trackChanged(); update(); };
        window.onOpen = [&](int w, int h) { showing = true; scene.open(w, h); };
        window.onClose = [&] { scene.close(); audio.setActive(false); };
        window.onVisible = [&](bool v) { showing = v; update(); };
        window.onDraw = [&] {
            scene.draw();
            window.setFps(scene.fps());
            update();
            return true;
        };
        LockState lockState(bus, [&](bool on) {
            if (on == locked) return;
            locked = on;
            logf(on ? "session locked; paused" : "session unlocked");
            window.setPaused(on);
            update();
        });
        auto quit = [](gpointer l) -> gboolean { g_main_loop_quit(static_cast<GMainLoop *>(l)); return G_SOURCE_CONTINUE; };
        g_unix_signal_add(SIGTERM, quit, loop);
        g_unix_signal_add(SIGINT, quit, loop);
        g_unix_signal_add(SIGUSR1, [](gpointer s) -> gboolean {
            std::error_code ec;
            const std::string dir = cacheHome() + "/bar-screen-dashboard";
            std::filesystem::create_directories(dir, ec);
            static_cast<Scene *>(s)->save(dir + "/screenshot.png");
            return G_SOURCE_CONTINUE;
        }, &scene);
        if (!window.connect()) return 3;      // not a session we can run in; don't restart
        g_main_loop_run(loop);
        logf("closing");
    }
    return 0;
}
