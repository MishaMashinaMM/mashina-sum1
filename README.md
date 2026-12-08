# SUM-1

**SUM-1** turns an M-VAVE FM-1 into a small USB audio mixer: the FM-1 acts as
**USB Host**, and every class-compliant audio device plugged into a
self-powered USB hub becomes one mixer channel (FM-1 knobs = channel levels,
TFT = meters, 3.5 mm jack = stereo mix out).

> [!IMPORTANT]
> **Status: Phase 0 PASSED (2026-12-08).** The feasibility spike proved that an
> FM-1 can enumerate multiple UAC1 audio devices behind a 4-port USB-C 3.2 hub
> and capture **100% gapless concurrent audio** (`240,000 / 240,000` packets
> over 120 s, `0` errors) using SOF-paced `BULK-EMU` (while spec `ISO` is
> capped by the AC7911B SIE at 1 IN per ms frame = `100/N` %). Mixing + DAC
> output is Phase 1. See [docs/DESIGN.md](docs/DESIGN.md) and
> [docs/TESTING.md](docs/TESTING.md).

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

`sum1.fwsc` uses the standard FM-1 package identity (`FM-1_5891`), so any FM-1
flasher works: `scripts/fm1_flash.py` (zero-dependency Linux ALSA RawMIDI),
`build/fm1/fm1_install.py`, the VizardFM web flasher, or The Firmware Hub.
Once flashed once over USB, SUM-1 joins your saved VizardFM Wi-Fi network
(`0x097000`, or SoftAP `SUM1-DBG` / `192.168.4.1`) and supports remote testing
and RAM-staged Wi-Fi OTA via `scripts/s1_debug.py`. SUM-1 always boots in
**USB Device** mode first and stays there if a computer configures it within
1.5 s, so you can always reflash it (or go back to VizardFM / stock) over USB.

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
