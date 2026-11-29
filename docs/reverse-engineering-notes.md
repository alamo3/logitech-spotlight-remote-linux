# Logitech Spotlight — reverse-engineering notes

A chronological lab notebook: each section records what was measured at the
time, and later sections correct earlier ones where marked. The raw captures
behind the claims are in `captures/`. `/dev/hidraw3..5` are simply the node
numbers the receiver had on the machine used; the tools autodetect them.

## Live HID++ feature table

Captured from the hardware on this machine (see `lab/tools/hidpp_dump.py`,
raw capture in `feature-table.json`).

| field | value |
|---|---|
| Device name (feature `0x0005`) | `SPOTLIGHT` |
| Receiver | `046d:c53e` "Logitech USB Receiver", bcdDevice `4101`, 3 interfaces |
| HID++ channel | `/dev/hidraw5` = interface `1.2`, vendor usage page `0xFF00` |
| Report IDs | `0x10` short (6 data), `0x11` long (19 data), `0x20`/`0x21` notifications |
| Device index | `1` |
| Ping reply | `11 01 00 1a 04 18 5a` → protocol bytes `04 18` |
| Battery | 100 %, next report 75 %, status `0x01` (charging) |
| Pointer speed | `0x14` (20) |

## Framing quirks verified against this firmware

All of these are standard HID++ 2.0 behaviour (Solaar and the kernel's
`hid-logitech-hidpp` do the same); they are listed because the early probe
scripts got them wrong:

1. **Feature IDs are big-endian on the wire.** `Root.getFeature(0x0001)` is sent
   as `10 01 00 0a 00 01 00` (hi, lo). Sent little-endian it silently returns
   index `0x00`. Same for `FeatureSet.getFeatureID` replies: bytes `1D 4B` mean
   feature `0x1D4B`, not `0x4B1D`.
2. **Short requests get long replies.** The device answers 7-byte requests with
   20-byte `0x11` frames, so a reader must not filter on report ID.
3. **Error sub-ids differ by origin.** The receiver uses the standard `0x8F`
   (`10 01 8f 00 1d 09 00`), the device uses `0xFF`
   (`11 01 ff 04 0a 07` = feature `0x04`, func `0x0a`, error `0x07`).
4. Requests use a non-zero software id (`0x0a`); notifications arrive with
   software id `0` and must not be matched as replies.
5. The receiver implements only shallow HID++1.0 registers `0x00`–`0x03`.
   Register `0xB5`/`0xB3` (Unifying pairing/activity info) are **not**
   implemented (`error 0x01`), so this dongle is a reduced Lightspeed-class
   receiver, not a Unifying one.

## Feature table

`FeatureSet` lives at index `0x01`: `fn0` = count, `fn1` = `getFeatureID(index)`.
Count = 26 (+ index 0).

| idx | feature | type | name | notes |
|----:|---------|------|------|-------|
| 0 | `0x0000` | 00 | ROOT | `fn0` getFeature, `fn1` ping |
| 1 | `0x0001` | 00 | FEATURE_SET | |
| 2 | `0x0003` | 00 | DEVICE_FW_VERSION | `fn0`=3 entities, `fn1`=getEntityInfo |
| 3 | `0x0005` | 00 | DEVICE_NAME | `fn1`=getName(offset) → `SPOTLIGHT` |
| 4 | `0x1D4B` | 00 | WIRELESS_DEVICE_STATUS | |
| 5 | `0x0020` | 00 | RESET | the Windows app's SDK calls this `ConfigChange` |
| 6 | `0x1000` | 00 | BATTERY_STATUS | `fn0` = `[pct, next_pct, status]` |
| 7 | `0x1B04` | 00 | REPROG_CONTROLS_V4 | 6 controls, see below |
| 8 | `0x2005` | 00 | SWAP_BUTTON_CANCEL | |
| 9 | `0x1A00` | 00 | **PRESENTER_CONTROL** | vibration/timer channel |
| 10 | `0x2205` | 00 | POINTER_SPEED | `fn0` = current level `0x14` |
| 11 | `0x1870` | 60 | *(hidden)* | |
| 12 | `0x1A01` | 00 | **SENSOR_3D** | 3D sensor streaming |
| 13 | `0x00C2` | 00 | DFUCONTROL_SIGNED | firmware update |
| 14 | `0x1803` | 60 | *(hidden)* | |
| 15 | `0x1805` | 60 | OOBSTATE | hidden |
| 16 | `0x1806` | 60 | CONFIG_DEVICE_PROPS | hidden |
| 17 | `0x1811` | 60 | *(hidden)* | |
| 18 | `0x1830` | 60 | *(hidden)* | |
| 19 | `0x1890` | 60 | *(hidden)* | |
| 20 | `0x1891` | 60 | *(hidden)* | |
| 21 | `0x18A1` | 60 | *(hidden)* | |
| 22 | `0x1DF3` | 60 | *(hidden)* | |
| 23 | `0x1E00` | 40 | *(hidden)* | |
| 24 | `0x1EB0` | 60 | *(hidden)* | |
| 25 | `0x1861` | 60 | *(hidden)* | |
| 26 | `0x1850` | 60 | *(hidden)* | |

Type byte bit 6 = *software hidden*, bit 7 = *obsolete*.

## Reprogrammable controls (`0x1B04`)

`fn0` = 7, `fn1(index)` = `getCidInfo`, reply layout
`[cid_hi, cid_lo, task_hi, task_lo, flags, pos, group, gmask, extra]`
(`extra` bit 0 = raw X/Y capable). **Index 0 was never dumped**, so one of the
seven controls is still unknown.

| idx | CID | task | flags |
|----:|-----|------|-------|
| 1 | `0x00D8` | `0x00B7` | `0x34` — main button **hold** (short click is not reported here) |
| 2 | `0x00DF` | `0x00BE` | `0x34` — double click |
| 3 | `0x00D9` | `0x00B6` | `0x34` |
| 4 | `0x00DA` | `0x00BC` | `0x34` — Next **hold** (short press is not reported here) |
| 5 | `0x00DB` | `0x00B8` | `0x34` |
| 6 | `0x00DC` | `0x00BD` | `0x34` — Back **hold** |

CIDs `0xD8`, `0xDA`, `0xDC`, `0xDF` match the values Projecteur documents for
click/next/back/double-click; `0xD9` and `0xDB` are not documented anywhere I
found.

## Presenter control (`0x1A00`)

| call | reply payload |
|---|---|
| `fn0` | `00 03 00` |
| `fn1`, `fn2` | `00 00 00` |
| `fn3` | `00 00 3c 02 00 00 00 ff ff` |
| `fn4`–`fn7` | error `0x07` (invalid function) |

`fn1` is the vibration path Projecteur uses:
`{0x10, 0x01, 0x09, 0x1d, len, 0xE8, intensity}` where the 4th byte is
`fn<<4 | swid`. `fn3`'s `0x3c` (60) and `0xff 0xff` look like timer/level limits.

Live (2026-11-29): `fn1 [03 e8 80]` and `fn1 [08 e8 ff]` are both ACKed with an
all-zero reply and no error (`Spotlight.vibrate`, `spotlight_reader.py vibrate`).

## Live re-check, 2026-11-29

* Full revert `0x22` reads back `0x00` for `0xD8` and `0xDF` — confirmed.
* Control index 0 is CID `0x0050`, task `0x0038` (standard left click), flags
  `0x34`. `getCidInfo` byte 8 (raw X/Y capable) is `1` for `0xD8`, `0xDA` and
  `0xDC` only.
* Battery sends an unsolicited HID++ event when the level changes:
  `11 01 06 00 19 05 00` = 25 %, next 5 %, discharging.
* Firmware: `BOT 26.01` build `0015`, `MPO 01.01` build `0032`.
* One `info` run right after the remote woke returned index 4 for
  `Root.getFeature(0x0001)`; it did not reproduce. Requests now rotate the
  software id so a stale reply cannot match, but the cause is unconfirmed.

## Sensor 3D (`0x1A01`)

`fn0` → zeros, `fn1` → `08 01 90 04`. This is the feature that is completely
undocumented publicly and the one a Linux port would still have to map.

## How this matches the Windows app

`LogiPresentation.exe` ("Guru" 1.60.33) implements exactly six generic feature
classes in its `devio` layer — `Feature0000Root`, `Feature0001FeatureSet`,
`Feature0003FirmwareInfo`, `Feature0005DeviceNameType`, `Feature0020ConfigChange`,
`Feature1D4BWirelessStatus` — which are precisely indexes 0, 1, 2, 3, 5 and 4
above. Everything else (`0x1A00`, `0x1A01`, `0x1B04`, `0x2205`, `0x2005`) it
sends as raw byte vectors through `IFeature::FeatureReport`, which is why the
Spotlight's command semantics cannot be read out of that binary.

## Reproducing

```bash
# install udev/70-spotlight.rules first (see the README)
python3 lab/tools/spotlight_reader.py info               # identity, feature table, divert state
python3 lab/tools/hidpp_dump.py --node /dev/hidrawN      # raw feature table dump
```

---

# Live capture: what the device actually sends while presenting

180 s capture during pointer use / Next / Back / click / double-click
(`lab/tools/sensor3d_capture.py`, saved as `captures/default-180s.log`, summary in
`capture-session-summary.txt`).

| interface | frames | content |
|---|---|---|
| `hidraw5` (vendor, HID++) | **0** | completely silent for the whole session |
| `hidraw3` (interface 1.0) | 26 | keyboard: `0x4F` = Right arrow = **Next**, `0x50` = Left = **Back**, each with a release |
| `hidraw4` (interface 1.1) | 1077 | report `0x02`: 16 button bits + 12-bit relative X + 12-bit relative Y + wheel + pan, ~100 Hz |

Pointer motion decoded from report `0x02`: X range `-39..36`, Y `-15..37` per
sample — ordinary relative mouse deltas.

## Conclusions

1. **`SENSOR_3D` (`0x1A01`) does not stream motion to the host.** The 3D sensor
   feeds the HID pointer report inside the device firmware; the host only ever
   sees relative mouse deltas. Nothing about `0x1A01` needs reversing to make
   the pointer work.
2. **The device never speaks HID++ unprompted.** Across 180 s of real use the
   vendor interface carried zero frames, so notifications are opt-in.
3. ~~The big button is invisible by default.~~ **Superseded:** this capture
   simply contains no short clicks. A short click is a native `BTN_LEFT`
   (`captures/divert.log`, 17:25:07, undiverted). The 1077 motion frames were
   sent while the button was *held*, with no button bit set. Only double-click
   and hold start/end need diversion.
4. Therefore on Linux the complete event surface is: evdev arrows + evdev mouse
   deltas for the default behaviour, and HID++ diversion (`0x1B04`) if you want
   click / double-click / hold events.

## Divert command (to verify)

Projecteur documents these as what Logitech's own software sends — long report,
feature index of `0x1B04`, function nibble `3`, software id `0x0d`:

```
click       11 01 07 3d 00 d8 33
double-click11 01 07 3d 00 df 03
next hold   11 01 07 3d 00 da 33
back hold   11 01 07 3d 00 dc 33
```

Layout: `[report 0x11][dev][featIdx][fn<<4|swid][cid_hi][cid_lo][flags]`.
Sending flags `0x00` for a CID reverses the diversion.

---

# Verified: diverted click / double-click / hold-move wire format

Experiment: diverted CIDs `0xD8` (click) and `0xDF` (double-click), then clicked
3×, double-clicked 3×, and held+moved twice. 418 HID++ frames captured
(`lab/tools/sensor3d_capture.py`, saved as `captures/divert.log`).

## Divert command `setCidReporting` — feature `0x1B04`, function 3

```
11 01 07 3d <cid_hi> <cid_lo> <flags>          (20-byte long report)
```

This is the standard `0x1B04` flag byte: each setting has a *valid* bit one
position higher, and a setting whose valid bit is clear is left unchanged.

| bit | meaning |
|---|---|
| `0x01` / `0x02` | divert / divert valid |
| `0x04` / `0x08` | persistent divert / valid |
| `0x10` / `0x20` | raw X/Y / raw X/Y valid |

That is why a write of `0x00` is ACKed and changes nothing.

| action | frame | read-back (fn2) |
|---|---|---|
| divert click | `11 01 07 3d 00 d8 33` | `0x11` |
| divert double-click | `11 01 07 3d 00 df 03` | `0x01` |
| partial revert (as captured) | `11 01 07 3d 00 d8 02` | `0x10` — divert off, **raw X/Y left on** |
| partial revert (as captured) | `11 01 07 3d 00 df 02` | `0x00` |
| **full revert** (what the library sends; not yet run live) | `11 01 07 3d 00 d8 22` | expect `0x00` |

Requested `0x33` reads back as `0x11` because read-back carries only the setting
bits, not the valid bits.

## Notification formats (func byte `0x00` = notification, software-id bit 3 clear)

**Control event — press then release:**

```
11 01 07 00 00 df 00 ...   click/double-click pressed   (CID big-endian at [4:6])
11 01 07 00 00 00 00 ...   released
```

**Raw X/Y while held — func byte `0x10`:**

```
11 01 07 10 <x_hi> <x_lo> <y_hi> <y_lo> 00 ...
```

`X` and `Y` are **int16 big-endian**. Observed ranges ±127 / ±116 at ~100 Hz
(333 frames in 3.4 s). Projecteur reads only the low byte of each; the full
int16 is the correct interpretation.

## Event map observed end to end

| physical action | HID (evdev) | HID++ |
|---|---|---|
| Next | `0x4F` Right arrow, iface 1.0 | — |
| Back | `0x50` Left arrow, iface 1.0 | — |
| pointer move | report `0x02` rel X/Y, iface 1.1, ~100 Hz | — |
| single click | `BTN_LEFT` press/release, iface 1.1 | — (even with `0xD8` diverted) |
| double click | **nothing** | `00 df` … `00 00` *only when diverted* |
| hold main button | nothing | `00 d8` … `00 00` *only when diverted* |
| hold + move, undiverted | pointer deltas, no button bit | — |
| hold + move, diverted with raw X/Y | **nothing** (0 frames during both holds) | raw X/Y stream, ~100 Hz |

The cursor only ever moves while the main button is held, so diverting `0xD8`
with raw X/Y takes the cursor away from the OS; the host must re-inject it.

## Consequences for a Linux implementation

* Pointer, page keys and single click need **no HID++ at all** — evdev is enough.
* Double-click and knowing *when* the button is held (needed to show an overlay)
  require the `0x1B04` diversion above; revert with both valid bits (`0x22`).
* While diverted, raw X/Y must be re-injected as cursor motion (`Mapper` does
  this by default). The raw-to-native scale is not calibrated yet.
* `SENSOR_3D` (`0x1A01`) is never involved.

---

# Verified: hold Next / hold Back (`captures/hold-next-back.log`, 2026-11-29)

Guided capture with `lab/tools/capture_holds.py`, five phases.

| phase | result |
|---|---|
| native, short press | arrow key press + release ~56–64 ms apart (the key is sent on button release) |
| native, hold + move | no motion, no HID++; the 8 s phase holds a single `Left` tap with a 1 ms press/release gap, so what a native hold emits is still ambiguous |
| diverted (`0x11`), short press | **still native arrows** — 2× Right, 2× Left, nothing on HID++ |
| diverted, hold Next + move | `00 da` → 347 raw X/Y frames → `00 00`; no key, no pointer motion |
| diverted, hold Back + move | `00 dc` → 435 raw X/Y frames → `00 00` |

So `0xDA` / `0xDC` behave exactly like `0xD8`: the HID++ event is the *hold*,
short presses are unaffected by diversion.

* Raw scale: a full up-down wrist sweep spans about 2000–2600 units of `dy`
  (per-frame peak ~120). Daemon defaults: 60 units per wheel click, 150 per
  volume step.
* One native pointer-motion frame leaks out ~8 ms before the release
  notification of a diverted hold (also visible at the end of both holds in
  `divert.log`), about 30 units of cursor jump.

---

# From the Windows app's own config (LogiPresentation 1.60.33)

The installer is nested NSIS archives (`7z x` three times: installer →
`Setup.exe` → `PDSetup.exe`). The app is .NET and ships its device model as
plain XML/JSON; copies are in `docs/vendor-config/` (not committed).
`6b503.xml` is the Spotlight, `6b505.xml` a second presenter ("BAFFIN").

## What every control is, in Logitech's words (`6b503.xml`)

| CID | vendor comment | default task |
|---|---|---|
| `0xD8` | "cursor button or left click long press" | `highlight` |
| `0xDF` | "change highlight notification" | `changehighlight` |
| `0xD9` | "next short press" | `donothing` (stays native) |
| `0xDA` | "next long press" | `startpresentation` |
| `0xDB` | "back short press" | `donothing` (stays native) |
| `0xDC` | "back long press" | `donothing` (`backtopresentation` commented out) |

This names the two controls that were unknown (`0xD9`, `0xDB`) and confirms the
hold model found by capture.

## Pointer modes

One task, `highlight`, on `0xD8`, with three modes named `vignette`
(highlight), `magnifier` and `circle` (laser). Its parameters:

* `highlightlist="vignette"` — the modes the user has enabled
* `isactive="vignette"` — the mode currently in use
* per mode: `diameter*`, `showcursor*`, `*color` (ARGB), `freeze*`
* defaults: vignette diameter `40`, colour `0xB2000000` (black at 70 %), cursor
  shown; magnifier diameter `40`; circle diameter `3.99`, colour `0xFF0900FF`,
  cursor hidden; `cursorCentering="1"`

**Runtime switching is the double-click:** `0xDF` runs `changehighlight`, which
moves `isactive` to the next entry of `highlightlist`.

## Other parameters

* `0x1A00`: `capability=3`, `timealert=1`, `batteryalert=1`,
  `vibrationintensity=128`
* `0x2205` pointer speed: `min=10`, `cur=20`, `max=30`
* `0x1000`: 4 battery levels, critical at 5 %
* Hold actions defined in `defaults.xml`: `startpresentation`,
  `backtopresentation`, `fastforwardbackward`, `focusscreen` (blank screen),
  plus the generic `keystroke`, `volumecommand`, scroll classes.
* `features.xml` lists `0x1D4B` under *ignored* features: the app does not rely
  on the reconnect notification.

## How the Windows app draws the overlays (static look at the binaries)

Three processes: `LogiPresentationMgr.exe` (native; devices and task handlers),
`LogiPresentationUI.exe` (.NET/WPF; settings and timer windows only) and
`LogiPresentation.exe` (native, internally "LogiPresenterAppBroker"), which
draws the overlays.

In `LogiPresentation.exe`:

* classes `Highlights::VingettePlane` and `Highlights::MagnifierPlane`, each
  with its own thread (`ThreadFunction`, `ShowSync`) and events such as
  `MagniferPlane_UpdatePositionDelta_Event`; window class
  `Magnifier_OverlayWindow`
* layered windows: `UpdateLayeredWindow`, `SetLayeredWindowAttributes`,
  `SetWindowRgn`
* screen capture by GDI: `GetDC`, `CreateCompatibleBitmap`, `BitBlt`; the only
  raster-op constant in the file is plain `SRCCOPY` (`0x00CC0020`, twice) —
  `CAPTUREBLT` (`0x40CC0020`) never occurs
* `Direct3DCreate9Ex` and `DwmIsCompositionEnabled`; GDI+ image drawing
* no Magnification API, no DXGI desktop duplication, no
  `SetWindowDisplayAffinity`

On Windows a screen `BitBlt` without `CAPTUREBLT` leaves layered windows out,
so the lens window is never part of what it captures. That is what lets a
magnifier re-capture continuously without feeding back. Whether it actually
re-captures on every frame was not established (that needs disassembly).

Linux equivalent on Plasma, measured on KWin 6.8.3 (2026-11-29):

| capture of two 300x300 areas, mean brightness | top-left | bottom-right |
|---|---|---|
| no overlay | 24.1 | 36.7 |
| highlight overlay shown (65 % dim) | 8.2 | 11.9 |
| overlay shown, `excludeFromCapture = true` set by a KWin script | 24.1 | 34.9 |
| overlay closed again | 24.1 | 34.9 |

So the property works for overlay-layer surfaces and for `ScreenShot2`
captures. `CaptureArea` costs a median 2.1 ms for 150x150 logical px (210x210
native) and 5.2 ms for 300x300. The overlay uses this for a live lens: it loads
the script over `org.kde.kwin.Scripting` at start-up, unloads it on exit, and
re-captures the patch under the lens at about 60 Hz.
