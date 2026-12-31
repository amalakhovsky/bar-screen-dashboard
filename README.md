# Bar Screen Dashboard

Turn a small, wide secondary screen (those 1920×480 "bar" displays, or any panel
at least 3:1) into a music dashboard: what's playing, with cover art and progress,
over a calm [Milkdrop](https://en.wikipedia.org/wiki/MilkDrop)-style visualizer that
moves to whatever your computer is playing. When nothing is playing it shows a quiet
clock with the date and outside temperature.

![Dashboard on a 1920x480 bar screen while music plays](screenshots/playing.jpg)

## What it does

- **Now playing** from any app that reports to the desktop (MPRIS): Spotify, browsers
  (YouTube, etc.), most music players. Cover art, title, artist, progress.
- **Visualizer**: [projectM](https://github.com/projectM-visualizer/projectm) (the open
  source Milkdrop engine) with a hand-picked list of calm, flowing presets, changing every
  couple of minutes with a slow crossfade. An automatic dimmer keeps bright presets
  from glaring in a dark room, and a preset that goes black is skipped.
- **Spectrum bars** over the visualizer (can be turned off), never taller than half
  the screen.
- **Hears the output, not the microphone**: it listens to a digital copy of what your
  speakers/headphones play. With Bluetooth headphones it delays the visuals to match
  their lag.
- **Small clock and outside temperature** in the corner.
- **Next calendar event** under the date (or the corner clock), pulsing at its reminder
  in step with the [Next Event](https://github.com/amalakhovsky/plasma-next-event) panel widget, if you use it.
- **Hands-off**: starts with your session, appears when the screen is connected and
  disappears when it's unplugged; stays put when you switch virtual desktops; never
  steals keyboard focus; pauses while the session is locked or the monitors are asleep.
- **Light**: one small native C++ program, no browser. About a tenth of one CPU core while
  music plays, 1% when idle, nothing while locked (2014 laptop CPU, GTX 970).
- **Lock screen clock** (optional, KDE Plasma): while locked, the bar screen shows the
  same clock, date and temperature instead of a squeezed lock screen.

- **Sleep clock** (optional, KDE Plasma): some bar screens never turn their backlight off. When
  your monitors go to sleep, this one can keep showing the clock while the others sleep.

## Requirements

- Linux with a **Wayland** session whose compositor supports `wlr-layer-shell`: KDE Plasma,
  Sway, Hyprland and most others, but not GNOME
- PipeWire or PulseAudio, OpenGL 3.3
- The lock screen clock is for **KDE Plasma 6** and needs Python 3

Version 1 (the last commit before `src/` appeared) ran on X11, in a Chrome window.

## Install

It is built from source. On Debian/Ubuntu, first:

```sh
sudo apt install build-essential cmake git pkg-config libwayland-dev libwayland-bin \
  wayland-protocols libegl-dev libopengl-dev libglib2.0-dev libpango1.0-dev \
  libgdk-pixbuf-2.0-dev libpulse-dev libcurl4-openssl-dev
```

Then:

```sh
git clone https://github.com/amalakhovsky/bar-screen-dashboard
cd bar-screen-dashboard
./install.sh               # just for you
./install.sh --lock-clock  # plus the lock screen clock (KDE Plasma)
```

It installs to `~/.local/share/bar-screen-dashboard` and runs as the systemd user service
`bar-screen-dashboard`. The lock screen clock starts working from your next login.

```sh
systemctl --user restart bar-screen-dashboard    # start, or restart after changing settings
systemctl --user stop bar-screen-dashboard       # stop until the next login
journalctl --user -u bar-screen-dashboard        # what it's doing
```

### For every account on the computer

```sh
sudo ./install.sh --system               # or: sudo ./install.sh --system --lock-clock
```

This installs to `/usr/local/share/bar-screen-dashboard` and enables the service for
all users (`systemctl --global`). Nothing is written into anyone's home as root: each
account sets up its own lock clock at its next login. Shared settings go in
`/etc/bar-screen-dashboard/config.env`; a user's own
`~/.config/bar-screen-dashboard/config.env` wins over it. A user who doesn't want it
runs `./uninstall.sh`, which turns it off for that account only.

### Update and remove

To update, `git pull` and run the same install command again. To remove,
`./uninstall.sh` (`--purge` also deletes settings); for a
system-wide install, each user runs `./uninstall.sh` and then an admin runs
`sudo ./uninstall.sh --system`.

## Settings

`~/.config/bar-screen-dashboard/config.env` (system-wide install: also
`/etc/bar-screen-dashboard/config.env`), then `systemctl --user restart bar-screen-dashboard`:

| Setting | Default | Meaning |
|---|---|---|
| `BAR_SCREEN` | `auto` | `auto` = first screen at least `BAR_MIN_RATIO` times wider than tall; or an output name (`HDMI-A-1`); or part of the monitor's own name |
| `BAR_MIN_RATIO` | `3` | How wide counts as a bar screen |
| `BAR_LAYER` | `bottom` | `bottom` = windows you move there cover the dashboard; `top` = it covers them |
| `BAR_CLOCK` | `auto` | `24`, `12`, or `auto` (your locale) |
| `BAR_LAT`, `BAR_LON` | empty | Location for the temperature; empty = reuse the [Weather Glance](https://github.com/amalakhovsky/plasma-weather-glance) widget's location, if present |
| `BAR_UNITS` | `auto` | `celsius`, `fahrenheit`, or `auto` (Weather Glance's setting, else your locale) |
| `BAR_LOCK_CLOCK` | `0` | `1` = clock and temperature on the bar screen while locked (KDE Plasma 6; from the next login) |
| `BAR_SLEEP_CLOCK` | `0` | `1` = keep the bar screen on while the other monitors sleep (KDE Plasma 6; see below) |
| `BAR_EVENTS` | `1` | Show the next event (today's, or tomorrow's first) from the [Next Event](https://github.com/amalakhovsky/plasma-next-event) widget, if installed; `0` = off |
| `BAR_QUERY` | empty | Extra options, joined with `&`: `bars=0` (no bars), `debug`, `force=playing`, `cycle=12` (preview presets quickly), `demo` (made-up track and cover art, for screenshots) |

Presets are the `.milk` files in `data/presets`: add or delete some and install again. Timing and
brightness are constants at the top of `src/visualizer.h`.

## How it works

A layer-shell surface is pinned to the bar screen's output, between the wallpaper and normal
windows (`src/window.cpp`). Everything is drawn with OpenGL (`src/scene.cpp`); text and cover
art are drawn once with cairo/pango and kept as textures. Players are followed over D-Bus
(MPRIS) and sound is captured from the *monitor* of the current output (`src/media.cpp`,
`src/audio.cpp`), both driven by change notifications rather than polling. Frames are paced by
the compositor, 30 a second with music and 12 without; the visualizer is loaded only while
something plays. `kill -USR1` saves a screenshot to `~/.cache/bar-screen-dashboard/`.

Normal programs can't draw over the lock screen, so the lock clock uses a lock screen
wallpaper plugin that draws the clock on wide screens (and your usual image on the
others), and a copy of Plasma's lock screen code that hides Plasma's own clock on wide
screens only. That copy is rebuilt from your installed Plasma at every login; if a
Plasma update changes the code too much, it falls back to Plasma's original.

### Sleep clock

KWin puts all screens to sleep or none, so with `BAR_SLEEP_CLOCK=1` the dashboard waits until
they are asleep (after your usual power settings), disables the other monitors, which keeps them
asleep, and wakes the bar screen. The first key or mouse movement turns the others back on with
the same position and priority; KWin puts the windows back. It also moves the pointer to the main
monitor, so the lock screen asks for the password there, and for a few seconds it corrects the
layout if KDE's power manager sends KWin an outdated one while undimming. The bar screen is never
restored as the main screen. To move the pointer, the installer adds a hidden
`bar-screen-dashboard.desktop` that lets the program send pointer input to KWin. What to restore is saved to
`~/.local/state/bar-screen-dashboard/sleeping-monitors` first, and is also restored when the
program stops, crashes or starts. If a monitor ever stays dark, this turns it on (use its name
from `kscreen-doctor -o`):

```sh
kscreen-doctor output.HDMI-A-1.enable
```

## Privacy

Everything stays on your machine; nothing listens on the network. The only outside requests are
the temperature (every 15 minutes) from [Open-Meteo](https://open-meteo.com) for the configured
location, and cover art when a player gives a web address for it (Spotify does).

## Credits and license

GPL-3.0-or-later. Built with [projectM](https://github.com/projectM-visualizer/projectm)
(LGPL-2.1) and [JSON for Modern C++](https://github.com/nlohmann/json) (MIT), downloaded during
the build. The presets in `data/presets` are by the authors in their file names, and the
textures come from projectM's Milkdrop texture pack; they have circulated freely with Milkdrop
for two decades without a formal license.
The files in `protocols/` have their own licenses inside.
