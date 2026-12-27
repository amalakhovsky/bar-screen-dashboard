// What's playing, from any MPRIS player on the session bus. Driven by change signals.
#pragma once
#include <gio/gio.h>

#include <cstdint>
#include <functional>
#include <map>
#include <string>

struct Track {
    enum Status { Stopped, Paused, Playing } status = Stopped;
    std::string player, title, artist, album, art;   // art: file:// or https:// URL, or empty
    int64_t lengthUs = 0, positionUs = -1;           // position at `sampledAt` (monotonic seconds)
    double rate = 1, sampledAt = 0;
    int64_t positionNow() const;
};

class Media {
public:
    explicit Media(GDBusConnection *bus);
    ~Media();
    std::function<void()> onChange;
    const Track &track() const { return track_; }

private:
    struct Player { std::string name; GDBusProxy *proxy = nullptr; };
    void add(const std::string &name);
    void remove(const std::string &name);
    void queueUpdate();
    void update();
    void askPosition();

    GDBusConnection *bus_;
    GCancellable *cancel_;
    std::map<std::string, Player> players_;
    std::string current_;
    Track track_;
    unsigned nameSub_ = 0, updateTimer_ = 0, resyncTimer_ = 0;
};
