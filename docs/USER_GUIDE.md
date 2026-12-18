# SUM-1 User Guide

Everything you need to *use* SUM-1. For wiring and flashing see
[SETUP.md](SETUP.md); for how it works inside see [DESIGN.md](DESIGN.md).

**Contents:** [The big idea: scopes](#the-big-idea-master-or-one-input) ·
[Screens](#screens) · [Keys and knobs](#keys-and-knobs) ·
[Effects](#effects) · [Multi-page EDIT](#multi-page-edit-keyscale--input-strip) ·
[Vocoder](#vocoder-lfo) · [USB-MIDI Controller](#usb-midi-controller-seq) ·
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

The black mixer display uses five horizontal bus rows and one common FX legend.

```
 SUM-1  MST  120B   [USB] [Wi-Fi] [BT] [battery]  2/4
 LP HP CR DR GT TR MN KL EC RV CP PH ST TN CH FB
 MST 100% C   ======== L
 EQ  LM       ======   R
 ■  ·  ·  ■  ·  ·  ·  ·  ■  ·  ·  ·  ·  –  –  –
 CH1  80% C   ======   L
 EQ           =====    R
 ·  ·  ·  ■  ·  ·  ·  ·  ·  ■  ·  ·  ·  ·  ·  ·
 CH2 …
 CH3 …
 CH4 …
 [K1]       [K2]       [K3]       [K4]
```

- **Top bar:** brand, current scope, tempo (`120B` = 120 BPM, with a beat blink
  while the clock runs), connection icons, and the **active channel count**
  (`2/4` = two inputs are live).
- **Icons:** USB (host/device, green when inputs are streaming, amber when waiting),
  Wi-Fi (station or hotspot), Bluetooth, battery.
- **Horizontal stereo meters** run green → yellow → red per side (L/R) for every
  channel and Master, with decaying **peak-hold** tick markers and red `CL`
  badges when a bus hits full scale.
- **Shared FX legend:** all 16 white-key effect names are shown once above the
  mixer. Each bus has a matching row of cells underneath its meters:
  dark grey = off (amount 0), near-black = unavailable. Active cells show the
  live K1 effect amount as a smooth green-to-yellow-to-red gradient: MIDI
  CC 1 = green, 64 = yellow, 127 = red. Intermediate values blend between
  those colors, regardless of whether the amount was changed on the FM-1 or
  via MIDI. A bypassed effect is amber with a dark strike-through.
  An amber outline marks the focused effect and selected bus.
  The last three effects are channel-only. Anti-Feedback remains active
  during channel FX bypass.
- **Left of each meter:** bus name, level percentage, pan, EQ tag and status
  indicators. Grey EQ = flat, teal = nonflat, cyan = focused for K1–K4 editing.
  Red `MU` = mute, cyan `S` = solo, amber `BP` = bypass.
  If more than four status tags are needed, the last slot cycles through
  the remaining tags. Unconnected audio channels display `OFF`; MIDI-only
  ports display `MIDI` and the device name.
- **Bottom panel:** what **K1–K4** currently control — by default **Mix Levels**
  (`C1`–`C4` volumes); switches to effect parameters (`FX` / white key),
  EQ (rightmost black key), Song/Channel setup (`EDIT`), or Vocoder (`LFO`).
- A short **banner** (about 1.5 s) confirms actions such as `CH2 MUTED` or `BPM: 128`.

### USB Tech screen

Press **GLO** twice (first press opens Settings, second press opens USB Tech) to
view the technical monitor (hub state, packets per second, error counts, delivery
percentage per channel). Handy for diagnosing a problematic device. Press **GLO**
again (or **HOME**) to go back to Home.

### GLO (settings)

See [Settings (GLO screen)](#settings-glo-screen).

## Keys and knobs

| Control | In Master scope | In an input scope (`CH1`–`CH4`) |
| --- | --- | --- |
| **Black keys 1–4** (`F♯3`–`C♯4`) | Select an input (hold = peek, tap = lock) | — |
| **Black keys 5–8** (`D♯4, F♯4, G♯4, A♯4`) | Direct mute toggle for **CH1–CH4** without changing scope | Same |
| **Black keys 9–10** (`C♯5, D♯5`) | **Quick Mix Scenes 1–2**: hold (~½ s) to save, tap to recall, **REC + tap** to clear | Same |
| **Rightmost black key (F♯5)** | Direct Master EQ: tap to focus K1–K4, hold (~½ s) without other controls to reset | Same, for the selected input |
| **White keys 1–16** (`F3`…`G5`) | Pick one of the 13 effects on **Master** (`F3`–`D5`; `E5` Auto-Tune / `F5` Choir / `G5` Anti-Feedback jump to first input) and switch K1–K4 to FX mode | Pick any of the 16 effects (`F3`–`G5`) on **that input only** |
| **K1–K4** | Default (`ENV`): adjust **CH1–CH4 levels simultaneously** (faster turns accelerate); in `FX`: edit the focused effect; in `EQ`: three-band EQ; in `EDIT`: Song Key, Limiter & Mono | Same (`ENV` = CH1–CH4 levels, `FX` = that input's effect, `EQ` = that input’s EQ, `EDIT` = Key/Scale or Input Strip) |
| **ENV** | Tap to toggle/latch K1–K4 between 4-channel levels and FX; **hold** while turning K1–K4 to peek levels and snap back on release | Same |
| **FX** | Return K1–K4 directly to the last focused effect | Same |
| **LFO** | Toggle Vocoder mode on the first active input | Toggle **Vocoder** mode on this input |
| **SELECT** knob | Master trim (or Vocoder mix in Vocoder mode) | **Input volume** (or **Vocoder mix** in Vocoder mode) |
| **ALGORITHM** knob | Master balance (left ↔ right) | **Input pan** |
| **MASTER** knob | Overall output volume (always the main output) | Same |
| **PLAY** | Mute / unmute Master | Mute / unmute the input |
| **SEL** | Clear all solos | Tap: solo the input; hold (~½ s): clear all solos |
| **REC** | Hold (~½ s): reset Master effects, trim, balance, limiter and mono | Hold (~½ s): reset that input completely |
| **EDIT** | Cycle Master Edit (`1/3 KEY` → `2/3 EQ` → `3/3 DUCK` → exit; long-press resets active page) | Cycle Channel Edit (`1/3 KEY` → `2/3 IN` → `3/3 EQ` → exit; long-press resets active page) |
| **PRESETS** knob | Tempo (BPM) | Tempo (BPM) |
| **SEQ** | Toggle the **USB-MIDI Controller** screen (`MIDI` mode) | Same |
| **ARP** | Tap: **Tap Tempo**; hold (~0.35 s): **Start / Stop** tempo clock | Same |
| **SAVE** | Save BPM, Master, Quick Mix Scenes, and connected USB profiles to flash immediately | Same |
| **OCT− / OCT+** | **OCT−:** FX Bypass (tap latch / hold ≥ 350 ms A-B peek); **OCT+:** Smooth Master Fade-Out/In | Same (or **Vocoder octave** `−1..+1` in `LFO` mode) |
| **GLO** | Cycle Settings → USB Tech → Home (press twice for USB Tech) | Same |
| **HOME** | Leaves USB Tech / GLO; pressed on Home it returns to Master scope and Mix Levels | Same |

> [!TIP]
> The **SELECT** knob is an *endless* encoder, so volume changes never "jump"
> when you switch input. The **MASTER** knob is a normal potentiometer and always
> controls the final 3.5 mm output level.

### Direct Mutes and Quick Mix Scenes

Outside Vocoder (`LFO`) mode, the middle and upper black keys provide instant live controls without leaving your current scope:

- **Direct CH1–CH4 Mutes (`D♯4, F♯4, G♯4, A♯4`):** Tap any key to mute or unmute `CH1`–`CH4` directly. The key stays **off** when unplugged, glows **faintly** when active and unmuted, and glows **bright** when muted.
- **Quick Mix Scenes 1 & 2 (`C♯5, D♯5`):**
  - **Save:** Hold a scene key (~½ s) until the banner says `SCENE N SAVED`.
  - **Recall:** Tap a lit scene key to jump back to that snapshot cleanly with no audio gap.
  - **Clear:** Hold **REC** and tap the scene key (`SCENE N CLEARED`).
  - **Key lights:** **Off** = empty, **faint** = saved (or modified since recall), **bright** = currently matching that scene.
  - **What a scene captures:** Channel `level`, `pan`, `mute`, `solo`, 3-band `EQ`, the 15 creative channel FX (`LP`–`CH`), Master `trim`, `balance`, `mute`, `limiter`, `mono`, Master `EQ`, Master FX (`LP`–`ST`), and Song Key/Scale. It intentionally leaves **Anti-Feedback (`G5`)**, **Input Strip (`PRE`/`IN`/`PHS`/`LC`)**, **Talkover Ducker**, **Tempo (`BPM`)**, and the physical **MASTER** pot untouched so mic safety and clock sync stay intact. Scenes recall smoothly with click-free gain slew and persist to flash when you press **SAVE**.

## Effects

All **16 white keys** hold an effect. The first 13 (`F3`–`D5`) are **contiguous and stackable** per input *and* on Master; the last three (`E5` `TN` Auto-Tune, `F5` `CH` Choir, and `G5` `FB` Anti-Feedback) are **per-input only** (`CH1–CH4`).

How effects work:

1. Every effect **starts off (0 %)**.
2. **Tap its white key** to focus it, then **turn K1** — the first knob is the
   *amount* (or *mix* / *send*); above 0 % the effect is on and its white-key light turns on.
3. K2–K4 shape the sound.
4. The effect **stays on** until you turn K1 back to 0 or **long-press its white
   key (~½ s)** to reset it.
5. White-key lights always reflect **the current scope** (Master, or the
   held/locked input): **off** = unused, **dim blink (`1 ↔ 0`)** = selected for
   K1–K4 in FX mode (currently 0 %), **full glow** = effect active (> 0 %),
   **bright pulse (`2 ↔ 1`)** = effect active *and* currently focused in FX mode.

| Key | Tag | Effect | K1 | K2 | K3 | K4 | What it does |
| --- | --- | --- | --- | --- | --- | --- | --- |
| F3 | **LP** | **LPF** | AMT | RES | DRV | MIX | Low-pass filter (muffle / sweep) |
| G3 | **HP** | **HPF** | AMT | SLP | AIR | MIX | High-pass filter (thin out) |
| A3 | **CR** | **CRUSH** | AMT | BIT | DEC | TON | Bit-crush and sample-rate reduction |
| B3 | **DR** | **DRIVE** | AMT | TON | ASY | MIX | Warm overdrive |
| C4 | **GT** | **GATE** | AMT | DIV | DTY | SMH | Rhythmic gate locked to the tempo |
| D4 | **TR** | **TREM** | AMT | DIV | PAN | SHP | Tempo-synced tremolo / auto-pan |
| E4 | **MN** | **MONO** | AMT | BAS | BAL | SID | Mono / stereo width |
| F4 | **KL** | **KILL** | AMT | MOD | FRQ | MIX | DJ-style band kill / cut |
| G4 | **EC** | **ECHO** | SND | DIV | FBK | TON | Tempo-synced dub echo send |
| A4 | **RV** | **REVERB** | SND | DEC | DMP | PRE | Stereo reverb send (decay, damping, pre-delay) |
| B4 | **CP** | **COMP** | AMT | THR | PMP | MUP | Compressor + BPM sidechain pump + makeup gain |
| C5 | **PH** | **PHASER** | AMT | RAT | FBK | CLR | 4-stage stereo all-pass phaser |
| D5 | **ST** | **STUT** | AMT | DIV | PIT | DEC | BPM-synced beat stutter / freeze (0.5×–2.0× pitch) |
| E5 | **TN** | **TUNE** | MIX | SPD | HUM | FLX | Per-input Auto-Tune (uses `EDIT` Key/Scale/Range) |
| F5 | **CH** | **CHOIR** | MIX | VOI | SPR | MOD | Per-input 4-voice Choir (uses `EDIT` Key/Scale) |
| G5 | **FB** | **ANTI-FB** | AMT | GAT | SHF | HPF | Per-input Anti-Feedback (gate + pitch shift + rumble cut) |

`GT`, `TR`, `EC`, `CP` (`PMP`), and `ST` follow the SUM-1 tempo (see below).

### Reverb (`A4` / `RV`), Compressor (`B4` / `CP`), Phaser (`C5` / `PH`), and Stutter (`D5` / `ST`)

- **Reverb (`RV`):** Shared stereo reverb send bus (like `EC`). Turn **K1 (`SND`)** up on any channel or Master; **K2 (`DEC`)** sets tail length, **K3 (`DMP`)** darkens high-frequency reflections, and **K4 (`PRE`)** sets pre-delay (`0–45 ms`).
- **Compressor / Pump (`CP`):** 4:1 compressor + tempo-locked sidechain pump. **K2 (`THR`)** lowers the threshold, **K3 (`PMP`)** ducks audio rhythmically on every beat, and **K4 (`MUP`)** adds makeup gain.
- **Phaser (`PH`):** 4-stage quadrature stereo phaser. **K2 (`RAT`)** sets LFO speed (`0.1–6.0 Hz`), **K3 (`FBK`)** adds resonance, and **K4 (`CLR`)** shifts the notch sweep center.
- **Beat Stutter (`ST`):** Captures a tempo-locked slice (`1/4`–`1/32` on **K2 `DIV`**) and loops it with click-free crossfading. **K3 (`PIT`)** bends playback speed (`0.5×`–`2.0×`) and **K4 (`DEC`)** fades repeats (`0%` = infinite freeze). Master `ST` takes priority if both Master and a channel enable it.

### Auto-Tune (`E5` / `TN`)

- **Per-input pitch correction & built-in chromatic tuner:** Tap `E5` while an input (`CH1–CH4`) is selected (tapping `E5` from Master jumps to the first active input). Leave **K1 (`MIX`) at `0%`** to use **Dry Chromatic Tuner** mode — live pitch detection (`TUNER A4 +0c`) displays on the bottom strip and in BBS without altering the dry audio, and even works when that channel is **muted** for silent tuning! Raise **K1 (`MIX`)** above `0%` to enable Auto-Tune pitch correction (runs after Anti-Feedback and before the channel's other effects).
- **Knobs:**
  - **K1 (`MIX`):** Dry/wet mix (`0%` = off, `100%` = full tuned vocal).
  - **K2 (`SPD`):** Retune speed (`0ms` = hard snap, higher `ms` = smoother glide).
  - **K3 (`HUM`):** Humanize (`0–100%` relaxes correction on long sustained notes).
  - **K4 (`FLX`):** Flex-Tune (`0–100%` preserves expressive vibrato and pitch slides).
- **Key, scale & vocal range:** Uses the effective Key, Scale, and Range (`-1` = `BAS` 70–420 Hz, `0` = `ALT` 90–700 Hz, `+1` = `SOP` 160–1100 Hz) set in **EDIT**. The bottom strip shows the active key/scale and live target note/cents while singing. When **Vocoder (`LFO`)** is actively running on the same channel, Auto-Tune yields until you exit Vocoder.

### Choir (`F5` / `CH`)

- **Per-input 4-voice vocal ensemble & harmonizer:** Tap `F5` while an input (`CH1–CH4`) is selected (tapping `F5` from Master jumps to the first active input). Raise **K1 (`MIX`)** above `0%` to blend up to four stereo-panned harmony voices. When stacked with **TN** (`E5`), Choir harmonies track the pitch-corrected note in a single granular pass without double latency.
- **Knobs:**
  - **K1 (`MIX`):** Dry/wet mix (`0%` = off, `100%` = full choir).
  - **K2 (`VOI`):** Chord/interval voicing (`UNI` unison, `OCT` ±octave, `3RD` diatonic ±3rd, `5TH` power/5th, `TRI` diatonic triad, `7TH` diatonic 7th, `OPN` open cathedral, `SUB` low bass choir).
  - **K3 (`SPR`):** Voice count & stereo spread (`0–100%`, scaling smoothly from 2 narrow voices up to 4 wide stereo voices).
  - **K4 (`MOD`):** Ensemble detune & timing drift (`0%` = tight locked harmony, `30–50%` = natural human choir, `100%` = wide lush chorus).
- **Key & scale:** Scale-aware voicings (`3RD`, `TRI`, `7TH`, `OPN`) follow the effective **EDIT** `RT` (Root) and `SC` (Scale), shown in the bottom strip (`C MAJ TRI (EDT)`). Like Auto-Tune, Choir yields while **Vocoder (`LFO`)** is actively running on the same channel.

### Anti-Feedback for microphones (`G5` / `FB`)

If a microphone (for example a webcam mic) picks up the speakers you get that howling feedback loop. SUM-1 has a dedicated pre-Vocoder/pre-FX stage **per input** on the rightmost white key (`G5`):

1. Select the noisy input (**hold or tap its black key**, or tap `G5` directly from Master to jump to the first active input).
2. Turn **K1 (`AMT`)** up above `0%` to switch it on.
3. Shape K2–K4:
   - **K2 (`GAT`):** Noise-gate threshold — silences the mic between sounds.
   - **K3 (`SHF`):** Shifts the mic's pitch by `0–12 Hz` so feedback can't build up.
   - **K4 (`HPF`):** Cuts low rumble (`60–300 Hz`).

Long-press `G5` (~½ s) resets Anti-Feedback for that input.

> [!TIP]
> Best results: move the mic away from the speakers or lower the volume first;
> then use `GAT` and a few Hz of `SHF` to stabilise the rest.

## Direct EQ (rightmost black key, F♯5)

On the Home Mixer, tap **F♯5** to place the four K knobs directly on the selected Master or channel EQ. The key glows bright while editing, and its EQ tag lights cyan beside the focused meters (grey = flat, teal = nonflat when unfocused). No EDIT page cycling is required.

- **K1 (LOW):** Low shelf (±12 dB).
- **K2 (MID):** Mid band gain (±12 dB).
- **K3 (FREQ):** Mid frequency (250 Hz–4 kHz).
- **K4 (HIGH):** High shelf (±12 dB).

Tap or hold a channel selection key to edit a different channel without leaving EQ mode. Hold F♯5 for ~½ s without moving any control to reset only that scope's EQ; turning a knob or changing scope cancels the reset gesture. Press a white FX key or FX to return to effect editing; ENV still provides level control/peek. F♯5 retains its normal HOLD/keyboard behavior in Vocoder and USB-MIDI Controller modes. EQ remains available through the original EDIT pages and SAVE.

## Multi-page EDIT (Key/Scale & Input Strip)

Press **EDIT** to open setup parameters for the current scope (press again to advance pages or exit; **long-press EDIT** ~½ s resets the active page):

### In Master scope (`MST EDIT`)

**Page 1/3 — Song Key & Master (`KEY`):**
- **K1 (`RT`):** Global Song Root (`C`–`B`) — inherited by all channels set to `GLB`.
- **K2 (`SC`):** Global Song Scale (`CHR`, `MAJ`, `MIN`, `DOR`, `MIX`, `PMJ`, `PMN`, `BLU`).
- **K3 (`LIM`):** Master Soft-Limiter drive/glue (`0–100%`).
- **K4 (`OUT`):** Master stereo/mono fold (`ST` / `MNO`).

**Page 2/3 — Master 3-Band EQ (`EQ`):**
- **K1 (`LO`):** Low shelf (`±12 dB`).
- **K2 (`MD`):** Mid peaking band (`±12 dB`).
- **K3 (`FRQ`):** Mid sweep frequency (`250 Hz`–`4.0 kHz`).
- **K4 (`HI`):** High shelf (`±12 dB`).

**Page 3/3 — Master Talkover Ducker (`DUCK`):**
- **K1 (`SRC`):** Voice/sidechain trigger channel (`OFF`, `CH1`–`CH4`). Automatically ducks all other active channels whenever `SRC` speaks or plays above threshold.
- **K2 (`DEP`):** Duck depth (`0` to `-24 dB`).
- **K3 (`THR`):** Envelope trigger threshold (`0–100%`).
- **K4 (`REL`):** Recovery release time (`50 ms`–`1.5 s`).

### In a channel scope (`CH1`–`CH4`)

**Page 1/3 — Musical Key & Range (`KEY`):**
- **K1 (`LNK`):** Key source — `GLB` (follows Master Song Root/Scale) or `CH` (independent override for this channel). Turning `RT` or `SC` automatically switches `LNK` to `CH`.
- **K2 (`RT`):** Channel Root (`C`–`B`).
- **K3 (`SC`):** Channel Scale (`CHR`..`BLU`).
- **K4 (`RNG`):** Vocal pitch-detection range (`BAS`, `ALT`, `SOP`, shared with Vocoder octave).

**Page 2/3 — Input Strip (`IN`, runs pre-FX):**
- **K1 (`PRE`):** Pre-FX input gain (`-12` to `+18 dB`) — boosts quiet mics before `TN`/`LFO`/`DR`.
- **K2 (`IN`):** Input channel routing (`ST` stereo, `L` left-to-both, `R` right-to-both, `L+R` mono sum).
- **K3 (`PHS`):** Polarity invert (`NRM` / `INV`).
- **K4 (`LC`):** Input low-cut rumble filter (`OFF`, `80H`, `120H`, `180H`).

**Page 3/3 — Channel 3-Band EQ (`EQ`):**
- **K1 (`LO`):** Low shelf (`±12 dB`).
- **K2 (`MD`):** Mid peaking band (`±12 dB`).
- **K3 (`FRQ`):** Mid sweep frequency (`250 Hz`–`4.0 kHz`).
- **K4 (`HI`):** High shelf (`±12 dB`).

## Vocoder (`LFO`)

Press **LFO** to switch the currently selected input (or first active input) into a 12-band polyphonic channel vocoder. Your channel's normal effects stay active after the vocoder, and its musical key/scale comes from **EDIT** (`GLB` or `CH`). Press **LFO** again (or switch back via **HOME** / **FX** / **EDIT**) to exit cleanly.

- **White keys (all 16):** play scale-quantized melodies (up to 4-voice polyphony with `CHORD = OFF`, or single-finger chords). Root-note keys glow faintly so you can see octaves; active keys glow bright. At `100%` mix, releasing all keys silences the vocoded channel cleanly.
- **Black keys 1–4:** switch which input feeds the vocoder.
- **Rightmost black key (`HOLD`):** glows faintly when available; press to latch active chords hands-free (bright glow while latched), press again to release.
- **Buttons & knobs in Vocoder mode:**
  - **OCT− / OCT+:** Octave shift (`-1`, `0`, `+1`).
  - **SELECT:** Vocoder dry/wet mix (`0–100%`, defaults to `100%`) — hold **ENV** briefly any time to tweak channel levels without stopping the vocoder.
  - **ALGORITHM:** Input pan (unchanged from normal channel mode).
  - **K1 (`CAR`):** Carrier waveform (`SAW`, `SUB`, `SUP` detuned dual-saw, `PLS` 25% pulse, `SQR` square+sub, `SYN` sync buzz, `WHS` whisper noise).
  - **K2 (`FMT`):** Formant shift (`-3` to `+3` filter bands — shifts vocal character up/down without changing pitch).
  - **K3 (`REL`):** Envelope release / smear (`0–100%` — from crisp articulate speech to lush pad tails).
  - **K4 (`CH`):** Chord mode (`OFF`, `OCT`, `5TH`, `TRI`, `7TH`, `SS2`, `SS4`).

## USB-MIDI Controller (`SEQ`)

Press **SEQ** from any screen to switch into **USB-MIDI Control** mode (`LED`: off when no USB-MIDI gear is attached, faint when ready, bright when open). You can play and tweak up to four USB-MIDI devices on hub ports `P1`–`P4` without interrupting USB audio capture or mixing:

- **Switch target port:** Tap **SEL** to cycle across connected MIDI ports (`P1`–`P4`), or hold **SEL** (~0.4 s) to arm **LAYER ALL** and drive every connected MIDI device together.
- **27-key keyboard & Hold/Latch:** Play the keys in Chromatic (`CHR`) or Scale-locked (`SCL`) mode (`SCL` disables unmapped black keys and follows Song Key/Scale). Tap **PLAY** to latch **HOLD** notes on the active target—latched notes keep sounding while you hop to another port to tweak or solo over them. Tap **PLAY** again on that port to release them cleanly.
- **3 × 4 CC banks + `MULTI` bank:** Tap **FX** to cycle `1/4 SYNTH` (`CUT`, `RES`, `ATK`, `REL`), `2/4 MOD/FX` (`MOD`, `EXP`, `REV`, `CHO`), `3/4 MIX/USR` (`VOL`, `PAN`, `SUS`, `BRT`), and `4/4 MULTI`, which lets **K1–K4** control one chosen CC on `P1`–`P4` simultaneously.
- **Encoders in MIDI mode:** **SELECT** adjusts the active port's audio channel volume (or Master Trim if that port is MIDI-only), **ALGORITHM** dials Program Change (`0–127`, sent after a 120 ms settle debounce), **PRESETS** adjusts BPM, and **OCT− / OCT+** shifts keyboard octave (`−3..+3`).
- **Quick Levels peek & Panic:** Hold **ENV** to turn **K1–K4** back into live `CH1–CH4` audio faders while held. Hold **REC** (~0.5 s) to send **MIDI Panic** (All Notes Off + All Sound Off + clear Hold) across all four ports.
- **Edit routing & CC numbers (`EDIT`):** Press **EDIT** to toggle `1/2 ROUT` (Channel `1..16`, Velocity `1..127`, `CHR`/`SCL`, per-port Clock Enable) and `2/2 MAP` (assign MIDI CC# `0..127` per knob, or pick which CC slot each port exposes in `MULTI`).
- **BBS MIDI Deck & templates:** Click **MIDI** in the top bar of BBS for a visual 4-port configurator with one-click synth templates, custom 4-character CC labels, cable/channel routing, and a clickable keyboard. Up to 16 USB-MIDI device configs auto-save in dedicated flash memory (`FL_AUTO`).

## MASHINA SUM1 MIDI mixer remote (incoming CCs)

Send Control Change messages on **MIDI channels 11–16** using the FM-1 TRS MIDI IN, BLE-MIDI (from a central/host such as a phone or computer), or USB-MIDI when SUM1 is in PC DEVICE mode. TRS and BLE can be used while audio devices are wired to the USB hub. USB MIDI behind the audio hub is output-only; this feature does not enable USB-host MIDI input or audio over Bluetooth/Wi-Fi.

On MIDI channel 16, each incoming transport has an independent remote target (Master by default); the FM-1 panel and BBS can keep their own display/FX focus. Select a target once, then send any number of per-effect or selected-bus controls. The remote target remains selected when a pad sends a release of 0. Targets reset on reboot; USB/BLE selectors also reset on disconnect.

| CC on MIDI channel 16 | Remote target (value 64–127 selects) |
| --- | --- |
| 80 | Master |
| 81 | Track 1 |
| 82 | Track 2 |
| 83 | Track 3 |
| 84 | Track 4 |

Alternatively, address the target directly using the message's MIDI channel. No selection message is required and direct messages never change the channel-16 selection.

| MIDI channel | Target |
| --- | --- |
| 11 | Master |
| 12 | Track 1 |
| 13 | Track 2 |
| 14 | Track 3 |
| 15 | Track 4 |
| 16 | Currently selected target |

| CC on channels 11–16 | Effect (0 = OFF, 1–127 = amount) |
| --- | --- |
| 42, 43, 44, 45 | LPF, HPF, CRUSH, DRIVE |
| 46, 47, 48, 49 | GATE, TREM, MONO/WIDTH, KILL |
| 50, 51, 52, 53 | ECHO, REVERB, COMP, PHASER |
| 54, 55, 56, 57 | STUT, TUNE, CHOIR, ANTI-FB |

Example: on MIDI channel 16 send CC81=127, then CC45=64 to set Track 1 DRIVE to approximately 50%. Or send CC45=64 on MIDI channel 12 to achieve the same result with a single message. CC45=0 turns it off; 127 sets the maximum amount. All 128 values set K1 (AMT, SND or MIX) directly; K2–K4 are never changed. Values are not binary ON/OFF and do not restore a previous amount. The current values are saved using SAVE as before. Echo/reverb tails decay naturally after the send is set to zero. TUNE, CHOIR and ANTI-FB are ignored on Master.

For momentary pads, send the desired FX amount on press and zero on release. Using a direct MIDI channel (11–15) guarantees the release addresses the same bus even if you change the channel-16 selection. Use fixed-value pads or continuous knobs/faders for precise amounts; controllers must support per-pad/knob MIDI channels to mix direct targets on one controller. On channel 16, both press and release act on whichever bus is selected at the time.

| CC on channels 11–16 | Selected or directly addressed bus control |
| --- | --- |
| 85 | Level (Master = Trim) |
| 86 | Pan/balance, 64 = centre |
| 87, 88, 89 | Mute, solo (channel only), FX-chain bypass |
| 90, 91, 92 | EQ low, mid, high (-12 to +12 dB, 64 = flat) |
| 93 | EQ mid frequency |

The following direct mappings also work on MIDI channel 16 regardless of remote selection; they are compatible with the author's documented mixer CC numbers.

| CC | Fixed target |
| --- | --- |
| 20–23 | CH1–CH4 level |
| 24–27 | CH1–CH4 pan |
| 28–31 | CH1–CH4 mute |
| 102–105 | CH1–CH4 solo |
| 106–109 | CH1–CH4 FX-chain bypass |
| 7, 10, 11 | Master output level, balance, trim |
| 12, 14, 15 | Master FX-chain bypass, mute, fade |
| 9 | Tap tempo (rising edge: 64–127; release to re-arm) |

Continuous controls accept 0–127; mute, solo, fade and bypass use 0–63 OFF / 64–127 ON. If a physical MASTER pot is moved after CC7, the pot takes over. Ordinary MIDI controllers do not receive BBS SysEx meter telemetry unless they initiate the BBS protocol. Outgoing SEQ controller banks and USB-MIDI clock remain unchanged.

## Tempo (BPM) and MIDI clock

- The tempo shown in the top bar drives `GT`, `TR`, `EC`, `CP` (`PMP`), and `ST`.
- Turn **PRESETS** (40–240 BPM; faster turns move faster) or tap **ARP** to
  tap a tempo.
- Hold **ARP** (~0.35 s) to start/stop the clock (`ARP` LED blinks on the beat
  when running). While the clock is *on* (GLO → **MIDI CLK**),
  SUM-1 sends standard **USB-MIDI clock** to connected MIDI devices whose
  per-port clock toggle (`MIDI EDIT 1/2`) is enabled. Devices without MIDI
  (microphones, webcams…) are ignored automatically.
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
  **mute**, **song key/scale**, **limiter**, **mono**, **Master EQ**, **Talkover
  Ducker**, **Master FX**), **Quick Mix Scenes 1 & 2** (`C♯5`/`D♯5`), **BLE MIDI**
  enable/disable preference, and up to **16 remembered USB devices** (each
  device's **volume**, **pan**, **mute**, **solo**, **input strip**
  `PRE`/`IN`/`PHS`/`LC`, **3-band EQ**, **per-channel key override**, **16 effects**, and
  **vocoder** `CAR`/`FMT`/`REL`/`CH`/`MIX`/`OCT` settings), plus up to
  **16 USB-MIDI controller profiles** (`CH`, `Cable`, velocity, octave, keymap,
  per-port clock toggle, Program Change, `MULTI` slot, and custom CC#/labels
  in dedicated flash `FL_AUTO`).
  Other global setup options (**USB ROLE**, **USB POLL**, **WIFI**, **DAC OUT**,
  **MIDI CLK**) intentionally reset to their boot defaults on power-up.
- **How saving works:** settings save only when you press **SAVE** (from any
  screen), so flash writes never interrupt audio playback. When unsaved changes
  exist, **SAVE** glows bright amber; once saved, the **SAVE** LED dims. Moving
  a USB device between hub ports during a session also carries its settings over
  in memory.
- **Unrecognized vs. identical devices:** plugging in a different USB device
  loads clean defaults rather than reusing another device's effects. If two
  identical devices without unique USB serial numbers are plugged in at the
  same time, SUM-1 keeps them separate using their hub port as a tie-breaker.

## Browser-Based Sister (BBS) & Connectivity

SUM-1 includes a built-in full-screen web mixer (**BBS**, controls and meters
only — no audio is streamed over BBS) reachable over four transports:

- **Wi-Fi (WebSocket):** connect to the `SUM-1` SoftAP (`SUM1DEBUG`,
  `http://192.168.4.1`) or join your Wi-Fi network in STA mode (`http://<ip>` or
  `http://sum1.local`).
- **USB-C Network (CDC-NCM):** when in `DEVICE (PC)` mode (or `AUTO` plugged
  into a computer), open `http://192.168.8.1` directly over USB-C — works even
  with Wi-Fi turned off.
- **USB WebMIDI:** in `DEVICE (PC)` mode, click **USB MIDI** in BBS (Chrome/Edge)
  to connect over standard 7-bit SysEx (`SUM-1 FM-1`).
- **BLE-MIDI (`SUM-1 XXXX`):** in Chrome/Edge (with Web Bluetooth enabled), click
  **BLE-MIDI** in BBS and select `SUM-1 XXXX` (shown in **GLO**). Works
  alongside live USB Host audio and Wi-Fi.

The top-bar Bluetooth icon shows **dim grey** when BLE is off, **blue** when
advertising, and **cyan** when a BLE-MIDI client is connected.

## Settings (GLO screen)

Press **GLO** to open Settings, press **GLO** a second time for the **USB Tech**
monitor, and press **GLO** again (or **HOME** from either screen) to return to
Home. Navigate Settings with the **PRESETS** or **K1**
knob; change values with **SELECT** (knob or button), **OCT−/OCT+** or **K2**.
The top box shows live **USB**, **WIFI** (`sum1.local`), and **BLE** (`SUM-1 XXXX`)
endpoints.

| Item | Values | Meaning |
| --- | --- | --- |
| **USB ROLE** | `AUTO (HOST)` / `HOST ONLY` / `DEVICE (PC)` | AUTO = host on its own, switches to PC mode when plugged into a computer. Use `DEVICE (PC)` to force flash mode. |
| **USB POLL** | `BULK-EMU` / `ISO` | Advanced capture method — leave on `BULK-EMU` (see [DESIGN](DESIGN.md#42-multi-device-capture-sof-paced-bulk-emu)). |
| **USB RESCAN** | action | Restart device detection. |
| **WIFI** | `OFF` / `SOFTAP` / `STA` | Hotspot, join saved network, or off. Shows the IP address and `sum1.local`. |
| **BLE MIDI** | `OFF` / `ADV` / `CONNECTED` | Turn Bluetooth LE MIDI radio on/off (`SUM-1 XXXX`). Saved with **SAVE**. |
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
| Everything is quiet except one channel | A channel may be **soloed** — press **SEL** in Master scope, or hold **SEL** (~½ s) from any channel, to clear solos. |
| Howling / feedback | Use [Anti-Feedback](#anti-feedback-for-microphones-g5--fb) (`G5`) and move the mic away from the speakers. |
| A device briefly disrupts the others when plugged in | Expected: ~0.1 s pause, once, then smooth. |
| Another FM-1 doesn't follow the tempo | Set its sync to USB and check **MIDI CLK** is ON. |
| Computer won't see the FM-1 for flashing | Set **USB ROLE** to `DEVICE (PC)` or power-cycle the FM-1 while connected to the computer. |

Still stuck? Capture diagnostics with the [Wi-Fi debugger](TESTING.md#4-wireless-debugger-and-wi-fi-ota)
and open an issue.
