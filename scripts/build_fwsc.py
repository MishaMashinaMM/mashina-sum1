#!/usr/bin/env python3
"""
Build a flashable M-VAVE FM-1 package for SUM-1 (build/fm1/sum1.fwsc) using
JieLi's Linux pi32v2 Clang toolchain + hugelton/felucca-bsp (MPL-2.0) + the
3 Apache-2.0 boot/config blobs from JieLi's fw-AC79_AIoT_SDK.

Run inside the SUM-1 WL82 Docker image (docker/Dockerfile.wl82):

  docker run --rm -u $(id -u):$(id -g) -v $PWD:/work -w /work sum1-wl82:local make firmware
"""
import argparse
import os
import re
import shutil
import struct
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "build" / "fm1"

APP_XIP = 0x02000120
LOADER_LOAD = 0x01C0A800
LOADER_NAME = b"usb_hid_ota.bin"
PRODUCT_ID = "FM-1_8915"
CHIP_KEY = "0x980F"

C_SRCS = [
    "src/platform/fm1/s1_libc.c",
    "src/mix/s1_stream.c",
    "src/mix/s1_vocoder.c",
    "src/mix/s1_autotune.c",
    "src/mix/s1_choir.c",
    "src/mix/s1_mixer.c",
    "src/midi/s1_midi_ctrl.c",
    "src/midi/s1_midi_remote.c",
    "src/store/s1_store.c",
    "src/ui/s1_text.c",
    "src/ui/s1_splash.c",
    "src/ui/s1_ui.c",
    "src/debug/s1_diag.c",
    "src/debug/s1_rpc.c",
    "src/core/s1_proto.c",
    "src/net/s1_mini_tcp.c",
    "src/net/s1_usb_ncm.c",
    "src/platform/fm1/sum1_fm1.c",
]


def run(cmd, cwd=ROOT):
    r = subprocess.run(cmd, cwd=cwd, capture_output=True, text=True)
    if r.returncode != 0:
        sys.stderr.write(f"CMD FAILED: {' '.join(map(str, cmd))}\n")
        sys.stderr.write(r.stdout + r.stderr)
        sys.exit(r.returncode)
    if r.stderr.strip():
        sys.stderr.write(r.stderr)
    return r.stdout


def find_compiler_rt(tc: Path):
    found = []
    for pat in ("*compiler-rt*.a", "*compiler_rt*.a"):
        for p in tc.rglob(pat):
            rel = str(p.relative_to(tc)).replace("\\", "/")
            if "pi32v2" in rel:
                found.append(p)

    def rank(p: Path):
        rel = str(p.relative_to(tc)).replace("\\", "/").lower()
        is_lto = 1 if ("lto" in rel or "bc" in rel) else 0
        is_hard = 1 if ("hard" in rel or "fpu" in rel) else 0
        if "/r1/" in rel:
            cpu = 0
        elif "/r3/" in rel:
            cpu = 2
        elif re.search(r"/r\d+/", rel):
            cpu = 3
        else:
            cpu = 1
        return (is_lto, is_hard, cpu, len(rel), rel)

    return sorted(set(found), key=rank)


def link_elf(ld, c_flags, app_dir, asm_objs, c_objs, tc, app_elf):
    ld_script = str(ROOT / "src" / "platform" / "fm1" / "sum1_fm1.ld")
    base = [str(ld), "--gc-sections", "-T", ld_script, *asm_objs, *c_objs]
    last_err = ""
    for rt_lib in find_compiler_rt(tc):
        r = subprocess.run([*base, "--start-group", str(rt_lib), "--end-group", "-o", str(app_elf)],
                           cwd=ROOT, capture_output=True, text=True)
        if r.returncode == 0:
            print(f"      linked compiler-rt: {rt_lib.relative_to(tc)}")
            return
        last_err = r.stdout + r.stderr
    softfp_obj = app_dir / "s1_softfp.o"
    run([*c_flags, "-c", str(ROOT / "src" / "platform" / "fm1" / "s1_softfp.c"), "-o", str(softfp_obj)])
    r = subprocess.run([*base, str(softfp_obj), "-o", str(app_elf)], cwd=ROOT, capture_output=True, text=True)
    if r.returncode == 0:
        print("      linked freestanding soft-float runtime (s1_softfp.c)")
        return
    sys.stderr.write(last_err + r.stdout + r.stderr)
    sys.exit(r.returncode)


def crc16_ccitt_zero(data: bytes) -> int:
    c = 0
    for b in data:
        c ^= b << 8
        for _ in range(8):
            c = ((c << 1) ^ 0x1021) if (c & 0x8000) else (c << 1)
        c &= 0xFFFF
    return c


def lz4_block_compress(src: bytes) -> bytes:
    """Greedy LZ4 block compressor for the RAM update loader."""
    n = len(src)
    out = bytearray()
    if n == 0:
        return bytes([0])
    table = {}
    anchor = 0
    i = 0
    limit = n - 12

    def emit_ext(v):
        while v >= 255:
            out.append(255)
            v -= 255
        out.append(v)

    while i < limit:
        key = src[i:i + 4]
        cand = table.get(key)
        table[key] = i
        if cand is None or i - cand > 0xFFFF or src[cand:cand + 4] != key:
            i += 1
            continue
        mlen = 4
        while i + mlen < n - 5 and src[cand + mlen] == src[i + mlen]:
            mlen += 1
        lit_len = i - anchor
        token = (min(lit_len, 15) << 4) | min(mlen - 4, 15)
        out.append(token)
        if lit_len >= 15:
            emit_ext(lit_len - 15)
        out.extend(src[anchor:i])
        out.extend(struct.pack("<H", i - cand))
        if mlen - 4 >= 15:
            emit_ext(mlen - 4 - 15)
        i += mlen
        anchor = i

    lit_len = n - anchor
    out.append(min(lit_len, 15) << 4)
    if lit_len >= 15:
        emit_ext(lit_len - 15)
    out.extend(src[anchor:])
    return bytes(out)


def wrap_ota_loader(image: bytes) -> bytes:
    def jlfs_hdr(dcrc, a, b, attr, name):
        body = struct.pack("<HIIBBH16s", dcrc, a, b, attr, 0, 0, name)
        return struct.pack("<H", crc16_ccitt_zero(body)) + body

    blocks = bytearray()
    for off in range(0, len(image), 4096):
        chunk = image[off:off + 4096]
        comp = lz4_block_compress(chunk)
        if len(comp) > 4096:
            raise SystemExit(f"ota loader block {off // 4096} exceeded 4096 B after LZ4")
        blocks += struct.pack("<II", len(comp), len(chunk)) + comp
    inner = jlfs_hdr(crc16_ccitt_zero(image), len(image), LOADER_LOAD, 0, LOADER_NAME)
    body = inner + bytes(blocks)
    return jlfs_hdr(crc16_ccitt_zero(body), 0x20, len(body), 0x41, LOADER_NAME) + body


def detect_version() -> str:
    """Resolve release version (without leading 'v') from env or latest git tag."""
    for env_key in ("SUM1_VERSION", "GITHUB_REF_NAME", "GITEA_REF_NAME"):
        val = os.environ.get(env_key, "").strip()
        if env_key == "SUM1_VERSION" and val:
            val = val[1:] if val.startswith("v") else val
            if re.match(r"^[0-9A-Za-z._-]{1,12}$", val):
                return val
        elif re.match(r"^v[0-9][0-9A-Za-z._-]{0,11}$", val):
            return val[1:]
    try:
        out = subprocess.check_output(
            ["git", "-c", "safe.directory=*", "describe", "--tags", "--abbrev=0"],
            cwd=str(ROOT), stderr=subprocess.DEVNULL, text=True,
        ).strip()
        if out.startswith("v"):
            out = out[1:]
        if re.match(r"^[0-9A-Za-z._-]{1,12}$", out):
            return out
    except Exception:
        pass
    return "0.4.0"


def main() -> int:
    ap = argparse.ArgumentParser(description="Build flashable SUM-1 .fwsc for M-VAVE FM-1")
    ap.add_argument("--toolchain", default=os.environ.get("JIELI_TOOLCHAIN", "/opt/jieli/toolchain"))
    ap.add_argument("--bsp", default=os.environ.get("FELUCCA_BSP", "/opt/felucca-bsp"))
    ap.add_argument("--sdk", default=os.environ.get("WL82_SDK_DIR", os.environ.get("AC79_SDK", "/opt/wl82_sdk")))
    ap.add_argument("--product", default=PRODUCT_ID)
    ap.add_argument("--wifi-ssid", default=os.environ.get("S1_WIFI_SSID", ""))
    ap.add_argument("--wifi-pass", default=os.environ.get("S1_WIFI_PASS", ""))
    args = ap.parse_args()

    tc, bsp, sdk = Path(args.toolchain).resolve(), Path(args.bsp).resolve(), Path(args.sdk).resolve()
    clang = tc / "pi32v2" / "bin" / "clang"
    ld = tc / "pi32v2" / "bin" / "ld"
    objcopy = tc / "common" / "bin" / "objcopy"
    objdump = tc / "common" / "bin" / "objdump"
    for p in (clang, ld, objcopy, objdump):
        if not p.exists():
            raise SystemExit(f"ERROR: Missing JieLi toolchain tool: {p}")
    for rel in ("cpu/wl82/tools/uboot.boot", "cpu/wl82/tools/cfg_tool.bin", "cpu/wl82/tools/cfg/eq_cfg_hw.bin"):
        if not (sdk / rel).exists():
            raise SystemExit(f"ERROR: Missing JieLi AC79 SDK file: {sdk / rel}")
    if not (bsp / "tools" / "fm1pkg.py").exists():
        raise SystemExit(f"ERROR: Missing felucca-bsp at {bsp}")

    OUT.mkdir(parents=True, exist_ok=True)
    ldr_dir, app_dir = OUT / "loader", OUT / "app"
    ldr_dir.mkdir(parents=True, exist_ok=True)
    app_dir.mkdir(parents=True, exist_ok=True)

    cc_base = [str(clang), "-target", "pi32v2", "-Os", "-ffunction-sections", "-fno-builtin"]
    bsp_inc = [f"-I{bsp / 'chip'}", f"-I{bsp / 'boards' / 'fm1'}"]

    print("[1/3] Building M-UPGRADE OTA loader (ota.bin)...")
    run([str(clang), "-target", "pi32v2", "-c", str(bsp / "loader" / "crt0_ldr.S"), "-o", str(ldr_dir / "crt0_ldr.o")])
    run([*cc_base, "-Wall", "-Wno-unused-function", *bsp_inc,
         "-c", str(bsp / "loader" / "loader.c"), "-o", str(ldr_dir / "loader.o")])
    ldr_elf = ldr_dir / "loader.elf"
    run([str(ld), "--gc-sections", "-e", "_start", "-T", str(bsp / "loader" / "loader.ld"),
         str(ldr_dir / "crt0_ldr.o"), str(ldr_dir / "loader.o"), "-o", str(ldr_elf)])
    ldr_bin = ldr_dir / "loader.bin"
    run([str(objcopy), "-O", "binary", "-j", ".text", str(ldr_elf), str(ldr_bin)])
    ota_path = OUT / "ota.bin"
    ota_path.write_bytes(wrap_ota_loader(ldr_bin.read_bytes()))
    print(f"      ota.bin: {ota_path.stat().st_size} bytes")

    version = detect_version()
    print(f"[2/3] Compiling SUM-1 FM-1 firmware v{version} (sum1.bin)...")
    asm_objs = []
    asm_defs = ["-DFM1_CPU1=1", "-DFM1_CPU1_FALLBACK=1", "-DFM1_CPU1_USTACK_BYTES=3072"]
    for name in ("crt0.S", "fm1_vec.S", "fm1_isr.S", "fm1_cpu1.S"):
        obj = app_dir / f"{Path(name).stem}.o"
        run([str(clang), "-target", "pi32v2", *asm_defs, "-c", str(bsp / "chip" / name), "-o", str(obj)])
        asm_objs.append(str(obj))

    # Provide ble_rf_tables.h expected by felucca-bsp's fm1_ble_rf.h
    rf_tbl_src = bsp / "chip" / "ble_rf_tables_v15.h"
    if rf_tbl_src.exists():
        shutil.copy2(rf_tbl_src, app_dir / "ble_rf_tables.h")

    c_flags = [
        *cc_base, "-std=c11", "-Wall", "-Wno-unused-function",
        "-DFM1_TARGET_FM1_BAREMETAL=1",
        "-DFM1_CPU1=1",
        "-DFM1_CPU1_FALLBACK=1",
        "-DFM1_CPU1_USTACK_BYTES=3072",
        f'-DS1_VERSION="{version}"',
        f'-DFELUCCA_ID="{args.product}"',
        f"-I{app_dir}",
        "-Isrc/platform/fm1/freestanding",
        "-Isrc/platform/fm1/wifi",
        "-Isrc/platform/fm1/ble",
        "-Isrc",
        *bsp_inc,
    ]
    if args.wifi_ssid:
        c_flags.append(f'-DS1_WIFI_SSID="{args.wifi_ssid}"')
        c_flags.append(f'-DS1_WIFI_PASS="{args.wifi_pass}"')
    c_objs = []
    for rel in C_SRCS:
        obj = app_dir / (rel.replace("/", "_") + ".o")
        run([*c_flags, "-c", str(ROOT / rel), "-o", str(obj)])
        c_objs.append(str(obj))

    app_elf = app_dir / "sum1.elf"
    link_elf(ld, c_flags, app_dir, asm_objs, c_objs, tc, app_elf)

    text_bin, data_bin, rt_bin = app_dir / "text.bin", app_dir / "data.bin", app_dir / "rt.bin"
    run([str(objcopy), "-O", "binary", "-j", ".text", str(app_elf), str(text_bin)])
    run([str(objcopy), "-O", "binary", "-j", ".data", str(app_elf), str(data_bin)])
    run([str(objcopy), "-O", "binary", "-j", ".ram_text", str(app_elf), str(rt_bin)])

    syms = run([str(objdump), "-t", str(app_elf)])

    def sym_addr(name):
        m = re.search(rf"^([0-9a-f]+)\s+.*\s{name}$", syms, re.M)
        if not m:
            raise SystemExit(f"ERROR: Symbol {name} missing in sum1.elf")
        return int(m.group(1), 16)

    if sym_addr("_start") != APP_XIP:
        raise SystemExit(f"ERROR: _start != {APP_XIP:#x}")
    bss_end = sym_addr("_bss_end")
    if bss_end > 0x01C74000:
        raise SystemExit(f"ERROR: .bss ends at {bss_end:#x}, past _guard0 (0x01C74000)")
    print(f"      .bss end: {bss_end:#x} (OK < 0x01c74000)")
    rt_size = rt_bin.stat().st_size
    if rt_size > 0x6000:
        raise SystemExit(f"ERROR: .ram_text size {rt_size} B exceeds 24,576 B RAMTEXT limit")
    print(f"      .ram_text: {rt_size} / 24576 bytes")

    img = bytearray(text_bin.read_bytes())
    for at, part in sorted([(sym_addr("_rt_load"), rt_bin.read_bytes()), (sym_addr("_data_load"), data_bin.read_bytes())]):
        if part:
            off = at - APP_XIP
            if off < len(img):
                raise SystemExit(f"ERROR: Section overlap at {at:#x}")
            img += b"\xff" * (off - len(img)) + part
    img += b"\xff" * (-len(img) % 4)
    app_bin = OUT / "sum1.bin"
    app_bin.write_bytes(img)
    print(f"      sum1.bin: {len(img)} bytes (slot max 581,564 B)")

    print("[3/3] Packaging flashable sum1.fwsc...")
    fwsc = OUT / "sum1.fwsc"
    print(run([sys.executable, str(bsp / "tools" / "fm1pkg.py"), str(app_bin), str(ota_path), str(fwsc),
               "--product", args.product, "--key", CHIP_KEY, "--sdk", str(sdk)]).strip())
    for src_f, dst in [
        (bsp / "tools" / "fm1_install.py", "fm1_install.py"),
        (bsp / "LICENSES" / "Apache-2.0.txt", "LICENSE-AC79-SDK-Apache-2.0.txt"),
        (bsp / "LICENSE", "LICENSE-felucca-bsp-MPL-2.0.txt"),
        (bsp / "NOTICE", "NOTICE-felucca-bsp.txt"),
    ]:
        if src_f.exists():
            shutil.copy2(src_f, OUT / dst)
    return 0


if __name__ == "__main__":
    sys.exit(main())
