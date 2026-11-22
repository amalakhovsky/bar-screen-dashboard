#!/usr/bin/env python3
"""Per-user setup, run by bar-screen-dashboard.service before the dashboard starts.

Idempotent and quick, so it can run at every login. This is what makes a system-wide
install (install.sh --system) work for every account without touching their homes as root:

- KDE window rule for the dashboard window (no border, all desktops, never takes focus).
- Lock screen clock, when BAR_LOCK_CLOCK=1 (system or user config.env):
  1. rebuild the private lock screen shell copy (lockshell.py; follows Plasma updates),
  2. point ksmserver at it with a drop-in in ~/.config/systemd/user,
  3. only once ksmserver actually runs with that drop-in (from the next login on), switch
     the lock screen wallpaper to org.kde.barscreenlock. Switching earlier would show two
     clocks on the bar screen until the next login.
"""
import os
import shutil
import subprocess
import sys

NAME = "bar-screen-dashboard"
HERE = os.path.dirname(os.path.abspath(__file__))
CFG = os.environ.get("XDG_CONFIG_HOME") or os.path.expanduser("~/.config")
DROPIN = os.path.join(CFG, "systemd/user/plasma-ksmserver.service.d/bar-screen-lock.conf")
SHELL_ID = "org.kde.plasma.barscreenlock"
PLUGIN = "org.kde.barscreenlock"

RULE = [("Description", "Bar screen dashboard"), ("wmclass", NAME), ("wmclasscomplete", "false"),
        ("wmclassmatch", "1"), ("noborder", "true"), ("noborderrule", "2"),
        ("skiptaskbar", "true"), ("skiptaskbarrule", "2"), ("skippager", "true"), ("skippagerrule", "2"),
        ("skipswitcher", "true"), ("skipswitcherrule", "2"), ("desktops", ""), ("desktopsrule", "2"),
        ("acceptfocus", "false"), ("acceptfocusrule", "2")]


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


def window_rule():
    if not shutil.which("kwriteconfig6"):
        return
    if all(kread("kwinrulesrc", [NAME], k) == v for k, v in RULE):
        return
    rules = [r for r in kread("kwinrulesrc", ["General"], "rules").split(",") if r]
    if NAME not in rules:
        rules.append(NAME)
    kwrite("kwinrulesrc", ["General"], "rules", ",".join(rules))
    kwrite("kwinrulesrc", ["General"], "count", str(len(rules)))
    for k, v in RULE:
        kwrite("kwinrulesrc", [NAME], k, v)
    for q in ("qdbus6", "qdbus"):
        if shutil.which(q):
            subprocess.run([q, "org.kde.KWin", "/KWin", "reconfigure"], capture_output=True)
            break
    log("window rule written")


def ksmserver_uses_shell():
    """True if this session's ksmserver was started with our PLASMA_DEFAULT_SHELL."""
    want = ("PLASMA_DEFAULT_SHELL=" + SHELL_ID).encode()
    r = subprocess.run(["pgrep", "-u", str(os.getuid()), "-x", "ksmserver"], capture_output=True, text=True)
    for pid in r.stdout.split():
        try:
            if want in open("/proc/%s/environ" % pid, "rb").read().split(b"\0"):
                return True
        except OSError:
            pass
    return False


def lock_clock():
    if not shutil.which("kwriteconfig6"):
        log("lock clock needs KDE Plasma 6; skipped")
        return
    r = subprocess.run([sys.executable, "-I", os.path.join(HERE, "lockshell.py")])
    if r.returncode != 0 or not os.path.isdir(os.path.expanduser("~/.local/share/plasma/shells/" + SHELL_ID)):
        log("lock shell copy failed; lock clock not enabled")
        return
    if not os.path.exists(DROPIN):
        os.makedirs(os.path.dirname(DROPIN), exist_ok=True)
        with open(DROPIN, "w") as f:
            f.write("# Added by bar-screen-dashboard (BAR_LOCK_CLOCK=1). The lock screen, which ksmserver\n"
                    "# starts, uses a copy of the Plasma shell package that hides Plasma's own clock on very\n"
                    "# wide screens, where the lock screen wallpaper draws a centred clock instead.\n"
                    "# Remove with ./uninstall.sh, or delete this file and log out and back in.\n"
                    "[Service]\nEnvironment=PLASMA_DEFAULT_SHELL=%s\n" % SHELL_ID)
        log("lock clock: ksmserver drop-in written; takes effect at the next login")
    if not ksmserver_uses_shell():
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
    try:
        window_rule()
    except Exception as e:  # never keep the dashboard from starting
        log("window rule failed:", e)
    if os.environ.get("BAR_LOCK_CLOCK", "").strip().lower() in ("1", "yes", "true", "on"):
        try:
            lock_clock()
        except Exception as e:
            log("lock clock failed:", e)


if __name__ == "__main__":
    main()
