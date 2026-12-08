# SUM-1

**SUM-1** turns an M-VAVE FM-1 into a small USB audio mixer: the FM-1 acts as
**USB Host**, and every class-compliant audio device plugged into a
self-powered USB hub becomes one mixer channel (FM-1 knobs = channel levels,
TFT = meters, 3.5 mm jack = stereo mix out).

> [!IMPORTANT]
> **Status: Phase 1.5 LIVE (`0.4.0-mix`, 2026-12-08).** Standalone 4-channel
> drift-locked USB audio mixer running on FM-1 hardware (`100%` gapless
> concurrent capture on 2 UAC1 devices behind a 4-port hub, `ISR ~100 us`,
> `0` overruns) with live stereo mix out on the 3.5 mm CS4344 DAC, stackable
> 4-parameter per-channel & master FX, per-channel Anti-Feedback DSP, USB-MIDI
> BPM clock sync, VizardFM-shared connectivity icons + GLO settings screen, and
> automatic USB Host / PC Device fallback. See [docs/DESIGN.md](docs/DESIGN.md)
> and [docs/TESTING.md](docs/TESTING.md).

SUM-1 reuses the bare-metal stack from
[VizardFM](../vizard) (felucca-bsp board support, the UAC1 descriptor parser and
the USB host enumeration code) under the same MPL-2.0 license.

## Hardware setup

```
 FM-1 (SUM-1) ──USB-C──> self-powered USB hub ──> input device 1 (UAC1, e.g. another FM-1)
                              │  ▲                ──> input device 2
                              │  └── USB-C PD charger (required)
                              └──────────────────> input device 3 ...
```

- **The hub needs 5 V on its upstream VBUS** (the FM-1 outputs 0 V and has
  passive 5.1 kΩ `Rd` CC pull-downs, so USB-C PD hubs wait for a PD `DR_Swap`
  and compliant USB 2.0 hubs gate `D+` on upstream 5 V). Use a dumb **5 V OTG
  power-injection Y-splitter** (with `D+`/`D-` isolated from the power source)
  plus a passive `USB-A(M) -> USB-C(F)` (`56 kΩ Rp`) adapter for USB-C hubs
  (leaving the hub's own PD-IN port unplugged).
- **Inputs** must be USB Audio Class 1 devices that send audio to a host
  (they show up as an audio input on a computer) and work at full speed.
  Other FM-1s qualify. Phones and UAC2-only interfaces will not work.

## Build

Host unit tests (any Linux/macOS with a C compiler):

```sh
make test
```

Flashable firmware (`build/fm1/sum1.fwsc`), using the same WL82 Docker image as
VizardFM (`docker/Dockerfile.wl82` pins felucca-bsp):

```sh
docker build -f docker/Dockerfile.wl82 -t vizard-wl82:local .   # once
docker run --rm -u $(id -u):$(id -g) -v $PWD:/work -w /work vizard-wl82:local make firmware
```

## Flash

`sum1.fwsc` uses the FM-1 package identity (`FM-1_8915`), so any FM-1
flasher works: `scripts/fm1_flash.py` (zero-dependency Linux ALSA RawMIDI),
`build/fm1/fm1_install.py`, the VizardFM web flasher, or The Firmware Hub.
Once flashed once over USB, SUM-1 joins your saved VizardFM Wi-Fi network
(`0x097000`, or SoftAP `SUM1-DBG` / `192.168.4.1`) and supports remote testing
and RAM-staged Wi-Fi OTA via `scripts/s1_debug.py`. SUM-1 always boots in
**USB Device** mode first and stays there if a computer configures it within
1.5 s, so you can always reflash it (or go back to VizardFM / stock) over USB.

## Mixer controls (`0.4.0-mix`)

Everything is direct and tactile with minimal menu diving. **By default, edits
target the merged Master mix (`MST`).** Use the first 4 black keys to target
individual inputs (`CH1–CH4`) via **hybrid tap-to-lock or hold-to-peek**:

| Control | Default (Master scope) | Input scope (Tap or Hold Black Key 1–4: `F#3, G#3, A#3, C#4`) |
| --- | --- | --- |
| **Black Keys 1–4** | Unplugged: off · Plugged: faint glow | Full bright glow — short tap latches `CH1–4` (tap again/`HOME` → `MST`); hold while tweaking snaps back on release |
| **White Keys 1–9** (`F3`–`G4`) | Focus stackable Master FX (`LPF`, `HPF`, `CRS`, `DRV`, `GAT`, `TRM`, `MNO`, `KIL`, `ECH`). Bright LED = enabled (`>0%`), dim = focused at `0%`. **Long-press resets FX to 0%.** | Same 9 stackable FX on **only** the selected/held channel |
| **KNOB 1–4** | Sculpt the 4 parameters of the focused FX (`K1:AMT/SND` enables from `0%`) | Sculpt the 4 parameters of `CH N`'s focused FX (or `ANTI-FB` when `EDIT` is active) |
| **EDIT** | Opens per-channel **Anti-Feedback** (`K1:AMT`, `K2:GAT`, `K3:SHF` +Hz Hilbert shifter, `K4:HPF`). **Long-press resets Anti-FB.** | Toggles `CH N` Anti-Feedback `K1–4` editing |
| **SELECT** | Master Trim | **`CH N` Volume** (endless encoder — zero pickup jumps!) |
| **ALGORITHM** | Master Balance | `CH N` Pan |
| **MASTER pot** | Dedicated physical Master 3.5 mm output volume | Dedicated physical Master 3.5 mm output volume |
| **PRESETS / SEQ / ARP** | Master **BPM** (`40–240`) · MIDI Clock Start/Stop · Tap Tempo | Same global BPM / USB-MIDI Clock (`24 PPQN` sent only to MIDI-capable devices) |
| **PLAY / SEL / REC** | Mute Master · Clear Solos · Reset Master FX | Mute `CH N` · Solo `CH N` · Reset `CH N` |
| **OCT± / GLO / HOME** | Toggle Mixer ↔ USB Tech · GLO Settings (`USB ROLE`, `POLL`, `RESCAN`, `WIFI`, `DAC OUT`, `MIDI CLK`) · Home / `MST` | — |

USB role defaults to **`AUTO (HOST)`**: FM-1 automatically enters USB Host mode
on standalone power, and automatically falls back to USB Device mode whenever
plugged into a PC so you can reflash firmware over USB at any time.

**To run the test on hardware, follow [docs/TESTING.md](docs/TESTING.md)**
(checklist, how to read the results, troubleshooting, and a results log template).

## License

MPL-2.0 (see [LICENSE](LICENSE)). Packaging uses felucca-bsp (MPL-2.0) and
three Apache-2.0 boot/config blobs from JieLi's AC79 SDK; their notices are
copied next to the built package.
