#!/usr/bin/env bash
# Install or upgrade the bar screen dashboard.
#   ./install.sh                        for you only
#   ./install.sh --lock-clock           ... plus the clock on the bar screen while locked (KDE Plasma)
#   sudo ./install.sh --system          for every account on this computer
#   sudo ./install.sh --system --lock-clock
# Each account's own bits (window rule, lock clock) are set up at that account's login.
set -euo pipefail
cd "$(dirname "$0")"

NAME=bar-screen-dashboard
LOCK=0 SYSTEM=0
for a in "$@"; do
    case "$a" in
        --lock-clock) LOCK=1 ;;
        --system) SYSTEM=1 ;;
        *) echo "unknown option: $a" >&2; exit 2 ;;
    esac
done

if ((SYSTEM)); then
    [ "$(id -u)" = 0 ] || { echo "--system needs root: sudo $0 $*" >&2; exit 1; }
    DEST=/usr/local/share/$NAME
    WALLDIR=/usr/local/share/plasma/wallpapers
    CONF=/etc/$NAME
    UNITDIR=/etc/systemd/user
else
    [ "$(id -u)" != 0 ] || { echo "Run without sudo for a single-user install, or use --system." >&2; exit 1; }
    DEST="${XDG_DATA_HOME:-$HOME/.local/share}/$NAME"
    WALLDIR="${XDG_DATA_HOME:-$HOME/.local/share}/plasma/wallpapers"
    CONF="${XDG_CONFIG_HOME:-$HOME/.config}/$NAME"
    UNITDIR="${XDG_CONFIG_HOME:-$HOME/.config}/systemd/user"
fi

# ---- checks
missing=()
for c in python3 xrandr xset pactl systemctl; do command -v "$c" >/dev/null || missing+=("$c"); done
python3 -c 'import gi; gi.require_version("Gio", "2.0")' 2>/dev/null || missing+=("python3-gi (PyGObject)")
if ((${#missing[@]})); then echo "Missing: ${missing[*]}" >&2; exit 1; fi
[ "${XDG_SESSION_TYPE:-x11}" = "x11" ] || echo "Note: this needs an X11 session (it uses xrandr); ${XDG_SESSION_TYPE} is not supported yet."
command -v google-chrome >/dev/null || command -v google-chrome-stable >/dev/null || command -v chromium >/dev/null \
    || command -v chromium-browser >/dev/null || command -v brave-browser >/dev/null \
    || echo "Note: no Chrome/Chromium found; install one or set BAR_BROWSER in $CONF/config.env."
if ((LOCK)) && ! command -v kwriteconfig6 >/dev/null; then
    echo "--lock-clock needs KDE Plasma 6" >&2; exit 1
fi

# ---- app files
mkdir -p "$DEST"
rm -rf "${DEST:?}/web" "${DEST:?}/__pycache__"
cp -r app/. "$DEST/"
rm -rf "${DEST:?}/__pycache__"

# ---- lock screen wallpaper plugin (draws the clock on the bar screen while locked)
if command -v kwriteconfig6 >/dev/null; then
    mkdir -p "$WALLDIR"
    rm -rf "${WALLDIR:?}/org.kde.barscreenlock"
    cp -r lock-wallpaper "$WALLDIR/org.kde.barscreenlock"
fi

# ---- settings
mkdir -p "$CONF"
[ -f "$CONF/config.env" ] || cp config.env.example "$CONF/config.env"
if ((LOCK)); then
    if grep -q '^#\?BAR_LOCK_CLOCK=' "$CONF/config.env"; then
        sed -i 's/^#\?BAR_LOCK_CLOCK=.*/BAR_LOCK_CLOCK=1/' "$CONF/config.env"
    else
        echo "BAR_LOCK_CLOCK=1" >>"$CONF/config.env"
    fi
fi

# ---- service
mkdir -p "$UNITDIR"
sed "s|@APPDIR@|$DEST|g" systemd/$NAME.service >"$UNITDIR/$NAME.service"
if ((SYSTEM)); then
    chmod -R a+rX "$DEST" "$WALLDIR/org.kde.barscreenlock" "$CONF" 2>/dev/null || true
    systemctl --global enable $NAME.service
    echo "Installed for every account. Each one gets it at their next login (or now with:"
    echo "  systemctl --user daemon-reload && systemctl --user restart $NAME)"
    echo "Settings for everyone: $CONF/config.env; per user: ~/.config/$NAME/config.env"
    for u in /home/*/.config/systemd/user/$NAME.service; do
        [ -e "$u" ] && echo "Note: $u is a single-user install and overrides this one for that account;" \
                             "that user can run ./uninstall.sh (keeps settings) to switch over."
    done
else
    systemctl --user daemon-reload
    systemctl --user enable $NAME.service >/dev/null 2>&1
    systemctl --user restart $NAME.service
    echo "Installed. Settings: $CONF/config.env (then: systemctl --user restart $NAME)"
fi
((LOCK)) && echo "The lock screen clock turns on from each account's next login after this one."
exit 0
