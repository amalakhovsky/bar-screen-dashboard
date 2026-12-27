// The slow-moving things: outside temperature, calendar events, session lock, cover art.
#pragma once
#include <cairo.h>
#include <gio/gio.h>

#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "config.h"

// Runs `work` on a worker thread, then `done` on the main thread.
void inBackground(std::function<void()> work, std::function<void()> done);

class Weather {                    // Open-Meteo, every 15 minutes
public:
    explicit Weather(const Config &cfg);
    ~Weather();                    // takes the temperature off the lock screen: nobody updates it now
    std::optional<int> temperature() const;
private:
    void read();
    void next(int seconds);
    void writeLockInfo();
    Config cfg_;
    std::optional<double> temp_;
    double at_ = 0;
    std::string lockInfo_ = "?";
};

struct Event { std::string id, title; int64_t start = 0, end = 0, remindAt = 0; };

class Events {                     // written by the Next Event panel widget
public:
    explicit Events(bool on);
    const std::vector<Event> &list();    // today's (then tomorrow's) events, or none if out of date
private:
    void read();
    std::string path_, date_;
    std::vector<Event> events_, none_;
    GFileMonitor *monitor_ = nullptr;
    unsigned timer_ = 0;
};

class LockState {
public:
    LockState(GDBusConnection *bus, std::function<void(bool)> changed);
};

// Cover art as a 32-bit premultiplied surface no larger than `size`, or nullptr.
void loadArt(const std::string &url, int size, std::function<void(cairo_surface_t *)> done);
