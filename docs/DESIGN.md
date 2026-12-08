# SUM-1 Design Notes

## Goal

A pocket USB audio mixer on the M-VAVE FM-1 (JieLi AC7911B / WL82):

- FM-1 is **USB Host**; each audio device behind a self-powered hub is one channel.
- Per-channel level (KNOB 1-4), pan/EQ (EDIT + knob), master (MASTER pot).
- TFT shows channel meters; mix goes to the CS4344 3.5 mm output.
- Later: Wi-Fi browser UI (faders/meters) reusing VizardFM's `mini_tcp` + WebSocket stack, plus shared VizardFM GLO connectivity screens and `FL_DATA_LO` (`0x097000`, `'FM1C'`) Wi-Fi config.

## Hardware constraints that shape the design

| Constraint | Impact |
| --- | --- |
| USB0 is **full-speed only** (12 Mbps) | About 1350 B/ms usable for audio. 4 x 16-bit 48 kHz stereo is about 62% of the frame; 4 x 24-bit stereo goes over budget. |
| USB0 SIE has **one global function address** (FADDR) | Only one device can be addressed at a time. Several devices must be served by switching FADDR between transactions inside each 1 ms frame. |
| Only **EP4** has a large FIFO + its own DMA slot | All audio goes through one shared host RX endpoint, round-robin across devices. |
| No 5 V VBUS output & passive `Rd` CC | Commercial USB 2.0 hubs gate their `D+` pull-up on upstream 5 V VBUS (USB 2.0 §7.1.5), and USB-C PD hubs require a USB PD `DR_Swap` that the passive-`Rd` FM-1 cannot send. Use a dumb 5 V OTG power-injection Y-splitter (with `D+`/`D-` isolated from the power source) plus a passive `USB-A(M) -> USB-C(F)` (56 kΩ `Rp`) adapter for USB-C hubs (PD port left unplugged). |
| Each input device has **its own clock** | One drift-locked resampler per channel before mixing (VizardFM has a single-stream version). |
| Port is Host *or* Device | The mixer cannot also appear as an audio interface on a computer. |

## The key unknown

Isochronous transfers are not retried, and a UAC1 device produces one packet per
1 ms frame. To capture gapless audio from N devices, the FM-1 must complete
N IN transactions **every frame**. Whether the AC79 SIE will issue more than one
ISO IN per frame on the same endpoint (with FADDR changed in between) is not
documented. Phase 0 exists to answer this.

The spike firmware tries two request styles on the shared EP4:

1. **`ISO`**: RXTYPE = isochronous (spec-correct). If the SIE schedules at most
   one ISO IN per frame, each of N devices gets about 1/N of its audio.
2. **`BULK-EMU`**: RXTYPE = bulk, data toggle cleared before every request.
   The device still answers its ISO endpoint with DATA0, but the SIE should send
   the IN token immediately, so several transactions can fit in one frame.

The TIMER5 ISR (about 10 kHz) drives a small state machine: in `BULK-EMU` mode,
each 1 ms USB SOF tick (`S_FRAME1`) kicks off one round-robin sweep of channels
`0..N-1` (point FADDR/RXTYPE at `cur`, write `ClrDataTog | ReqPkt`, and on
RxPktRdy / error / 3 ms timeout record the result and immediately issue the next
channel in the sweep). Pacing `BULK-EMU` to one sweep per 1 ms SOF frame is
critical: hammering the same ISO endpoint multiple times inside one frame wedges
EP4 `S_RXCSR1` at `0x03`.

## Code layout

| Path | Role |
| --- | --- |
| `src/platform/fm1/sum1_fm1.c` | Board bring-up, TIMER5 ISR + jitter stats, USB & RAM-staged Wi-Fi OTA commit, boot guard, TFT screens, buttons |
| `src/platform/fm1/s1_usb_host.h` | Multi-device host: hub enumeration of every port (2048 B config buffer for composite devices), SOF-paced round-robin ISO IN scheduler |
| `src/platform/fm1/s1_wifi_fm1.h` | Bare-metal cooperative Wi-Fi STA/SoftAP + mDNS (`sum1.local`) + UDP port `5891` debug/OTA transport |
| `src/platform/fm1/wifi/*` | Portable MPL-2.0 Wi-Fi core from VizardFM (`wifi_sta`, `wifi_ap`, `wifi_ap_dhcp`, `wifi_ip`, `wifi_crypto`, `fm1_wifi_wlc.h`) |
| `src/debug/s1_diag.[ch]` | Portable event log ring, hub/descriptor snapshots, ISR jitter stats, and timed Phase 0 capture recorder (up to 180 s) |
| `src/debug/s1_rpc.[ch]` | Portable UDP JSON RPC dispatcher, IEEE 802.3 CRC32, and RAM-staged Wi-Fi OTA staging verifier |
| `src/debug/s1_wifi_cfg.h` | Read-only VizardFM flash Wi-Fi credential parser (`0x097000`, `'FM1C'`) and mDNS A-record builder |
| `src/mix/s1_stream.[ch]` | Portable channel table, round-robin order, stats windows, per-error counters, bus-load/delivery math, PCM peak metering |
| `src/usb/uac_host_desc.h` | UAC1 + USB-MIDI descriptor parser (from VizardFM) |
| `src/ui/s1_text.[ch]` | 240x240 RGB565 text, fills and level bars |
| `tests/test_spike.c` | Host unit tests for everything portable |
| `scripts/build_fwsc.py` | JieLi pi32v2 build + felucca-bsp `.fwsc` packaging |
| `scripts/fm1_flash.py` | Zero-dependency Linux ALSA RawMIDI USB flasher wrapper for `fm1_install.py` |
| `scripts/s1_debug.py` | Wireless UDP debugger, automated Phase 0 test runner, and RAM-staged Wi-Fi OTA flasher |

## Phase 0: hardware verdict (PASSED — 2026-12-08)

Full hardware measurements and logs are recorded in [TESTING.md](TESTING.md#recorded-results).
Tested on M-VAVE FM-1 running `0.2.0-dbg` behind a **UGREEN 4-port USB-C 3.2 hub**
(fed via a 5 V power-injection Y-splitter with battery-pack `D+`/`D-` pins isolated
and a passive `USB-A(M) -> USB-C(F)` adapter) with 2 concurrent UAC1 inputs
(composite USB webcam mic `16.0 kHz 1x16` on Port 3 + second FM-1 running Sloop
`44.1 kHz 2x16` on Port 4):

| Mode | `TXN/S` | CH1 (Webcam `16K 1x16`) | CH2 (FM-1 B `44.1K 2x16`) | Errors / TO | `ISR_MAX` (live Wi-Fi) | Verdict |
| --- | --- | --- | --- | --- | --- | --- |
| **`BULK-EMU` (SOF-paced, 120 s soak)** | **2000** (`240,000 / 120 s`) | **99–100%** (`1000 pkt/s`) | **100%** (`1000 pkt/s`) | **0 / 0** | **100 µs** (`ovr=0`) | **GO for Phase 1** |
| **`ISO` (spec, 15 s comparison)** | **1000** (`15,000 / 15 s`) | **49–50%** (`500 pkt/s`) | **51%** (`500 pkt/s`) | **0 / 0** | **100 µs** (`ovr=0`) | SIE capped at 1 ISO IN / ms |

## Roadmap

| Phase | Scope |
| --- | --- |
| 0 | Feasibility spike: multi-device enumeration + concurrent capture + Wi-Fi debugger/OTA (**passed 2026-12-08**) |
| 1 | Per-channel ring buffers + drift-locked resamplers, 4-channel mix to the CS4344 DAC, KNOB 1-4 levels, MASTER volume, mute/solo, shared VizardFM GLO connectivity screens |
| 2 | Hot-plug per hub port, per-channel pan + 3-band EQ + limiter (CPU1), presets in flash |
| 3 | Wi-Fi browser mixer (faders, meters, routing) reusing VizardFM's mini_tcp/WebSocket stack; optional BLE-MIDI remote |

## Open questions

- **Answered (YES, via SOF-paced `BULK-EMU`):** Does the AC79 SIE accept FADDR changes between back-to-back transactions within one frame? Spec `ISO` is limited to 1 ISO IN per ms frame (`100/N` % per channel), while SOF-paced `BULK-EMU` sustains 100% (`2000 txn/s`, `0` errors over 240,000 transactions).
- **Answered (YES):** Do devices behind a high-speed hub with a full-speed upstream link behave the same as on a USB 1.1/2.0 FS hub? Verified on the UGREEN 4-port USB 3.2 hub.
- **Answered (NO via PD port; YES via 5 V VBUS + `Rp`):** Do USB-C PD hubs or self-powered USB 2.0 hubs enumerate without upstream 5 V VBUS? No — PD hubs wait for a USB PD `DR_Swap` and spec USB 2.0 hubs gate `D+` on upstream 5 V VBUS. A dumb 5 V OTG power-injection Y-splitter (with `D+`/`D-` isolated from the power source) + passive `USB-A(M) -> USB-C(F)` (`56 kΩ Rp`) adapter solves it cleanly.
- **Open:** Verify 3–4 simultaneous 44.1/48 kHz stereo devices (Tests C/D) and confirm the EP4 FIFO (~384 B) handles 24-bit stereo 48 kHz packets (288 B) across every channel in turn.
