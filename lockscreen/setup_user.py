#!/usr/bin/env python3
"""Lock screen clock, run by bar-screen-dashboard.service before the dashboard starts.

Does nothing unless BAR_LOCK_CLOCK=1. Idempotent and quick, so it can run at every login;
this is what makes a system-wide install work without touching anyone's home as root:

1. rebuild the private lock screen shell copy (lockshell.py; follows Plasma updates),
2. point the programs that start the lock screen at it with systemd drop-ins: KWin on
   Wayland, ksmserver on X11,
3. only once the running session was started with the drop-in (from the next login on),
   switch the lock screen wallpaper to org.kde.barscreenlock. Switching earlier would show
   two clocks on the bar screen until the next login.
"""
import os
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
CFG = os.environ.get("XDG_CONFIG_HOME") or os.path.expanduser("~/.config")
UNITS = ("plasma-kwin_wayland.service", "plasma-ksmserver.service")
SHELL_ID = "org.kde.plasma.barscreenlock"
PLUGIN = "org.kde.barscreenlock"


def dropin(unit):
    return os.path.join(CFG, "systemd/user", unit + ".d", "bar-screen-lock.conf")


def log(*a):
    print("setup_user:", *a, flush=True)


def kread(file, groups, key):
    args = ["kreadconfig6", "--file", file]
    for g in groups:
        args += ["--group", g]
    return subprocess.run(args + ["--key", key], capture_output=True, text=True).stdout.strip()


def kwrite(file, groups, key, value):
    args = ["kwriteconfig6", "--file", file]
    for g in groups:
        args += ["--group", g]
    subprocess.run(args + ["--key", key, value], check=True)


def session_uses_shell():
    """True if this session's lock screen host was started after its drop-in was written."""
    unit = UNITS[0] if os.environ.get("WAYLAND_DISPLAY") else UNITS[1]
    out = subprocess.run(["systemctl", "--user", "show", unit, "-p", "ExecMainStartTimestamp", "--timestamp=unix", "--value"],
                         capture_output=True, text=True).stdout.strip()          # "@1766700000", or empty
    try:
        return os.path.getmtime(dropin(unit)) < int(out.lstrip("@"))
    except (ValueError, OSError):
        return False


def lock_clock():
    if not shutil.which("kwriteconfig6"):
        log("lock clock needs KDE Plasma 6; skipped")
        return
    r = subprocess.run([sys.executable, "-I", os.path.join(HERE, "lockshell.py")])
    if r.returncode != 0 or not os.path.isdir(os.path.expanduser("~/.local/share/plasma/shells/" + SHELL_ID)):
        log("lock shell copy failed; lock clock not enabled")
        return
    for unit in UNITS:
        path = dropin(unit)
        if os.path.exists(path):
            continue
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w") as f:
            f.write("# Added by bar-screen-dashboard (BAR_LOCK_CLOCK=1). The lock screen uses a copy of the\n"
                    "# Plasma shell package that hides Plasma's own clock on very wide screens, where the lock\n"
                    "# screen wallpaper draws a centred clock instead.\n"
                    "# Remove with ./uninstall.sh, or delete this file and log out and back in.\n"
                    "[Service]\nEnvironment=PLASMA_DEFAULT_SHELL=%s\n" % SHELL_ID)
        log("lock clock: %s drop-in written; takes effect at the next login" % unit)
    if not session_uses_shell():
        return
    cur = kread("kscreenlockerrc", ["Greeter"], "WallpaperPlugin") or "org.kde.image"
    if cur == PLUGIN:
        return
    # Keep the lock screen image this user already has on their normal screens.
    img = kread("kscreenlockerrc", ["Greeter", "Wallpaper", cur, "General"], "Image")
    kwrite("kscreenlockerrc", ["Greeter", "Wallpaper", PLUGIN, "General"], "Image", img)
    kwrite("kscreenlockerrc", ["Greeter"], "BarScreenPreviousPlugin", cur)
    kwrite("kscreenlockerrc", ["Greeter"], "WallpaperPlugin", PLUGIN)
    log("lock clock: lock screen wallpaper switched")


def main():
    if os.environ.get("BAR_LOCK_CLOCK", "").strip().lower() in ("1", "yes", "true", "on"):
        try:
            lock_clock()
        except Exception as e:  # never keep the dashboard from starting
            log("lock clock failed:", e)


if __name__ == "__main__":
    main()
