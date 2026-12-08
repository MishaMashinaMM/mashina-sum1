#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Zero-dependency Linux ALSA RawMIDI wrapper around build/fm1/fm1_install.py.

Uses /dev/snd/midiC*D* directly (discovered via `amidi -l`) so flashing works
without installing mido or python-rtmidi.

Usage:
  scripts/fm1_flash.py --info
  scripts/fm1_flash.py build/fm1/sum1.fwsc --yes
"""
import errno
import importlib.util
import os
import queue
import re
import select
import subprocess
import sys
import threading
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
INSTALLER_PATH = ROOT / "build" / "fm1" / "fm1_install.py"


def _load_installer():
    if not INSTALLER_PATH.exists():
        sys.exit(f"ERROR: {INSTALLER_PATH} not found (run `make firmware` first)")
    spec = importlib.util.spec_from_file_location("fm1_install", INSTALLER_PATH)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def _list_alsa_ports() -> dict[str, str]:
    """Return {display_name: '/dev/snd/midiC<c>D<d>'} from `amidi -l`."""
    r = subprocess.run(["amidi", "-l"], capture_output=True, text=True, check=False)
    ports: dict[str, str] = {}
    for line in r.stdout.splitlines():
        m = re.match(r"^\s*([IO]+)\s+hw:(\d+),(\d+)(?:,\d+)?\s+(.+?)\s*$", line)
        if not m:
            continue
        direction, card, dev, name = m.group(1), m.group(2), m.group(3), m.group(4)
        if "I" in direction and "O" in direction:
            ports[f"{name} [hw:{card},{dev}]"] = f"/dev/snd/midiC{card}D{dev}"
    return ports


class AlsaRawMidiLink:
    def __init__(self, backend, name: str, dev_path: str):
        self.backend = backend
        self.name = name
        self.dev_path = dev_path
        self.fd = os.open(dev_path, os.O_RDWR | os.O_NONBLOCK)
        self.q: queue.Queue[bytes] = queue.Queue()
        self._closed = False
        self._err = False
        self._thread = threading.Thread(target=self._rx_loop, daemon=True)
        self._thread.start()
        time.sleep(0.15)

    def _rx_loop(self) -> None:
        in_sysex = False
        buf = bytearray()
        while not self._closed:
            try:
                rlist, _, _ = select.select([self.fd], [], [], 0.1)
            except (OSError, ValueError):
                self._err = True
                break
            if not rlist:
                continue
            try:
                chunk = os.read(self.fd, 4096)
            except BlockingIOError:
                continue
            except OSError:
                self._err = True
                break
            if not chunk:
                self._err = True
                break
            for b in chunk:
                if b == 0xF0:
                    buf = bytearray([0xF0])
                    in_sysex = True
                elif in_sysex:
                    if b == 0xF7:
                        buf.append(0xF7)
                        self.q.put(bytes(buf))
                        buf.clear()
                        in_sysex = False
                    elif b >= 0xF8:
                        # Real-time MIDI byte (clock/active sense): ignore inside SysEx
                        continue
                    elif b & 0x80:
                        # Unexpected status aborts current SysEx
                        buf.clear()
                        in_sysex = False
                    else:
                        buf.append(b)

    @property
    def lost(self) -> bool:
        if self._err or self._closed:
            return True
        return self.name not in self.backend.input_names()

    def send(self, pkt: bytes) -> bool:
        if self._closed or self._err:
            return False
        mv = memoryview(pkt)
        sent = 0
        deadline = time.monotonic() + 5.0
        while sent < len(pkt):
            rem = deadline - time.monotonic()
            if rem <= 0:
                return False
            try:
                _, wlist, _ = select.select([], [self.fd], [], min(rem, 0.25))
            except (OSError, ValueError):
                self._err = True
                return False
            if not wlist:
                continue
            try:
                n = os.write(self.fd, mv[sent:])
                if n <= 0:
                    self._err = True
                    return False
                sent += n
            except BlockingIOError:
                continue
            except OSError as e:
                if e.errno in (errno.EAGAIN, errno.EWOULDBLOCK):
                    continue
                self._err = True
                return False
        return True

    def read(self, timeout: float):
        try:
            return self.q.get(timeout=max(timeout, 0.0))
        except queue.Empty:
            return None

    def drain(self) -> None:
        while not self.q.empty():
            try:
                self.q.get_nowait()
            except queue.Empty:
                break

    def close(self) -> None:
        if not self._closed:
            self._closed = True
            try:
                os.close(self.fd)
            except OSError:
                pass


class AlsaRawMidiBackend:
    def _ports(self) -> dict[str, str]:
        return _list_alsa_ports()

    def input_names(self) -> list[str]:
        return list(self._ports().keys())

    def output_names(self) -> list[str]:
        return list(self._ports().keys())

    def open(self, in_name: str, out_name: str) -> AlsaRawMidiLink:
        del out_name
        ports = self._ports()
        if in_name not in ports:
            raise OSError(f"MIDI port disappeared: {in_name}")
        return AlsaRawMidiLink(self, in_name, ports[in_name])


def main() -> int:
    mod = _load_installer()
    return mod.main(argv=sys.argv[1:], backend=AlsaRawMidiBackend())


if __name__ == "__main__":
    sys.exit(main())
