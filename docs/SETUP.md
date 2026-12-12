# SUM-1 Setup Guide

How to wire up, flash and start using SUM-1. For *what the controls do*, see
the [User Guide](USER_GUIDE.md). For *why* the wiring is the way it is, see
[DESIGN.md §3](DESIGN.md#3-usb-power-and-hub-requirements).

**Contents:** [1. Hardware setup](#1-hardware-setup) ·
[2. Flashing the firmware](#2-flashing-the-firmware) ·
[3. First start](#3-first-start) ·
[4. Wi-Fi and wireless updates](#4-wi-fi-and-wireless-updates) ·
[5. Going back to a computer / stock firmware](#5-going-back-to-a-computer--stock-firmware)

---

## 1. Hardware setup

### What you need

| Item | Notes |
| --- | --- |
| **M-VAVE FM-1** | Runs on its own battery in this setup. |
| **USB hub** (4 ports) | Tested: UGREEN 4-port USB-C 3.2 hub. Any self-powered or bus-powered hub should do; leave any "PD charging in" port on the hub **unplugged**. |
| **5 V power source** | Any USB power bank or phone charger (5 V, ideally ≥ 1 A so the hub and devices are happy). |
| **Splitter** | One of the two options below. |
| **USB audio inputs** | See [which devices work](USER_GUIDE.md#which-devices-work). |
| **Speakers / headphones** | 3.5 mm jack on the FM-1. |

### The idea in one picture

```
 power bank ──(5 V only)──┐
                          ├─[ splitter ]──> hub ──> port 1 → CH1
 FM-1 ──(data only)───────┘                    ├──> port 2 → CH2
                                                ├──> port 3 → CH3
                                                └──> port 4 → CH4
```

The splitter feeds the hub **power from the power bank** and **data from the
FM-1**, and the two must not be mixed — see [why](DESIGN.md#3-usb-power-and-hub-requirements).
In short: the FM-1 can't power a hub, and a power bank's "fast-charge" signal
on the data wires (**D+ / D−**) must never reach the hub.

### Option A — USB-C power/data splitter (recommended, cleanest)

A small 3-port USB-C board made for Raspberry Pi / PiKVM setups
(search for *"USB-C power and data splitter"*, *Geekworm* or *8086*;
pick the one with **three USB-C female ports** labelled roughly
`PWR`, `DATA`, and `OUT`).

```
FM-1 ──USB-C cable──> [DATA]  splitter  [OUT] ──> hub's USB-C upstream port
                              [PWR]
                                ▲
                      power bank / charger
```

- Needs **no tape and no extra adapters**: power and data are physically kept
  apart on the board.
- Use a plain USB-C cable from the FM-1 to `DATA`, and from your power bank to `PWR`.
- `OUT` goes straight into the hub's normal USB-C (upstream) port.

> [!NOTE]
> This is the option we recommend and have on order; the verified setup so far
> is Option B below. If you try Option A, please report how it goes.

### Option B — OTG "Y" cable + tape (verified)

Works with parts you can find almost anywhere, but needs one bit of tape:

```
FM-1 ──[USB-C male | OTG Y-cable | USB-A female]──[USB-A male → USB-C female adapter]──> hub
                          │
                  [USB-A male] ──> power bank
```

1. Use a **USB-C OTG power-injection Y-cable** (USB-C male to the FM-1,
   USB-A female towards the hub, USB-A male towards the power bank).
2. Add a plain **USB-A (male) → USB-C (female) adapter** between the Y-cable and
   the hub's upstream USB-C port. Passive adapters have a 56 kΩ resistor that
   tells the hub "I'm a regular host", which is exactly what we want.
3. **Cover the two middle pins** of the Y-cable's power-bank plug (the USB-A
   plug that goes into the power bank) with a small piece of tape or kapton.
   Those are the data pins (D− / D+). Power bank chargers often put a
   "fast-charge" voltage on them that would otherwise reach the hub and stop it
   from starting. (A USB "data blocker" adapter snapped onto that plug does the same
   job without tape.)
4. Leave the hub's own PD / charging port **unplugged**.

### Plugging it all in

1. Make sure the FM-1 is **not** connected to a computer.
2. Connect the splitter / Y-cable to the hub and to the power bank.
3. Connect the FM-1 to the data side of the splitter / Y-cable.
4. Plug your audio devices into the hub. **Port 1 → CH1 … port 4 → CH4** —
   each device keeps its channel (and settings) if you unplug and replug it
   into the same port.
5. Plug speakers/headphones into the FM-1's 3.5 mm jack.

### Quick checks if nothing shows up

| Symptom | Likely cause |
| --- | --- |
| Home screen shows `0/4` and the USB icon stays amber | Hub isn't getting 5 V (power bank off / not connected to `PWR`). |
| Hub lights flicker or it never "wakes up" | Power-bank data pins reach the hub (tape missing / wrong pins), or you used a hub's PD port instead of a plain upstream port. |
| A device is found but the channel stays greyed out | It isn't a USB Audio Class 1 full-speed device — see the [User Guide](USER_GUIDE.md#which-devices-work). |

More in [User Guide → Troubleshooting](USER_GUIDE.md#troubleshooting).

---

## 2. Flashing the firmware

SUM-1 uses the normal FM-1 firmware-package format (`.fwsc`, product
identity `FM-1_8915`), so any FM-1 flasher works.

1. **Get `sum1-<version>.fwsc`** from the project's Releases page, or build it
   yourself ([DEVELOPMENT.md](DEVELOPMENT.md)).
2. **Connect the FM-1 directly to your computer** (not through the hub) with a
   USB-C data cable. SUM-1/stock firmware shows up as a USB-MIDI device.
3. **Flash it** with one of:
   - `scripts/fm1_flash.py sum1.fwsc --yes` — Linux, zero dependencies
     (uses ALSA raw-MIDI).
   - `fm1_install.py` — the official FM-1 installer script, shipped with each release.
   - The Firmware Hub, or any other FM-1-compatible flasher.
4. Wait for the FM-1 to reboot. While it is still connected to the computer
   it shows **USB DEVICE** on its screen; that's expected.

> [!TIP]
> You can flash over a USB hub-less direct connection any time. SUM-1 never
> blocks the flasher: on power-up it waits ~1.5 s for a computer before
> switching to USB-host mode.

## 3. First start

1. Disconnect the FM-1 from the computer and connect the hub setup from §1.
2. After about 1.5 s SUM-1 switches to **USB host** mode on its own.
3. On the **Home** screen you should see:
   - the **top bar**: `SUM-1`, scope (`MST`), BPM, USB / Wi-Fi / Bluetooth /
     battery icons and the **active channel count** (`2/4`, etc.);
   - **Master** at the top followed by four **channel strips** (greyed out until a device appears);
   - the first four **black keys** glowing faintly for every connected input.
4. Play audio on an input — its meter should move and you should hear it on the
   3.5 mm output.

Next stop: the [User Guide](USER_GUIDE.md).

## 4. Wi-Fi and wireless updates

SUM-1's Wi-Fi is for **updates and diagnostics** (a mixer web UI is planned):

- If your FM-1 already has a saved Wi-Fi network (from other FM-1 firmware that
  stores one), SUM-1 reuses it automatically and shows the address on the
  **GLO** screen.
- Otherwise it can open its own hotspot **`SUM1-DBG`** (password `SUM1DEBUG`,
  address `192.168.4.1`).
- On the **GLO** screen, the **WIFI** item cycles *off / hotspot / join network*.
  Turning Wi-Fi off can save a little power and RF noise.

With Wi-Fi on you can update the firmware without unplugging anything:

```sh
python3 scripts/s1_debug.py discover                           # find the FM-1 (sum1.local)
python3 scripts/s1_debug.py ota sum1.fwsc                      # flash over Wi-Fi
python3 scripts/s1_debug.py --host <IP> ota sum1.fwsc          # if discovery fails
```

More commands (status, logs, diagnostics) are in [TESTING.md](TESTING.md#4-wireless-debugger-and-wi-fi-ota).

## 5. Going back to a computer / stock firmware

- **Plug the FM-1 into a computer** — SUM-1 detects it and drops back to normal
  USB-device mode automatically so you can reflash it.
- To force it, open **GLO** and set **USB ROLE** to **DEVICE (PC)** (or power-cycle
  the FM-1 *while it is connected to the computer*). Set it back to **AUTO (HOST)**
  afterwards.
- Flash the stock M-VAVE firmware (or any other FM-1 firmware) the usual way.
- Safety nets: SUM-1 never touches the FM-1's boot sector, and two failed boots
  in a row make it fall back to the USB updater ([DESIGN.md §8](DESIGN.md#8-networking-debug-and-ota)).
