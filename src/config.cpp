#include "config.h"

#include <glib.h>

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;

void logf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    fputs("[bar-screen] ", stdout);
    vprintf(fmt, ap);
    va_end(ap);
    fputc('\n', stdout);
    fflush(stdout);
}

std::string cacheHome() { return g_get_user_cache_dir(); }
std::string configHome() { return g_get_user_config_dir(); }
double monotonic() { return g_get_monotonic_time() / 1e6; }

std::string dataDir() {
    static const std::string dir = [] {
        std::error_code ec;
        const fs::path exe = fs::read_symlink("/proc/self/exe", ec).parent_path();
        // installed next to the program, or run from the build folder
        for (const fs::path &p : {exe / "data", exe / "../data"})
            if (fs::is_directory(p / "presets", ec)) return fs::canonical(p, ec).string();
        return std::string("data");
    }();
    return dir;
}

static std::string trim(std::string s) {
    auto space = [](unsigned char c) { return std::isspace(c); };
    s.erase(s.begin(), std::find_if_not(s.begin(), s.end(), space));
    s.erase(std::find_if_not(s.rbegin(), s.rend(), space).base(), s.end());
    if (s.size() >= 2 && (s.front() == '"' || s.front() == '\'') && s.back() == s.front()) s = s.substr(1, s.size() - 2);
    return s;
}

static void readEnvFile(const std::string &path, std::map<std::string, std::string> &out) {
    std::ifstream f(path);
    for (std::string line; std::getline(f, line);) {
        line = trim(line);
        const auto eq = line.find('=');
        if (line.empty() || line[0] == '#' || eq == std::string::npos) continue;
        out[trim(line.substr(0, eq))] = trim(line.substr(eq + 1));
    }
}

Config Config::load() {
    std::map<std::string, std::string> v;
    readEnvFile("/etc/bar-screen-dashboard/config.env", v);
    readEnvFile(configHome() + "/bar-screen-dashboard/config.env", v);
    auto get = [&](const char *key, const std::string &def) {
        const std::string k = std::string("BAR_") + key;
        if (const char *e = g_getenv(k.c_str())) return trim(e).empty() ? def : trim(e);
        auto i = v.find(k);
        return i == v.end() || i->second.empty() ? def : i->second;
    };
    Config c;
    c.screen = get("SCREEN", c.screen);
    c.minRatio = g_ascii_strtod(get("MIN_RATIO", "3").c_str(), nullptr);
    if (c.minRatio <= 0) c.minRatio = 3;
    c.layer = get("LAYER", c.layer);
    c.lat = get("LAT", "");
    c.lon = get("LON", "");
    c.units = get("UNITS", c.units);
    c.clock = get("CLOCK", c.clock);
    const std::string ev = get("EVENTS", "1");
    c.events = !(ev == "0" || ev == "no" || ev == "false" || ev == "off");
    const std::string sl = get("SLEEP_CLOCK", "0");
    c.sleepClock = sl == "1" || sl == "yes" || sl == "true" || sl == "on";
    std::string q = get("QUERY", "");
    if (!q.empty() && q[0] == '?') q.erase(0, 1);
    for (size_t p = 0; p < q.size();) {
        size_t e = q.find('&', p);
        if (e == std::string::npos) e = q.size();
        const std::string item = q.substr(p, e - p);
        const auto eq = item.find('=');
        if (!item.empty()) c.query[item.substr(0, eq)] = eq == std::string::npos ? "" : item.substr(eq + 1);
        p = e + 1;
    }
    return c;
}
