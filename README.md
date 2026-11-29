# spotlightd

Linux support for the **Logitech Spotlight** presentation remote, aiming at
feature parity with Logitech's Windows "Presentation" application. Written
from scratch from a reverse-engineered protocol; no Logitech software is
needed.

Three programs:

- **`spotlightd`** — a small daemon that talks to the remote over HID++,
  turns its hold and double-click events into input, and publishes them on a
  local socket. C++20, no dependencies beyond the kernel headers.
- **`spotlight-overlay`** — draws the on-screen pointer (highlight, magnifier,
  laser) while the main button is held. Qt 6.
- **`spotlight-settings`** — a settings window for both, listed in the
  application launcher as "Spotlight Remote". Qt 6.

Not affiliated with or endorsed by Logitech. "Logitech" and "Spotlight" are
trademarks of their owner.

## What works

| Feature | Status |
|---|---|
| Next / Back / click / cursor | Native; these work without this project |
| Hold main button: highlight, magnifier or laser pointer | Yes |
| Double-click main button: switch pointer mode | Yes |
| Hold Next / Back + move: scroll, volume, or a keystroke | Yes |
| Vibration | Command only (`spotlightd ctl vibrate`) |
| Battery level | Yes (`spotlightd ctl status`) |
| Presentation timer with vibration alerts | Not yet |
| Setting pointer speed on the device | Not yet |
| Settings window | Yes (`spotlight-settings`, "Spotlight Remote" in the app launcher) |
| Bluetooth connection | Not yet (USB receiver `046d:c53e` only) |

### Desktop support for the overlay

| Environment | Highlight / laser | Magnifier |
|---|---|---|
| KDE Plasma, Wayland | Yes | Live |
| Wayland compositors with layer-shell (Sway, Hyprland, COSMIC, ...) | Expected to work, untested | Not available |
| X11, any desktop | Implemented, untested on a real X11 session | Still frame |
| GNOME, Wayland | Not supported yet | Not supported yet |

Development and testing so far happened on one machine: Fedora 44, KDE Plasma
6.8 on Wayland, a single display. The daemon itself does not depend on the
desktop.

"Live" means the lens keeps showing what is happening underneath it. That
needs the compositor to leave the overlay out of screen captures, which only
KWin offers; elsewhere the lens magnifies a frame taken when the hold started.

## Install

### From a package

Releases carry a `.deb` and an `.rpm`. They are dynamically linked: the
package manager installs the distribution's own Qt alongside.

```
sudo apt install ./spotlightd_*.deb      # Debian 13 or newer, Ubuntu 25.04 or newer
sudo dnf install ./spotlightd-*.rpm      # Fedora 43 or newer
```

The package installs the programs, the udev rule, the systemd user units and a
"Spotlight Remote" entry in the application launcher.
There is nothing to enable: plug in the receiver and the daemon and overlay
start in your session; unplug it and they stop. See
[Starting and stopping](#starting-and-stopping).

Each package is built on the oldest release listed and runs on newer ones;
older releases lack the Qt 6 build of LayerShellQt and need a source build.

### From source

#### 1. Dependencies

Fedora:

```
sudo dnf install gcc-c++ cmake qt6-qtbase-devel layer-shell-qt-devel
```

Other distributions need the equivalents: a C++20 compiler, CMake 3.20 or
newer, Qt 6 (Gui, Widgets, Network, DBus) and LayerShellQt. On Debian/Ubuntu these
should be `g++ cmake qt6-base-dev liblayershellqtinterface-dev`; on Arch,
`gcc cmake qt6-base layer-shell-qt` (neither was tried). Without Qt only the
daemon is built; without LayerShellQt the overlay is X11-only.

#### 2. Build and install

```
cmake -S . -B build -DCMAKE_INSTALL_PREFIX=$HOME/.local
cmake --build build -j
ctest --test-dir build
cmake --install build
```

Choose the prefix at configure time: the service files are generated with the
full path of the binaries. `$HOME/.local` needs no root; make sure
`~/.local/bin` is on your `PATH` if you want to run the programs by name.

#### 3. Device permissions

The daemon needs access to the receiver's hidraw node and to `/dev/uinput`.
Install the udev rule, then unplug and replug the receiver:

```
sudo cp udev/70-spotlight.rules /etc/udev/rules.d/
sudo udevadm control --reload
sudo udevadm trigger
```

#### 4. Start it

Try it in two terminals first:

```
spotlightd --verbose
spotlight-overlay
```

Press a button on the remote to wake it; the daemon prints
`remote online: SPOTLIGHT, battery NN%`. Stop both again, then let systemd
take over:

```
systemctl --user daemon-reload
```

and replug the receiver. From then on it starts by itself; see
[Starting and stopping](#starting-and-stopping).

#### Uninstall

```
systemctl --user stop spotlightd.service
xargs rm -f < build/install_manifest.txt
sudo rm /etc/udev/rules.d/70-spotlight.rules
```

## Starting and stopping

The udev rule asks the systemd instance of the logged-in user to start
`spotlightd.service` when the receiver appears. That unit pulls in
`spotlight-overlay.service`, and the daemon exits when the receiver is removed,
which stops the overlay too. Nothing runs while the receiver is unplugged, and
no `systemctl enable` is needed.

```
systemctl --user status spotlightd spotlight-overlay    # what is running
systemctl --user stop spotlightd                         # stop both until the next plug-in
systemctl --user mask spotlightd                         # never start automatically
```

If the receiver is already plugged in when you log in, the daemon starts with
your session and the overlay follows once the desktop is up.

## Using the remote

| Action | Result |
|---|---|
| Hold the main button and move | Pointer overlay in the current mode |
| Double-click the main button | Next pointer mode (shown briefly) |
| Hold Next and move up / down | Scroll |
| Hold Back and move up / down | Volume |
| Short press of any button | Unchanged: click, Right arrow, Left arrow |

`spotlight-overlay --preview 5` shows the overlay for five seconds without the
remote; add `--mode highlight|magnify|laser` to pick the mode.

## Configuration

### Settings window

Open **Spotlight Remote** from the application launcher, or run
`spotlight-settings`.

- **Pointer** — which modes double-click cycles through, the starting mode,
  circle size, highlight darkness, magnifier zoom, laser colour and size.
  *Apply and Preview* shows the result at the mouse pointer for three seconds.
- **Buttons** — what double-click and holding Next or Back do, and the pointer,
  scroll and volume speeds.
- **Device** — receiver, remote and battery status, and a vibration test.

*Apply* writes the two files described below and the running daemon and
overlay pick the changes up immediately. Comments in hand-edited files are not
kept when the window saves them.

### Files

Both files are optional. Annotated examples with every key and its default are
in [`examples/`](examples).

**`~/.config/spotlightd/config`** — the daemon. After editing by hand, run
`spotlightd ctl reload`.

| Key | Default | Meaning |
|---|---|---|
| `double_click` | `none` | Key or chord to tap on double-click, e.g. `KEY_B`. `none` leaves it to the overlay's mode switch |
| `hold_next` | `scroll` | `none`, `scroll`, `volume` or `key:<KEY>` |
| `hold_back` | `volume` | Same choices. `key:KEY_B` blanks the screen in most presentation programs |
| `pointer_scale` | `1.0` | Cursor speed while the main button is held |
| `scroll_divisor` | `60` | Motion per wheel click; larger is slower |
| `volume_divisor` | `150` | Motion per volume step; larger is slower |

Key names are Linux input names (`KEY_B`, `KEY_F5`, `KEY_PAGEDOWN`, ...);
chords are joined with `+`, as in `KEY_LEFTCTRL+KEY_L`.

**`~/.config/spotlightd/overlay.conf`** — the overlay, which reloads the file
by itself when it changes.

| Key | Default | Meaning |
|---|---|---|
| `mode` | `highlight` | Mode at start-up |
| `modes` | `highlight, magnify, laser` | Modes a double-click cycles through, in order |
| `radius` | `150` | Highlight and magnifier radius, logical pixels |
| `dim` | `0.65` | Highlight: darkness of the rest of the screen, 0 to 1 |
| `zoom` | `2.0` | Magnifier factor |
| `live_magnify` | `true` | Use the live lens where the compositor allows it |
| `laser_color` | `#ff1e1e` | Laser dot colour |
| `laser_size` | `16` | Laser dot diameter, logical pixels |

## Controlling the daemon

```
spotlightd ctl status                       # receiver, remote, battery
spotlightd ctl reload                       # re-read the configuration file
spotlightd ctl vibrate [length] [intensity] # length 0-10, intensity 25-255
spotlightd ctl monitor                      # stream events as JSON lines
```

The same socket (`$XDG_RUNTIME_DIR/spotlightd.sock`) is what the overlay
listens to: send `subscribe` and read one JSON object per line
(`hold_start`, `hold_move`, `hold_end`, `double_click`, `battery`, `online`,
`offline`).

## Troubleshooting

- **`cannot open receiver ... Permission denied`** — the udev rule is not
  installed, or the receiver was not replugged afterwards.
- **`fatal: open /dev/uinput`** — same rule; it also covers uinput.
- **Nothing happens when holding the button** — the remote sleeps when idle;
  press a button and check `spotlightd ctl status` shows `"online":true`.
- **Nothing starts when the receiver is plugged in** — check that the udev rule
  is the current one (it must contain `SYSTEMD_USER_WANTS`) and that
  `systemctl --user cat spotlightd` finds the unit; after a source install run
  `systemctl --user daemon-reload`.
- **The cursor moves but no overlay appears** — the overlay is not running;
  see `systemctl --user status spotlight-overlay`.
- **`spotlightd is already running`** — one daemon per session. Also stop it
  before using the tools in `lab/`, which talk to the remote directly.
- **Logs** — when started by systemd: `journalctl --user -u spotlightd -u spotlight-overlay`.

## Known limitations

- The cursor jumps by one small step when a hold is released; the remote sends
  one stray motion report at that moment.
- The pointer mode chosen by double-click is not remembered across an overlay
  restart; it starts in the configured `mode`.
- The overlay hides the cursor in every mode.
- If KWin restarts while the overlay is running, the live magnifier loses its
  capture exclusion until the overlay is restarted.
- Sleep/wake and unplug/replug of the receiver are handled in code but have
  had little testing.

## How it works

The receiver shows up as an ordinary keyboard and mouse, which is why the
basic buttons work everywhere. Everything else goes through its third,
vendor-specific interface, which speaks Logitech's HID++ 2.0 protocol:

- The daemon asks the remote to *divert* four controls (feature `0x1B04`).
  Diverted controls report a **hold** over HID++, together with a raw motion
  stream, instead of doing nothing. Short presses are never diverted.
- While the main button is held and diverted the remote stops sending normal
  mouse motion, so the daemon re-injects it through a virtual input device
  (uinput). Scroll, volume and keystrokes go out the same way.
- Diversions are volatile. The daemon releases them on exit and re-applies
  them when the remote wakes up or reconnects.
- The overlay is a separate process so the daemon stays free of any display
  dependency. On Wayland it is a layer-shell surface that exists only for the
  duration of a hold.

The full protocol notes, with the captures they are based on, are in
[`docs/reverse-engineering-notes.md`](docs/reverse-engineering-notes.md).

## Repository layout

| Path | Contents |
|---|---|
| `daemon/` | `spotlightd` and its replay test |
| `overlay/` | `spotlight-overlay` |
| `settings/` | `spotlight-settings`, the settings window |
| `udev/` | Device permission rule |
| `examples/` | Annotated configuration files |
| `docs/` | Protocol notes and the raw captures the tests replay |
| `lab/` | Python tools used for the reverse engineering; see [`lab/README.md`](lab/README.md) |
| `packaging/`, `.github/` | Package scripts and the workflow that builds the `.deb` and `.rpm` |

## Development

```
cmake -S . -B build && cmake --build build -j && ctest --test-dir build
python3 -m unittest discover -s lab/tests
```

The daemon's test replays captures recorded from a real remote
(`docs/captures/`) through the decoder and the input mapper, so protocol
changes can be checked without the hardware.

### Packages and releases

The **Packages** workflow builds, tests and install-checks both packages in
Debian and Fedora containers. Run it from the Actions tab to get the packages
as run artifacts. To publish a release, set the version in `VERSION`, commit,
and push a matching tag (`v0.1.0` for `0.1.0`).

The same script runs locally with podman or docker:

```
mkdir -p dist
podman run --rm -v "$PWD":/src:ro -v "$PWD/dist":/out debian:13 \
    sh /src/packaging/build-in-container.sh deb
podman run --rm -v "$PWD":/src:ro -v "$PWD/dist":/out fedora:43 \
    sh /src/packaging/build-in-container.sh rpm
```

(On SELinux systems add `--security-opt label=disable`.)

## License

[MIT](LICENSE). The Qt libraries the overlay and settings window link against
at run time are the distribution's own and carry their own licences.
