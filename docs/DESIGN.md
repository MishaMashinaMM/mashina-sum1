# SUM-1 Design Notes

## Goal

A pocket USB audio mixer on the M-VAVE FM-1 (JieLi AC7911B / WL82):

- FM-1 is **USB Host**; each audio device behind a self-powered hub is one channel.
- Per-channel level (KNOB 1-4), pan/EQ (EDIT + knob), master (MASTER pot).
- TFT shows channel meters; mix goes to the CS4344 3.5 mm output.
- Later: Wi-Fi browser UI (faders/meters) reusing VizardFM's mini_tcp + WebSocket stack.

## Hardware constraints that shape the design

| Constraint | Impact |
| --- | --- |
| USB0 is **full-speed only** (12 Mbps) | About 1350 B/ms usable for audio. 4 x 16-bit 48 kHz stereo is about 62% of the frame; 4 x 24-bit stereo goes over budget. |
| USB0 SIE has **one global function address** (FADDR) | Only one device can be addressed at a time. Several devices must be served by switching FADDR between transactions inside each 1 ms frame. |
| Only **EP4** has a large FIFO + its own DMA slot | All audio goes through one shared host RX endpoint, round-robin across devices. |
| No 5 V VBUS output | The hub must be self-powered (PD charger on the Belkin AVC018, or a powered USB 2.0 hub). |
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

The TIMER5 ISR (about 10 kHz) drives a small state machine: point FADDR/RXTYPE
at device `cur`, set ReqPkt, and on RxPktRdy / error / 3 ms timeout record the
result and immediately issue the next device's request.

## Code layout

| Path | Role |
| --- | --- |
| `src/platform/fm1/sum1_fm1.c` | Board bring-up, TIMER5 ISR, OTA hooks, boot guard, TFT screens, buttons |
| `src/platform/fm1/s1_usb_host.h` | Multi-device host: hub enumeration of every port, round-robin ISO IN scheduler (forked from VizardFM `vizard_usb_host.h`) |
| `src/mix/s1_stream.[ch]` | Portable channel table, round-robin order, stats windows, bus-load and delivery math, PCM peak metering |
| `src/usb/uac_host_desc.h` | UAC1 + USB-MIDI descriptor parser (from VizardFM) |
| `src/ui/s1_text.[ch]` | 240x240 RGB565 text, fills and level bars |
| `tests/test_spike.c` | Host unit tests for everything portable |
| `scripts/build_fwsc.py` | JieLi pi32v2 build + felucca-bsp `.fwsc` packaging |

## Phase 0: spike procedure

Setup: SUM-1 FM-1 -> self-powered hub -> two input devices (for example two
FM-1s running stock firmware or VizardFM in USB Device mode), each playing audio.

1. Flash `build/fm1/sum1.fwsc`, unplug from the computer, connect the hub.
   SUM-1 enters Host mode after 1.5 s and enumerates every port.
2. Check the header: `HUB: 4P`, `CH: 2`, `STATUS: STREAMING`. If not, note the
   status text (`NO ANSWER`, `HUB: NO AUDIO DEVS`, `LINK LOST`...).
3. **`BULK-EMU` mode** (default): note each channel's delivery %, PKT/S,
   ERR/S, and whether the meters move with the audio. Leave it for 2+ minutes.
4. Press `SEL` for **`ISO` mode** and repeat.
5. Add a third (and fourth) input device, press `GLO` to re-enumerate, repeat 3-4.
6. Optional: repeat through the Belkin AVC018 with a PD charger attached.

### Reading the results

| Observation | Meaning |
| --- | --- |
| Every channel near 100%, ERR/S near 0 | Multi-device capture works; go to Phase 1 |
| `ISO` gives about 100/N % per channel, `BULK-EMU` near 100% | SIE limits ISO to one per frame; ship with the bulk-emulation trick |
| Both modes well under 100% | Per-transaction overhead too high at 10 kHz polling. Next step: SOF-interrupt driven scheduling, fewer channels, or lower sample rates |
| `NO ANSWER` with a hub | Hub not powered or not seeing the FM-1 as host: try a PD charger or a powered USB 2.0 hub via OTG |
| A device is skipped (`SKIPPED` count) | No UAC1 audio-in interface at full speed (UAC2-only or not an audio source) |

## Roadmap

| Phase | Scope |
| --- | --- |
| 0 | Feasibility spike: multi-device enumeration + concurrent capture stats (this repo today) |
| 1 | Per-channel ring buffers + drift-locked resamplers, 4-channel mix to the CS4344 DAC, KNOB 1-4 levels, MASTER volume, mute/solo |
| 2 | Hot-plug per hub port, per-channel pan + 3-band EQ + limiter (CPU1), presets in flash |
| 3 | Wi-Fi browser mixer (faders, meters, routing) reusing VizardFM's mini_tcp/WebSocket stack; optional BLE-MIDI remote |

## Open questions

- Does the AC79 SIE accept FADDR changes between back-to-back transactions within one frame? (Phase 0)
- Do devices behind a high-speed hub with a full-speed upstream link behave the same as on a USB 1.1/2.0 FS hub?
- Does the Belkin AVC018 present its USB 2.0 hub to a host that does not drive VBUS, with a PD charger attached?
- Is the EP4 FIFO (about 384 B) enough for 24-bit stereo 48 kHz packets (288 B) from every channel in turn?
