import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import vm from 'node:vm';
import zlib from 'node:zlib';
import { fileURLToPath } from 'node:url';

import {
  FX_META,
  MIDI_BANK_NAMES,
  MIDI_TEMPLATES,
  PARAM_GROUP,
  PKT_MAGIC_0,
  PKT_MAGIC_1,
  PKT_TYPE,
  PKT_VERSION,
  P_MIDI,
  P_STRIP,
  SCOPE,
  crc16,
  createDefaultState,
  decodePacket,
  formatFxParam,
  packMidiLabel,
  packParamSet,
  packSimple,
  packWifiCreds,
  parseBusSnapshot,
  parseMetersPacket,
  parseMidiLabel,
  parseMidiSnapshot,
  parseParamSet,
  parseSysDiag,
  sysexDecode,
  sysexEncode,
  verifyPacketCrc,
} from '../bbs/src/protocol.js';
import { Fm1Transport, bleMidiDecodePacket, bleMidiEncodeSysex } from '../bbs/src/io.js';

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const ROOT = path.resolve(__dirname, '..');

// 1. Standard CCITT CRC-16 check ("123456789" -> 0x29B1)
const chk = new TextEncoder().encode('123456789');
assert.equal(crc16(chk), 0x29b1);

// 2. SysEx 7-bit round-trip (F0 7D 53 31 ... F7) and VizardFM prefix rejection
for (let n = 0; n <= 96; n++) {
  const raw = new Uint8Array(n);
  for (let i = 0; i < n; i++) raw[i] = (i * 37 + 0x80) & 0xff;
  const sx = sysexEncode(raw);
  assert.equal(sx[0], 0xf0);
  assert.equal(sx[1], 0x7d);
  assert.equal(sx[2], 0x53);
  assert.equal(sx[3], 0x31);
  assert.equal(sx[sx.length - 1], 0xf7);
  for (let j = 1; j < sx.length - 1; j++) assert.equal(sx[j] & 0x80, 0);
  const dec = sysexDecode(sx);
  assert.deepEqual(dec, raw);
}
assert.equal(sysexDecode(new Uint8Array([0xf0, 0x7d, 0x46, 0x31, 0x00, 0x01, 0xf7])), null);

// 3. BLE-MIDI packet framing round-trip (both single-packet and fragmented MTU=20)
{
  const big = new Uint8Array(64);
  for (let i = 0; i < big.length; i++) big[i] = i * 4;
  const sx = sysexEncode(big);
  for (const mtu of [180, 20]) {
    const chunks = bleMidiEncodeSysex(sx, mtu, 123);
    assert.ok(chunks.length >= 1);
    const rx = { inSysex: false, sysex: [], rs: 0, msg: [], need: 0 };
    const msgs = [];
    for (const c of chunks) msgs.push(...bleMidiDecodePacket(c, rx));
    assert.equal(msgs.length, 1);
    assert.deepEqual(sysexDecode(msgs[0]), big);
  }
}

// 4. PARAM_SET + simple packets + Wi-Fi provisioning
{
  const p = packParamSet(SCOPE.MASTER, PARAM_GROUP.STRIP, 0, P_STRIP.PAN, -32);
  assert.equal(p.length, 12);
  assert.ok(verifyPacketCrc(p));
  const parsed = parseParamSet(p);
  assert.deepEqual(parsed, { scope: -1, group: 0, slot: 0, param: 1, val: -32 });

  const sync = packSimple(PKT_TYPE.SYNC_REQ);
  assert.equal(sync.length, 6);
  assert.ok(verifyPacketCrc(sync));
  assert.equal(decodePacket(sync).type, PKT_TYPE.SYNC_REQ);

  const w = packWifiCreds('StudioNet', 'secret123');
  assert.ok(verifyPacketCrc(w));
  assert.equal(w[3], PKT_TYPE.WIFI_PROVISION);
  assert.equal(w[4], 9);
  assert.equal(w[5], 9);
}

// 5. METERS, CH/MASTER BUS_SNAPSHOT, and SYS_DIAG parsing
{
  const m = new Uint8Array(32);
  const dv = new DataView(m.buffer);
  m[0] = PKT_MAGIC_0; m[1] = PKT_MAGIC_1; m[2] = PKT_VERSION; m[3] = PKT_TYPE.METERS;
  dv.setUint16(4, 77, true);
  m[6] = 128; m[10] = 64; m[14] = 200; m[15] = 190;
  m[16] = 0b10110001; // ch0 active, clip, bpmRunning, dacEnabled
  m[17] = 0b01000010; // ch1 mute, ch2 solo
  m[18] = (1 << 2) | (2 << 5); // vocCh=0, selectedCh=1
  m[19] = 0x48; // focusedFx=8, kMode=0, vocHold=true
  dv.setUint16(20, 128, true);
  m[22] = 32; m[23] = 88;
  dv.setInt8(25, -42);
  m[26] = 60; m[27] = 64;
  dv.setUint16(30, crc16(m, 30), true);

  const pm = parseMetersPacket(m);
  assert.equal(pm.seq, 77);
  assert.equal(pm.chActive[0], true);
  assert.equal(pm.chMute[1], true);
  assert.equal(pm.chSolo[2], true);
  assert.equal(pm.vocCh, 0);
  assert.equal(pm.selectedCh, 1);
  assert.equal(pm.focusedFx, 8);
  assert.equal(pm.vocHold, true);
  assert.equal(pm.bpm, 128);
  assert.equal(pm.batteryPct, 88);
  assert.equal(pm.wifiRssi, -42);
  assert.deepEqual(pm.vocNotes, [60, 64, 0, 0]);

  const chSnap = new Uint8Array(96);
  const cdv = new DataView(chSnap.buffer);
  chSnap[0] = PKT_MAGIC_0; chSnap[1] = PKT_MAGIC_1; chSnap[2] = PKT_VERSION; chSnap[3] = PKT_TYPE.BUS_SNAPSHOT;
  chSnap[4] = 2;
  chSnap[5] = 0b11011001; // active, phaseInv, lowCut=1, inMode=3
  chSnap[6] = 200;
  cdv.setInt8(7, -15);
  cdv.setInt8(8, 6);
  cdv.setUint32(12, 48000, true);
  chSnap[25] = 1; // fxBypass
  chSnap[26 + 8 * 4] = 140; // ECHO SND=140
  cdv.setInt8(90, -3); chSnap[92] = 64; cdv.setInt8(91, 5); cdv.setInt8(93, 2);
  cdv.setUint16(94, crc16(chSnap, 94), true);
  const pcs = parseBusSnapshot(chSnap);
  assert.equal(pcs.busId, 2);
  assert.equal(pcs.active, true);
  assert.equal(pcs.fxBypass, true);
  assert.equal(pcs.phaseInv, true);
  assert.equal(pcs.lowCut, 1);
  assert.equal(pcs.inMode, 3);
  assert.equal(pcs.pan, -15);
  assert.equal(pcs.preDb, 6);
  assert.equal(pcs.srcRate, 48000);
  assert.equal(pcs.fx[8][0], 140);
  assert.deepEqual(pcs.eq, { low: -3, mid: 5, frq: 64, hi: 2 });

  const mstSnap = new Uint8Array(80);
  const mdv = new DataView(mstSnap.buffer);
  mstSnap[0] = PKT_MAGIC_0; mstSnap[1] = PKT_MAGIC_1; mstSnap[2] = PKT_VERSION; mstSnap[3] = PKT_TYPE.BUS_SNAPSHOT;
  mstSnap[4] = 0xff;
  mstSnap[5] = 0b00110010; // dacEnabled, midiClkOn, saveDirty
  mstSnap[6] = 210; mstSnap[7] = 200;
  mdv.setUint16(12, 132, true);
  mdv.setInt8(18, 4); mdv.setInt8(19, -2); mstSnap[20] = 192; mdv.setInt8(21, 6);
  mstSnap[22] = 1; mstSnap[23] = 200; mstSnap[24] = 90; mstSnap[25] = 80;
  mdv.setUint16(78, crc16(mstSnap, 78), true);
  const pms = parseBusSnapshot(mstSnap);
  assert.equal(pms.busId, -1);
  assert.equal(pms.dacEnabled, true);
  assert.equal(pms.saveDirty, true);
  assert.equal(pms.bpm, 132);
  assert.equal(pms.fx.length, 13);
  assert.deepEqual(pms.eq, { low: 4, mid: -2, frq: 192, hi: 6 });
  assert.deepEqual(pms.duck, { src: 1, dep: 200, thr: 90, rel: 80 });

  const diag = new Uint8Array(64);
  const ddv = new DataView(diag.buffer);
  diag[0] = PKT_MAGIC_0; diag[1] = PKT_MAGIC_1; diag[2] = PKT_VERSION; diag[3] = PKT_TYPE.SYS_DIAG;
  ddv.setUint32(4, 42, true);
  ddv.setUint32(12, 690, true);
  ddv.setUint32(16, 2000, true);
  diag[20] = 58;
  diag[24] = 100; diag[25] = 0; ddv.setUint16(26, 2, true);
  diag.set(new TextEncoder().encode('192.168.4.1'), 40);
  diag.set(new TextEncoder().encode('0.4.0'), 56);
  ddv.setUint16(62, crc16(diag, 62), true);
  const pd = parseSysDiag(diag);
  assert.equal(pd.isrMaxUs, 42);
  assert.equal(pd.alnkMaxUs, 690);
  assert.equal(pd.busLoadPct, 58);
  assert.equal(pd.channels[0].deliveryPct, 100);
  assert.equal(pd.channels[0].underruns, 2);
  assert.equal(pd.wifiIp, '192.168.4.1');
  assert.equal(pd.version, '0.4.0');
}

// 6. FX metadata, default Master scope & formatter parity with src/mix/s1_mixer.c
assert.equal(createDefaultState().selectedScope, SCOPE.MASTER);
assert.equal(FX_META.length, 16);
for (const fx of FX_META) {
  assert.ok(fx.shortName && fx.fullName, `Missing expanded name for ${fx.name}`);
  assert.equal(fx.paramLabels.length, 4);
  for (let i = 0; i < 4; i++) {
    assert.ok(fx.paramLabels[i].includes(`[${fx.params[i]}]`), `Missing param acronym [${fx.params[i]}] in ${fx.paramLabels[i]}`);
  }
}
assert.equal(formatFxParam(4, 1, 128), '1/16');  // GATE DIV
assert.equal(formatFxParam(5, 1, 64), '1/4');    // TREM DIV
assert.equal(formatFxParam(7, 1, 200), 'HI');    // KILL MOD
assert.equal(formatFxParam(8, 1, 128), '1/8');   // ECHO DIV
assert.equal(formatFxParam(9, 3, 255), '45ms');  // REVERB PRE
assert.equal(formatFxParam(11, 1, 0), '0.1H');   // PHASER RAT
assert.equal(formatFxParam(12, 2, 128), '1.0x'); // STUT PIT
assert.equal(formatFxParam(13, 1, 255), '100ms');// TUNE SPD
assert.equal(formatFxParam(14, 1, 128), 'TRI');  // CHOIR VOI
assert.equal(formatFxParam(15, 2, 255), '+12.0');// AFB SHF
assert.equal(formatFxParam(0, 0, 255), '100%');

// 6b. METERS packet dry chromatic tuner decoding (vocCh < 0 vs vocCh >= 0)
{
  const mkMeters = (bfl, b26, b27, b28, b29) => {
    const p = new Uint8Array(32);
    p[0] = PKT_MAGIC_0;
    p[1] = PKT_MAGIC_1;
    p[2] = PKT_VERSION;
    p[3] = PKT_TYPE.METERS;
    p[18] = bfl;
    p[26] = b26;
    p[27] = b27;
    p[28] = b28;
    p[29] = b29 & 0xff;
    const c = crc16(p.subarray(0, 30), 30);
    p[30] = c & 0xff;
    p[31] = (c >> 8) & 0xff;
    return p;
  };
  const m1 = parseMetersPacket(mkMeters(0x00, 1, 1, 69, -2));
  assert.ok(m1 && m1.tuner);
  assert.deepEqual(m1.tuner, { ch: 0, voiced: true, midi: 69, cents: -2 });
  const m2 = parseMetersPacket(mkMeters(0x04, 1, 1, 69, -2)); // vocCh = 0 suppresses tuner
  assert.ok(m2 && m2.tuner === null);
}

// 6c. Fm1Transport auto-reconnect, silence watchdog & mode-switch cancellation
{
  const origWs = globalThis.WebSocket;
  const origNavDesc = Object.getOwnPropertyDescriptor(globalThis, 'navigator');
  const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
  const sockets = [];
  class MockWs {
    static OPEN = 1;
    static CLOSED = 3;
    constructor(url) {
      this.url = url;
      this.readyState = 0;
      this.sent = [];
      this.closed = false;
      sockets.push(this);
    }
    send(b) { this.sent.push(b); }
    close() { this.closed = true; this.readyState = 3; }
  }
  const createMockBle = () => {
    let connectCalls = 0;
    const devListeners = {};
    const charObj = {
      addEventListener() {},
      async startNotifications() {},
    };
    const dev = {
      name: 'SUM-1 BLE',
      listeners: devListeners,
      addEventListener(ev, fn) { (devListeners[ev] ||= []).push(fn); },
      removeEventListener(ev, fn) {
        if (devListeners[ev]) devListeners[ev] = devListeners[ev].filter((x) => x !== fn);
      },
      gatt: {
        connected: false,
        async connect() {
          connectCalls++;
          this.connected = true;
          return {
            async getPrimaryService() {
              return { async getCharacteristic() { return charObj; } };
            },
          };
        },
        disconnect() { this.connected = false; },
      },
    };
    return {
      dev,
      getConnectCalls: () => connectCalls,
      fireDisconnect() {
        dev.gatt.connected = false;
        for (const fn of [...(devListeners.gattserverdisconnected || [])]) fn();
      },
    };
  };

  const bleMock = createMockBle();
  let t;
  try {
    globalThis.WebSocket = MockWs;
    Object.defineProperty(globalThis, 'navigator', {
      configurable: true,
      value: {
        bluetooth: {
          async requestDevice() { return bleMock.dev; },
        },
      },
    });

    const statuses = [];
    const connects = [];
    t = new Fm1Transport(null, (txt, mode) => statuses.push({ txt, mode }), (m, rec) => connects.push({ m, rec }));

    // A. WS drop auto-reconnects when preferredMode === 'WS'
    t.connectWebSocket('ws://192.168.4.1/ws');
    assert.equal(sockets.length, 1);
    sockets[0].readyState = 1;
    sockets[0].onopen();
    assert.equal(t.mode, 'WS');
    assert.equal(t.preferredMode, 'WS');
    assert.deepEqual(connects[0], { m: 'WS', rec: false });

    t.wsRetryMs = 20;
    sockets[0].onclose();
    assert.equal(t.mode, 'DISCONNECTED');
    assert.ok(statuses.some((s) => /reconnecting/i.test(s.txt)));
    await sleep(45);
    assert.equal(sockets.length, 2);
    sockets[1].readyState = 1;
    sockets[1].onopen();
    assert.deepEqual(connects[1], { m: 'WS', rec: true });

    // B. WS silence watchdog sends PING at >=3s and force-reconnects at >=5s
    const sentBefore = sockets[1].sent.length;
    t.lastRxMs = Date.now() - 3200;
    t.checkWsWatchdog();
    assert.equal(sockets[1].sent.length, sentBefore + 1);
    assert.equal(t.wsPingSent, true);
    t.lastRxMs = Date.now() - 5200;
    t.checkWsWatchdog();
    assert.equal(sockets[1].closed, true);
    assert.equal(t.mode, 'DISCONNECTED');
    assert.ok(t.wsRetryTimer !== null);

    // C. Switching to BLE cancels pending WS reconnect and prevents WS takeover
    const bleOk = await t.connectBleMidi();
    assert.equal(bleOk, true);
    assert.equal(t.preferredMode, 'BLE');
    assert.equal(t.mode, 'BLE');
    assert.equal(t.wsRetryTimer, null);
    const sockCountAfterBle = sockets.length;
    await sleep(600);
    assert.equal(sockets.length, sockCountAfterBle);

    // D. BLE unexpected drop auto-reconnects; manual disconnect stops retries
    t.bleRetryMs = 20;
    bleMock.fireDisconnect();
    assert.equal(t.mode, 'DISCONNECTED');
    assert.equal(t.preferredMode, 'BLE');
    assert.ok(t.bleRetryTimer !== null);
    await sleep(45);
    assert.equal(bleMock.getConnectCalls(), 2);
    assert.equal(t.mode, 'BLE');
    assert.deepEqual(connects[connects.length - 1], { m: 'BLE', rec: true });

    const callsBeforeManualOff = bleMock.getConnectCalls();
    const offRes = await t.connectBleMidi();
    assert.equal(offRes, false);
    assert.equal(t.preferredMode, null);
    assert.equal(t.mode, 'DISCONNECTED');
    assert.equal(t.bleRetryTimer, null);
    await sleep(45);
    assert.equal(bleMock.getConnectCalls(), callsBeforeManualOff);
  } finally {
    if (t) {
      t.stopWs();
      t.disconnectBleMidi(false);
      t.stopWebMidi();
    }
    globalThis.WebSocket = origWs;
    if (origNavDesc) Object.defineProperty(globalThis, 'navigator', origNavDesc);
    else delete globalThis.navigator;
  }
}

// 6b. USB-MIDI Controller protocol & templates
{
  const def = createDefaultState();
  assert.equal(def.midi.ports.length, 4);
  assert.equal(def.midi.ports[0].armed, true);
  assert.equal(MIDI_BANK_NAMES.length, 4);
  assert.ok(MIDI_TEMPLATES.length >= 4);
  for (const tpl of MIDI_TEMPLATES) {
    assert.equal(tpl.cc.length, 12);
    for (const item of tpl.cc) {
      assert.ok(item.cc >= 0 && item.cc <= 127);
      assert.ok(item.lbl.length >= 1 && item.lbl.length <= 4);
    }
  }

  const lp = packMidiLabel(2, 5, 'flt1x');
  assert.equal(lp.length, 12);
  assert.ok(verifyPacketCrc(lp));
  const decL = decodePacket(lp);
  assert.equal(decL.type, PKT_TYPE.MIDI_LABEL);
  assert.deepEqual(decL.data, { port: 2, ccIdx: 5, lbl: 'FLT1' });
  assert.deepEqual(parseMidiLabel(lp), { port: 2, ccIdx: 5, lbl: 'FLT1' });

  const ms = new Uint8Array(96);
  const dv = new DataView(ms.buffer);
  ms[0] = PKT_MAGIC_0; ms[1] = PKT_MAGIC_1; ms[2] = PKT_VERSION; ms[3] = PKT_TYPE.MIDI_SNAPSHOT;
  ms[4] = 1; // port 1
  ms[5] = 1 | 2 | 8 | 16 | 32; // conn + SCL + hold + lyr_all + armed; clk=0
  ms[6] = 1 | (2 << 4); // activePort=1, bank=2
  ms[7] = 9; ms[8] = 2; ms[9] = 115;
  dv.setInt8(10, -2);
  ms[11] = 44; ms[12] = 7;
  const enc = new TextEncoder();
  ms.set(enc.encode('PRO-800 '), 13);
  for (let i = 0; i < 12; i++) {
    ms[21 + i] = 10 + i;
    ms[33 + i] = 50 + i;
    ms.set(enc.encode(`L${String(i).padStart(2, '0')}`), 45 + i * 4);
  }
  dv.setUint16(94, crc16(ms, 94), true);
  const decS = decodePacket(ms);
  assert.equal(decS.type, PKT_TYPE.MIDI_SNAPSHOT);
  assert.equal(decS.data.port, 1);
  assert.equal(decS.data.connected, true);
  assert.equal(decS.data.keyMode, 1);
  assert.equal(decS.data.clkEn, false);
  assert.equal(decS.data.holdOn, true);
  assert.equal(decS.data.layerAll, true);
  assert.equal(decS.data.armed, true);
  assert.equal(decS.data.activePort, 1);
  assert.equal(decS.data.bank, 2);
  assert.equal(decS.data.ch, 9);
  assert.equal(decS.data.oct, -2);
  assert.equal(decS.data.pgm, 44);
  assert.equal(decS.data.multiCcIdx, 7);
  assert.equal(decS.data.name, 'PRO-800');
  assert.equal(decS.data.ccNum[11], 21);
  assert.equal(decS.data.ccVal[11], 61);
  assert.equal(decS.data.ccLbl[11], 'L11');

  const pm = packParamSet(1, PARAM_GROUP.MIDI, 5, P_MIDI.CC_VAL, 99);
  assert.deepEqual(parseParamSet(pm), { scope: 1, group: PARAM_GROUP.MIDI, slot: 5, param: P_MIDI.CC_VAL, val: 99 });
}

// 7. Packed BBS bundle validation
const bbsHtmlPath = path.join(ROOT, 'build', 'bbs.html');
const bbsGzPath = path.join(ROOT, 'build', 'bbs.html.gz');
const bbsHeaderPath = path.join(ROOT, 'src', 'net', 'bbs_assets.h');

assert.ok(fs.existsSync(bbsHtmlPath), 'build/bbs.html must exist');
assert.ok(fs.existsSync(bbsGzPath), 'build/bbs.html.gz must exist');
assert.ok(fs.existsSync(bbsHeaderPath), 'src/net/bbs_assets.h must exist');

const gzBytes = fs.readFileSync(bbsGzPath);
assert.ok(gzBytes.length <= 64 * 1024, `Gzipped BBS too large: ${gzBytes.length}`);
const rawHtml = zlib.gunzipSync(gzBytes).toString('utf-8');
assert.equal(rawHtml, fs.readFileSync(bbsHtmlPath, 'utf-8'));

// Extract inline <script> and verify JS syntax parses cleanly
const mScript = rawHtml.match(/<script>([\s\S]*?)<\/script>/);
assert.ok(mScript, 'Packed BBS must contain inline <script>');
new vm.Script(mScript[1]);

// Verify embedded SUM-1 User Guide, favicon, per-bus expanded layout, and absence of old global inspector or VizardFM leftovers
const mIcon = rawHtml.match(/<link\s+rel="icon"[^>]*>/);
assert.ok(mIcon, 'BBS favicon <link rel="icon"> missing');
assert.ok(!mIcon[0].includes('>S1<') && !mIcon[0].includes('%3ES1%3C'), 'Favicon must not contain S1 text');
assert.ok(mIcon[0].includes('%23ffb400') && mIcon[0].includes('%237800ff') && mIcon[0].includes('%237a02fc') && mIcon[0].includes('url(%23g)'), 'Favicon must preserve logo colors and gradient');
assert.ok(rawHtml.includes('SUM-1 User Guide'), 'User Guide modal missing');
assert.ok(rawHtml.includes('Anti-Feedback'), 'SUM-1 User Guide content missing');
assert.ok(rawHtml.includes('Low-Pass Filter'), 'Expanded FX names missing');
assert.ok(rawHtml.includes('Resonance [RES]'), 'Expanded FX param acronyms missing');
assert.ok(rawHtml.includes('btn-clear-solos'), 'Topbar Clear Solos button missing');
assert.ok(rawHtml.includes('btn-toggle-all'), 'Topbar Expand/Collapse All button missing');
assert.ok(rawHtml.includes('confirm-danger'), 'Inline reset confirmation guard missing');
assert.ok(rawHtml.includes('fx-bypassed'), 'FX bypass dimming missing');
assert.ok(rawHtml.includes('ch-rng-'), 'Channel vocal range select missing');
assert.ok(rawHtml.includes('ch-root-'), 'Channel root key select missing');
assert.ok(rawHtml.includes('collapsed-meter'), 'Collapsed mini-meter missing');
assert.ok(rawHtml.includes('btn-midi-deck') && rawHtml.includes('id="midi-deck"'), 'USB-MIDI Deck UI missing');
assert.ok(!rawHtml.includes('id="inspector"'), 'Global inspector panel should be removed');
for (const forbidden of ['mediabunny', 'viz-canvas', 'stage-pop', 'graphics-only', 'shader-open']) {
  assert.ok(!rawHtml.includes(forbidden), `Unexpected VizardFM artifact "${forbidden}" in packed BBS`);
}

console.log(`PASS: SUM-1 BBS & protocol tests (gzip=${(gzBytes.length / 1024).toFixed(1)} kB)`);
