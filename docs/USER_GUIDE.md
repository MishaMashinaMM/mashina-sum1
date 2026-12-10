# SUM-1 User Guide

Everything you need to *use* SUM-1. For wiring and flashing see
[SETUP.md](SETUP.md); for how it works inside see [DESIGN.md](DESIGN.md).

**Contents:** [The big idea: scopes](#the-big-idea-master-or-one-input) ·
[Screens](#screens) · [Keys and knobs](#keys-and-knobs) ·
[Effects](#effects) · [Anti-Feedback](#anti-feedback-for-microphones) ·
[Tempo / BPM and MIDI clock](#tempo-bpm-and-midi-clock) ·
[Plugging devices in and out](#plugging-devices-in-and-out) ·
[Settings (GLO)](#settings-glo-screen) · [Which devices work](#which-devices-work) ·
[Troubleshooting](#troubleshooting)

---

## The big idea: Master or one input

SUM-1 has **five things you can adjust**: the four inputs (**CH1–CH4**) and the
merged **Master** mix. Every control — volume, pan, effects — acts on the current
**scope**:

| Scope | How you get there | What you adjust |
| --- | --- | --- |
| **Master** (`MST`) — default | Nothing selected, or press **HOME** on the Home screen | The merged output |
| **One input** (`CH1`…`CH4`) | Use the first **four black keys** (see below) | Only that input |

The first four **black keys** on the FM-1 (`F♯3, G♯3, A♯3, C♯4`) *are* the four inputs:

| Key light | Meaning |
| --- | --- |
| Off | Nothing plugged into that port |
| Faint glow | A device is connected |
| Full glow | That input is selected or the key is pressed |

Two ways to use them:

- **Hold** a black key while you turn a knob or tap an effect: only that input
  changes. Let go and you're back on Master. *(Quick, "peek" edits.)*
- **Tap** a black key to **lock** that input as the scope; tap it again (or
  press **HOME**) to go back to Master. *(Longer sessions.)*

Selected scope is always shown as a pill in the **top bar** (`MST` or `CH2`…).

## Screens

### Home (default)

```
 SUM-1  MST  120B   [USB] [Wi-Fi] [BT] [battery]  2/4
 CH1 ▮▮▮▮▮▮▮▮▮▮▯▯▯▯   gradient L/R level meter
     LPF HPF CRS DRV GAT TRM MNO KIL ECH   ← effects on this channel (faded = off)
 CH2 …
 CH3 …
 CH4 …
 MST …
 C1:100%  C2:100%  C3:100%  C4:100%         ← K1–K4 (Mix Levels by default)
```

- **Top bar:** brand, current scope, tempo (`120B` = 120 BPM, with a beat blink
  while the clock runs), connection icons, and the **active channel count**
  (`2/4` = two inputs are live).
- **Icons:** USB (host/device, green when inputs are streaming, amber when waiting),
  Wi-Fi (station or hotspot), Bluetooth, battery.
- **Level meters** run green → yellow → red per side (L/R) for every channel and Master.
- **Effect row** under each meter shows the 3-letter names of effects that are
  switched **on** for that channel; faded ones are off.
- **Bottom strip:** what **K1–K4** currently control — by default **Mix Levels**
  (`C1`–`C4` volumes); switches to effect parameters (`FX` / white key) or
  Anti-Feedback (`EDIT`).
- A short **banner** (about 1.5 s) confirms actions such as `CH2 MUTED` or `BPM: 128`.

### USB Tech screen

Press **OCT−** or **OCT+** to flip between Home and a technical monitor (hub
state, packets per second, error counts, delivery percentage per channel). Handy
for diagnosing a problematic device. Press either button again to go back.

### GLO (settings)

See [Settings (GLO screen)](#settings-glo-screen).

## Keys and knobs

| Control | In Master scope | In an input scope (`CH1`–`CH4`) |
| --- | --- | --- |
| **Black keys 1–4** | Select an input (hold = peek, tap = lock) | — |
| **White keys 1–11** (`F3`…`B4`) | Pick one of the 9 effects on **Master** (`F3`–`G4`; `A4` Auto-Tune / `B4` Choir jump to first input) and switch K1–K4 to FX mode | Pick one of the 11 effects (`F3`–`B4`) on **that input only** |
| **K1–K4** | Default (`ENV`): adjust **CH1–CH4 levels simultaneously** (faster turns accelerate); in `FX` mode: edit the focused effect | Same (`ENV` = CH1–CH4 levels, `FX` = that input's effect, `EDIT` = Anti-Feedback) |
| **ENV** | Tap to toggle/latch K1–K4 between 4-channel levels and FX; **hold** while turning K1–K4 to peek levels and snap back on release | Same |
| **FX** | Return K1–K4 directly to the last focused effect | Same |
| **LFO** | Toggle Vocoder mode on the first active input | Toggle **Vocoder** mode on this input |
| **SELECT** knob | Master trim (or Vocoder mix in Vocoder mode) | **Input volume** (or **Vocoder mix** in Vocoder mode) |
| **ALGORITHM** knob | Master balance (left ↔ right) | **Input pan** (or **Vocoder octave** in Vocoder mode) |
| **MASTER** knob | Overall output volume (always the main output) | Same |
| **PLAY** | Mute / unmute Master | Mute / unmute the input |
| **SEL** | Clear all solos | Solo the input |
| **REC** | Reset Master effects, trim and balance | Reset that input completely |
| **EDIT** | Jumps to the first connected input and opens its Anti-Feedback | Toggle Anti-Feedback on the K1–K4 knobs (long-press resets it) |
| **PRESETS** knob | Tempo (BPM) | Tempo (BPM) |
| **SEQ** | Start / stop the tempo clock | Same |
| **ARP** | Tap tempo (tap twice or more) | Same |
| **SAVE** | Save BPM, Master, and connected USB device profiles to flash immediately | Same |
| **OCT− / OCT+** | Home ↔ USB Tech | Same |
| **GLO** | Settings screen | Same |
| **HOME** | Leaves USB Tech / GLO; pressed on Home it returns to Master scope and Mix Levels | Same |

> [!TIP]
> The **SELECT** knob is an *endless* encoder, so volume changes never "jump"
> when you switch input. The **MASTER** knob is a normal potentiometer and always
> controls the final 3.5 mm output level.

## Effects

Eleven effects live on the white keys. The first nine are **stackable** per input *and* on Master; the tenth (**TUN** Auto-Tune on `A4`) and eleventh (**CHO** Choir on `B4`) are **per-input only** (`CH1–CH4`).

How effects work:

1. Every effect **starts off (0 %)**.
2. **Tap its white key** to focus it, then **turn K1** — the first knob is the
   *amount* (or *mix*); above 0 % the effect is on and its white-key light turns on.
3. K2–K4 shape the sound.
4. The effect **stays on** until you turn K1 back to 0 or **long-press its white
   key (~½ s)** to reset it.
5. White-key lights always reflect **the current scope** (Master, or the
   held/locked input): **off** = unused, **faint glow** = selected for K1–K4
   in FX mode (currently 0 %), **full glow** = effect active (> 0 %).

| Key | Effect | K1 | K2 | K3 | K4 | What it does |
| --- | --- | --- | --- | --- | --- | --- |
| F3 | **LPF** | AMT | RES | DRV | MIX | Low-pass filter (muffle / sweep) |
| G3 | **HPF** | AMT | SLP | AIR | MIX | High-pass filter (thin out) |
| A3 | **CRS** | AMT | BIT | DEC | TON | Bit-crush and sample-rate reduction |
| B3 | **DRV** | AMT | TON | ASY | MIX | Warm overdrive |
| C4 | **GAT** | AMT | DIV | DTY | SMH | Rhythmic gate locked to the tempo |
| D4 | **TRM** | AMT | DIV | PAN | SHP | Tempo-synced tremolo / auto-pan |
| E4 | **MNO** | AMT | BAS | BAL | SID | Mono / stereo width |
| F4 | **KIL** | AMT | MOD | FRQ | MIX | DJ-style band kill / cut |
| G4 | **ECH** | SND | DIV | FBK | TON | Tempo-synced dub echo send |
| A4 | **TUN** | MIX | SPD | HUM | FLX | Per-input Auto-Tune (uses `LFO` Root/Scale/Octave) |
| B4 | **CHO** | MIX | VOI | SPR | MOD | Per-input 4-voice Choir (uses `LFO` Root/Scale) |

`GAT`, `TRM` and `ECH` follow the SUM-1 tempo (see below).

### Auto-Tune (`A4` / `TUN`)

- **Per-input pitch correction:** Tap `A4` while an input (`CH1–CH4`) is selected (tapping `A4` from Master automatically jumps to the first active input). Raise **K1 (`MIX`)** above `0%` to enable Auto-Tune; it runs after Anti-Feedback and before the channel's other effects (`DRV`, `ECH`, etc.).
- **Knobs:**
  - **K1 (`MIX`):** Dry/wet mix (`0%` = off, `100%` = full tuned vocal).
  - **K2 (`SPD`):** Retune speed (`0ms` = hard snap, higher `ms` = smoother glide).
  - **K3 (`HUM`):** Humanize (`0–100%` relaxes correction on long sustained notes).
  - **K4 (`FLX`):** Flex-Tune (`0–100%` preserves expressive vibrato and pitch slides).
- **Key, scale & vocal range:** Reuses the channel's **Vocoder (`LFO`)** `RT` (Root), `SC` (Scale), and `ALGORITHM` Octave (`-1` = `BAS` 70–420 Hz, `0` = `ALT` 90–700 Hz, `+1` = `SOP` 160–1100 Hz). The bottom strip shows the active key/scale and live target note/cents while singing. When **Vocoder (`LFO`)** is actively running on the same channel, Auto-Tune yields until you exit Vocoder.

### Choir (`B4` / `CHO`)

- **Per-input 4-voice vocal ensemble & harmonizer:** Tap `B4` while an input (`CH1–CH4`) is selected (tapping `B4` from Master jumps to the first active input). Raise **K1 (`MIX`)** above `0%` to blend up to four stereo-panned harmony voices. When stacked with **TUN** (`A4`), Choir harmonies track the pitch-corrected note in a single granular pass without double latency.
- **Knobs:**
  - **K1 (`MIX`):** Dry/wet mix (`0%` = off, `100%` = full choir).
  - **K2 (`VOI`):** Chord/interval voicing (`UNI` unison, `OCT` ±octave, `3RD` diatonic ±3rd, `5TH` power/5th, `TRI` diatonic triad, `7TH` diatonic 7th, `OPN` open cathedral, `SUB` low bass choir).
  - **K3 (`SPR`):** Voice count & stereo spread (`0–100%`, scaling smoothly from 2 narrow voices up to 4 wide stereo voices).
  - **K4 (`MOD`):** Ensemble detune & timing drift (`0%` = tight locked harmony, `30–50%` = natural human choir, `100%` = wide lush chorus).
- **Key & scale:** Scale-aware voicings (`3RD`, `TRI`, `7TH`, `OPN`) follow the channel's **Vocoder (`LFO`)** `RT` (Root) and `SC` (Scale), shown in the bottom strip (`C MAJ TRI (LFO)`). Like Auto-Tune, Choir yields while **Vocoder (`LFO`)** is actively running on the same channel.

## Vocoder (`LFO`)

Press **LFO** to switch the currently selected input (or first active input) into a 12-band polyphonic channel vocoder. Your channel's normal effects stay active after the vocoder. Press **LFO** again (or switch back via **HOME** / **FX** / **EDIT**) to exit cleanly.

- **White keys (all 16):** play scale-quantized melodies (up to 4-voice polyphony with `CHORD = OFF`, or single-finger chords). Root-note keys glow faintly so you can see octaves; active keys glow bright. At `100%` mix, releasing all keys silences the vocoded channel cleanly.
- **Black keys 1–4:** switch which input feeds the vocoder.
- **Rightmost black key (`HOLD`):** glows faintly when available; press to latch active chords hands-free (bright glow while latched), press again to release.
- **Knobs in Vocoder mode:**
  - **SELECT:** Vocoder dry/wet mix (`0–100%`, defaults to `100%`) — hold **ENV** briefly any time to tweak channel levels without stopping the vocoder.
  - **ALGORITHM:** Octave shift (`-1`, `0`, `+1`).
  - **K1 (`CAR`):** Carrier waveform (`SAW`, `SUB`, `SUP` detuned dual-saw, `PLS` 25% pulse, `SQR` square+sub, `SYN` sync buzz, `WHS` whisper noise).
  - **K2 (`RT`):** Musical root (`C`–`B`).
  - **K3 (`SC`):** Scale (`CHR`, `MAJ`, `MIN`, `DOR`, `MIX`, `PMJ`, `PMN`, `BLU`).
  - **K4 (`CH`):** Chord mode (`OFF`, `OCT`, `5TH`, `TRI`, `7TH`, `SS2`, `SS4`).

## Anti-Feedback for microphones

If a microphone (for example a webcam mic) picks up the speakers you get that
howling feedback loop. SUM-1 has a dedicated stage **per input** to calm it down:

1. Select the noisy input (**hold or tap its black key**).
2. Press **EDIT**. The bottom strip switches to Anti-Feedback.
3. Turn the knobs:

| Knob | Setting | What it does |
| --- | --- | --- |
| **K1** | AMT | Anti-Feedback amount (0 = off) |
| **K2** | GAT | Noise-gate threshold — silences the mic between sounds |
| **K3** | SHF | Shifts the mic's pitch by 0–12 Hz so feedback can't build up |
| **K4** | HPF | Cuts low rumble (60–300 Hz) |

Press **EDIT** again to go back to effects. **Long-press EDIT** (~½ s) resets
Anti-Feedback for that input.

> [!TIP]
> Best results: move the mic away from the speakers or lower the volume first;
> then use `GAT` and a few Hz of `SHF` to stabilise the rest.

## Tempo (BPM) and MIDI clock

- The tempo shown in the top bar drives `GAT`, `TRM` and `ECH`.
- Turn **PRESETS** (40–240 BPM; faster turns move faster) or tap **ARP** to
  tap a tempo.
- **SEQ** starts/stops the clock. While the clock is *on* (GLO → **MIDI CLK**),
  SUM-1 sends standard **USB-MIDI clock** to every connected device that
  understands MIDI. Devices without MIDI (microphones, webcams…) are ignored
  automatically.
- The other device must be set to follow external USB clock. For another FM-1
  running Sloop: **GLO → SYSTEM → SYNC = USB**. It will lock on within about a
  second (Sloop smooths its tempo display, so it may lag a bit).

## Plugging devices in and out

- **Inputs map to hub ports:** port 1 → CH1, port 2 → CH2, port 3 → CH3, port 4 → CH4.
- **Unplugging** a device mutes just that channel; everything else carries on.
- **Plugging in** a device: its channel appears automatically (the black key
  starts to glow). The other channels may pause for roughly a tenth of a second
  while the hub switches the new port on — this happens once, then audio is
  smooth again.
- **Remembered devices:** if that USB audio device was saved before, SUM-1
  recognizes it by its USB device ID and restores its volume, pan, mute, solo,
  effects, and Anti-Feedback — even on a different hub port. New devices start
  with clean defaults.
- You don't need to press anything to rescan; the **RESCAN** item in GLO is only a
  manual fallback.

## Saving settings and device memory

- **What gets saved:** tempo (**BPM**), Master controls (**trim**, **balance**,
  **mute**, **Master FX**), and up to **16 remembered USB devices** (each
  device's **volume**, **pan**, **mute**, **solo**, **effects**,
  **Anti-Feedback**, and **vocoder** settings). Global setup options (**USB ROLE**, **USB POLL**,
  **WIFI**, **DAC OUT**, **MIDI CLK**) intentionally reset to their boot
  defaults on power-up.
- **How saving works:** settings save only when you press **SAVE** (from any
  screen), so flash writes never interrupt audio playback. When unsaved changes
  exist, **SAVE** glows bright amber; once saved, the **SAVE** LED dims. Moving
  a USB device between hub ports during a session also carries its settings over
  in memory.
- **Unrecognized vs. identical devices:** plugging in a different USB device
  loads clean defaults rather than reusing another device's effects. If two
  identical devices without unique USB serial numbers are plugged in at the
  same time, SUM-1 keeps them separate using their hub port as a tie-breaker.

## Settings (GLO screen)

Press **GLO** to open it (press again to leave). Navigate with the **PRESETS** or **K1**
knob; change values with **SELECT** (knob or button), **OCT−/OCT+** or **K2**.

| Item | Values | Meaning |
| --- | --- | --- |
| **USB ROLE** | `AUTO (HOST)` / `HOST ONLY` / `DEVICE (PC)` | AUTO = host on its own, switches to PC mode when plugged into a computer. Use `DEVICE (PC)` to force flash mode. |
| **USB POLL** | `BULK-EMU` / `ISO` | Advanced capture method — leave on `BULK-EMU` (see [DESIGN](DESIGN.md#42-multi-device-capture-sof-paced-bulk-emu)). |
| **USB RESCAN** | action | Restart device detection. |
| **WIFI** | `OFF` / `SOFTAP` / `STA` | Hotspot, join saved network, or off. Shows the IP address and firmware version. |
| **DAC OUT** | `ON (3.5MM)` / `MUTED` | Master switch for the 3.5 mm output. |
| **MIDI CLK** | `ON (24PPQN)` / `OFF` | Send tempo clock to MIDI devices. |

The header shows `SUM-1 v<version>` so you can always see which firmware is running.

## Which devices work

SUM-1 accepts devices that are:

- **USB Audio Class 1** (UAC1) — the "plug in and it just works" class on
  Windows/macOS/Linux/Chromebooks with no driver.
- **Full speed** (USB 1.1 / 12 Mbit/s).
- 16- or 24-bit, mono or stereo (up to 8 channels are decoded), sample rates from
  8 kHz to 48 kHz. Every input runs at its own rate and is converted internally,
  so a 16 kHz webcam and a 44.1 kHz FM-1 mix fine together.

✅ Typically works: other FM-1s, USB microphones, many webcams, many USB
headsets and simple sound cards.

❌ Typically doesn't: most **phones/tablets** (they act as USB-audio-2 or don't
send audio to a host), **UAC2-only** high-end interfaces, anything that needs a
vendor driver. A device that is found but isn't compatible is skipped (the
channel stays greyed out).

## Troubleshooting

| Symptom | Try this |
| --- | --- |
| Channel count stays `0/4` and the USB icon is amber | The hub isn't powered — check the power bank is connected to the splitter's power input and switched on ([Setup](SETUP.md#1-hardware-setup)). |
| Hub powers up but a port shows nothing | Device may not be UAC1/full-speed; try another device or open the **USB Tech** screen. |
| No sound out | Check **MASTER** knob, **DAC OUT** (GLO), Master mute (**PLAY** in Master scope) and the channel's mute/solo. |
| Everything is quiet except one channel | A channel may be **soloed** — press **SEL** in Master scope to clear solos. |
| Howling / feedback | Use [Anti-Feedback](#anti-feedback-for-microphones) and move the mic away from the speakers. |
| A device briefly disrupts the others when plugged in | Expected: ~0.1 s pause, once, then smooth. |
| Another FM-1 doesn't follow the tempo | Set its sync to USB and check **MIDI CLK** is ON. |
| Computer won't see the FM-1 for flashing | Set **USB ROLE** to `DEVICE (PC)` or power-cycle the FM-1 while connected to the computer. |

Still stuck? Capture diagnostics with the [Wi-Fi debugger](TESTING.md#4-wireless-debugger-and-wi-fi-ota)
and open an issue.
