# Lab

Python used to reverse engineer the remote. It is not needed to use the daemon
or the overlay; it is the quickest way to probe the device and it found every
protocol fact in `docs/reverse-engineering-notes.md`.

| path | what |
|---|---|
| `spotlight/` | small HID++ library: transport, device, event decoding, uinput mapping |
| `tools/spotlight_reader.py` | `info`, `watch`, `divert`, `vibrate` against the live remote |
| `tools/capture_holds.py` | guided capture of short presses and holds, with and without diversion |
| `tools/sensor3d_capture.py`, `tools/hidpp_dump.py` | raw capture / feature-table dump (take explicit hidraw nodes) |
| `tools/early-probes/` | the first probing scripts, kept for the record; they hardcode `/dev/hidraw5` and predate the correct framing |
| `tests/` | replays `docs/captures/divert.log` through the library |

```
python3 lab/tools/spotlight_reader.py info
python3 -m unittest discover -s lab/tests
```

Stop `spotlightd` before running anything here that diverts controls
(`watch --divert`, `divert`, `capture_holds.py`): both would fight over the
same settings on the remote.
