<p>
  <img src="docs/assets/sum1-logo.svg" alt="SUM-1" height="64">
</p>

# SUM-1 — a pocket USB audio mixer for the M-VAVE FM-1

> 🚀 **New here? Start with the [Quick Start guide](docs/QUICK_START.md)** — a 3-minute read to get mixing.

**SUM-1** is replacement firmware that turns an M-VAVE FM-1 into a
small **4-input audio mixer**. Plug up to four USB audio devices (other FM-1s,
USB microphones, webcams, headsets…) into a USB hub, and SUM-1 mixes them
together and plays the result out of the FM-1's **3.5 mm headphone/line jack**.

> [!NOTE]
> **Status: working beta.** SUM-1 runs on real FM-1 hardware with two live
> inputs on a 4-port hub (gap-free capture, plug/unplug while playing).
> Setups with 3–4 inputs and saving your settings are still on the to-do list
> — see [Known limitations](#known-limitations).

## What you can do with it

- **Mix up to 4 USB audio sources** and hear them on speakers or headphones.
- **Shape every input separately** — volume, left/right position, input strip
  (pre-gain, stereo/L/R routing, phase, low-cut), and **16 white-key effects**
  (13 stackable on both inputs and Master: filters, bit-crusher, overdrive,
  rhythmic gate, tremolo, mono/width, DJ kill, dub echo, reverb,
  compressor/pump, phaser, beat stutter; plus 3 per-input vocal/mic effects:
  Auto-Tune, 4-voice Choir, and Anti-Feedback).
- **Tame microphone feedback** with the per-channel *Anti-Feedback* effect on
  key `G5` (`FB` — noise gate + low-cut + tiny pitch shift).
- **Plug and unplug devices while playing** — the other inputs keep going and
  each input keeps its settings.
- **Play and control up to 4 USB-MIDI devices (`SEQ`):** Switch between
  synths/grooveboxes on hub ports `P1`–`P4` (with `iProduct` names on screen),
  play notes in Chromatic or Scale-locked mode with cross-port **Hold/Latch** and
  **Layer All**, tweak 3 × 4 CC banks plus a 4-port `MULTI` bank, send debounced
  Program Changes, adjust per-port channel volume directly, and customize CC
  maps/templates in the browser.
- **Horizontal HOME mixer:** five stereo meter rows, one shared FX legend, per-bus FX amount cells (green → yellow → red), and a large K1–K4 parameter panel.
- **Direct EQ shortcut:** Tap the rightmost black key (F♯5) on the mixer to adjust the selected bus’s low/mid/mid-frequency/high EQ with K1–K4.
- **MASHINA MIDI mixer remote:** Incoming CCs on channels 11–15 directly address Master or CH1–CH4; channel 16 controls the selected bus. Set all supported FX amounts with values 0–127, plus levels, pan, mutes, solo, EQ and bypass. Control from TRS MIDI IN, BLE-MIDI or USB-device MIDI. See the [incoming CC map](docs/USER_GUIDE.md#mashina-sum1-midi-mixer-remote-incoming-ccs).
- **Keep other gear in time:** SUM-1 sends a tempo clock (BPM, hold **ARP**) to
  connected USB-MIDI devices such as a second FM-1 running Sloop.
- **Update the firmware like any other FM-1** — over USB from a computer, or
  over Wi-Fi.

Everything is on the FM-1's own keys and knobs, with as little menu-diving as
possible. See the [User Guide](docs/USER_GUIDE.md).

## What you need

| Item | Why |
| --- | --- |
| An **M-VAVE FM-1** | Runs SUM-1 (and is the "brain" of the mixer). |
| A **USB hub** (4 ports recommended) | Each device on the hub becomes one mixer channel. |
| A **5 V power source** (power bank or phone charger) | The FM-1 can't power a hub by itself — [see why below](#why-the-special-cable). |
| A **USB-C power/data splitter** (or an OTG "Y" cable) | Joins the FM-1's data wires with the power bank's power wires. |
| **USB audio devices** | Anything that shows up as a plain microphone/audio input on a computer (see [limitations](#known-limitations)). |
| Speakers or headphones | Plug into the FM-1's 3.5 mm jack. |

Step-by-step wiring (with pictures-in-text) is in [docs/SETUP.md](docs/SETUP.md).

### Why the special cable?

This is the one part that surprises people, so here it is in plain language:

1. **A hub needs power from "upstream".** Normally a computer powers the hub
   through the same cable that carries the data. The FM-1 acts like a tiny
   computer here (it is the USB *host*), but **its USB-C port can't send power
   out**. Without that 5 V from upstream, ordinary hubs simply stay switched off.
2. **USB-C hubs with a charging port are even pickier.** They wait for a
   digital "handshake" to decide who powers whom. The FM-1 can't take part in
   that handshake, so the hub waits forever.
3. **The fix is a splitter.** A small splitter (or Y-cable) takes *power only*
   from a power bank and *data only* from the FM-1, and presents both to the
   hub on one plug — the hub thinks it's plugged into a normal computer.
4. **Why people mention "D pins" and tape.** A USB plug has 4 wires: 2 for
   power and 2 for data (**D+ / D−**). Many power banks put a small "I can fast
   charge" signal on the data wires. If that signal reaches the hub it
   confuses it. Splitters that keep power and data apart avoid this; with a
   cheap Y-cable you have to **cover the two middle data pins** of the
   power-bank plug with tape.

Technical details: [USB power and hub requirements](docs/DESIGN.md#3-usb-power-and-hub-requirements).

```
 power bank / charger ──(power only)──┐
                                      ├─[ splitter ]──> USB hub ──> input 1 (CH1)
 FM-1 running SUM-1 ──(data only)─────┘                         ├─> input 2 (CH2)
                                                                 ├─> input 3 (CH3)
 3.5 mm out ──> speakers / headphones                            └─> input 4 (CH4)
```

## Known limitations

SUM-1 is a young project and the FM-1 is a small, specialised chip. Honest
list of what to expect:

| Limitation | In plain terms | Details |
| --- | --- | --- |
| **Needs a power splitter** | The hub must be powered from a power bank; the FM-1 can't do it. Your power bank's data pins must not reach the hub. | [Setup](docs/SETUP.md), [why](docs/DESIGN.md#3-usb-power-and-hub-requirements) |
| **Up to 4 inputs** | One channel per hub port (port 1 = CH1 … port 4 = CH4). | [Design](docs/DESIGN.md#44-hot-plug-and-port-to-channel-mapping) |
| **Only "plain" USB audio devices** | Devices must be *USB Audio Class 1* and *full speed* (the kind that works on any computer without a driver). Most phones and many high-end audio interfaces will **not** work. | [User Guide](docs/USER_GUIDE.md#which-devices-work) |
| **Output is the 3.5 mm jack only** | While acting as a USB host, the FM-1 can't also appear as a sound card on your computer. | [Design](docs/DESIGN.md#2-hardware-constraints) |
| **Short hiccup when plugging in a device** | Connecting a new device pauses the *other* inputs for roughly a tenth of a second, once. Unplugging is seamless. | [Design](docs/DESIGN.md#44-hot-plug-and-port-to-channel-mapping) |
| **Up to 16 remembered USB devices** | Master tempo/effects and per-device channel settings are saved across reboots and matched by USB device ID (the oldest profile rotates out after 16 distinct devices). | [User Guide](docs/USER_GUIDE.md#saving-settings-and-device-memory) |
| **3–4 inputs at once not yet fully tested** | 2 simultaneous inputs are verified gap-free; the hardware budget allows 4. | [Testing](docs/TESTING.md) |
| **Tempo sync &amp; MIDI control** | Tempo clock follows master BPM (hold **ARP**; Sloop: *GLO → SYSTEM → SYNC = USB*); **SEQ** toggles the 4-port USB-MIDI Controller with 16 remembered MIDI device profiles. | [User Guide](docs/USER_GUIDE.md#usb-midi-controller-seq) |

## Quick start

New to SUM-1? Follow the **[Quick Start guide](docs/QUICK_START.md)**: download,
flash, wire up and start mixing in a few minutes. You can also
[build the firmware yourself](docs/DEVELOPMENT.md).

> [!TIP]
> Plug the FM-1 back into a computer at any time to update or replace the
> firmware — SUM-1 automatically falls back to normal USB-device mode.

## Documentation

| Document | For | Contents |
| --- | --- | --- |
| [docs/QUICK_START.md](docs/QUICK_START.md) | Everyone | 3-minute path from unboxing to your first mix |
| [docs/SETUP.md](docs/SETUP.md) | Everyone | Parts list, wiring options, flashing, Wi-Fi, updating, going back to stock |
| [docs/USER_GUIDE.md](docs/USER_GUIDE.md) | Everyone | Screens, keys & knobs, effects, Anti-Feedback, tempo sync, troubleshooting |
| [docs/DESIGN.md](docs/DESIGN.md) | Developers | Architecture, USB host internals, audio pipeline, safety, code layout, roadmap |
| [docs/DEVELOPMENT.md](docs/DEVELOPMENT.md) | Developers | Building, versioning, flashing during development, releases/CI |
| [docs/TESTING.md](docs/TESTING.md) | Developers / testers | Host tests, hardware checklist, Wi-Fi debugger, recorded results |

## License

MPL-2.0 (see [LICENSE](LICENSE)). Packaging uses felucca-bsp (MPL-2.0) and
three Apache-2.0 boot/config blobs from JieLi's AC79 SDK; their notices are
copied next to the built package.
