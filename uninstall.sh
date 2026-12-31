#!/usr/bin/env bash
# Remove the bar screen dashboard.
#   ./uninstall.sh            for you: undoes your lock clock, removes a
#                             single-user install; with a system-wide install it is turned
#                             off for you only (systemctl --user mask); if you have both,
#                             the first run removes yours and leaves you on the shared one
#   ./uninstall.sh --purge    ... and deletes your settings (and the browser
#                             profile left by versions before 2.0)
#   sudo ./uninstall.sh --system
#                             removes the system-wide install. Each user should run
#                             ./uninstall.sh first (or the lock screen keeps the copy of
#                             Plasma's lock screen, without the clock).
set -uo pipefail
NAME=bar-screen-dashboard
PURGE=0 SYSTEM=0
for a in "$@"; do
    case "$a" in
        --purge) PURGE=1 ;;
        --system) SYSTEM=1 ;;
        *) echo "unknown option: $a" >&2; exit 2 ;;
    esac
done

if ((SYSTEM)); then
    [ "$(id -u)" = 0 ] || { echo "--system needs root: sudo $0 --system" >&2; exit 1; }
    systemctl --global disable $NAME.service >/dev/null 2>&1
    rm -f /etc/systemd/user/$NAME.service /usr/local/share/applications/$NAME.desktop
    rm -rf /usr/local/share/$NAME /usr/local/share/plasma/wallpapers/org.kde.barscreenlock
    ((PURGE)) && rm -rf /etc/$NAME
    echo "Removed the system-wide install. Running dashboards stop at each user's next login."
    exit 0
fi

DEST="${XDG_DATA_HOME:-$HOME/.local/share}/$NAME"
CONF="${XDG_CONFIG_HOME:-$HOME/.config}/$NAME"
STATE="${XDG_STATE_HOME:-$HOME/.local/state}/$NAME"
UNITDIR="${XDG_CONFIG_HOME:-$HOME/.config}/systemd/user"
DROPINS=("$UNITDIR/plasma-kwin_wayland.service.d/bar-screen-lock.conf" "$UNITDIR/plasma-ksmserver.service.d/bar-screen-lock.conf")

SWITCH=0      # had a single-user install on top of the system-wide one: go over to that one
systemctl --user stop $NAME.service >/dev/null 2>&1
if [ -f "$UNITDIR/$NAME.service" ] && [ ! -L "$UNITDIR/$NAME.service" ]; then
    systemctl --user disable $NAME.service >/dev/null 2>&1
    rm -f "$UNITDIR/$NAME.service"
    [ -f /etc/systemd/user/$NAME.service ] && SWITCH=1
fi
if ((!SWITCH)) && [ -f /etc/systemd/user/$NAME.service ]; then
    systemctl --user mask $NAME.service >/dev/null 2>&1
    echo "Turned off for you (system-wide install stays for others; undo: systemctl --user unmask $NAME)."
fi
systemctl --user daemon-reload

# window rule (left by versions before 2.0)
if command -v kwriteconfig6 >/dev/null && kreadconfig6 --file kwinrulesrc --group General --key rules | grep -q "$NAME"; then
    rules=$(kreadconfig6 --file kwinrulesrc --group General --key rules | tr ',' '\n' | grep -vx "$NAME" | paste -sd, -)
    kwriteconfig6 --file kwinrulesrc --group General --key rules "$rules"
    kwriteconfig6 --file kwinrulesrc --group General --key count "$(tr ',' '\n' <<<"$rules" | grep -c .)"
    kwriteconfig6 --file kwinrulesrc --group "$NAME" --key Description --delete
    for k in wmclass wmclasscomplete wmclassmatch noborder noborderrule skiptaskbar skiptaskbarrule \
             skippager skippagerrule skipswitcher skipswitcherrule desktops desktopsrule acceptfocus acceptfocusrule; do
        kwriteconfig6 --file kwinrulesrc --group "$NAME" --key "$k" --delete
    done
    (qdbus6 org.kde.KWin /KWin reconfigure || qdbus org.kde.KWin /KWin reconfigure) >/dev/null 2>&1
fi

# lock screen clock
if [ -f "${DROPINS[0]}" ] || [ -f "${DROPINS[1]}" ] || [ "$(kreadconfig6 --file kscreenlockerrc --group Greeter --key WallpaperPlugin 2>/dev/null)" = org.kde.barscreenlock ]; then
    prev=$(kreadconfig6 --file kscreenlockerrc --group Greeter --key BarScreenPreviousPlugin)
    if [ "$(kreadconfig6 --file kscreenlockerrc --group Greeter --key WallpaperPlugin)" = org.kde.barscreenlock ]; then
        kwriteconfig6 --file kscreenlockerrc --group Greeter --key WallpaperPlugin "${prev:-org.kde.image}"
    fi
    kwriteconfig6 --file kscreenlockerrc --group Greeter --key BarScreenPreviousPlugin --delete
    for d in "${DROPINS[@]}"; do
        rm -f "$d"
        rmdir "$(dirname "$d")" 2>/dev/null
    done
    rm -rf "${XDG_DATA_HOME:-$HOME/.local/share}/plasma/shells/org.kde.plasma.barscreenlock"
    echo "Lock screen clock removed; log out and back in to finish."
fi
rm -rf "${XDG_DATA_HOME:-$HOME/.local/share}/plasma/wallpapers/org.kde.barscreenlock"

rm -rf "${DEST:?}"
rm -f "${XDG_DATA_HOME:-$HOME/.local/share}/applications/$NAME.desktop"
rm -rf "${XDG_CACHE_HOME:-$HOME/.cache}/$NAME"
if ((PURGE)); then
    rm -rf "${CONF:?}" "${STATE:?}"
fi
if ((SWITCH)); then
    systemctl --user start $NAME.service
    echo "Removed your own copy; you now use the system-wide install. (Run this again to turn that off for you.)"
else
    echo "Removed $NAME for $(id -un)."
fi
