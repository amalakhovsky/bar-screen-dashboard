// Keeps the bar screen showing while the other monitors sleep (BAR_SLEEP_CLOCK=1, KWin only).
//
// KWin puts all screens to sleep or none. So when they have all gone to sleep, this disables
// the other monitors (they lose their signal and stay asleep) and wakes the rest: the bar
// screen. The first key or mouse movement enables them again as they were, and moves the pointer
// back to the main one: the lock screen asks for the password where the pointer is.
//
// KDE's power manager undims the screens at that same moment, by sending KWin the whole screen
// layout as it knew it. If that was from before the monitors were back, the bar screen becomes
// the main screen, or a monitor goes off again. So the layout is watched for a while afterwards.
//
// A disabled monitor would stay dark, even after a reboot, if nobody enabled it again. So what
// has to be restored is written to a file first, and that is acted on when the program quits,
// when it starts, and by `bar-screen-dashboard --wake` (run by systemd after every stop).
#pragma once
#include <wayland-client.h>

#include <functional>
#include <memory>
#include <string>
#include <vector>

struct org_kde_kwin_dpms_manager;
struct org_kde_kwin_dpms;
struct kde_output_management_v2;
struct kde_output_configuration_v2;
struct kde_output_device_v2;
struct ext_idle_notifier_v1;
struct ext_idle_notification_v1;
struct org_kde_kwin_fake_input;

class SleepClock {
public:
    explicit SleepClock(wl_display *d);
    ~SleepClock();
    bool supported() const;
    void enable() { enabled_ = true; }
    std::function<std::string()> barName;        // output the dashboard is on, or ""
    std::function<void(bool)> onNight;           // the bar screen is on by itself / no longer
    void lockChanged(bool locked);
    void barChanged();                           // the dashboard's screen came or went
    bool restoreNow();                           // wait for the monitors to be back; for exit and --wake
    static bool pending();                       // something has to be restored

    // Wayland event entry points
    struct Screen { SleepClock *owner; uint32_t id; kde_output_device_v2 *dev; std::string name, uuid; bool on = false, ready = false; int x = 0, y = 0; uint32_t priority = 0; };
    struct Power { SleepClock *owner; uint32_t id; wl_output *out; org_kde_kwin_dpms *dpms; bool off = false; std::string name; int w = 0, h = 0, transform = 0, scale = 1; };
    void addGlobal(wl_registry *, uint32_t, const char *, uint32_t);
    void removeGlobal(uint32_t);
    void powerChanged();
    void screenChanged();
    void applied(bool ok);
    void activity();

private:
    struct Saved { std::string uuid, name; int x, y; uint32_t priority; bool wasOn; int w = 0, h = 0; };   // w, h: not in the file
    void later(int ms);
    void check();
    void sleepOthers();
    void wake();
    void lightBar();
    void watchActivity(bool on);
    bool monitorLeftOff() const;                 // connected, but still off because of us
    bool restore(const std::vector<Saved> &to);  // asks for it; applied() gets the answer
    void startGuard();
    void guard();                                // put the layout back if something changed it
    void pointerToMain();
    void nudge();
    void apply(const std::function<void(kde_output_configuration_v2 *)> &fill);
    void save();
    void load();

    wl_display *display_;
    wl_registry *registry_ = nullptr;
    wl_seat *seat_ = nullptr;
    org_kde_kwin_dpms_manager *dpms_ = nullptr;
    kde_output_management_v2 *management_ = nullptr;
    kde_output_configuration_v2 *config_ = nullptr;
    ext_idle_notifier_v1 *idle_ = nullptr;
    ext_idle_notification_v1 *notification_ = nullptr;
    org_kde_kwin_fake_input *input_ = nullptr;   // only there with our .desktop file installed
    std::vector<std::unique_ptr<Screen>> screens_;
    std::vector<std::unique_ptr<Power>> powers_;
    std::vector<Saved> saved_;                   // still to be restored
    std::vector<Saved> guarded_;                 // restored just now; keep it that way
    int64_t guardUntil_ = 0;
    int fixes_ = 0;
    bool locked_ = false, monitorWasOff_ = false;
    int nudges_ = 0;
    unsigned nudgeTimer_ = 0;
    enum { Awake, Falling, Night, Waking } state_ = Awake;
    bool enabled_ = false;
    int tries_ = 0;
    unsigned timer_ = 0;
};
