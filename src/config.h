// Settings: BAR_* from the environment, then the user's config.env, then the system one.
#pragma once
#include <map>
#include <string>

struct Config {
    std::string screen = "auto";     // auto | output name (HDMI-A-1) | part of the monitor's name
    double minRatio = 3;
    std::string layer = "bottom";    // bottom: windows can cover it; top: it covers windows
    std::string lat, lon, units = "auto", clock = "auto";
    bool events = true;
    bool sleepClock = false;         // keep the bar screen on while the other monitors sleep
    std::map<std::string, std::string> query;   // BAR_QUERY: bars=0, debug, force=playing, cycle=12, demo

    bool bars() const { auto i = query.find("bars"); return i == query.end() || i->second != "0"; }
    bool has(const char *k) const { return query.count(k) > 0; }
    std::string opt(const char *k) const { auto i = query.find(k); return i == query.end() ? "" : i->second; }

    static Config load();
};

void logf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
std::string cacheHome();      // $XDG_CACHE_HOME or ~/.cache
std::string configHome();     // $XDG_CONFIG_HOME or ~/.config
std::string dataDir();        // presets/ and textures/
double monotonic();           // seconds
