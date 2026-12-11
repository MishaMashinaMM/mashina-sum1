#!/usr/bin/env python3
"""
Parse exact vector SVG glyph paths from SUM-1's logo and rasterize 8x supersampled
4-bpp alpha masks (plus the 1-knockout halo mask) for the 240x240 FM-1 boot splash.

Run to verify bounding boxes and regenerate C tables or scratch previews.
"""
import math
import re
from pathlib import Path
from PIL import Image, ImageDraw, ImageFilter

PATHS = {
    "S": "M240.7,926.988c0,85.482,86.935,87.662,150.59,91.662,40.012,2.55,70.93,5.82,70.93,28.01,0,16.73-17.823,25.1-55.653,25.1-47.65,0-72.021-13.1-72.021-38.92H236.7c0,69.84,55.653,108.76,163.685,108.76,102.939,0,158.592-35.29,158.592-106.94,0-80.755-96.028-78.936-166.231-84.392-30.191-2.183-55.653-5.82-55.653-24.371,0-17.1,19.642-28.736,55.653-28.736,37.466,0,63.655,12.367,63.655,37.466h97.484c0-69.476-55.653-107.3-156.774-107.3C297.812,827.322,240.7,863.7,240.7,926.988Z",
    "U": "M753.225,1141.6c103.667,0,162.958-45.11,162.958-123.68V831.687H820.154V1015.74c0,29.1-23.643,45.11-66.929,45.11s-67.293-16.01-67.293-45.11V831.687H589.9V1017.92C589.9,1096.49,649.558,1141.6,753.225,1141.6Z",
    "M": "M958.015,1137.23h93.845V930.262l85.12,162.6h67.65l80.76-159.325v203.7h93.84V831.687H1247.56l-77.12,144.77-80.75-144.77H958.015V1137.23Z",
    "1": "M1580.75,1135.36h96.02V829.81H1504.72v78.933h76.03V1135.36Z",
}

TOKEN_RE = re.compile(r"[A-Za-z]|[-+]?(?:\d*\.\d+|\d+)(?:[eE][-+]?\d+)?")


def sample_cubic(p0, p1, p2, p3, steps=48):
    pts = []
    for i in range(1, steps + 1):
        t = i / steps
        mt = 1.0 - t
        x = mt**3 * p0[0] + 3 * mt**2 * t * p1[0] + 3 * mt * t**2 * p2[0] + t**3 * p3[0]
        y = mt**3 * p0[1] + 3 * mt**2 * t * p1[1] + 3 * mt * t**2 * p2[1] + t**3 * p3[1]
        pts.append((x, y))
    return pts


def parse_svg_path(d: str):
    tokens = TOKEN_RE.findall(d)
    idx = 0
    cmd = None
    cx, cy = 0.0, 0.0
    sx, sy = 0.0, 0.0
    last_c2 = None
    last_cmd = None
    polys = []
    cur = []

    def is_cmd(tok):
        return len(tok) == 1 and tok.isalpha()

    def num():
        nonlocal idx
        val = float(tokens[idx])
        idx += 1
        return val

    while idx < len(tokens):
        if is_cmd(tokens[idx]):
            cmd = tokens[idx]
            idx += 1
            if cmd in ("Z", "z"):
                if cur:
                    polys.append(cur)
                    cur = []
                cx, cy = sx, sy
                last_c2 = None
                last_cmd = cmd
                continue
        else:
            if cmd == "M":
                cmd = "L"
            elif cmd == "m":
                cmd = "l"

        if cmd in ("M", "m"):
            x, y = num(), num()
            if cmd == "m":
                x += cx
                y += cy
            if cur:
                polys.append(cur)
            cur = [(x, y)]
            cx, cy = x, y
            sx, sy = x, y
            last_c2 = None
            last_cmd = cmd
        elif cmd in ("L", "l"):
            x, y = num(), num()
            if cmd == "l":
                x += cx
                y += cy
            cur.append((x, y))
            cx, cy = x, y
            last_c2 = None
            last_cmd = cmd
        elif cmd in ("H", "h"):
            x = num()
            if cmd == "h":
                x += cx
            cur.append((x, cy))
            cx = x
            last_c2 = None
            last_cmd = cmd
        elif cmd in ("V", "v"):
            y = num()
            if cmd == "v":
                y += cy
            cur.append((cx, y))
            cy = y
            last_c2 = None
            last_cmd = cmd
        elif cmd in ("C", "c"):
            x1, y1, x2, y2, x, y = num(), num(), num(), num(), num(), num()
            if cmd == "c":
                x1 += cx
                y1 += cy
                x2 += cx
                y2 += cy
                x += cx
                y += cy
            cur.extend(sample_cubic((cx, cy), (x1, y1), (x2, y2), (x, y)))
            cx, cy = x, y
            last_c2 = (x2, y2)
            last_cmd = cmd
        elif cmd in ("S", "s"):
            x2, y2, x, y = num(), num(), num(), num()
            if cmd == "s":
                x2 += cx
                y2 += cy
                x += cx
                y += cy
            if last_cmd in ("C", "c", "S", "s") and last_c2 is not None:
                x1 = 2.0 * cx - last_c2[0]
                y1 = 2.0 * cy - last_c2[1]
            else:
                x1, y1 = cx, cy
            cur.extend(sample_cubic((cx, cy), (x1, y1), (x2, y2), (x, y)))
            cx, cy = x, y
            last_c2 = (x2, y2)
            last_cmd = cmd
        else:
            raise ValueError(f"Unsupported SVG command: {cmd}")

    if cur:
        polys.append(cur)
    return polys


def main():
    # Source coordinate system: X in [236.700 .. 1781.01] -> screen X in [10 .. 230] (220px wide)
    src_x0 = 236.700
    src_x1 = 1781.01
    src_y0 = 827.322
    src_y1 = 1141.600
    k = 220.0 / (src_x1 - src_x0)  # 0.142458444...
    dst_x0 = 10.0
    dst_y0 = 98.0
    logo_h = 45
    ss = 8

    print(f"Scale k = {k:.8f}, total height = {(src_y1 - src_y0) * k:.2f}px")

    # Verify bounding boxes
    all_polys = {}
    for name, d in PATHS.items():
        polys = parse_svg_path(d)
        all_polys[name] = polys
        xs = [p[0] for poly in polys for p in poly]
        ys = [p[1] for poly in polys for p in poly]
        print(f"Glyph {name}: src x=[{min(xs):.2f}..{max(xs):.2f}] y=[{min(ys):.2f}..{max(ys):.2f}]")

    # Rasterize each glyph on full 240x45 canvas at 8x supersampling, then crop tight
    glyph_data = {}
    for name, polys in all_polys.items():
        img = Image.new("L", (240 * ss, logo_h * ss), 0)
        draw = ImageDraw.Draw(img)
        for poly in polys:
            pts = [((dst_x0 + (px - src_x0) * k) * ss, ((py - src_y0) * k) * ss) for px, py in poly]
            draw.polygon(pts, fill=255)
        down = img.resize((240, logo_h), Image.Resampling.BOX)

        # Find tight horizontal bounding box where alpha > 0
        px_acc = down.load()
        min_x, max_x = 240, -1
        for y in range(logo_h):
            for x in range(240):
                if px_acc[x, y] > 0:
                    if x < min_x:
                        min_x = x
                    if x > max_x:
                        max_x = x
        w = max_x - min_x + 1
        # Pad width to even for 4bpp packing (2 pixels per byte)
        w_even = w + (w & 1)
        if min_x + w_even > 240:
            min_x = 240 - w_even
        packed = []
        for y in range(logo_h):
            for x in range(0, w_even, 2):
                a0 = int(round(px_acc[min_x + x, y] * 15.0 / 255.0))
                a1 = int(round(px_acc[min_x + x + 1, y] * 15.0 / 255.0))
                packed.append((a0 << 4) | a1)
        glyph_data[name] = (min_x, w_even, w, packed)
        print(f"  -> {name}: x={min_x}, w={w} (even={w_even}), bytes={len(packed)}")

    # Rasterize 1-knockout halo (stroke-width=22 -> radius=11*k in screen px)
    # In supersampled canvas, dilate the '1' mask by radius round(11 * k * ss)
    img1 = Image.new("L", (240 * ss, logo_h * ss), 0)
    draw1 = ImageDraw.Draw(img1)
    for poly in all_polys["1"]:
        pts = [((dst_x0 + (px - src_x0) * k) * ss, ((py - src_y0) * k) * ss) for px, py in poly]
        draw1.polygon(pts, fill=255)
    # Exact circular dilation at 8x SS: radius = 11 * k * ss (~12.5 px in SS space -> 25x25 MaxFilter or circle stamp)
    r_ss = 11.0 * k * ss
    r_int = int(round(r_ss))
    # Use a slightly larger 2*r_int+1 MaxFilter? MaxFilter is square, better to use distance or polygon stroke!
    # Actually PIL polygon doesn't stroke cleanly with round joins, so let's do exact Euclidean dilation on the tight SS crop!
    one_x, one_w_even, one_w, _ = glyph_data["1"]
    pad = 3
    hx = max(0, one_x - pad)
    hw = one_w + pad * 2
    hw_even = hw + (hw & 1)
    # Crop img1 to [hx*ss .. (hx+hw_even)*ss]
    crop1 = img1.crop((hx * ss, 0, (hx + hw_even) * ss, logo_h * ss))
    c_px = crop1.load()
    cw, ch = crop1.size
    halo_ss = Image.new("L", (cw, ch), 0)
    h_px = halo_ss.load()
    r2 = r_ss * r_ss
    # Collect disk offsets
    disk = []
    ri = int(math.ceil(r_ss))
    for dy in range(-ri, ri + 1):
        for dx in range(-ri, ri + 1):
            if dx * dx + dy * dy <= r2:
                disk.append((dx, dy))
    # Dilate boundary/filled pixels
    for sy in range(ch):
        for sx in range(cw):
            if c_px[sx, sy] > 127:
                for dx, dy in disk:
                    nx, ny = sx + dx, sy + dy
                    if 0 <= nx < cw and 0 <= ny < ch:
                        h_px[nx, ny] = 255
    halo_down = halo_ss.resize((hw_even, logo_h), Image.Resampling.BOX)
    hd_px = halo_down.load()
    halo_packed = []
    for y in range(logo_h):
        for x in range(0, hw_even, 2):
            a0 = int(round(hd_px[x, y] * 15.0 / 255.0))
            a1 = int(round(hd_px[x + 1, y] * 15.0 / 255.0))
            halo_packed.append((a0 << 4) | a1)
    print(f"  -> 1 halo: x={hx}, w={hw} (even={hw_even}), bytes={len(halo_packed)}")

    # Print stripe geometry mapping
    stripe_y0 = int(round((964.0 - src_y0) * k))
    stripe_y1 = int(round((1009.26 - src_y0) * k))
    stripe_1_x0 = int(round(dst_x0 + (1475.01 - src_x0) * k))
    stripe_1_x1 = int(round(dst_x0 + (1781.01 - src_x0) * k))
    print(f"Stripe: dst_y={int(dst_y0)+stripe_y0}..{int(dst_y0)+stripe_y1} (local {stripe_y0}..{stripe_y1}, h={stripe_y1-stripe_y0}), "
          f"purple x={stripe_1_x0}..{stripe_1_x1} (w={stripe_1_x1-stripe_1_x0})")

    # Emit C header/arrays snippet to stdout or file
    out_c = Path(__file__).resolve().parents[1] / "src" / "ui" / "s1_splash_glyphs.inc"
    lines = ["/* Auto-generated by scripts/gen_splash_glyphs.py — 4bpp glyph masks (220x45 centered on 240x240) */\n"]
    for name in ("S", "U", "M", "1"):
        gx, gw_even, gw, packed = glyph_data[name]
        cname = "1" if name == "1" else name
        lines.append(f"#define SPLASH_G_{cname}_X {gx}\n")
        lines.append(f"#define SPLASH_G_{cname}_W {gw}\n")
        lines.append(f"#define SPLASH_G_{cname}_STRIDE {gw_even // 2}\n")
        lines.append(f"static const uint8_t k_glyph_{cname}_4bpp[{len(packed)}] = {{\n")
        for i in range(0, len(packed), 16):
            chunk = ", ".join(f"0x{b:02X}u" for b in packed[i:i + 16])
            lines.append(f"    {chunk},\n")
        lines.append("};\n\n")

    lines.append(f"#define SPLASH_HALO_X {hx}\n")
    lines.append(f"#define SPLASH_HALO_W {hw_even}\n")
    lines.append(f"#define SPLASH_HALO_STRIDE {hw_even // 2}\n")
    lines.append(f"static const uint8_t k_halo_1_4bpp[{len(halo_packed)}] = {{\n")
    for i in range(0, len(halo_packed), 16):
        chunk = ", ".join(f"0x{b:02X}u" for b in halo_packed[i:i + 16])
        lines.append(f"    {chunk},\n")
    lines.append("};\n")
    out_c.write_text("".join(lines))
    print(f"Wrote {out_c}")


if __name__ == "__main__":
    main()
