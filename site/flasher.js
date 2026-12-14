/* SPDX-License-Identifier: MPL-2.0
 * SUM-1 Browser WebMIDI Firmware Flasher
 * Exact JS port of the FM-1 SysEx / fast sector-diff update protocol from fm1_install.py. */
(function (root, factory) {
  if (typeof module === 'object' && module.exports) {
    module.exports = factory();
  } else {
    root.Sum1Flasher = factory();
  }
})(typeof globalThis !== 'undefined' ? globalThis : this, function () {
  'use strict';

  const HS_QUERY = new Uint8Array([0xF0, 0x00, 0x32, 0x45, 0x00, 0x00, 0x00, 0x40, 0x7F, 0xF7]);
  const HS_FULL  = new Uint8Array([0xF0, 0x00, 0x32, 0x45, 0x08, 0x00, 0x00, 0x40, 0x00, 0x7E, 0x01, 0xF7]);
  const UPGRADE  = new Uint8Array([0xF0, 0x22, 0x24, 0x35, 0x7F, 0xF7]);

  const FINISH_CHECK = 0xE0000000;
  const FINISH_WRITE = 0xF0000000;
  const MAXDATA      = 512;
  const FAST_CMD     = 0x31;
  const CHECK_CMD    = 0x32;
  const FAST_CHUNK   = 4096;
  const TABLE        = 0xD0000000;
  const TABLE_END    = 0xE0000000;
  const BLOCKS       = 20;
  const BLK          = 0x30;
  const KEEP         = 0x2F;
  const LOADER_MARK  = new TextEncoder().encode('FELUCCA-LOADER-1');
  const STOCK_V15_SHA256 = 'db1642b2b6fa5c2cccb11ffd13878068bb28601678d3644049f99dc40e7edb8a';
  const PORT_RE      = /fm-?1|felucca|ota|composite|sinco|usb-midi/i;

  const DELAY = {
    open: 300,
    start: 2000,
    startFast: 50,
    fastHello: 500,
    reply: 10,
    loader: 3000,
    reboot: 3000,
    retry: 1000,
    poll: 1000,
    hs: 1000,
    hsFull: 600,
    idleCheck: 8000,
    idleWrite: 180000,
    waitLoader: 30000,
    waitReboot: 40000,
  };

  function sleep(ms) {
    return new Promise((resolve) => setTimeout(resolve, ms));
  }

  function toU8(data) {
    return data instanceof Uint8Array ? data : new Uint8Array(data);
  }

  function pack7(data) {
    const src = toU8(data);
    const out = [];
    let acc = 0;
    let nb = 0;
    for (let i = 0; i < src.length; i++) {
      acc |= src[i] << nb;
      nb += 8;
      while (nb >= 7) {
        out.push(acc & 0x7F);
        acc >>>= 7;
        nb -= 7;
      }
    }
    if (nb > 0) {
      out.push(acc & 0x7F);
    }
    return new Uint8Array(out);
  }

  function unpack7(s) {
    const src = toU8(s);
    const out = [];
    let acc = 0;
    let nb = 0;
    for (let i = 0; i < src.length; i++) {
      acc |= (src[i] & 0x7F) << nb;
      nb += 7;
      while (nb >= 8) {
        out.push(acc & 0xFF);
        acc >>>= 8;
        nb -= 8;
      }
    }
    return new Uint8Array(out);
  }

  /* XMODEM CRC16 (poly 0x1021, init 0) matching binascii.crc_hqx */
  function crc16(data, init = 0) {
    const src = toU8(data);
    let crc = init & 0xFFFF;
    for (let i = 0; i < src.length; i++) {
      crc ^= src[i] << 8;
      for (let b = 0; b < 8; b++) {
        crc = (crc & 0x8000) ? (((crc << 1) ^ 0x1021) & 0xFFFF) : ((crc << 1) & 0xFFFF);
      }
    }
    return crc;
  }

  const CRC32_TABLE = (() => {
    const t = new Uint32Array(256);
    for (let i = 0; i < 256; i++) {
      let c = i;
      for (let b = 0; b < 8; b++) {
        c = (c & 1) ? (0xEDB88320 ^ (c >>> 1)) : (c >>> 1);
      }
      t[i] = c >>> 0;
    }
    return t;
  })();

  function crc32(data) {
    const src = toU8(data);
    let c = 0xFFFFFFFF;
    for (let i = 0; i < src.length; i++) {
      c = CRC32_TABLE[(c ^ src[i]) & 0xFF] ^ (c >>> 8);
    }
    return (c ^ 0xFFFFFFFF) >>> 0;
  }

  function sumBytes(arr, start, end) {
    let s = 0;
    for (let i = start; i < end; i++) s += arr[i];
    return s;
  }

  function wrapSysex(packed) {
    const pkt = new Uint8Array(packed.length + 2);
    pkt[0] = 0xF0;
    pkt.set(packed, 1);
    pkt[pkt.length - 1] = 0xF7;
    return pkt;
  }

  function response(addr, data, fl = 0) {
    const payload = toU8(data);
    const n = payload.length;
    const uAddr = addr >>> 0;
    const body = new Uint8Array(14 + n + 1);
    body[0] = 0x00;
    body[1] = 0x59;
    body[2] = 0x30;
    body[3] = (n + 8) & 0xFF;
    body[4] = ((n + 8) >>> 8) & 0xFF;
    body[5] = 0;
    body[6] = fl & 0xFF;
    body[7] = uAddr & 0xFF;
    body[8] = (uAddr >>> 8) & 0xFF;
    body[9] = (uAddr >>> 16) & 0xFF;
    body[10] = (uAddr >>> 24) & 0xFF;
    body[11] = n & 0xFF;
    body[12] = (n >>> 8) & 0xFF;
    body[13] = 0;
    body.set(payload, 14);
    body[14 + n] = (~sumBytes(body, 6, 14 + n)) & 0xFF;
    return wrapSysex(pack7(body));
  }

  function frame(cmd, bodyData) {
    const payload = toU8(bodyData);
    const n = payload.length;
    const u = new Uint8Array(6 + n + 1);
    u[0] = 0x00;
    u[1] = 0x59;
    u[2] = cmd & 0xFF;
    u[3] = n & 0xFF;
    u[4] = (n >>> 8) & 0xFF;
    u[5] = (n >>> 16) & 0xFF;
    u.set(payload, 6);
    u[6 + n] = (~sumBytes(payload, 0, n)) & 0xFF;
    return wrapSysex(pack7(u));
  }

  const FAST_HELLO = frame(FAST_CMD, new Uint8Array([1, FAST_CHUNK & 0xFF, (FAST_CHUNK >>> 8) & 0xFF]));

  function parseFrame(pkt) {
    const p = toU8(pkt);
    if (p.length < 2 || p[0] !== 0xF0 || p[p.length - 1] !== 0xF7) return null;
    const u = unpack7(p.subarray(1, p.length - 1));
    if (u.length < 7 || u[0] !== 0x00 || u[1] !== 0x59) return null;
    const n = (u[3] | (u[4] << 8) | (u[5] << 16)) >>> 0;
    if (u.length !== 7 + n) return null;
    const chk = (~sumBytes(u, 6, 6 + n)) & 0xFF;
    if (chk !== u[6 + n]) return null;
    return { cmd: u[2], body: u.slice(6, 6 + n) };
  }

  function sectorTable(image, off, count) {
    const img = toU8(image);
    const out = new Uint8Array(count * 6);
    for (let k = 0; k < count; k++) {
      const start = off + k * FAST_CHUNK;
      const sec = img.subarray(start, start + FAST_CHUNK);
      const c16 = crc16(sec);
      const c32 = crc32(sec);
      const base = k * 6;
      out[base + 0] = c16 & 0xFF;
      out[base + 1] = (c16 >>> 8) & 0xFF;
      out[base + 2] = c32 & 0xFF;
      out[base + 3] = (c32 >>> 8) & 0xFF;
      out[base + 4] = (c32 >>> 16) & 0xFF;
      out[base + 5] = (c32 >>> 24) & 0xFF;
    }
    return out;
  }

  function parseRequest(pkt) {
    const p = toU8(pkt);
    if (p.length < 2 || p[0] !== 0xF0 || p[p.length - 1] !== 0xF7) return null;
    const u = unpack7(p.subarray(1, p.length - 1));
    if (u.length !== 15 || u[0] !== 0x00 || u[1] !== 0x59 || u[2] !== 0x30) return null;
    const chk = (~sumBytes(u, 6, 14)) & 0xFF;
    if (chk !== u[14]) return null;
    const addr = (u[7] | (u[8] << 8) | (u[9] << 16) | (u[10] << 24)) >>> 0;
    const len  = (u[11] | (u[12] << 8) | (u[13] << 16)) >>> 0;
    return { flags: u[6], addr, len };
  }

  function parseIdentity(pkt) {
    const p = toU8(pkt);
    if (p.length < 2 || p[0] !== 0xF0 || p[p.length - 1] !== 0xF7) return null;
    const d = unpack7(p.subarray(1, p.length - 1));
    if (d.length !== 34 || d[0] !== 0x00 || d[1] !== 0x59 || d[2] !== 0x11) return null;
    let txt = '';
    for (let i = 6; i < 33; i++) {
      if (d[i] === 0) break;
      txt += String.fromCharCode(d[i]);
    }
    const m = /^([^_]+)_(\d+)$/.exec(txt);
    if (!m) return null;
    return {
      text: txt,
      model: m[1],
      version: Number(m[2]),
      loader: m[1].toLowerCase().startsWith('ota-'),
    };
  }

  function productOf(raw) {
    const src = toU8(raw);
    if (src.length < BLOCKS * BLK) {
      throw new Error('Not an FM-1 package (file is too short).');
    }
    let out = '';
    for (let i = 0; i < BLOCKS; i++) {
      const m = src[i * BLK + KEEP];
      if (m !== 0x7D) {
        out += String.fromCharCode((m - i - 1) & 0xFF);
      }
    }
    return out;
  }

  function logicalImage(raw) {
    const src = toU8(raw);
    const tailLen = Math.max(0, src.length - BLOCKS * BLK);
    const out = new Uint8Array(BLOCKS * KEEP + tailLen);
    for (let i = 0; i < BLOCKS; i++) {
      out.set(src.subarray(i * BLK, i * BLK + KEEP), i * KEEP);
    }
    if (tailLen > 0) {
      out.set(src.subarray(BLOCKS * BLK), BLOCKS * KEEP);
    }
    return out;
  }

  function modelOf(text) {
    return String(text).split('_')[0].replace(/^ota-/i, '');
  }

  function containsBytes(haystack, needle) {
    const h = toU8(haystack);
    const n = toU8(needle);
    if (n.length === 0) return true;
    if (h.length < n.length) return false;
    outer: for (let i = 0; i <= h.length - n.length; i++) {
      if (h[i] !== n[0]) continue;
      for (let j = 1; j < n.length; j++) {
        if (h[i + j] !== n[j]) continue outer;
      }
      return true;
    }
    return false;
  }

  async function sha256Hex(raw) {
    const src = toU8(raw);
    if (typeof crypto !== 'undefined' && crypto.subtle && crypto.subtle.digest) {
      const digest = await crypto.subtle.digest('SHA-256', src);
      return Array.from(new Uint8Array(digest), (b) => b.toString(16).padStart(2, '0')).join('');
    }
    return '';
  }

  async function validatePackage(raw, force = false) {
    const src = toU8(raw);
    const product = productOf(src);
    if (!/^[^_]+_\d+$/.test(product)) {
      throw new Error(`Not a valid FM-1 package (identity: ${JSON.stringify(product)}).`);
    }
    const sha256 = await sha256Hex(src);
    const hasLoaderMark = containsBytes(src, LOADER_MARK);
    const isOfficialV15 = sha256 === STOCK_V15_SHA256;
    if (!hasLoaderMark && !isOfficialV15 && !force) {
      throw new Error('This package lacks FELUCCA-LOADER-1 and is not official FM-1 V15.');
    }
    const image = logicalImage(src);
    return {
      product,
      model: modelOf(product),
      image,
      hasLoaderMark,
      isOfficialV15,
      sha256,
      size: src.length,
    };
  }

  /* ---- WebMIDI Link & Port Discovery ---- */

  class WebMidiLink {
    constructor(midiAccess, inPort, outPort) {
      this.midiAccess = midiAccess;
      this.inPort = inPort;
      this.outPort = outPort;
      this.name = inPort.name || 'FM-1';
      this._queue = [];
      this._waiters = [];
      this._closed = false;
      this._onMsg = (ev) => {
        const d = ev.data;
        if (!d || d.length < 2 || d[0] !== 0xF0 || d[d.length - 1] !== 0xF7) return;
        const pkt = new Uint8Array(d);
        if (this._waiters.length > 0) {
          const w = this._waiters.shift();
          clearTimeout(w.timer);
          w.resolve(pkt);
        } else {
          this._queue.push(pkt);
        }
      };
    }

    async open() {
      await Promise.all([this.inPort.open(), this.outPort.open()]);
      this.inPort.onmidimessage = this._onMsg;
      await sleep(DELAY.open);
    }

    get lost() {
      if (this._closed) return true;
      return this.inPort.state !== 'connected' || this.outPort.state !== 'connected';
    }

    send(pkt) {
      if (this._closed) return false;
      try {
        this.outPort.send(pkt);
        return true;
      } catch (_) {
        return false;
      }
    }

    read(timeoutMs) {
      if (this._queue.length > 0) {
        return Promise.resolve(this._queue.shift());
      }
      if (timeoutMs <= 0) return Promise.resolve(null);
      return new Promise((resolve) => {
        const entry = {
          resolve,
          timer: setTimeout(() => {
            const idx = this._waiters.indexOf(entry);
            if (idx >= 0) this._waiters.splice(idx, 1);
            resolve(null);
          }, timeoutMs),
        };
        this._waiters.push(entry);
      });
    }

    drain() {
      this._queue.length = 0;
    }

    async close() {
      if (this._closed) return;
      this._closed = true;
      this.inPort.onmidimessage = null;
      while (this._waiters.length > 0) {
        const w = this._waiters.shift();
        clearTimeout(w.timer);
        w.resolve(null);
      }
      try { await this.inPort.close(); } catch (_) {}
      try { await this.outPort.close(); } catch (_) {}
    }
  }

  function listPorts(midiAccess) {
    const inputs = [];
    const outputs = [];
    for (const p of midiAccess.inputs.values()) {
      if (p.state === 'connected') inputs.push(p);
    }
    for (const p of midiAccess.outputs.values()) {
      if (p.state === 'connected') outputs.push(p);
    }
    return { inputs, outputs };
  }

  function pairOutput(inName, outputs) {
    const exact = outputs.find((o) => o.name === inName);
    if (exact) return exact;
    const base = String(inName).replace(/\s+\d+$/, '');
    const same = outputs.filter((o) => String(o.name).replace(/\s+\d+$/, '') === base);
    if (same.length === 1) return same[0];
    return outputs.length === 1 ? outputs[0] : null;
  }

  function candidateInputs(inputs, preferredName, onlyPreferred) {
    if (preferredName) {
      const needle = preferredName.toLowerCase();
      const mine = inputs.filter((p) => (p.name || '').toLowerCase().includes(needle));
      if (onlyPreferred) return mine;
      return mine.concat(inputs.filter((p) => !mine.includes(p) && PORT_RE.test(p.name || '')));
    }
    return inputs.filter((p) => PORT_RE.test(p.name || ''));
  }

  async function askHandshake(link, query, timeoutMs) {
    if (!link.send(query)) return false;
    const deadline = Date.now() + timeoutMs;
    while (true) {
      const left = deadline - Date.now();
      if (left <= 0) return null;
      const pkt = await link.read(left);
      if (!pkt) return null;
      const ident = parseIdentity(pkt);
      if (ident) return ident;
    }
  }

  async function handshake(link, tries = 3) {
    link.drain();
    for (let t = 0; t < tries; t++) {
      const ident = await askHandshake(link, HS_QUERY, DELAY.hs);
      if (ident === false) return null;
      if (!ident) continue;
      if (ident.loader || !/^[^_]+_\d{3}$/.test(ident.text)) {
        return ident;
      }
      const full = await askHandshake(link, HS_FULL, DELAY.hsFull);
      if (full && full.model === ident.model && full.text.startsWith(ident.text)) {
        return full;
      }
      return ident;
    }
    return null;
  }

  async function findDevice(midiAccess, wantFn = null, preferredName = '', onlyPreferred = true) {
    const { inputs, outputs } = listPorts(midiAccess);
    const cands = candidateInputs(inputs, preferredName, onlyPreferred);
    for (const inPort of cands) {
      const outPort = pairOutput(inPort.name || '', outputs);
      if (!outPort) continue;
      const link = new WebMidiLink(midiAccess, inPort, outPort);
      try {
        await link.open();
      } catch (_) {
        await link.close();
        continue;
      }
      const ident = await handshake(link, 2);
      if (ident && (!wantFn || wantFn(ident))) {
        return { link, id: ident, name: inPort.name || 'FM-1' };
      }
      await link.close();
    }
    return null;
  }

  async function waitForDevice(midiAccess, wantFn, timeoutMs, preferredName = '') {
    const deadline = Date.now() + timeoutMs;
    while (Date.now() < deadline) {
      const dev = await findDevice(midiAccess, wantFn, preferredName, false);
      if (dev) return dev;
      await sleep(DELAY.retry);
    }
    return null;
  }

  async function serve(link, image, finishAddr, idleMs, onProgress, opts = {}) {
    const { loader = false, fast = false, onChecked = null } = opts;
    let served = 0;
    let last = Date.now();
    while (true) {
      const pkt = await link.read(DELAY.poll);
      if (!pkt) {
        if (link.lost) return { served, finished: false, lost: true };
        if (Date.now() - last > idleMs) return { served, finished: false, lost: false };
        continue;
      }
      const req = parseRequest(pkt);
      if (!req) {
        if (loader && onChecked) {
          const f = parseFrame(pkt);
          if (f && f.cmd === CHECK_CMD && f.body.length === 4) {
            last = Date.now();
            const k = f.body[0] | (f.body[1] << 8);
            const n = f.body[2] | (f.body[3] << 8);
            onChecked(k, n);
          }
        }
        continue;
      }

      const { flags, addr, len } = req;
      last = Date.now();
      if (addr === FINISH_CHECK || addr === FINISH_WRITE) {
        link.send(response(addr, new TextEncoder().encode('success\0')));
        if (addr === finishAddr) return { served, finished: true, lost: false };
        continue;
      }

      let data;
      if (loader && addr >= TABLE && addr < TABLE_END) {
        const off = addr - TABLE;
        const k = Math.floor(len / 6);
        if (len === 0 || (len % 6) !== 0 || len > FAST_CHUNK || off + k * FAST_CHUNK > image.length) {
          throw new Error(`Device asked for sector table at 0x${off.toString(16)} (${len} B), outside package.`);
        }
        data = sectorTable(image, off, k);
      } else {
        const maxReq = loader ? FAST_CHUNK : MAXDATA;
        if (len > maxReq || addr + len > image.length) {
          throw new Error(`Device asked for 0x${addr.toString(16)}+${len}, outside package.`);
        }
        data = image.subarray(addr, addr + len);
      }

      if (!fast) {
        await sleep(DELAY.reply);
      }
      if (!link.send(response(addr, data, flags))) {
        return { served, finished: false, lost: true };
      }
      served += 1;
      onProgress(served, addr, len);
    }
  }

  async function fastHello(link) {
    link.drain();
    if (!link.send(FAST_HELLO)) return false;
    const deadline = Date.now() + DELAY.fastHello;
    while (true) {
      const left = deadline - Date.now();
      if (left <= 0) return false;
      const pkt = await link.read(left);
      if (!pkt) return false;
      const f = parseFrame(pkt);
      if (f && f.cmd === FAST_CMD && f.body.length === 3 && f.body[0] === 1) {
        const maxChunk = f.body[1] | (f.body[2] << 8);
        if (maxChunk >= FAST_CHUNK) return true;
      }
    }
  }

  async function requestMidiAccess() {
    if (typeof navigator === 'undefined' || !navigator.requestMIDIAccess) {
      throw new Error('WebMIDI is not supported in this browser. Use Chrome, Edge, or Opera.');
    }
    return navigator.requestMIDIAccess({ sysex: true });
  }

  async function detectDevice(midiAccess, preferredName = '') {
    const { inputs } = listPorts(midiAccess);
    const portNames = inputs.map((p) => p.name || '(unnamed MIDI port)');
    const dev = await findDevice(midiAccess, null, preferredName, Boolean(preferredName));
    if (!dev) {
      return { found: false, device: null, ports: portNames };
    }
    await dev.link.close();
    return {
      found: true,
      device: { id: dev.id, name: dev.name },
      ports: portNames,
    };
  }

  async function installFirmware(midiAccess, rawBytes, opts = {}) {
    const {
      portName = '',
      classic = false,
      force = false,
      onStep = () => {},
      onLog = () => {},
    } = opts;

    const pkg = await validatePackage(rawBytes, force);
    onLog(`Package ready: ${pkg.product} (${(pkg.size / 1024).toFixed(1)} KiB)`);

    const dev = await findDevice(midiAccess, null, portName, Boolean(portName));
    if (!dev) {
      throw new Error('FM-1 not found. Connect it directly over USB-C (not through a hub) and try again.');
    }

    if (modelOf(dev.id.text) !== pkg.model) {
      await dev.link.close();
      throw new Error(`Connected device is ${dev.id.text}, but package is for ${pkg.product}.`);
    }

    let ota = dev;
    if (!dev.id.loader) {
      onStep('start', dev.id.text);
      onLog(`Starting update on ${dev.id.text} (${dev.name})...`);
      dev.link.send(UPGRADE);
      await sleep(DELAY.start);
      const chkRes = await serve(
        dev.link,
        pkg.image,
        FINISH_CHECK,
        DELAY.idleCheck,
        (k) => onStep('check', k)
      );
      await dev.link.close();
      if (!chkRes.finished) {
        throw new Error(
          `FM-1 ${chkRes.lost ? 'disconnected' : 'stopped answering'} after ${chkRes.served} reads; nothing was written.`
        );
      }
      onStep('loader', null);
      onLog('Switching to update loader...');
      await sleep(DELAY.loader);
      ota = await waitForDevice(midiAccess, (id) => id.loader, DELAY.waitLoader, '');
      if (!ota) {
        throw new Error('Update loader did not reconnect. Replug the USB-C cable and flash again.');
      }
    } else {
      onLog(`Device already in update loader (${dev.id.text}); resuming write...`);
    }

    const useClassic = Boolean(classic) || !containsBytes(pkg.image, LOADER_MARK);
    const fast = !useClassic && await fastHello(ota.link);
    onStep('mode', fast ? 'fast' : 'classic');
    onLog(
      fast
        ? 'Fast install: writing only changed 4 KiB sectors...'
        : 'Classic install: writing full firmware image...'
    );

    const bar = { pct: 0, off: null, n: 0 };
    const showPct = (pct) => {
      if (pct > bar.pct) {
        bar.pct = pct;
        onStep('write', pct);
      }
    };

    ota.link.send(UPGRADE);
    await sleep(fast ? DELAY.startFast : DELAY.start);
    const wrRes = await serve(
      ota.link,
      pkg.image,
      FINISH_WRITE,
      DELAY.idleWrite,
      (_k, addr, len) => {
        if (addr >= TABLE && addr < TABLE_END) {
          bar.off = addr - TABLE;
          bar.n = Math.floor(len / 6);
        } else if (bar.off !== null) {
          if (bar.n > 0 && addr >= bar.off) {
            showPct(Math.min(99, Math.floor((Math.floor((addr - bar.off) / FAST_CHUNK) + 1) * 100 / bar.n)));
          }
        } else {
          showPct(Math.min(99, Math.floor(((addr + len) * 100) / pkg.image.length)));
        }
      },
      {
        loader: true,
        fast,
        onChecked: (k, n) => {
          if (n > 0) showPct(Math.min(99, Math.floor((k * 100) / n)));
        },
      }
    );
    await ota.link.close();

    if (!wrRes.finished) {
      throw new Error(
        `Loader ${wrRes.lost ? 'disconnected' : 'stopped answering'} after ${wrRes.served} requests. Replug USB and run flash again to finish.`
      );
    }

    onStep('write', 100);
    onStep('reboot', null);
    onLog('Write complete. Waiting for FM-1 to reboot...');
    await sleep(DELAY.reboot);

    const back = await waitForDevice(midiAccess, (id) => !id.loader, DELAY.waitReboot, '');
    if (!back) {
      throw new Error('FM-1 did not reconnect after reboot; power-cycle it and check the screen.');
    }
    await back.link.close();

    if (back.id.text !== pkg.product) {
      throw new Error(`Written, but FM-1 reports ${back.id.text} (expected ${pkg.product}).`);
    }

    onStep('done', back.id.text);
    onLog(`Done! FM-1 is now running ${back.id.text}.`);
    return back.id.text;
  }

  return {
    HS_QUERY,
    HS_FULL,
    UPGRADE,
    FAST_HELLO,
    FINISH_CHECK,
    FINISH_WRITE,
    MAXDATA,
    FAST_CMD,
    CHECK_CMD,
    FAST_CHUNK,
    TABLE,
    TABLE_END,
    BLOCKS,
    BLK,
    KEEP,
    STOCK_V15_SHA256,
    PORT_RE,
    pack7,
    unpack7,
    crc16,
    crc32,
    sectorTable,
    frame,
    parseFrame,
    response,
    parseRequest,
    parseIdentity,
    productOf,
    logicalImage,
    modelOf,
    sha256Hex,
    validatePackage,
    requestMidiAccess,
    listPorts,
    detectDevice,
    installFirmware,
  };
});
