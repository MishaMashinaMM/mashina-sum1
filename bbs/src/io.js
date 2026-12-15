// SUM-1 Pure Control & Telemetry Transport Layer
// Supports Wi-Fi / USB-NCM WebSocket, USB WebMIDI (7-bit SysEx), and BLE-MIDI.

import {
  PKT_TYPE,
  decodePacket, packMidiLabel, packParamSet, packSimple, packWifiCreds,
  sysexEncode, sysexDecode,
} from './protocol.js';

export const BLE_MIDI_SVC = '03b80e5a-ede8-4b33-a751-6ce34ec4c700';
export const BLE_MIDI_CHAR = '7772e5db-3868-4112-a1a9-f2669d106bf3';

export function bleMidiEncodeSysex(sx, maxChunk = 180, tsMs = 0) {
  if (!sx || sx.length < 2 || sx[0] !== 0xf0 || sx[sx.length - 1] !== 0xf7) return [];
  const ts = (tsMs | 0) & 0x1fff;
  const hdr = 0x80 | ((ts >> 7) & 0x3f);
  const lo = 0x80 | (ts & 0x7f);
  const cap = Math.max(8, maxChunk | 0);
  if (sx.length + 3 <= cap) {
    const out = new Uint8Array(sx.length + 3);
    out[0] = hdr;
    out[1] = lo;
    out.set(sx.subarray(0, sx.length - 1), 2);
    out[sx.length + 1] = lo;
    out[sx.length + 2] = 0xf7;
    return [out];
  }
  const chunks = [];
  let cur = [hdr, lo, 0xf0];
  for (let i = 1; i < sx.length - 1; i++) {
    if (cur.length >= cap) {
      chunks.push(new Uint8Array(cur));
      cur = [hdr];
    }
    cur.push(sx[i]);
  }
  if (cur.length + 2 <= cap) {
    cur.push(lo, 0xf7);
    chunks.push(new Uint8Array(cur));
  } else {
    chunks.push(new Uint8Array(cur));
    chunks.push(new Uint8Array([hdr, lo, 0xf7]));
  }
  return chunks;
}

export function bleMidiDecodePacket(data, rx) {
  const out = [];
  if (!data || data.length < 2 || (data[0] & 0xc0) !== 0x80) return out;
  let afterTs = false;
  for (let i = 1; i < data.length; i++) {
    const b = data[i];
    if (b >= 0x80) {
      if (!afterTs) { afterTs = true; continue; }
      afterTs = false;
      if (b >= 0xf8) {
        out.push(new Uint8Array([b]));
      } else if (b === 0xf0) {
        rx.inSysex = true; rx.sysex = [0xf0]; rx.rs = 0; rx.need = 0;
      } else if (b === 0xf7) {
        if (rx.inSysex) {
          rx.sysex.push(0xf7);
          out.push(new Uint8Array(rx.sysex));
          rx.inSysex = false; rx.sysex = [];
        }
      } else {
        rx.inSysex = false; rx.sysex = [];
        const need = b < 0xf0 ? ((b & 0xe0) === 0xc0 ? 1 : 2) : (b === 0xf2 ? 2 : (b === 0xf1 || b === 0xf3 ? 1 : 0));
        rx.rs = b < 0xf0 ? b : 0;
        if (need === 0) { out.push(new Uint8Array([b])); rx.need = 0; }
        else { rx.msg = [b]; rx.need = need; }
      }
    } else {
      afterTs = false;
      if (rx.inSysex) {
        if (rx.sysex.length < 512) rx.sysex.push(b);
      } else {
        if (rx.need === 0 && rx.rs) {
          rx.msg = [rx.rs];
          rx.need = (rx.rs & 0xe0) === 0xc0 ? 1 : 2;
        }
        if (rx.need > 0) {
          rx.msg.push(b);
          if (rx.msg.length === rx.need + 1) {
            out.push(new Uint8Array(rx.msg));
            rx.msg = []; rx.need = 0;
          }
        }
      }
    }
  }
  return out;
}

export class Fm1Transport {
  constructor(onPacket, onStatus, onConnect = null) {
    this.onPacket = onPacket;
    this.onStatus = onStatus;
    this.onConnect = onConnect;
    this.ws = null;
    this.wsUrl = null;
    this.wsWasOpen = false;
    this.wsRetryTimer = null;
    this.wsRetryMs = 1000;
    this.wsWatchdogTimer = null;
    this.wsPingSent = false;
    this.lastRxMs = 0;
    this.midiAccess = null;
    this.midiOut = null;
    this.midiIn = null;
    this.midiIns = [];
    this.midiRebindTimer = null;
    this.sysexEnabled = false;
    this.bleDevice = null;
    this.bleChar = null;
    this.bleChunkMax = 180;
    this.bleTxBusy = false;
    this.bleUrgentQ = [];
    this.bleRetryTimer = null;
    this.bleRetryMs = 1500;
    this.bleWasOpen = false;
    this.bleConnecting = false;
    this.bleBoundDevice = null;
    this.bleDisconnectHandler = null;
    this.bleRxState = { inSysex: false, sysex: [], rs: 0, msg: [], need: 0 };
    this.rxCount = 0;
    this.txCount = 0;
    this.mode = 'DISCONNECTED';
    this.preferredMode = null;
  }

  emitStatus(text) {
    if (this.onStatus) this.onStatus(text, this.mode);
  }

  stopWsWatchdog() {
    clearInterval(this.wsWatchdogTimer);
    this.wsWatchdogTimer = null;
    this.wsPingSent = false;
  }

  stopWs() {
    clearTimeout(this.wsRetryTimer);
    this.wsRetryTimer = null;
    this.stopWsWatchdog();
    const ws = this.ws;
    this.ws = null;
    if (ws) {
      ws.onopen = null;
      ws.onclose = null;
      ws.onerror = null;
      ws.onmessage = null;
      try { ws.close(); } catch {}
    }
  }

  stopWebMidi() {
    clearTimeout(this.midiRebindTimer);
    this.midiRebindTimer = null;
    for (const prev of this.midiIns) prev.onmidimessage = null;
    this.midiOut = null;
    this.midiIn = null;
    this.midiIns = [];
  }

  stopOtherTransports(nextMode) {
    if (nextMode !== 'WS') this.stopWs();
    if (nextMode !== 'BLE') this.disconnectBleMidi(false);
    if (nextMode !== 'WEBMIDI') this.stopWebMidi();
    if (this.mode !== nextMode && this.mode !== 'DISCONNECTED') {
      this.mode = 'DISCONNECTED';
    }
  }

  scheduleWsReconnect(overrideMs = null) {
    if (this.preferredMode !== 'WS') return;
    clearTimeout(this.wsRetryTimer);
    const delay = overrideMs != null ? overrideMs : this.wsRetryMs;
    if (overrideMs == null) {
      this.wsRetryMs = Math.min(5000, this.wsRetryMs * 2);
    }
    this.wsRetryTimer = setTimeout(() => {
      this.wsRetryTimer = null;
      if (this.preferredMode === 'WS') this.connectWebSocket(this.wsUrl, true);
    }, delay);
  }

  checkWsWatchdog() {
    if (this.mode !== 'WS' || this.preferredMode !== 'WS' || !this.ws) {
      this.stopWsWatchdog();
      return;
    }
    const idle = Date.now() - this.lastRxMs;
    if (idle >= 5000) {
      this.stopWs();
      this.mode = 'DISCONNECTED';
      this.emitStatus('WS Stalled — reconnecting...');
      this.wsRetryMs = 1000;
      this.scheduleWsReconnect(500);
    } else if (idle >= 3000 && !this.wsPingSent) {
      this.wsPingSent = true;
      this.sendPing();
    }
  }

  startWsWatchdog() {
    this.stopWsWatchdog();
    this.wsWatchdogTimer = setInterval(() => this.checkWsWatchdog(), 1000);
  }

  connectWebSocket(url, isAuto = false) {
    if (isAuto && this.preferredMode !== 'WS') return;
    if (!isAuto) {
      this.preferredMode = 'WS';
      this.wsRetryMs = 1000;
      this.stopOtherTransports('WS');
    }
    this.stopWs();
    try {
      const proto = (typeof location !== 'undefined' && location.protocol === 'https:') ? 'wss' : 'ws';
      const host = (typeof location !== 'undefined' && location.host) ? location.host : '192.168.4.1';
      const wsUrl = url || this.wsUrl || `${proto}://${host}/ws`;
      this.wsUrl = wsUrl;
      if (!isAuto && this.mode === 'DISCONNECTED') {
        this.emitStatus('Connecting Wi-Fi WS...');
      }
      const ws = new WebSocket(wsUrl);
      ws.binaryType = 'arraybuffer';
      this.ws = ws;
      ws.onopen = () => {
        if (this.ws !== ws) return;
        if (this.preferredMode !== 'WS') {
          this.stopWs();
          return;
        }
        const reconnected = this.wsWasOpen;
        this.wsWasOpen = true;
        this.wsRetryMs = 1000;
        this.wsPingSent = false;
        this.lastRxMs = Date.now();
        this.mode = 'WS';
        this.emitStatus('Wi-Fi WS Connected');
        this.sendSyncReq();
        this.startWsWatchdog();
        if (this.onConnect) this.onConnect('WS', reconnected);
      };
      ws.onclose = () => {
        if (this.ws !== ws) return;
        this.stopWsWatchdog();
        this.ws = null;
        if (this.mode === 'WS') this.mode = 'DISCONNECTED';
        if (this.preferredMode === 'WS') {
          this.emitStatus('WS Disconnected — reconnecting...');
          this.scheduleWsReconnect();
        }
      };
      ws.onerror = () => {};
      ws.onmessage = (ev) => {
        if (this.ws !== ws) return;
        this.lastRxMs = Date.now();
        this.wsPingSent = false;
        if (ev.data instanceof ArrayBuffer) {
          const u8 = new Uint8Array(ev.data);
          this.rxCount++;
          const pkt = decodePacket(u8);
          if (pkt && this.onPacket) this.onPacket(pkt);
        }
      };
    } catch {
      if (this.preferredMode === 'WS') this.scheduleWsReconnect();
    }
  }

  listMidiPorts() {
    if (!this.midiAccess) return { inputs: [], outputs: [] };
    const mapPort = (p) => ({ id: p.id, name: p.name || p.id, state: p.state || '' });
    return {
      inputs: Array.from(this.midiAccess.inputs.values()).map(mapPort),
      outputs: Array.from(this.midiAccess.outputs.values()).map(mapPort),
    };
  }

  async bindMidiPorts(outputs, inputs) {
    if (this.preferredMode !== 'WEBMIDI') return false;
    for (const prev of this.midiIns) prev.onmidimessage = null;
    this.midiOut = outputs[0] || null;
    this.midiIns = inputs;
    this.midiIn = this.midiIns[0] || null;

    if (this.midiOut && typeof this.midiOut.open === 'function') {
      try { await this.midiOut.open(); } catch {}
    }
    for (const inp of this.midiIns) {
      if (typeof inp.open === 'function') {
        try { await inp.open(); } catch {}
      }
      inp.onmidimessage = (ev) => this.handleMidiIn(ev.data);
    }

    if (this.midiOut || this.midiIns.length) {
      const wasConnected = this.mode === 'WEBMIDI';
      this.mode = 'WEBMIDI';
      const outName = this.midiOut ? this.midiOut.name : 'none';
      const sxTag = this.sysexEnabled ? '' : ' [no-sysex]';
      this.emitStatus(`USB MIDI: ${outName}${sxTag}`);
      this.sendSyncReq();
      if (this.onConnect) this.onConnect('WEBMIDI', wasConnected);
      return true;
    }
    this.emitStatus('No SUM-1 USB MIDI device');
    return false;
  }

  async selectMidiPorts(outId, inId) {
    if (!this.midiAccess) return this.connectWebMidi();
    this.preferredMode = 'WEBMIDI';
    this.stopOtherTransports('WEBMIDI');
    const allOut = Array.from(this.midiAccess.outputs.values());
    const allIn = Array.from(this.midiAccess.inputs.values());
    const selOut = outId === '__none__' ? [] : allOut.filter((p) => p.id === outId);
    const selIn = inId === '__all__' ? allIn : (inId === '__none__' ? [] : allIn.filter((p) => p.id === inId));
    return this.bindMidiPorts(selOut, selIn);
  }

  async connectWebMidi() {
    if (!navigator.requestMIDIAccess) {
      this.emitStatus('WebMIDI unsupported');
      return false;
    }
    try {
      this.midiAccess = await navigator.requestMIDIAccess({ sysex: true });
      this.sysexEnabled = true;
    } catch {
      try {
        this.midiAccess = await navigator.requestMIDIAccess({ sysex: false });
        this.sysexEnabled = false;
      } catch {
        const hint = (typeof window !== 'undefined' && !window.isSecureContext) ? ' (requires HTTPS/localhost)' : '';
        this.emitStatus(`WebMIDI blocked${hint}`);
        return false;
      }
    }

    this.preferredMode = 'WEBMIDI';
    this.stopOtherTransports('WEBMIDI');

    const isThrough = (name) => (name || '').toLowerCase().includes('midi through');
    const isSum1Port = (name) => {
      const n = (name || '').toLowerCase();
      return !isThrough(n) && (n.includes('sum-1') || n.includes('sum1') || n.includes('fm-1') || n.includes('fm1'));
    };

    const autoBind = () => {
      const outputs = Array.from(this.midiAccess.outputs.values()).filter((p) => p.state !== 'disconnected');
      const inputs = Array.from(this.midiAccess.inputs.values()).filter((p) => p.state !== 'disconnected');
      const nonThroughOut = outputs.filter((p) => !isThrough(p.name));
      const nonThroughIn = inputs.filter((p) => !isThrough(p.name));
      const matchedOut = nonThroughOut.find((p) => isSum1Port(p.name)) || nonThroughOut[0] || null;
      const matchedIns = nonThroughIn.filter((p) => isSum1Port(p.name));
      const chosenIns = matchedIns.length ? matchedIns : (nonThroughIn[0] ? [nonThroughIn[0]] : []);
      return this.bindMidiPorts(matchedOut ? [matchedOut] : [], chosenIns);
    };

    this.midiAccess.onstatechange = (ev) => {
      const p = ev.port;
      if (!p) return;
      if (p.state === 'disconnected') {
        if (this.midiOut && this.midiOut.id === p.id) this.midiOut = null;
        this.midiIns = this.midiIns.filter((x) => x.id !== p.id);
        this.midiIn = this.midiIns[0] || null;
        if (!this.midiOut && !this.midiIns.length && this.mode === 'WEBMIDI') {
          this.mode = 'DISCONNECTED';
          this.emitStatus(this.preferredMode === 'WEBMIDI' ? 'USB MIDI Disconnected — waiting...' : 'USB MIDI Disconnected');
        }
      } else if (p.state === 'connected' && this.preferredMode === 'WEBMIDI' && !isThrough(p.name)) {
        const missing = (p.type === 'output' && (!this.midiOut || this.midiOut.state === 'disconnected')) ||
                        (p.type === 'input' && !this.midiIns.some((x) => x.id === p.id));
        if (missing || this.mode === 'DISCONNECTED') {
          clearTimeout(this.midiRebindTimer);
          this.midiRebindTimer = setTimeout(() => { autoBind(); }, 200);
        }
      }
    };

    return autoBind();
  }

  disconnectBleMidi(emit = true) {
    clearTimeout(this.bleRetryTimer);
    this.bleRetryTimer = null;
    this.bleUrgentQ = [];
    this.bleTxBusy = false;
    this.bleConnecting = false;
    this.bleWasOpen = false;
    if (this.bleBoundDevice && this.bleDisconnectHandler) {
      try { this.bleBoundDevice.removeEventListener('gattserverdisconnected', this.bleDisconnectHandler); } catch {}
    }
    this.bleBoundDevice = null;
    this.bleDisconnectHandler = null;
    const dev = this.bleDevice;
    this.bleChar = null;
    this.bleDevice = null;
    if (dev?.gatt?.connected) {
      try { dev.gatt.disconnect(); } catch {}
    }
    if (emit && this.mode === 'BLE') {
      this.mode = 'DISCONNECTED';
      this.emitStatus('BLE-MIDI Disconnected');
    }
  }

  async attachBleDevice(device, reconnected) {
    const server = await device.gatt.connect();
    const service = await server.getPrimaryService(BLE_MIDI_SVC);
    const ch = await service.getCharacteristic(BLE_MIDI_CHAR);
    ch.addEventListener('characteristicvaluechanged', (ev) => {
      this.lastRxMs = Date.now();
      const v = ev.target?.value;
      if (!v) return;
      const u8 = new Uint8Array(v.buffer, v.byteOffset, v.byteLength);
      const msgs = bleMidiDecodePacket(u8, this.bleRxState);
      for (const m of msgs) this.handleMidiIn(m);
    });
    await ch.startNotifications();
    if (this.preferredMode !== 'BLE' || this.bleDevice !== device) {
      try { device.gatt.disconnect(); } catch {}
      return false;
    }
    this.bleChar = ch;
    this.mode = 'BLE';
    this.bleWasOpen = true;
    this.bleRetryMs = 1500;
    this.lastRxMs = Date.now();
    this.emitStatus(`BLE-MIDI: ${device.name || 'SUM-1'}`);
    this.sendSyncReq();
    if (this.onConnect) this.onConnect('BLE', reconnected);
    return true;
  }

  scheduleBleReconnect(overrideMs = null) {
    if (this.preferredMode !== 'BLE' || !this.bleDevice || this.bleChar || this.bleConnecting) return;
    clearTimeout(this.bleRetryTimer);
    const delay = overrideMs != null ? overrideMs : this.bleRetryMs;
    if (overrideMs == null) {
      this.bleRetryMs = Math.min(5000, Math.round(this.bleRetryMs * 1.8));
    }
    this.bleRetryTimer = setTimeout(async () => {
      this.bleRetryTimer = null;
      if (this.preferredMode !== 'BLE' || !this.bleDevice || this.bleChar || this.bleConnecting) return;
      this.bleConnecting = true;
      try {
        this.bleRxState = { inSysex: false, sysex: [], rs: 0, msg: [], need: 0 };
        await this.attachBleDevice(this.bleDevice, true);
      } catch {
        if (this.preferredMode === 'BLE' && this.bleDevice) {
          this.emitStatus('BLE-MIDI Reconnecting...');
          this.scheduleBleReconnect();
        }
      } finally {
        this.bleConnecting = false;
      }
    }, delay);
  }

  async connectBleMidi() {
    if ((this.mode === 'BLE' && this.bleChar) || (this.preferredMode === 'BLE' && this.bleDevice)) {
      this.preferredMode = null;
      this.disconnectBleMidi(true);
      if (this.mode === 'DISCONNECTED') this.emitStatus('BLE-MIDI Disconnected');
      return false;
    }
    if (typeof navigator === 'undefined' || !navigator.bluetooth) {
      const isLinux = typeof navigator !== 'undefined' && /linux/i.test(navigator.userAgent || '') && !/android/i.test(navigator.userAgent || '');
      const hint = (typeof window !== 'undefined' && !window.isSecureContext)
        ? ' (requires HTTPS/localhost)'
        : (isLinux ? ' (enable chrome://flags/#enable-web-bluetooth)' : ' (use Chrome/Edge)');
      this.emitStatus(`Web Bluetooth unavailable${hint}`);
      return false;
    }
    try {
      this.emitStatus('Scanning BLE-MIDI...');
      const device = await navigator.bluetooth.requestDevice({
        filters: [{ services: [BLE_MIDI_SVC] }],
      });
      this.preferredMode = 'BLE';
      this.bleRetryMs = 1500;
      this.stopOtherTransports('BLE');
      this.disconnectBleMidi(false);
      this.bleDevice = device;
      this.bleChunkMax = 180;
      this.bleRxState = { inSysex: false, sysex: [], rs: 0, msg: [], need: 0 };
      const onDisc = () => {
        if (this.bleDevice !== device) return;
        this.bleChar = null;
        this.bleUrgentQ = [];
        this.bleTxBusy = false;
        if (this.mode === 'BLE') this.mode = 'DISCONNECTED';
        if (this.preferredMode === 'BLE') {
          this.emitStatus('BLE-MIDI Disconnected — reconnecting...');
          this.scheduleBleReconnect();
        }
      };
      this.bleBoundDevice = device;
      this.bleDisconnectHandler = onDisc;
      device.addEventListener('gattserverdisconnected', onDisc);
      return await this.attachBleDevice(device, false);
    } catch (err) {
      if (err?.name !== 'NotFoundError') {
        this.emitStatus(`BLE failed: ${err?.message || err}`);
        if (this.preferredMode === 'BLE' && this.bleDevice) this.scheduleBleReconnect();
      } else if (this.mode === 'DISCONNECTED') {
        this.emitStatus('Offline');
      }
      return false;
    }
  }

  async flushBleTx() {
    if (this.bleTxBusy || !this.bleChar || this.mode !== 'BLE') return;
    this.bleTxBusy = true;
    try {
      while (this.bleChar && this.mode === 'BLE' && this.bleUrgentQ.length) {
        const sx = this.bleUrgentQ.shift();
        const ts = (typeof performance !== 'undefined' && performance.now) ? performance.now() : Date.now();
        let chunks = bleMidiEncodeSysex(sx, this.bleChunkMax, ts);
        for (let i = 0; i < chunks.length; i++) {
          if (!this.bleChar || this.mode !== 'BLE') break;
          try {
            if (this.bleChar.writeValueWithoutResponse) await this.bleChar.writeValueWithoutResponse(chunks[i]);
            else await this.bleChar.writeValue(chunks[i]);
          } catch (err) {
            if (this.bleChunkMax > 20 && chunks[i].length > 20) {
              this.bleChunkMax = 20;
              chunks = bleMidiEncodeSysex(sx, 20, ts);
              i = -1;
              continue;
            }
            throw err;
          }
        }
        this.txCount++;
      }
    } catch {
    } finally {
      this.bleTxBusy = false;
      if (this.bleUrgentQ.length && this.bleChar && this.mode === 'BLE') {
        setTimeout(() => this.flushBleTx(), 4);
      }
    }
  }

  handleMidiIn(data) {
    if (!data || !data.length) return;
    this.rxCount++;
    if (data[0] === 0xf0) {
      const raw = sysexDecode(data);
      if (raw) {
        const pkt = decodePacket(raw);
        if (pkt && this.onPacket) this.onPacket(pkt);
      }
    }
  }

  sendRaw(bytes) {
    if (this.mode === 'BLE' && this.bleChar) {
      const sx = sysexEncode(bytes);
      if (this.bleUrgentQ.length >= 24) this.bleUrgentQ.shift();
      this.bleUrgentQ.push(sx);
      this.flushBleTx();
      return true;
    }
    if (this.mode === 'WS' && this.ws && this.ws.readyState === WebSocket.OPEN) {
      this.ws.send(bytes);
      this.txCount++;
      return true;
    }
    if (this.mode === 'WEBMIDI' && this.midiOut && this.midiOut.state === 'connected' && this.sysexEnabled) {
      try {
        this.midiOut.send(sysexEncode(bytes));
        this.txCount++;
        return true;
      } catch {
        return false;
      }
    }
    return false;
  }

  pokeReconnect() {
    if (this.mode !== 'DISCONNECTED') return;
    if (this.preferredMode === 'WS') {
      this.wsRetryMs = 1000;
      clearTimeout(this.wsRetryTimer);
      this.wsRetryTimer = null;
      this.connectWebSocket(this.wsUrl, true);
    } else if (this.preferredMode === 'BLE' && this.bleDevice && !this.bleConnecting) {
      this.bleRetryMs = 1500;
      this.scheduleBleReconnect(200);
    }
  }

  sendParam(scope, group, slot, param, val) {
    return this.sendRaw(packParamSet(scope, group, slot, param, val));
  }

  sendMidiLabel(port, ccIdx, lbl) {
    return this.sendRaw(packMidiLabel(port, ccIdx, lbl));
  }

  sendSyncReq() {
    return this.sendRaw(packSimple(PKT_TYPE.SYNC_REQ));
  }

  sendPing() {
    return this.sendRaw(packSimple(PKT_TYPE.PING));
  }

  sendWifiCreds(ssid, pass) {
    if (!ssid) return false;
    return this.sendRaw(packWifiCreds(ssid, pass));
  }
}
