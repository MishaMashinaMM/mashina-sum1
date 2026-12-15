# SUM-1 Quick Start

**Turn a small M-VAVE FM-1 into a pocket mixer that blends up to 4 USB mics and audio devices — in about 15 minutes of setup.**

*Reading time: ~3 minutes.*

```
  Mic ─┐
  Webcam ─┤                                    ┌─> Speakers /
  Headset ─┼─> [USB hub] ─> [FM-1 + SUM-1] ───┤   headphones
  Other FM-1 ─┘      ▲                          └─  (3.5 mm jack)
                     │
              [Power bank]
```

## What you'll end up with

- Up to **4 USB audio sources mixed together**, live.
- **Volume, left/right position and effects** (echo, overdrive, filters…) for each source.
- **Keep other gear in time or play synths:** SUM-1 sends BPM clock to USB-MIDI gear (hold **ARP**) and includes a 4-port **USB-MIDI Controller** mode (**SEQ**) with CC banks, Program Change, Hold, and Layer.

## Before you start

| You need | Notes |
| --- | --- |
| **M-VAVE FM-1** | The device that becomes your mixer |
| **USB hub** | 4 ports is ideal |
| **Power bank or phone charger** | Powers the hub |
| **USB-C power/data splitter** (or OTG "Y" cable) | Lets the power bank feed the hub. The FM-1 can't. |
| **USB audio devices** | Microphones, headsets, many webcams, other FM-1s |
| **Speakers or headphones** | Plug into the FM-1's 3.5 mm jack |
| **A computer** | Only for the one-time install |

> [!NOTE]
> Most phones and high-end audio interfaces **won't work** as inputs. Simple "plug and play" USB mics and headsets usually do.

## Step 1: Install SUM-1 on your FM-1 (one time)

1. **Download** the latest `sum1-<version>.fwsc` from the project's **Releases** page.
2. **Connect** the FM-1 to your computer with USB.
3. **Flash it** using your usual FM-1 flasher (details: [Flashing guide](SETUP.md#2-flashing-the-firmware)).
4. **Unplug** the FM-1 from the computer.

## Step 2: Connect everything

1. **Join power and data** with the splitter: power bank on its power side, FM-1 on its data side.
2. **Plug the splitter into the hub.**
3. **Plug your devices into the hub.** Port 1 becomes channel 1, port 2 channel 2, and so on.
4. **Plug speakers or headphones** into the FM-1's 3.5 mm jack.

Wiring photos and tips: [Setup guide](SETUP.md#1-hardware-setup).

## Step 3: Check it's alive

After about 2 seconds the screen shows your inputs.

- The top bar shows something like **`2/4`**, meaning two inputs are live.
- Each connected input's **black key glows faintly** on the FM-1.
- Speak into a mic. You should see the **level meter move** and hear it.

## Step 4: Try your first mix (the "aha" moment)

1. **Turn the K1–K4 knobs** to set the volume of channels 1–4.
2. **Hold a black key** (the first four) and turn **SELECT** to change *only* that input's volume. Turn **ALGORITHM** to move it left or right.
3. **Add an effect:** hold a black key, tap a **white key** (try `G4` for echo), then turn **K1**. The more you turn, the more effect you hear.
4. **Keep everything in time & control MIDI synths:** turn **PRESETS** to set the tempo, hold **ARP** to start/stop MIDI clock, and press **SEQ** to play notes or tweak CCs on USB-MIDI gear.
5. **Press SAVE** to remember your settings.

> [!TIP]
> **Mic squealing?** Move it away from the speakers, hold its black key and tap the rightmost white key (**`G5`** / `FB`), then turn **K1** up for Anti-Feedback. Press **EDIT** on Master or any input to set the song key/scale or input pre-gain/routing.

## Quick fixes

| Problem | Try this |
| --- | --- |
| Screen shows `0/4` | The hub has no power. Check the power bank is on and plugged into the splitter. |
| A device isn't detected | It may not be a compatible device. Try another one. |
| No sound | Turn up the **MASTER** knob. Check the channel isn't muted (**PLAY**). |
| Need to re-flash | Plug the FM-1 into your computer. SUM-1 switches back automatically. |

More: [Troubleshooting](USER_GUIDE.md#troubleshooting).

## What's next?

- **[User Guide](USER_GUIDE.md):** every screen, key, knob and effect.
- **[Setup guide](SETUP.md):** wiring options, Wi-Fi updates, going back to stock firmware.
- **[Main README](../README.md):** how it works, and known limitations.
