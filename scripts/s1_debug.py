#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""SUM-1 Wi-Fi debugger, automated Phase 0 test runner, and RAM-staged Wi-Fi OTA tool.

Talks to the SUM-1 FM-1 firmware over UDP port 5891 (LAN STA or SoftAP 192.168.4.1).
Zero external dependencies (Python 3 stdlib only).

Examples:
  scripts/s1_debug.py discover
  scripts/s1_debug.py status --watch
  scripts/s1_debug.py mode iso
  scripts/s1_debug.py rescan
  scripts/s1_debug.py diag
  scripts/s1_debug.py logs --follow
  scripts/s1_debug.py run --mode both --duration 120 --quiet --hub "Belkin AVC018"
  scripts/s1_debug.py ota build/fm1/sum1.fwsc
"""
import argparse
import binascii
import datetime
import json
import socket
import struct
import sys
import time
import zlib
from pathlib import Path

UDP_PORT = 5891
OTA_APP_LO = 0x4000
OTA_APP_END = 0x93000
OTA_SECTOR = 4096
OTA_CHUNK = 1024
OTA_TOTAL_SECTORS = (OTA_APP_END - OTA_APP_LO) // OTA_SECTOR  # 143


# ---------------- .fwsc -> flash.bin extractor (matches felucca-bsp fm1pkg.py) ----------------

def _crc16_xmodem(data: bytes, crc: int = 0) -> int:
    return binascii.crc_hqx(data, crc)


def _jl_enc(buf: bytearray, key: int = 0xFFFF) -> None:
    for i in range(len(buf)):
        buf[i] ^= key & 0xFF
        key = ((key << 1) ^ (0x1021 if (key & 0x8000) else 0)) & 0xFFFF


def extract_fwsc_flash_bin(fwsc_bytes: bytes) -> tuple[str, bytes]:
    """Return (product_id, flash_bin) from an FM-1 .fwsc package with full CRC16 checks."""
    blocks, blk, keep = 20, 0x30, 0x2F
    if len(fwsc_bytes) < blocks * blk + 0x400:
        raise ValueError("file too short to be an FM-1 .fwsc package")
    product = "".join(
        chr((m - i - 1) & 0xFF)
        for i in range(blocks)
        if (m := fwsc_bytes[i * blk + keep]) != 0x7D
    )
    logical = bytearray()
    for i in range(blocks):
        logical += fwsc_bytes[i * blk:i * blk + keep]
    logical += fwsc_bytes[blocks * blk:]

    hdr = bytearray(logical[0:0x40])
    _jl_enc(hdr)
    hdr_crc, lst_crc, total, nfiles = struct.unpack_from("<HHIH", hdr, 0)
    if _crc16_xmodem(bytes(hdr[2:0x40])) != hdr_crc:
        raise ValueError("UFW header CRC16 mismatch")
    if total > len(logical) or nfiles == 0 or nfiles > 16:
        raise ValueError(f"invalid UFW header (total={total}, nfiles={nfiles})")

    raw_lst = bytes(logical[0x40:0x40 + nfiles * 0x50])
    if _crc16_xmodem(raw_lst) != lst_crc:
        raise ValueError("UFW directory CRC16 mismatch")

    for i in range(nfiles):
        e = bytearray(raw_lst[i * 0x50:(i + 1) * 0x50])
        _jl_enc(e)
        typ, _idx, dcrc, _res, off, size, _al = struct.unpack_from("<HHHHIII", e, 0)
        name = bytes(e[0x40:0x50]).split(b"\x00", 1)[0].decode("ascii", errors="replace")
        if name == "flash.bin" or typ == 0:
            if off + size > len(logical):
                raise ValueError("flash.bin truncated in .fwsc")
            flash_bin = bytes(logical[off:off + size])
            if _crc16_xmodem(flash_bin) != dcrc:
                raise ValueError("flash.bin payload CRC16 mismatch")
            if len(flash_bin) < OTA_APP_END:
                raise ValueError(f"flash.bin too small ({len(flash_bin)} B)")
            return product, flash_bin
    raise ValueError("flash.bin entry not found in .fwsc")


# ---------------- UDP RPC client ----------------

class S1Client:
    def __init__(self, host: str, port: int = UDP_PORT, timeout: float = 1.0, retries: int = 5):
        self.host = host
        self.port = port
        self.timeout = timeout
        self.retries = retries
        self.seq = 1
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.settimeout(timeout)

    def close(self) -> None:
        self.sock.close()

    def _next_seq(self) -> int:
        s = self.seq
        self.seq = (self.seq + 1) & 0xFFFF
        if self.seq == 0:
            self.seq = 1
        return s

    def call(self, cmd: str, timeout: float | None = None, retries: int | None = None) -> dict:
        seq = self._next_seq()
        want = f"{seq:04x}"
        pkt = f"{want} {cmd}\n".encode("ascii")
        self.sock.settimeout(timeout if timeout is not None else self.timeout)
        tries = retries if retries is not None else self.retries
        for _ in range(tries):
            self.sock.sendto(pkt, (self.host, self.port))
            deadline = time.monotonic() + (timeout if timeout is not None else self.timeout)
            while True:
                rem = deadline - time.monotonic()
                if rem <= 0:
                    break
                self.sock.settimeout(rem)
                try:
                    data, _addr = self.sock.recvfrom(2048)
                except socket.timeout:
                    break
                text = data.decode("utf-8", errors="replace").strip()
                if len(text) >= 5 and text[:4].lower() == want and text[4] == " ":
                    return json.loads(text[5:])
        raise TimeoutError(f"no reply from {self.host}:{self.port} for '{cmd}'")

    def send_ota_chunk(self, slot: int, flash_off: int, chunk_idx: int, data: bytes) -> dict:
        assert len(data) == OTA_CHUNK
        seq = self._next_seq()
        want = f"{seq:04x}"
        crc = zlib.crc32(data) & 0xFFFFFFFF
        hdr = struct.pack("<4sHBBII", b"\x01OTA", seq, slot, chunk_idx, flash_off, crc)
        pkt = hdr + data
        for _ in range(self.retries):
            self.sock.sendto(pkt, (self.host, self.port))
            deadline = time.monotonic() + self.timeout
            while True:
                rem = deadline - time.monotonic()
                if rem <= 0:
                    break
                self.sock.settimeout(rem)
                try:
                    rep, _ = self.sock.recvfrom(2048)
                except socket.timeout:
                    break
                text = rep.decode("utf-8", errors="replace").strip()
                if len(text) >= 5 and text[:4].lower() == want and text[4] == " ":
                    return json.loads(text[5:])
        raise TimeoutError(f"OTA chunk timeout (slot={slot}, chunk={chunk_idx})")


def discover_fm1(port: int = UDP_PORT, timeout: float = 2.0) -> tuple[str, dict] | None:
    """Find a SUM-1 FM-1 via sum1.local mDNS or UDP broadcast ping."""
    # 1. Try mDNS hostname first (fast if avahi/mDNS is active)
    try:
        ip = socket.gethostbyname("sum1.local")
        c = S1Client(ip, port=port, timeout=0.6, retries=2)
        try:
            r = c.call("ping")
            return ip, r
        finally:
            c.close()
    except Exception:
        pass

    # 2. UDP broadcast ping on 255.255.255.255 (and SoftAP default 192.168.4.1)
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        s.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
        s.settimeout(0.35)
        pkt = b"0001 ping\n"
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            for target in ("255.255.255.255", "192.168.4.1"):
                try:
                    s.sendto(pkt, (target, port))
                except OSError:
                    pass
            try:
                data, addr = s.recvfrom(2048)
                text = data.decode("utf-8", errors="replace").strip()
                if text.startswith("0001 "):
                    return addr[0], json.loads(text[5:])
            except socket.timeout:
                pass
    finally:
        s.close()
    return None


def resolve_host(host_arg: str, port: int) -> str:
    if host_arg and host_arg != "auto":
        return host_arg
    found = discover_fm1(port=port)
    if not found:
        sys.exit("ERROR: No SUM-1 FM-1 found on LAN (try --host <ip> shown on the FM-1 TFT)")
    ip, info = found
    print(f"[auto] Found SUM-1 {info.get('ver', '?')} at {ip} (RSSI {info.get('rssi', 0)} dBm)", file=sys.stderr)
    return ip


# ---------------- Formatting helpers ----------------

def fmt_rate(hz: int) -> str:
    return f"{hz / 1000:.1f}K"


def print_status(st: dict) -> None:
    hdr_status = (
        f"STREAMING ({st['probed']} PROBED, {st['skipped']} SKIPPED)"
        if st["run"]
        else st["err"]
    )
    print(
        f"POLL: {st['mode']}   HUB: {st['ports'] if st['hub'] else 0}P   "
        f"CH: {len(st['ch'])}   STATUS: {hdr_status}"
    )
    print(
        f"BUS LOAD: {st['bus']}%   TXN/S: {st['txns_s']}   "
        f"ISR: {st['isr_min']}..{st['isr_max']} us (ovr={st['isr_ovr']})   "
        f"WIFI RSSI: {st['rssi']} dBm"
    )
    if st.get("cap") == 1:
        print(f"CAPTURE RUNNING: {st['cap_s']}/{st['cap_dur']} s")
    if not st["ch"]:
        print("  (no UAC1 audio channels)")
        return
    print("  CH | P | A | Format      | Deliv% | PKT/S | ERR/S | NR/DE/ST/TO       | Peak L/R")
    print("  ---+---+---+-------------+--------+-------+-------+-------------------+----------")
    for idx, ch in enumerate(st["ch"], 1):
        fmt = f"{fmt_rate(ch['r'])} {ch['c']}x{ch['b']}"
        errs = f"{ch['nr']}/{ch['de']}/{ch['st']}/{ch['to']}"
        print(
            f"  {idx:<2} | {ch['p']} | {ch['a']} | {fmt:<11} | {ch['dp']:>5}% | "
            f"{ch['ps']:>5} | {ch['es']:>5} | {errs:<17} | {ch['pl']:>5}/{ch['pr']:<5}"
        )


def decode_port_status(hex_str: str) -> str:
    v = int(hex_str, 16)
    st = v & 0xFFFF
    chg = (v >> 16) & 0xFFFF
    flags = []
    for bit, name in [
        (0, "CONN"), (1, "EN"), (2, "SUSP"), (3, "OC"), (4, "RST"),
        (8, "PWR"), (9, "LS"), (10, "HS"),
    ]:
        if st & (1 << bit):
            flags.append(name)
    return f"st=0x{st:04x} chg=0x{chg:04x} ({' '.join(flags) or 'EMPTY'})"


def format_testing_log(cap: dict, st: dict, test_label: str, hub: str, commit: str = "") -> str:
    today = datetime.date.today().isoformat()
    dur = max(1, cap.get("rec", 1))
    txns_s = cap.get("txns", 0) // dur
    lines = [
        "```",
        f"Date: {today}",
        f"Firmware: sum1 {st.get('ver', '0.2.0-dbg')} (commit: {commit})",
        f"Hub: {hub}",
        f"Test: {test_label}     Mode: {cap['mode']} (quiet={cap['quiet']}, {dur}s)",
        "",
        f"Header: HUB: {st['ports'] if st['hub'] else 0}P   CH: {len(cap['ch'])}   "
        f"STATUS: {'STREAMING' if st['run'] else st['err']}   BUS LOAD: {st['bus']}%   "
        f"TXN/S: {txns_s}   ISR_MAX: {cap['isr_max']}us (ovr={cap['isr_ovr']})",
        "",
        "CH | Device         | Port | Format     | Deliv % (min-max) | PKT/S | ERR/S | TO | Meters move?",
    ]
    for i in range(4):
        if i < len(cap["ch"]):
            c = cap["ch"][i]
            fmt = f"{fmt_rate(c['r'])} {c['c']}x{c['b']}"
            deliv = f"{c['avg']}% ({c['min']}-{c['max']}%)"
            pkts_s = c["pk"] // dur
            errs_s = c["er"] // dur
            moved = f"yes ({c['pl']}/{c['pr']})" if (c["pl"] > 8 or c["pr"] > 8) else "no (silence)"
            lines.append(
                f"{i + 1:<2} | addr={c['a']:<9} | P{c['p']:<3} | {fmt:<10} | "
                f"{deliv:<17} | {pkts_s:<5} | {errs_s:<5} | {c['to']:<2} | {moved}"
            )
        else:
            lines.append(f"{i + 1:<2} |                |      |            |                   |       |       |    |")
    lines += [
        "",
        f"Notes: total_txns={cap['txns']} elapsed_ms={cap['el_ms']}",
        "```",
    ]
    return "\n".join(lines)


# ---------------- Subcommands ----------------

def cmd_run(client: S1Client, args: argparse.Namespace) -> None:
    modes = ["bulk", "iso"] if args.mode == "both" else [args.mode]
    labels = [args.label] if len(modes) == 1 else [args.label, chr(ord(args.label) + 1)]
    for mode, label in zip(modes, labels):
        st0 = client.call("status")
        if not st0["run"]:
            print(f"WARNING: FM-1 is not streaming yet (STATUS={st0['err']})", file=sys.stderr)
        q = 1 if args.quiet else 0
        print(f"\n==> Starting capture: Test {label}, mode={mode.upper()}, {args.duration}s, quiet={q}")
        r = client.call(f"run {mode} {args.duration} {q}")
        if not r.get("ok"):
            sys.exit(f"ERROR starting capture: {r}")

        if args.quiet:
            print(f"    Wi-Fi RF paused for {args.duration}s quiet measurement window...")
            time.sleep(args.duration + 1.5)
            # Wait for FM-1 Wi-Fi to resume (and auto-rejoin STA if router deauthed it)
            cap = None
            deadline = time.monotonic() + 35.0
            while time.monotonic() < deadline:
                try:
                    c = client.call("cap", timeout=1.0, retries=2)
                    if c.get("state") == 2:
                        cap = c
                        break
                except TimeoutError:
                    time.sleep(1.0)
            if cap is None:
                sys.exit("ERROR: timed out waiting for FM-1 to reconnect after quiet capture")
        else:
            while True:
                time.sleep(2.0)
                c = client.call("cap")
                sys.stdout.write(f"\r    progress: {c['rec']}/{c['dur']}s (state={c['state']})   ")
                sys.stdout.flush()
                if c["state"] == 2:
                    print()
                    cap = c
                    break

        st = client.call("status")
        ping = client.call("ping")
        st["ver"] = ping.get("ver", "0.2.0-dbg")
        block = format_testing_log(cap, st, label, args.hub)
        print(block)

        if args.dump_seconds:
            print("\nPer-second buckets (sec, txns, isr_max_us, [[deliv%, pkts, errs], ...]):")
            rec = cap["rec"]
            for off in range(0, rec, 10):
                sec = client.call(f"cap_sec {off} 10")
                for row in sec.get("rows", []):
                    print(f"  t={row['s']:>3}s tx={row['tx']:>4} isr={row['im']:>3}us  {row['d']}")

        if args.append_log:
            with open(args.append_log, "a", encoding="utf-8") as f:
                f.write("\n\n" + block + "\n")
            print(f"Appended results to {args.append_log}")


def cmd_ota(client: S1Client, args: argparse.Namespace) -> None:
    fwsc_path = Path(args.fwsc)
    raw = fwsc_path.read_bytes()
    product, flash_bin = extract_fwsc_flash_bin(raw)
    print(f"Package: {fwsc_path} (product={product}, flash.bin={len(flash_bin)} B)")

    info = client.call("ota_info")
    if not info.get("ok") or not info.get("flash_ok"):
        sys.exit(f"ERROR: FM-1 flash not ready: {info}")
    max_slots = info["max_slots"]
    print(f"Target:  JEDEC={info['jedec']} app=[0x{info['app_lo']:x}, 0x{info['app_end']:x}) max_slots={max_slots}")

    # 1. Read all 143 sector CRCs currently in flash
    cur_crcs: list[int] = []
    for first in range(0, OTA_TOTAL_SECTORS, 48):
        cnt = min(48, OTA_TOTAL_SECTORS - first)
        r = client.call(f"ota_crcs {first} {cnt}", timeout=3.0)
        if not r.get("ok"):
            sys.exit(f"ERROR reading flash CRCs at sector {first}: {r}")
        cur_crcs.extend(int(h, 16) for h in r["crcs"])
    assert len(cur_crcs) == OTA_TOTAL_SECTORS

    # 2. Diff against new flash.bin[0x4000:0x93000]
    changed: list[tuple[int, bytes, int]] = []
    for s in range(OTA_TOTAL_SECTORS):
        off = OTA_APP_LO + s * OTA_SECTOR
        sec = flash_bin[off:off + OTA_SECTOR]
        ncrc = zlib.crc32(sec) & 0xFFFFFFFF
        if args.force or ncrc != cur_crcs[s]:
            changed.append((off, sec, ncrc))

    if not changed:
        print("Flash already matches this .fwsc identically — nothing to write!")
        return

    print(f"Diff:    {len(changed)}/{OTA_TOTAL_SECTORS} sectors changed ({len(changed) * 4} KiB)")
    if len(changed) > max_slots:
        sys.exit(
            f"ERROR: {len(changed)} changed sectors exceeds OTA staging limit ({max_slots} slots = {max_slots * 4} KiB). "
            "Flash once via USB (fm1_install.py), then subsequent SUM-1 updates fit easily over Wi-Fi."
        )

    # 3. Compute total staging CRC32 matching s1_ota_stage_total_crc()
    total_crc = 0
    for off, sec, _ in changed:
        total_crc = zlib.crc32(struct.pack("<I", off), total_crc)
        total_crc = zlib.crc32(sec, total_crc)
    total_crc &= 0xFFFFFFFF

    # 4. Stage all changed sectors in RAM
    r = client.call(f"ota_begin {len(changed)} {total_crc:08x}")
    if not r.get("ok"):
        sys.exit(f"ERROR ota_begin: {r}")

    t0 = time.monotonic()
    for slot, (off, sec, scrc) in enumerate(changed):
        for chunk_idx in range(4):
            chunk = sec[chunk_idx * OTA_CHUNK:(chunk_idx + 1) * OTA_CHUNK]
            rc = client.send_ota_chunk(slot, off, chunk_idx, chunk)
            if not rc.get("ok"):
                sys.exit(f"ERROR chunk slot={slot} chunk={chunk_idx}: {rc}")
        chk = client.call(f"ota_slot_check {slot} {off:08x} {scrc:08x}", timeout=2.0)
        if not chk.get("ok"):
            sys.exit(f"ERROR slot check slot={slot}: {chk}")
        sys.stdout.write(f"\rStaged:  {slot + 1}/{len(changed)} sectors (0x{off:05x})   ")
        sys.stdout.flush()
    print(f"\nStaged {len(changed) * 4} KiB in {time.monotonic() - t0:.2f}s — CRC32 {total_crc:08x} verified.")

    if args.dry_run:
        client.call("ota_abort")
        print("Dry run complete (aborted before commit; flash untouched).")
        return

    # 5. Commit from flash staging & wait for reboot
    rc = client.call(f"ota_commit {total_crc:08x}", timeout=4.0)
    if not rc.get("ok"):
        sys.exit(f"ERROR ota_commit: {rc}")
    print("Committed! FM-1 is flashing from RAM and rebooting...")

    time.sleep(3.0)
    deadline = time.monotonic() + 30.0
    while time.monotonic() < deadline:
        try:
            p = client.call("ping", timeout=1.0, retries=2)
            print(f"Back online! ver={p.get('ver')} up_ms={p.get('up_ms')} ip={p.get('ip')} mode={p.get('mode')}")
            return
        except TimeoutError:
            time.sleep(1.0)
    print("WARNING: FM-1 did not reply within 30s (check TFT for IP or fault)", file=sys.stderr)


def main() -> int:
    ap = argparse.ArgumentParser(description="SUM-1 Wi-Fi debugger, Phase 0 test runner & OTA tool")
    ap.add_argument("--host", default="auto", help="FM-1 IP/hostname, or 'auto' to discover")
    ap.add_argument("--port", type=int, default=UDP_PORT)
    sub = ap.add_subparsers(dest="cmd", required=True)

    sub.add_parser("discover", help="Find SUM-1 FM-1 on the LAN")
    sub.add_parser("ping", help="Ping FM-1 and print identity/RSSI")

    p_st = sub.add_parser("status", help="Show live Phase 0 telemetry")
    p_st.add_argument("--watch", action="store_true", help="Refresh every 1 s")

    p_mode = sub.add_parser("mode", help="Switch poll strategy")
    p_mode.add_argument("value", choices=["bulk", "iso"])

    sub.add_parser("rescan", help="Force USB bus reset and re-enumerate")
    sub.add_parser("host", help="Switch to USB Host mode")
    sub.add_parser("device", help="Switch to USB Device (flash) mode")
    sub.add_parser("reset-stats", help="Zero counters and ISR jitter stats")
    sub.add_parser("reboot", help="Reboot FM-1")
    sub.add_parser("uboot", help="Enter UBOOT USB rescue mode")

    p_diag = sub.add_parser("diag", help="Dump USB/SIE registers, hub ports, and raw descriptors")
    p_diag.add_argument("--raw", action="store_true", help="Also print full config descriptor hex")

    p_logs = sub.add_parser("logs", help="Show firmware event log")
    p_logs.add_argument("--follow", action="store_true", help="Tail log continuously")

    p_run = sub.add_parser("run", help="Run timed Phase 0 test(s) and print TESTING.md log block")
    p_run.add_argument("--mode", choices=["bulk", "iso", "both"], default="both")
    p_run.add_argument("--duration", type=int, default=120, help="Seconds per test (1..180)")
    p_run.add_argument("--quiet", action="store_true", help="Pause Wi-Fi RF during capture")
    p_run.add_argument("--label", default="A", help="Test label (e.g. A, C, E)")
    p_run.add_argument("--hub", default="", help="Hub model description for results log")
    p_run.add_argument("--dump-seconds", action="store_true", help="Print per-second buckets")
    p_run.add_argument("--append-log", default="", help="Append results block to this markdown file")

    p_ota = sub.add_parser("ota", help="Flash a .fwsc firmware package over Wi-Fi")
    p_ota.add_argument("fwsc", help="Path to build/fm1/sum1.fwsc")
    p_ota.add_argument("--dry-run", action="store_true", help="Stage & verify in RAM without flashing")
    p_ota.add_argument("--force", action="store_true", help="Write all sectors even if CRC matches")

    args = ap.parse_args()

    if args.cmd == "discover":
        found = discover_fm1(port=args.port, timeout=3.0)
        if not found:
            print("No SUM-1 FM-1 found.")
            return 1
        ip, info = found
        print(f"Found SUM-1 at {ip}: {json.dumps(info)}")
        return 0

    host = resolve_host(args.host, args.port)
    client = S1Client(host, port=args.port)
    try:
        if args.cmd == "ping":
            print(json.dumps(client.call("ping"), indent=2))
        elif args.cmd == "status":
            if args.watch:
                while True:
                    st = client.call("status")
                    sys.stdout.write("\033[2J\033[H")
                    print_status(st)
                    time.sleep(1.0)
            else:
                print_status(client.call("status"))
        elif args.cmd == "mode":
            print(json.dumps(client.call(f"mode {args.value}")))
        elif args.cmd == "rescan":
            print(json.dumps(client.call("rescan")))
        elif args.cmd == "host":
            print(json.dumps(client.call("host")))
        elif args.cmd == "device":
            print(json.dumps(client.call("device")))
        elif args.cmd == "reset-stats":
            print(json.dumps(client.call("reset_stats")))
        elif args.cmd == "reboot":
            print(json.dumps(client.call("reboot")))
        elif args.cmd == "uboot":
            print(json.dumps(client.call("uboot")))
        elif args.cmd == "diag":
            d = client.call("diag")
            print(f"Flash JEDEC: 0x{d['jedec']} (ok={d['flash_ok']})")
            print(f"SIE: DEVCTL=0x{d['devctl']} POWER=0x{d['power']} RXCSR1=0x{d['rxcsr1']} LAST_ERR_CSR=0x{d['last_csr']}")
            print(f"Hub desc: {d['hub_desc'] or '(none)'}")
            for i, ps in enumerate(d["ports"], 1):
                if ps != "00000000":
                    print(f"  Port {i}: {decode_port_status(ps)}")
            for idx, dev in enumerate(d["devs"]):
                print(
                    f"  Dev[{idx}]: P{dev['p']} A{dev['a']} accepted={dev['ok']} "
                    f"cfg={dev['len']}/{dev['tot']}B dev8={dev['d8']}"
                )
                if args.raw:
                    desc = client.call(f"desc {idx} 0")
                    print(f"    cfg hex: {desc.get('hex', '')}")
        elif args.cmd == "logs":
            cursor = 0
            while True:
                r = client.call(f"logs {cursor}")
                for seq, ms, msg in r.get("items", []):
                    print(f"[{seq:04d} {ms / 1000:8.3f}s] {msg}")
                cursor = r.get("next", cursor)
                if not args.follow and cursor >= r.get("seq", 0):
                    break
                time.sleep(0.5 if args.follow else 0.05)
        elif args.cmd == "run":
            cmd_run(client, args)
        elif args.cmd == "ota":
            cmd_ota(client, args)
    except KeyboardInterrupt:
        pass
    finally:
        client.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
