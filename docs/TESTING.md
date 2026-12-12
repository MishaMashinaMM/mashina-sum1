# SUM-1 Testing and Debugging

Test procedures for SUM-1: automated host tests, a hardware checklist, the on-device
USB Tech monitor, the wireless debugger, interpretation tables and the recorded
results. For build commands see [DEVELOPMENT.md](DEVELOPMENT.md); for architecture see
[DESIGN.md](DESIGN.md).

**Contents:**
[1. Host tests](#1-host-tests) ·
[2. Hardware smoke test](#2-hardware-smoke-test) ·
[3. USB capture soak test](#3-usb-capture-soak-test) ·
[4. Wireless debugger and Wi-Fi OTA](#4-wireless-debugger-and-wi-fi-ota) ·
[5. Interpreting results](#5-interpreting-results) ·
[6. Troubleshooting](#6-troubleshooting) ·
[7. Recorded results](#7-recorded-results) ·
[8. Results log template](#8-results-log-template)

---

## 1. Host tests

```sh
make test
```

Runs `tests/test_spike.c` (`-std=c11 -Wall -Wextra -Werror`). Must print
`PASS: SUM-1 host tests (...)`. Run before every commit.

## 2. Hardware smoke test

You need: an FM-1 flashed with SUM-1, a hub + power splitter ([SETUP.md](SETUP.md#1-hardware-setup)),
and **at least two UAC1 audio inputs** that are producing sound (e.g. a second FM-1 running
Sloop, a USB webcam/mic/headset). Speakers or headphones on the 3.5 mm jack.

| # | Check | Expected |
| --- | --- | --- |
| 1 | Boot with the FM-1 connected to the computer | Shows USB DEVICE; flasher can reach it |
| 2 | Unplug from the computer, power via the hub setup | ≤ ~2 s later: host mode; top bar USB icon turns green once a channel streams |
| 3 | Home screen | `n/4` matches the number of connected inputs; their black keys glow faintly; unused ones are dark |
| 4 | Play audio on each input | Its meter moves (green→yellow→red) and it is audible on the 3.5 mm jack |
| 5 | Hold black key *n* + turn **SELECT** | Only CH *n* volume changes; releasing returns to `MST` |
| 6 | Tap black key *n* (lock), turn **K1** on an FX white key | FX applies to CH *n* only; white-key LED lights; FX tag appears under CH *n*'s meter |
| 7 | Long-press the same white key | FX resets to 0 %, LED turns off |
| 8 | **EDIT** on a mic channel | Anti-Feedback strip; `AMT/GAT/SHF/HPF` respond |
| 9 | Unplug one input | That channel greys out; the others keep playing **without a gap** |
| 10 | Replug into the same port | Channel returns with its previous level/pan/FX; other channels may pause once for ~0.1–0.2 s |
| 11 | Turn **PRESETS**, press **SEQ** with a Sloop FM-1 set to `SYNC = USB` | BPM follows (with Sloop's small display delay); non-MIDI devices cause no errors |
| 12 | Plug the FM-1 into the computer again | Falls back to USB device mode; flashing works |

Record anything unexpected with the debugger ([§4](#4-wireless-debugger-and-wi-fi-ota))
using `status`, `diag --raw` and `logs`.

## 3. USB capture soak test

This is the original Phase 0 feasibility measurement, still useful to validate a new
hub, power setup or device: *can one FM-1 pull uninterrupted audio from several USB
devices at once?*

1. Put 2–4 audio devices on the hub, each producing sound so meters move.
2. Open the **USB Tech** screen (press **GLO** twice), or run from the computer:

   ```sh
   scripts/s1_debug.py run --mode both --duration 120 --quiet --hub "UGREEN 4P"
   ```

   `--quiet` pauses the Wi-Fi MAC during the capture window so radio traffic cannot skew
   USB timing, then resumes and prints a paste-ready results block.
3. Let each run last **at least 2 minutes**.

| # | Setup | How |
| --- | --- | --- |
| A | 2 devices, `BULK-EMU` | default |
| B | 2 devices, `ISO` | GLO → **USB POLL** (or `s1_debug.py mode iso`) |
| C | 3–4 devices, `BULK-EMU` | plug in more devices; GLO → **USB RESCAN** if needed |
| D | 3–4 devices, `ISO` | switch poll mode |

What each channel row on the **USB Tech** screen shows:

```
CH1 P2 A3 44.1K 2X16  100%      <- hub port, USB address, format, delivered audio %
PKT/S 1000  ERR/S 0  TO 0       <- packets/s (1000 = one per ms), errors/s, timeouts
[==========        ]  L         <- live peak meters
[========          ]  R
```

The line is green at ≥ 98 %, amber at 50–97 %, red below 50 %. The header shows
`HUB: nP`, `CH: n`, `STATUS`, bus load, `TXN/S` and `ISR_MAX`.

## 4. Wireless debugger and Wi-Fi OTA

`scripts/s1_debug.py` talks to the FM-1 over UDP port `5891` (mDNS name `sum1.local`).
The FM-1 must be on Wi-Fi — either joining your saved network or running its `SUM1-DBG`
hotspot ([SETUP.md](SETUP.md#4-wi-fi-and-wireless-updates)). `--host <IP>` (a global option,
placed before the subcommand) overrides auto-discovery.

| Command | Purpose |
| --- | --- |
| `discover` / `ping` | Find the FM-1; print identity, firmware version, RSSI |
| `status [--watch]` | Live hub / channel / ISR telemetry |
| `diag [--raw]` | SIE registers, hub port status, descriptors (add `--raw` for config-descriptor hex) |
| `logs [--follow]` | Firmware event log ring |
| `mode bulk` / `mode iso` | Switch poll strategy |
| `rescan` / `host` / `device` | Re-enumerate; force USB host / PC-device mode |
| `reset-stats` | Zero counters and ISR jitter stats |
| `run --mode … --duration … --quiet --hub … [--append-log FILE]` | Timed capture test with results block |
| `ota FILE.fwsc [--dry-run] [--force]` | Flash over Wi-Fi (stages and CRC-verifies in RAM first) |
| `reboot` / `uboot` | Reboot; enter UBOOT USB rescue mode |

## 5. Interpreting results

| What you see | Meaning | Next step |
| --- | --- | --- |
| Every channel near **100 %**, `ERR/S` ≈ 0 in `BULK-EMU` | Multi-device capture works | Done |
| `ISO` ≈ 100/*N* % per channel, `BULK-EMU` ≈ 100 % | Chip allows one ISO IN per ms; the SOF-paced workaround fixes it | Use `BULK-EMU` (default) |
| Both modes well under 100 % | Too much overhead for the current polling | Fewer channels / lower rates |
| ≈ 100 % with 2 devices, drops with 3–4 | Bandwidth or timing limit | Plan for 2–3 channels or 16-bit/44.1 kHz inputs |
| Meters don't move but delivery is 100 % | Packets arrive but carry silence | Check the device is actually sending audio |
| `ISR_MAX` ≫ 100 µs or `ovr` > 0 | ISR overrun, audio glitches | Capture `diag`/`logs`; check Wi-Fi activity |

## 6. Troubleshooting

| `STATUS` / symptom | Likely cause | Try |
| --- | --- | --- |
| `WAITING HUB/DEV` | Hub not powered: upstream VBUS is 0 V, or a USB-C PD hub is waiting for `DR_Swap` | Check 5 V reaches the hub's upstream VBUS ([DESIGN §3](DESIGN.md#3-usb-power-and-hub-requirements)) |
| `NO ANSWER` | Hub/device not responding, or the power bank's `D+`/`D−` hold the data lines high (`SE1`, `ln=3` in `diag`) | Isolate the two centre pins of the power plug / use a splitter that separates data from power |
| `HUB: NO AUDIO DEVS` | Hub found, but no usable audio device | Check devices work as audio inputs on a computer; `SKIPPED` = not UAC1 / not full speed |
| `NO UAC1 AUDIO` | Device plugged directly isn't a UAC1 source | Use a different device |
| `LINK LOST` | Hub or device disconnected while streaming | Reconnect; it re-enumerates automatically |
| `LOW-SPEED DEV` | Keyboard/mouse on the root port | Use a hub; low-speed isn't supported |
| A channel disappears and `P3 GET_DEV8 ERR -11` loops in `logs` | Hot-plug raced the audio scheduler (fixed in v0.4+) | Update the firmware; report with `logs` if it recurs |
| Audio pause on *other* channels when a device is plugged in | Full-Speed hub `PORT_RESET` needs a quiet bus ([DESIGN §4.4](DESIGN.md#44-hot-plug-and-port-to-channel-mapping)) | Expected: ~70–200 ms, once |
| Sloop BPM doesn't follow | Sloop is on `INT` sync | Set `GLO → SYSTEM → SYNC = USB`; check **MIDI CLK** is ON |

To get back to the computer at any time: GLO → **USB ROLE** = `DEVICE (PC)`, or plug into
the computer (AUTO mode falls back by itself), then flash SUM-1 or stock firmware as usual.

## 7. Recorded results

### 2026-12-08 — Phase 0 pass (2 devices behind UGREEN 4-port USB-C 3.2 hub)

Hardware path: `FM-1 (A, SUM-1 0.2.0-dbg)` → USB-C OTG Y-cable (5 V battery pack on the
`USB-A(M)` leg with the `D−`/`D+` centre pins taped off) → `USB-A(M)→USB-C(F)` adapter →
`UGREEN 4-port USB-C 3.2 hub` (95 W PD port unplugged) → Port 3: USB webcam (`16.0 kHz 1x16`
UAC1 mic inside a 1,117 B composite descriptor) + Port 4: FM-1 (B, Sloop `44.1 kHz 2x16`).

**Test A — 2-minute soak (`BULK-EMU`, SOF-paced, live Wi-Fi):**

```
Date: 2026-12-08
Firmware: sum1 0.2.0-dbg
Hub: UGREEN 4P USB-C 3.2 + 5V Y-splitter (D+/D- isolated)
Test: A     Mode: BULK-EMU (quiet=0, 120s)

Header: HUB: 4P   CH: 2   STATUS: STREAMING   BUS LOAD: 17%   TXN/S: 2000   ISR_MAX: 100us (ovr=0)

CH | Device         | Port | Format     | Deliv % (min-max) | PKT/S | ERR/S | TO | Meters move?
1  | Webcam (A4)    | P3   | 16.0K 1x16 | 99% (99-100%)     | 1000  | 0     | 0  | yes (3052/3052)
2  | FM-1 B (A5)    | P4   | 44.1K 2x16 | 100% (100-100%)   | 1000  | 0     | 0  | yes (2248/2231)

Notes: total_txns=240000 elapsed_ms=120000 (0 errors, 0 timeouts, 0 ISR overruns with live Wi-Fi).
```

**Test B — side-by-side comparison (`ISO` spec mode, 15 s):**

```
Date: 2026-12-08
Firmware: sum1 0.2.0-dbg
Hub: UGREEN 4P USB-C 3.2 + 5V Y-splitter (D+/D- isolated)
Test: B     Mode: ISO (quiet=0, 15s)

Header: HUB: 4P   CH: 2   STATUS: STREAMING   BUS LOAD: 17%   TXN/S: 1000   ISR_MAX: 100us (ovr=0)

CH | Device         | Port | Format     | Deliv % (min-max) | PKT/S | ERR/S | TO | Meters move?
1  | Webcam (A4)    | P3   | 16.0K 1x16 | 49% (49-50%)      | 500   | 0     | 0  | yes (3625/3625)
2  | FM-1 B (A5)    | P4   | 44.1K 2x16 | 51% (51-51%)      | 500   | 0     | 0  | yes (3715/4018)

Notes: total_txns=15000 elapsed_ms=15000. Confirms the AC7911B SIE limits spec ISO to 1 IN/ms; SOF-paced BULK-EMU fixes it completely.
```

### 2026-12-08 — Phase 1/1.5 hardware verification (v0.4.0, `FM-1_8915`)

Same hub setup (Port 3 webcam, Port 4 FM-1 B with Sloop):

- Live 2-channel mix on the 3.5 mm DAC with gradient meters, per-channel/master FX and Anti-Feedback.
- USB-MIDI clock to Sloop (`MIDI TX OK A5 EP1`), following after setting Sloop `SYNC = USB`.
- Hot-unplug of the webcam preserves CH4 audio and all settings; hot-plug restores CH3's
  settings. A single ~70–200 ms pause on CH4 at plug-in was observed and accepted for now.

## 8. Results log template

Copy per test run and fill it in.

```
Date:
Firmware: sum1 <version> (commit: )
Hub: (model, power splitter / power bank)
Test: A / B / C / D     Mode: BULK-EMU / ISO

Header: HUB: _P   CH: _   STATUS: ______   BUS LOAD: __%   TXN/S: ____

CH | Device         | Port | Format     | Deliv % | PKT/S | ERR/S | TO | Meters move?
1  |                |      |            |         |       |       |    |
2  |                |      |            |         |       |       |    |
3  |                |      |            |         |       |       |    |
4  |                |      |            |         |       |       |    |

Notes:
```
