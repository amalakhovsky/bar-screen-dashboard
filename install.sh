#!/usr/bin/env bash
# Install or upgrade the bar screen dashboard.
#   ./install.sh                        for you only
#   ./install.sh --lock-clock           ... plus the clock on the bar screen while locked (KDE Plasma)
#   sudo ./install.sh --system          for every account on this computer
#   sudo ./install.sh --system --lock-clock
# Builds the program first. Each account's lock clock is set up at that account's login.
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
    APPS=/usr/local/share/applications
else
    [ "$(id -u)" != 0 ] || { echo "Run without sudo for a single-user install, or use --system." >&2; exit 1; }
    DEST="${XDG_DATA_HOME:-$HOME/.local/share}/$NAME"
    WALLDIR="${XDG_DATA_HOME:-$HOME/.local/share}/plasma/wallpapers"
    CONF="${XDG_CONFIG_HOME:-$HOME/.config}/$NAME"
    UNITDIR="${XDG_CONFIG_HOME:-$HOME/.config}/systemd/user"
    APPS="${XDG_DATA_HOME:-$HOME/.local/share}/applications"
fi

# ---- build
missing=()
for c in cmake c++ make git pkg-config wayland-scanner; do command -v "$c" >/dev/null || missing+=("$c"); done
if command -v pkg-config >/dev/null; then
    for m in wayland-client wayland-egl wayland-protocols egl opengl gio-unix-2.0 pangocairo gdk-pixbuf-2.0 \
             libpulse libpulse-mainloop-glib libcurl; do
        pkg-config --exists "$m" || missing+=("$m")
    done
fi
if ((${#missing[@]})); then
    echo "Missing for the build: ${missing[*]}" >&2
    echo "On Debian/Ubuntu: sudo apt install build-essential cmake git pkg-config libwayland-dev libwayland-bin" \
         "wayland-protocols libegl-dev libopengl-dev libglib2.0-dev libpango1.0-dev libgdk-pixbuf-2.0-dev" \
         "libpulse-dev libcurl4-openssl-dev" >&2
    exit 1
fi
if ((LOCK)) && ! command -v kwriteconfig6 >/dev/null; then
    echo "--lock-clock needs KDE Plasma 6" >&2; exit 1
fi
echo "Building (the first time takes a few minutes and downloads projectM)..."
build() { cmake -S . -B build >/dev/null && cmake --build build -j"$(nproc)" >build/build.log 2>&1 || { tail -30 build/build.log >&2; return 1; }; }
ADMIN="${SUDO_USER:-}"
[ -n "${PKEXEC_UID:-}" ] && ADMIN=$(id -nu "$PKEXEC_UID")
if ((SYSTEM)) && [ -n "$ADMIN" ] && [ "$ADMIN" != root ]; then
    runuser -u "$ADMIN" -- bash -c "$(declare -f build); build"      # no root-owned files in your copy
else
    build
fi

# ---- program and data
mkdir -p "$DEST"
rm -rf "${DEST:?}/data" "${DEST:?}/lockscreen"
rm -rf "${DEST:?}/web" "${DEST:?}/__pycache__" "$DEST/server.py" "$DEST/setup_user.py" "$DEST/lockshell.py"   # before 2.0
install -m 755 -s build/bar-screen-dashboard "$DEST/bar-screen-dashboard.new"
mv -f "$DEST/bar-screen-dashboard.new" "$DEST/bar-screen-dashboard"      # works while the old one runs
cp -r data "$DEST/data"
mkdir -p "$DEST/lockscreen"
cp lockscreen/*.py "$DEST/lockscreen/"

# ---- lock screen wallpaper plugin (draws the clock on the bar screen while locked)
if command -v kwriteconfig6 >/dev/null; then
    mkdir -p "$WALLDIR"
    rm -rf "${WALLDIR:?}/org.kde.barscreenlock"
    cp -r lockscreen/wallpaper "$WALLDIR/org.kde.barscreenlock"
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
[ -L "$UNITDIR/$NAME.service" ] && rm -f "$UNITDIR/$NAME.service"        # masked by ./uninstall.sh: turn it on again
sed "s|@APPDIR@|$DEST|g" systemd/$NAME.service >"$UNITDIR/$NAME.service"
mkdir -p "$APPS"
sed "s|@APPDIR@|$DEST|g" systemd/$NAME.desktop >"$APPS/$NAME.desktop"      # lets it move the pointer (BAR_SLEEP_CLOCK)
if ((SYSTEM)); then
    chmod -R a+rX "$DEST" "$WALLDIR/org.kde.barscreenlock" "$CONF" "$APPS/$NAME.desktop" 2>/dev/null || true
    systemctl --global enable $NAME.service
    echo "Installed for every account. Each one gets it at their next login (or now with:"
    echo "  systemctl --user daemon-reload && systemctl --user restart $NAME)"
    echo "Settings for everyone: $CONF/config.env; per user: ~/.config/$NAME/config.env"
    for u in /home/*/.config/systemd/user/$NAME.service; do
        [ -e "$u" ] && echo "Note: $u is a single-user install and overrides this one for that account;" \
                             "that user can run ./uninstall.sh (keeps settings) to switch over."
    done
else
    if [ -z "${WAYLAND_DISPLAY:-}" ]; then echo "Note: this isn't a Wayland session; the dashboard will start in the next one that is."; fi
    systemctl --user daemon-reload
    systemctl --user enable $NAME.service >/dev/null 2>&1
    systemctl --user restart $NAME.service
    echo "Installed. Settings: $CONF/config.env (then: systemctl --user restart $NAME)"
fi
((LOCK)) && echo "The lock screen clock turns on from each account's next login after this one."
exit 0
