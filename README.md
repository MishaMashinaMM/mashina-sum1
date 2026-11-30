# SUM-1

**SUM-1** turns an M-VAVE FM-1 into a small USB audio mixer: the FM-1 acts as
**USB Host**, and every class-compliant audio device plugged into a
self-powered USB hub becomes one mixer channel (FM-1 knobs = channel levels,
TFT = meters, 3.5 mm jack = stereo mix out).

> [!IMPORTANT]
> **Status: Phase 0 (feasibility spike).** The current firmware does **not** mix
> or output audio yet. It enumerates every UAC1 device behind a hub and measures
> whether the FM-1 can pull gapless audio from all of them at the same time.
> See [docs/DESIGN.md](docs/DESIGN.md) for the plan and the open questions.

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

- **The hub must be self-powered.** The FM-1 does not output 5 V on its USB-C
  port. With the Belkin AVC018, plug a USB-C PD charger into the hub; without
  it the hub stays unpowered. A powered USB 2.0 hub through a USB-C to USB-A
  OTG adapter is the fallback.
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

`sum1.fwsc` uses the standard FM-1 package identity (`FM-1_5891`), so any FM-1
flasher works: the VizardFM web flasher, `build/fm1/fm1_install.py`, or
The Firmware Hub. SUM-1 always boots in **USB Device** mode first and stays
there if a computer configures it within 1.5 s, so you can always reflash it
(or go back to VizardFM / stock) by plugging it into a computer.

## Spike controls

| Button | Action |
| --- | --- |
| `HOME` | Toggle USB Host (spike) and USB Device (flash) mode |
| `SEL` | Switch poll strategy: `BULK-EMU` (default) or `ISO` |
| `GLO` | Bus reset and re-enumerate all devices |

The host screen shows, per channel: hub port, USB address, format,
**delivered audio %** (100% = gapless), packets/s, errors/s, timeouts, and L/R
peak meters.

**To run the test on hardware, follow [docs/TESTING.md](docs/TESTING.md)**
(checklist, how to read the results, troubleshooting, and a results log template).

## License

MPL-2.0 (see [LICENSE](LICENSE)). Packaging uses felucca-bsp (MPL-2.0) and
three Apache-2.0 boot/config blobs from JieLi's AC79 SDK; their notices are
copied next to the built package.
