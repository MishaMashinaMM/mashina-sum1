#!/usr/bin/env python3
"""
Generate visual assets for the SUM-1 static website (`site/`):
1. Copies brand SVGs from `docs/assets/` to `site/assets/`.
2. Compiles and runs `scripts/render_sim_screens.c` to render authentic 240x240
   RGB565 FM-1 hardware UI frames ("SIM") and scales them 3x (nearest-neighbor)
   to `site/assets/screenshots/sim-{mixer,fx,vocoder,glo}.png`.
3. Builds `build/bbs-demo.html` (a self-contained demo snapshot of BBS) so
   headless Chrome can capture `site/assets/screenshots/bbs-{mixer,vocoder}.png`.
4. Generates `site/assets/og-card.png` (1200x630 Open Graph preview card).
"""
import argparse
import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "scripts"))
import pack_bbs  # noqa: E402

SITE_DIR = os.path.join(ROOT, "site")
SITE_ASSETS = os.path.join(SITE_DIR, "assets")
SHOTS_DIR = os.path.join(SITE_ASSETS, "screenshots")
BUILD_DIR = os.path.join(ROOT, "build")
SIM_RAW_DIR = os.path.join(BUILD_DIR, "sim_raw")

SIM_C_SRCS = [
    "scripts/render_sim_screens.c",
    "src/mix/s1_stream.c",
    "src/mix/s1_vocoder.c",
    "src/mix/s1_autotune.c",
    "src/mix/s1_choir.c",
    "src/mix/s1_mixer.c",
    "src/midi/s1_midi_ctrl.c",
    "src/store/s1_store.c",
    "src/ui/s1_text.c",
    "src/ui/s1_splash.c",
    "src/ui/s1_ui.c",
]

SIM_NAMES = ["sim-mixer", "sim-fx", "sim-vocoder", "sim-midi", "sim-glo"]

DEMO_BOOTSTRAP_JS = r"""
(function setupDemoSnapshot() {
  const params = new URLSearchParams(window.location.search);
  const view = params.get('view');
  if (!view) return;

  function applyDemo() {
    const chCfg = [
      { active: true, rate: 48000, ch: 2, port: 1, level: 200, pan: -10, peakL: 208, peakR: 192, holdL: 234, holdR: 222 },
      { active: true, rate: 44100, ch: 2, port: 2, level: 176, pan: 12,  peakL: 168, peakR: 180, holdL: 196, holdR: 206 },
      { active: true, rate: 16000, ch: 1, port: 3, level: 192, pan: 0,   peakL: 160, peakR: 160, holdL: 190, holdR: 190 },
      { active: false, rate: 0,    ch: 0, port: 4, level: 200, pan: 0,   peakL: 0,   peakR: 0,   holdL: 0,   holdR: 0 },
    ];
    for (let i = 0; i < 4; i++) {
      const cfg = chCfg[i];
      const c = state.ch[i];
      c.active = cfg.active;
      c.srcRate = cfg.rate;
      c.srcChannels = cfg.ch;
      c.srcSubframe = 2;
      c.hubPort = cfg.port;
      c.level = cfg.level;
      c.pan = cfg.pan;
      c.peakL = cfg.peakL;
      c.peakR = cfg.peakR;
      dispPeaks.chL[i] = cfg.peakL;
      dispPeaks.chR[i] = cfg.peakR;
      dispPeaks.chHoldL[i] = cfg.holdL;
      dispPeaks.chHoldR[i] = cfg.holdR;
      holdTimers.chL[i] = performance.now() + 10000;
      holdTimers.chR[i] = performance.now() + 10000;
    }

    state.ch[0].eq = { low: 2, mid: -1, frq: 96, hi: 3 };
    state.ch[0].fx[8][0] = 110;  // ECHO
    state.ch[0].fx[9][0] = 95;   // REVERB

    state.ch[1].fx[3][0] = 84;   // DRIVE
    state.ch[1].fx[10][0] = 120; // COMP
    state.ch[1].fx[10][2] = 90;

    state.ch[2].inMode = 3;      // L+R
    state.ch[2].lowCut = 1;      // 80Hz
    state.ch[2].preDb = 6;
    state.ch[2].fx[15][0] = 150; // ANTI-FB
    state.ch[2].fx[13][0] = 192; // TUNE
    state.ch[2].fx[13][1] = 46;
    state.ch[2].fx[13][2] = 90;
    state.ch[2].fx[13][3] = 102;
    state.ch[2].fx[9][0]  = 72;  // REVERB
    state.tuner = { ch: 2, voiced: true, midi: 67, cents: 2 };

    state.master.vol = 218;
    state.master.trim = 200;
    state.master.lim = 90;
    state.master.bpm = 124;
    state.master.bpmRunning = true;
    state.master.beatPhase = 0;
    state.master.songRoot = 0;
    state.master.songScale = 1;
    state.master.peakL = 224;
    state.master.peakR = 214;
    dispPeaks.mstL = 224;
    dispPeaks.mstR = 214;
    dispPeaks.mstHoldL = 242;
    dispPeaks.mstHoldR = 235;
    holdTimers.mstL = performance.now() + 10000;
    holdTimers.mstR = performance.now() + 10000;
    state.master.fx[9][0] = 110;  // REVERB
    state.master.fx[10][0] = 96;  // COMP
    state.sys.batteryPct = 86;

    const pill = $('conn-status');
    if (pill) {
      pill.textContent = 'Wi-Fi · sum1.local';
      pill.className = 'pill ok';
    }
    const wsBtn = $('btn-connect-ws');
    if (wsBtn) wsBtn.classList.add('active');

    if (view === 'vocoder') {
      state.selectedScope = 2;
      state.vocCh = 2;
      state.vocHold = true;
      state.vocNotes = [60, 64, 67, 0]; // C4 E4 G4
      state.ch[2].voc = {
        mix: 255, carrier: 2, root: 0, scale: 1,
        chord: 3, octave: 0, formant: 1, release: 108, keyOvr: false,
      };
      busManualCollapse[4] = true;
      busManualCollapse[0] = true;
      busManualCollapse[1] = true;
      busManualCollapse[2] = false;
      busManualCollapse[3] = true;
    } else if (view === 'midi') {
      midiDeckOpen = true;
      state.midi.activePort = 0;
      state.midi.bank = 0;
      state.midi.ports[0].connected = true;
      state.midi.ports[0].name = 'JUNO-D';
      state.midi.ports[0].armed = true;
      state.midi.ports[0].holdOn = true;
      state.midi.ports[0].pgm = 24;
      state.midi.ports[0].ccVal[0] = 96;
      state.midi.ports[0].ccVal[1] = 48;
      state.midi.ports[0].ccVal[2] = 24;
      state.midi.ports[0].ccVal[3] = 72;
      state.midi.ports[1].connected = true;
      state.midi.ports[1].name = 'S-1';
      state.midi.ports[2].connected = true;
      state.midi.ports[2].name = 'DIGITA';
      busManualCollapse.fill(true);
    } else {
      state.selectedScope = 2;
      busManualCollapse[4] = false;
      busManualCollapse[0] = false;
      busManualCollapse[1] = true;
      busManualCollapse[2] = false;
      busManualCollapse[3] = true;
      busOpenFx[4].add(9);   // Master Reverb card
      busOpenFx[0].add(8);   // CH1 Echo card
      busOpenFx[2].add(13);  // CH3 Auto-Tune card
      busOpenFx[2].add(15);  // CH3 Anti-FB card
    }

    syncAllBusCollapse();
    renderHeaderState();
    syncMasterStripDom();
    for (let i = 0; i < 4; i++) {
      syncChannelStripDom(i);
      syncFxPillsDom(i);
      renderBusFxCards(i);
      renderChannelVocoder(i);
    }
    syncFxPillsDom(SCOPE.MASTER);
    renderBusFxCards(SCOPE.MASTER);
    updateTunerDisplay();

    if (view === 'vocoder') {
      updateVocNotesDisplay(2);
    }
    if (view === 'midi') {
      renderMidiDeck();
      document.querySelectorAll('#midi-deck [data-mkey="7"], #midi-deck [data-mkey="11"], #midi-deck [data-mkey="14"]')
        .forEach((el) => el.classList.add('down'));
    } else {
      syncMidiTopDot();
    }

    const paintNow = (fillId, holdId, cFillId, val, holdVal) => {
      const f = $(fillId);
      const h = $(holdId);
      const cf = $(cFillId);
      const pct = Math.min(100, (val * 100) / 255);
      const hpct = Math.min(100, (holdVal * 100) / 255);
      const clip = `inset(0 ${(100 - pct).toFixed(1)}% 0 0)`;
      if (f) f.style.clipPath = clip;
      if (cf) cf.style.clipPath = clip;
      if (h) h.style.left = `${hpct.toFixed(1)}%`;
    };
    for (let i = 0; i < 4; i++) {
      paintNow(`m-ch-${i}-l`, `mh-ch-${i}-l`, `cm-ch-${i}-l`, dispPeaks.chL[i], dispPeaks.chHoldL[i]);
      paintNow(`m-ch-${i}-r`, `mh-ch-${i}-r`, `cm-ch-${i}-r`, dispPeaks.chR[i], dispPeaks.chHoldR[i]);
    }
    paintNow('m-mst-l', 'mh-mst-l', 'cm-mst-l', dispPeaks.mstL, dispPeaks.mstHoldL);
    paintNow('m-mst-r', 'mh-mst-r', 'cm-mst-r', dispPeaks.mstR, dispPeaks.mstHoldR);
  }

  if (document.readyState === 'loading') {
    document.addEventListener('DOMContentLoaded', () => setTimeout(applyDemo, 20));
  } else {
    setTimeout(applyDemo, 20);
  }
})();
"""


def rgb565_to_png(rgb565_path: str, png_path: str, scale: int = 3) -> None:
    from PIL import Image
    with open(rgb565_path, "rb") as f:
        raw = f.read()
    expected = 240 * 240 * 2
    if len(raw) != expected:
        raise ValueError(f"{rgb565_path}: expected {expected} bytes, got {len(raw)}")
    pixels = struct.unpack(f"<{240 * 240}H", raw)
    rgb = bytearray(240 * 240 * 3)
    for i, c in enumerate(pixels):
        r5 = (c >> 11) & 0x1F
        g6 = (c >> 5) & 0x3F
        b5 = c & 0x1F
        rgb[i * 3 + 0] = (r5 << 3) | (r5 >> 2)
        rgb[i * 3 + 1] = (g6 << 2) | (g6 >> 4)
        rgb[i * 3 + 2] = (b5 << 3) | (b5 >> 2)
    img = Image.frombytes("RGB", (240, 240), bytes(rgb))
    if scale > 1:
        img = img.resize((240 * scale, 240 * scale), Image.Resampling.NEAREST)
    img.save(png_path, "PNG", optimize=True)


def render_sim_screenshots(version: str) -> None:
    os.makedirs(SIM_RAW_DIR, exist_ok=True)
    os.makedirs(SHOTS_DIR, exist_ok=True)
    bin_path = os.path.join(BUILD_DIR, "render_sim_screens")

    cmd = [
        os.environ.get("CC", "cc"),
        "-std=c11",
        "-Wall",
        "-Wextra",
        "-Werror",
        "-O2",
        "-Isrc",
        f'-DS1_VERSION="{version}"',
        *SIM_C_SRCS,
        "-o",
        bin_path,
    ]
    print("Compiling SIM renderer:", " ".join(cmd))
    subprocess.run(cmd, cwd=ROOT, check=True)
    subprocess.run([bin_path, SIM_RAW_DIR], cwd=ROOT, check=True)

    for name in SIM_NAMES:
        raw_path = os.path.join(SIM_RAW_DIR, f"{name}.rgb565")
        out_path = os.path.join(SHOTS_DIR, f"{name}.png")
        rgb565_to_png(raw_path, out_path, scale=3)
        print(f"Wrote {os.path.relpath(out_path, ROOT)}")


def build_bbs_demo_html(version: str) -> str:
    with open(os.path.join(ROOT, "bbs", "index.html"), "r", encoding="utf-8") as f:
        html = f.read()
    html = re.sub(
        r"((?:SUM-1 Browser-Based Sister|BBS)\s*·\s*)v[0-9A-Za-z._-]+",
        rf"\1v{version}",
        html,
        count=1,
    )
    parts = ["(function(){'use strict';"]
    for mod in ("protocol.js", "io.js", "app.js"):
        with open(os.path.join(ROOT, "bbs", "src", mod), "r", encoding="utf-8") as f:
            parts.append(pack_bbs.strip_module_syntax(f.read()))
    parts.append(DEMO_BOOTSTRAP_JS)
    parts.append("})();")
    script = "\n".join(parts)

    tag = '<script type="module" src="./src/app.js"></script>'
    if tag not in html:
        raise RuntimeError("Could not find app.js script tag in bbs/index.html")
    out_html = os.path.join(BUILD_DIR, "bbs-demo.html")
    os.makedirs(BUILD_DIR, exist_ok=True)
    with open(out_html, "w", encoding="utf-8") as f:
        f.write(html.replace(tag, f"<script>\n{script}\n</script>"))
    print(f"Wrote {os.path.relpath(out_html, ROOT)}")
    return out_html


def capture_bbs_screenshots(demo_html_path: str) -> bool:
    chrome = shutil.which("google-chrome-stable") or shutil.which("google-chrome") or shutil.which("chromium")
    if not chrome:
        print("Chrome binary not found; skipping BBS screenshot capture.", file=sys.stderr)
        return False

    specs = [
        ("mixer", "bbs-mixer.png", "1360,990"),
        ("vocoder", "bbs-vocoder.png", "1360,820"),
        ("midi", "bbs-midi.png", "1360,820"),
    ]
    for view, fname, win_size in specs:
        out_path = os.path.join(SHOTS_DIR, fname)
        url = f"file://{demo_html_path}?view={view}"
        cmd = [
            chrome,
            "--headless=new",
            "--disable-gpu",
            "--no-sandbox",
            "--hide-scrollbars",
            f"--window-size={win_size}",
            "--virtual-time-budget=1200",
            f"--screenshot={out_path}",
            url,
        ]
        res = subprocess.run(cmd, capture_output=True, text=True)
        if res.returncode != 0 or not os.path.isfile(out_path):
            print(
                f"Chrome capture failed for {fname} (code {res.returncode}): {res.stderr.strip()}",
                file=sys.stderr,
            )
            return False
        print(f"Wrote {os.path.relpath(out_path, ROOT)}")
    return True


def load_font(paths, size: int):
    from PIL import ImageFont
    for p in paths:
        if os.path.isfile(p):
            return ImageFont.truetype(p, size)
    return ImageFont.load_default()


def generate_og_card(version: str) -> None:
    from PIL import Image, ImageDraw, ImageFont
    w, h = 1200, 630
    img = Image.new("RGB", (w, h), (6, 10, 14))
    draw = ImageDraw.Draw(img)

    # Subtle diagonal ambient accent glow on top-right
    for r in range(280, 0, -4):
        alpha = max(0, int((1 - r / 280) * 18))
        col = (
            min(255, 6 + int(alpha * 1.4)),
            min(255, 10 + int(alpha * 0.8)),
            min(255, 14 + int(alpha * 2.2)),
        )
        draw.ellipse((860 - r, 210 - r, 860 + r, 210 + r), fill=col)

    # Outer subtle border
    draw.rounded_rectangle((24, 24, w - 24, h - 24), radius=24, outline=(30, 52, 58), width=2)

    bold_fonts = [
        "/usr/share/fonts/truetype/noto/NotoSans-Bold.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
    ]
    reg_fonts = [
        "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
    ]
    mono_fonts = [
        "/usr/share/fonts/truetype/noto/NotoSansMono-Regular.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
    ]

    f_pill = load_font(mono_fonts, 20)
    f_title = load_font(bold_fonts, 60)
    f_sub = load_font(reg_fonts, 26)
    f_foot = load_font(mono_fonts, 22)

    # Pill
    draw.rounded_rectangle((72, 86, 480, 128), radius=21, fill=(14, 34, 34), outline=(56, 232, 184), width=1)
    draw.text((92, 95), f"M-VAVE FM-1 FIRMWARE · v{version}", font=f_pill, fill=(56, 232, 184))

    # Headline
    draw.text((72, 162), "SUM-1", font=load_font(bold_fonts, 72), fill=(255, 180, 0))
    draw.text((72, 250), "A pocket 4-channel", font=f_title, fill=(230, 242, 239))
    draw.text((72, 318), "USB audio mixer.", font=f_title, fill=(230, 242, 239))

    # Subtitle
    draw.text((72, 412), "Blend USB mics, headsets, webcams & FM-1s", font=f_sub, fill=(142, 174, 168))
    draw.text((72, 448), "live with 16 built-in FX, Vocoder & Auto-Tune.", font=f_sub, fill=(142, 174, 168))

    # Footer URL
    draw.text((72, 534), "sum-1.io", font=f_foot, fill=(56, 189, 248))

    # Hardware bezel + SIM screenshot on the right
    sim_path = os.path.join(SHOTS_DIR, "sim-mixer.png")
    if os.path.isfile(sim_path):
        sim = Image.open(sim_path).convert("RGB").resize((400, 400), Image.Resampling.NEAREST)
        bx, by = 716, 115
        draw.rounded_rectangle((bx - 22, by - 22, bx + 422, by + 422), radius=26, fill=(13, 21, 28), outline=(44, 72, 80), width=3)
        img.paste(sim, (bx, by))

    out_path = os.path.join(SITE_ASSETS, "og-card.png")
    img.save(out_path, "PNG", optimize=True)
    print(f"Wrote {os.path.relpath(out_path, ROOT)}")


def stamp_site_version(manifest: dict, site_dir: str = SITE_DIR) -> None:
    tag = manifest["tag"]
    ver = manifest["version"]
    prod = manifest["product"]
    fname = manifest["filename"]
    size = int(manifest["size"])
    kib = f"{size / 1024.0:.1f}"
    sha = manifest["sha256"]

    idx_path = os.path.join(site_dir, "index.html")
    if os.path.isfile(idx_path):
        with open(idx_path, "r", encoding="utf-8") as f:
            s = f.read()
        s = re.sub(r"(<span data-site-tag>)v[0-9A-Za-z._-]+(</span>)", rf"\g<1>{tag}\g<2>", s)
        s = re.sub(r"(<span data-site-fwsc>)[^<]+(</span>)", rf"\g<1>{fname}\g<2>", s)
        s = re.sub(r'(<span id="dl-tag">)v[0-9A-Za-z._-]+(</span>)', rf"\g<1>{tag}\g<2>", s)
        s = re.sub(
            r'(<strong id="flash-pkg-info">)[^<]+(</strong>)',
            rf"\g<1>SUM-1 {tag} &middot; {prod} &middot; {kib} KiB\g<2>",
            s,
        )
        s = re.sub(
            r'(<a id="btn-download-fwsc"[^>]*?\bdownload=")[^"]+("[^>]*>\s*)Download\s+sum1-[^<\s]+\.fwsc(\s*</a>)',
            rf"\g<1>{fname}\g<2>Download {fname}\g<3>",
            s,
        )
        s = re.sub(r'(<span id="dl-size">)[^<]+(</span>)', rf"\g<1>{kib} KiB\g<2>", s)
        s = re.sub(
            r'(<code id="dl-sha">)[^<]+(</code>)',
            rf"\g<1>{sha[:8]}&hellip;{sha[-8:]}\g<2>",
            s,
        )
        s = re.sub(
            r'(<button id="btn-copy-sha"[^>]*?\bdata-sha=")[0-9a-fA-F]+(")',
            rf"\g<1>{sha}\g<2>",
            s,
        )
        s = re.sub(
            r"(assets/(?:screenshots/[A-Za-z0-9._-]+|og-card)\.png)(?:\?v=[0-9A-Za-z._-]+)?",
            rf"\g<1>?v={tag}",
            s,
        )
        with open(idx_path, "w", encoding="utf-8") as f:
            f.write(s)

    docs_path = os.path.join(site_dir, "docs.html")
    if os.path.isfile(docs_path):
        with open(docs_path, "r", encoding="utf-8") as f:
            s = f.read()
        s = re.sub(r"(<span data-site-tag>)v[0-9A-Za-z._-]+(</span>)", rf"\g<1>{tag}\g<2>", s)
        s = re.sub(
            r"(assets/(?:screenshots/[A-Za-z0-9._-]+|og-card)\.png)(?:\?v=[0-9A-Za-z._-]+)?",
            rf"\g<1>?v={tag}",
            s,
        )
        with open(docs_path, "w", encoding="utf-8") as f:
            f.write(s)

    app_path = os.path.join(site_dir, "app.js")
    if os.path.isfile(app_path):
        with open(app_path, "r", encoding="utf-8") as f:
            s = f.read()
        rep = (
            "let manifest = {\n"
            f"    version: '{ver}',\n"
            f"    tag: '{tag}',\n"
            f"    product: '{prod}',\n"
            f"    fwsc: '{manifest['fwsc']}',\n"
            f"    filename: '{fname}',\n"
            f"    size: {size},\n"
            f"    sha256: '{sha}',\n"
            "  };"
        )
        s = re.sub(r"let manifest = \{[\s\S]*?\};", lambda _m: rep, s, count=1)
        with open(app_path, "w", encoding="utf-8") as f:
            f.write(s)


def stage_firmware(version: str, fwsc_path: str = None) -> bool:
    src = fwsc_path or os.path.join(BUILD_DIR, "fm1", "sum1.fwsc")
    if not os.path.isfile(src):
        print(f"Skipping firmware staging: {src} not found.")
        return False

    with open(src, "rb") as f:
        raw = f.read()
    product = "FM-1_8915"
    if len(raw) >= 20 * 0x30:
        chars = []
        for i in range(20):
            m = raw[i * 0x30 + 0x2F]
            if m != 0x7D:
                chars.append(chr((m - i - 1) & 0xFF))
        parsed = "".join(chars)
        if re.match(r"^[^_]+_\d+$", parsed):
            product = parsed

    fw_dir = os.path.join(SITE_DIR, "firmware")
    os.makedirs(fw_dir, exist_ok=True)
    dst_fwsc = os.path.join(fw_dir, "sum1-latest.fwsc")
    with open(dst_fwsc, "wb") as f:
        f.write(raw)

    tag = version if version.startswith("v") else f"v{version}"
    ver_clean = version[1:] if version.startswith("v") else version
    manifest = {
        "version": ver_clean,
        "tag": tag,
        "product": product,
        "fwsc": "firmware/sum1-latest.fwsc",
        "filename": f"sum1-{tag}.fwsc",
        "size": len(raw),
        "sha256": hashlib.sha256(raw).hexdigest(),
    }
    dst_json = os.path.join(fw_dir, "latest.json")
    with open(dst_json, "w", encoding="utf-8") as f:
        json.dump(manifest, f, indent=2)
        f.write("\n")

    stamp_site_version(manifest)
    print(f"Staged {os.path.relpath(dst_fwsc, ROOT)} and {os.path.relpath(dst_json, ROOT)} ({tag}, {len(raw)} B)")
    return True


def main() -> int:
    ap = argparse.ArgumentParser(description="Generate SUM-1 static site screenshots & assets")
    ap.add_argument("--no-chrome", action="store_true", help="Skip headless Chrome BBS screenshot capture")
    ap.add_argument("--fwsc", default="", help="Path to .fwsc firmware package to stage into site/firmware/")
    ap.add_argument("--firmware-only", action="store_true", help="Only stage site/firmware/sum1-latest.fwsc & latest.json")
    args = ap.parse_args()

    version = pack_bbs.detect_version()
    if args.firmware_only:
        return 0 if stage_firmware(version, args.fwsc or None) else 1

    os.makedirs(SITE_ASSETS, exist_ok=True)
    os.makedirs(SHOTS_DIR, exist_ok=True)

    for svg in ("sum1-logo.svg", "sum1-icon.svg"):
        shutil.copyfile(os.path.join(ROOT, "docs", "assets", svg), os.path.join(SITE_ASSETS, svg))
        print(f"Copied site/assets/{svg}")

    render_sim_screenshots(version)
    demo_html = build_bbs_demo_html(version)
    if not args.no_chrome:
        capture_bbs_screenshots(demo_html)
    generate_og_card(version)
    stage_firmware(version, args.fwsc or None)
    return 0


if __name__ == "__main__":
    sys.exit(main())
