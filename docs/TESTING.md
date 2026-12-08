# Running the Phase 0 Test

A self-contained checklist for running the SUM-1 feasibility test on hardware.
The question it answers: **can one FM-1 pull uninterrupted audio from several
USB audio devices on a hub at the same time?** Background is in
[DESIGN.md](DESIGN.md).

## What you need

- [ ] The FM-1 that will run SUM-1.
- [ ] A **USB hub + dumb 5 V upstream VBUS injection** (FM-1 does not output
      5 V and has passive 5.1 kΩ `Rd` CC pull-downs, so commercial USB 2.0 hubs
      gate `D+` on upstream 5 V VBUS and USB-C PD hubs wait for a PD `DR_Swap`).
      Verified working setup: a dumb **5 V OTG power-injection Y-splitter**
      (with `D+`/`D-` isolated from the power bank/charger — tape over the two
      center pins of the power USB-A plug if a splitter shares data lines) +
      passive `USB-A(M) -> USB-C(F)` (56 kΩ `Rp`) adapter into a 4-port USB-C
      hub (hub's own PD-IN left unplugged).
- [ ] At least **two USB audio input devices** that show up as an audio input on
      a computer (for example a second FM-1 running stock/Sloop firmware, or a
      USB webcam/headset/mic with a UAC1 Full-Speed mic interface). Have each
      one producing sound so the meters move.
- [ ] A computer with the WL82 Docker image (`vizard-wl82:local`) to build, and
      `scripts/fm1_flash.py` (zero-dependency Linux ALSA RawMIDI), `fm1_install.py`,
      or Chrome/Edge to flash once over USB (subsequent updates can use Wi-Fi OTA).

## 1. Build

```sh
cd sum-1
make test
docker run --rm -u $(id -u):$(id -g) -v $PWD:/work -w /work vizard-wl82:local make firmware
```

Output: `build/fm1/sum1.fwsc`.

## 2. Flash

Plug the SUM-1 FM-1 into the computer and flash `build/fm1/sum1.fwsc` with any
FM-1 flasher (vizardfm.com, `build/fm1/fm1_install.py`, or The Firmware Hub).
It uses the standard `FM-1_5891` identity.

After flashing, SUM-1 shows **USB DEVICE / FLASH MODE** while it's still
connected to the computer. That's expected.

### Wireless debugger & Wi-Fi OTA (`scripts/s1_debug.py`)

Once flashed once over USB, SUM-1 joins your saved 2.4 GHz Wi-Fi network
automatically (reading VizardFM's saved credentials from flash `0x097000`, or
falling back to SoftAP `SUM1-DBG` / `192.168.4.1`) and shows its IP on the TFT
(`WIFI: <ip>`). It listens on UDP port `5891` and advertises `sum1.local`:

```sh
scripts/s1_debug.py discover
scripts/s1_debug.py status --watch
scripts/s1_debug.py diag --raw
scripts/s1_debug.py logs --follow
scripts/s1_debug.py run --mode both --duration 120 --quiet --hub "Belkin AVC018"
scripts/s1_debug.py ota build/fm1/sum1.fwsc   # reflash over Wi-Fi without unplugging from the hub
```

`--quiet` pauses the Wi-Fi MAC during the capture window so radio traffic cannot
skew USB timing, then resumes and prints a ready-to-paste results log block.

## 3. Connect the hub

1. Unplug the FM-1 from the computer.
2. Connect: FM-1 USB-C -> hub upstream cable. PD charger into the hub.
   Input devices into the hub's other ports.
3. Power-cycle the FM-1 (or press `HOME`). After 1.5 s with no computer it
   switches to **USB HOST** and scans every hub port.

Check the top of the screen:

| Line | Expected |
| --- | --- |
| `POLL:` | `BULK-EMU` (default) |
| `HUB:` | `4P` (or your hub's port count) |
| `CH:` | number of audio devices found (2+) |
| `STATUS:` | `STREAMING (n PROBED, m SKIPPED)` |

If `STATUS` shows something else, see [Troubleshooting](#troubleshooting).

## 4. Measure

For each test below, let it run **at least 2 minutes**, then write down each
channel's numbers in the [results log](#results-log).

| # | Setup | Buttons |
| --- | --- | --- |
| A | 2 devices, `BULK-EMU` | none (default) |
| B | 2 devices, `ISO` | press `SEL` |
| C | 3-4 devices, `BULK-EMU` | plug in more devices, press `GLO` to rescan, `SEL` back to `BULK-EMU` if needed |
| D | 3-4 devices, `ISO` | press `SEL` |
| E | Repeat A/B through the Belkin AVC018 + PD charger (if not already used) | |

What each channel row shows:

```
CH1 P2 A3 44.1K 2X16  100%      <- hub port, USB address, format, delivered audio %
PKT/S 1000  ERR/S 0  TO 0       <- packets/s (1000 = one per ms), errors/s, timeouts
[==========        ]  L         <- live peak meters (should move with the audio)
[========          ]  R
```

The channel line turns green at 98%+, amber at 50-97%, red below 50%.

## 5. Interpret

| What you see | Meaning | Next step |
| --- | --- | --- |
| Every channel near **100%**, ERR/S near 0, in either mode | Multi-device capture works | Start Phase 1 (mixing + DAC output) using the mode that worked |
| `ISO` about 100/N % per channel, `BULK-EMU` near 100% | The chip allows only one standard audio request per ms; the workaround fixes it | Phase 1 with `BULK-EMU` |
| Both modes well under 100% | Too much overhead per request at the current polling rate | Try fewer channels / lower sample rates; next firmware step is start-of-frame interrupt scheduling |
| Near 100% with 2 devices, drops with 3-4 | Bandwidth or timing limit reached | Plan for 2-3 channels, or 16-bit / 44.1 kHz inputs only |
| Meters don't move but delivery is 100% | Packets arrive but carry silence | Check the input device is actually playing / routed to USB audio out |

## Troubleshooting

| `STATUS` | Likely cause | Try |
| --- | --- | --- |
| `WAITING HUB/DEV` | Hub not powered, or upstream VBUS is 0 V / USB-C PD hub waiting for `DR_Swap` | Verify 5 V reaches the hub's upstream VBUS (via a dumb 5 V OTG Y-splitter + `USB-A(M)->USB-C(F)` for USB-C hubs) |
| `NO ANSWER` | Hub/device not responding, or battery pack `D+`/`D-` charging divider holding both lines HIGH (`SE1`, `ln=3` in `s1_debug.py diag`) | Check `scripts/s1_debug.py diag`; if `ln=3`, isolate the two center (`D-`/`D+`) pins on the splitter's power plug |
| `HUB: NO AUDIO DEVS` | Hub found, but no port has a usable audio device | Check devices work as audio inputs on a computer; `SKIPPED` = not UAC1 / not full speed |
| `NO UAC1 AUDIO` | Single device plugged in directly isn't a UAC1 audio source | Use a different device |
| `LINK LOST` | Hub or device disconnected while streaming | Reconnect; it re-enumerates automatically |
| `LOW-SPEED DEV` | A low-speed device (keyboard/mouse) is on the root port | Use a hub; low-speed devices aren't supported |

To get back to the computer at any time: press `HOME` (USB Device mode) and
plug into the computer, or power-cycle while connected. Flash VizardFM or stock
firmware the usual way.

## Recorded results

### 2026-12-08 — Phase 0 Pass (2 devices behind UGREEN 4-port USB-C 3.2 hub)

Hardware path:
`FM-1 (A, SUM-1 0.2.0-dbg)` → `Micro-USB OTG Y-splitter` (5 V battery pack on `USB-A(M)` with `D-`/`D+` center pins taped off) → `USB-A(M) -> USB-C(F)` adapter → `UGREEN 4-port USB-C 3.2 hub` (95 W PD port unplugged) → Port 3: USB webcam (`16.0 kHz 1x16` UAC1 mic inside 1,117 B composite descriptor) + Port 4: FM-1 (B, Sloop `44.1 kHz 2x16`).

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
3  |                |      |            |                   |       |       |    |
4  |                |      |            |                   |       |       |    |

Notes: total_txns=240000 elapsed_ms=120000 (0 errors, 0 timeouts, 0 ISR overruns with live Wi-Fi).
```

**Test B — Side-by-side comparison (`ISO` spec mode, 15 s):**

```
Date: 2026-12-08
Firmware: sum1 0.2.0-dbg
Hub: UGREEN 4P USB-C 3.2 + 5V Y-splitter (D+/D- isolated)
Test: B     Mode: ISO (quiet=0, 15s)

Header: HUB: 4P   CH: 2   STATUS: STREAMING   BUS LOAD: 17%   TXN/S: 1000   ISR_MAX: 100us (ovr=0)

CH | Device         | Port | Format     | Deliv % (min-max) | PKT/S | ERR/S | TO | Meters move?
1  | Webcam (A4)    | P3   | 16.0K 1x16 | 49% (49-50%)      | 500   | 0     | 0  | yes (3625/3625)
2  | FM-1 B (A5)    | P4   | 44.1K 2x16 | 51% (51-51%)      | 500   | 0     | 0  | yes (3715/4018)
3  |                |      |            |                   |       |       |    |
4  |                |      |            |                   |       |       |    |

Notes: total_txns=15000 elapsed_ms=15000. Confirms AC7911B SIE limits spec ISO to 1 IN/ms; SOF-paced BULK-EMU fixes it completely.
```

## Results log

Copy this block per test run and fill it in.

```
Date:
Firmware: sum1 0.1.0-spike (commit: )
Hub: (model, PD charger W / powered USB 2.0 hub)
Test: A / B / C / D / E     Mode: BULK-EMU / ISO

Header: HUB: _P   CH: _   STATUS: ______   BUS LOAD: __%   TXN/S: ____

CH | Device         | Port | Format     | Deliv % | PKT/S | ERR/S | TO | Meters move?
1  |                |      |            |         |       |       |    |
2  |                |      |            |         |       |       |    |
3  |                |      |            |         |       |       |    |
4  |                |      |            |         |       |       |    |

Notes:
```
