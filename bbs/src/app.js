import {
  FX_META, IN_MODES, LOW_CUTS,
  MIDI_BANK_NAMES, MIDI_DEF_CC_LBL, MIDI_DEF_CC_NUM, MIDI_DEF_CC_VAL, MIDI_TEMPLATES,
  PARAM_GROUP, PKT_TYPE, P_ACT, P_DUCK, P_EQ, P_GLO, P_IN, P_MIDI, P_STRIP, P_VOC, SCOPE,
  VOC_CARRIERS, VOC_CHORDS, VOC_ROOTS, VOC_SCALES, WHITE_KEY_LABELS,
  createDefaultState, formatDuckRel, formatEqFrq, formatFxParam, formatPan,
} from './protocol.js';
import { Fm1Transport } from './io.js';

const $ = (id) => document.getElementById(id);
const state = createDefaultState();

// Per-bus FX visibility & collapse state (indices 0..3 = CH1..CH4, 4 = MASTER)
const busShowAllFx = [false, false, false, false, false];
const busOpenFx = [new Set(), new Set(), new Set(), new Set(), new Set()];
const busManualCollapse = [null, null, null, null, null];
const prevChActive = [false, false, false, false];

let draggingKey = null;
const dragThrottleTimers = {};
let toastTimer = null;
let lastDiagReqMs = 0;

// Smooth UI display peaks (0..255) + peak hold
const dispPeaks = {
  chL: [0, 0, 0, 0],
  chR: [0, 0, 0, 0],
  chHoldL: [0, 0, 0, 0],
  chHoldR: [0, 0, 0, 0],
  mstL: 0,
  mstR: 0,
  mstHoldL: 0,
  mstHoldR: 0,
};
const holdTimers = { chL: [0, 0, 0, 0], chR: [0, 0, 0, 0], mstL: 0, mstR: 0 };
const clipUntil = { ch: [0, 0, 0, 0] };
const lastNonZeroAmt = Array.from({ length: 5 }, () => new Uint8Array(16).fill(128));
let heldWhiteKeyMask = 0;
let vocKeysDom = [];
let meterDom = null;
let midiDeckOpen = false;
const heldMidiNotes = new Map(); // domKeyIdx -> midiNote

const VOC_SCALE_IVS = [
  [0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11], // CHR
  [0, 2, 4, 5, 7, 9, 11],                 // MAJ
  [0, 2, 3, 5, 7, 8, 10],                 // MIN
  [0, 2, 3, 5, 7, 9, 10],                 // DOR
  [0, 2, 4, 5, 7, 9, 10],                 // MIX
  [0, 2, 4, 7, 9],                        // PMJ
  [0, 3, 5, 7, 10],                       // PMN
  [0, 3, 5, 6, 7, 10],                    // BLU
];
const VOC_QWERTY = { a: 0, s: 1, d: 2, f: 3, g: 4, h: 5, j: 6, k: 7, l: 8, ';': 9, q: 10, w: 11, e: 12, r: 13, t: 14, y: 15 };

function vocDegToMidi(root, scale, octave, deg) {
  const iv = VOC_SCALE_IVS[scale] || VOC_SCALE_IVS[1];
  const octs = Math.floor(deg / iv.length);
  const step = deg % iv.length;
  const oct = Math.max(-1, Math.min(1, octave | 0));
  let midi = 48 + (root % 12) + oct * 12 + octs * 12 + iv[step];
  while (midi < 24) midi += 12;
  while (midi > 96) midi -= 12;
  return midi;
}

function showToast(msg) {
  const el = $('toast');
  if (!el) return;
  el.textContent = msg;
  el.classList.add('show');
  clearTimeout(toastTimer);
  toastTimer = setTimeout(() => el.classList.remove('show'), 1800);
}

const transport = new Fm1Transport(handleIncomingPacket, handleTransportStatus, handleConnect);

function busIdx(scope) {
  return scope < 0 ? 4 : scope;
}

function busPrefix(scope) {
  return scope < 0 ? 'm' : String(scope);
}

function getBusFxArray(scope) {
  return scope < 0 ? state.master.fx : state.ch[scope].fx;
}

function isBusCollapsed(scope) {
  const bi = busIdx(scope);
  if (busManualCollapse[bi] !== null) return busManualCollapse[bi];
  if (scope >= 0 && transport.mode !== 'DISCONNECTED' && !state.ch[scope].active) return true;
  return false;
}

function syncBusCollapseDom(scope) {
  const row = $(scope < 0 ? 'strip-master' : `strip-ch-${scope}`);
  if (!row) return;
  const collapsed = isBusCollapsed(scope);
  row.classList.toggle('collapsed', collapsed);
  const sum = $(`bus-sum-${busPrefix(scope)}`);
  if (sum) {
    if (scope < 0) {
      const cnt = state.master.fx.filter((p) => p[0] > 0).length;
      sum.textContent = `${state.master.mute ? 'MUTED · ' : ''}${cnt} FX active`;
    } else {
      const c = state.ch[scope];
      const cnt = c.fx.filter((p) => p[0] > 0).length;
      const flags = [];
      if (c.mute) flags.push('MUTE');
      if (c.solo) flags.push('SOLO');
      if (state.vocCh === scope) flags.push('VOC');
      if (cnt > 0) flags.push(`${cnt} FX`);
      sum.textContent = flags.length ? flags.join(' · ') : (c.active ? 'Ready' : 'No USB audio device');
    }
  }
  syncToggleAllButton();
}

function syncToggleAllButton() {
  const btn = $('btn-toggle-all');
  if (!btn) return;
  const anyOpen = !isBusCollapsed(SCOPE.MASTER) || [0, 1, 2, 3].some((i) => !isBusCollapsed(i));
  btn.textContent = anyOpen ? 'Collapse All' : 'Expand All';
}

function syncAllBusCollapse() {
  for (let i = 0; i < 4; i++) syncBusCollapseDom(i);
  syncBusCollapseDom(SCOPE.MASTER);
  syncToggleAllButton();
}

function handleTransportStatus(text, mode) {
  const pill = $('conn-status');
  if (pill) {
    pill.textContent = text;
    if (mode !== 'DISCONNECTED') pill.className = 'pill ok';
    else pill.className = /reconnect|waiting|connecting/i.test(text) ? 'pill warn' : 'pill';
  }
  const bleBtn = $('btn-connect-ble');
  if (bleBtn) bleBtn.classList.toggle('active', mode === 'BLE');
  const wsBtn = $('btn-connect-ws');
  if (wsBtn) wsBtn.classList.toggle('active', mode === 'WS');
  const midiBtn = $('btn-connect-midi');
  if (midiBtn) midiBtn.classList.toggle('active', mode === 'WEBMIDI');
  syncAllBusCollapse();
}

function handleConnect(mode, reconnected) {
  showToast(`${mode} ${reconnected ? 'reconnected' : 'connected'} — syncing`);
  if (mode === 'WEBMIDI') populateMidiPortSelectors();
  syncAllBusCollapse();
}

function sendParamThrottled(key, scope, group, slot, param, val, immediate = false) {
  if (immediate) {
    if (dragThrottleTimers[key]) {
      clearTimeout(dragThrottleTimers[key]);
      delete dragThrottleTimers[key];
    }
    transport.sendParam(scope, group, slot, param, val);
    return;
  }
  if (!dragThrottleTimers[key]) {
    transport.sendParam(scope, group, slot, param, val);
    dragThrottleTimers[key] = setTimeout(() => {
      delete dragThrottleTimers[key];
    }, 33);
  }
}

function markDirtyLocal() {
  state.saveDirty = true;
  renderHeaderState();
}

function applyRemoteParam(d) {
  const sc = d.scope;
  const g = d.group;
  const p = d.param;
  const v = d.val;

  if (g === PARAM_GROUP.STRIP) {
    if (sc >= 0 && sc < 4) {
      const ch = state.ch[sc];
      if (p === P_STRIP.LEVEL && draggingKey !== `lvl-${sc}`) ch.level = Math.max(0, Math.min(255, v));
      else if (p === P_STRIP.PAN && draggingKey !== `pan-${sc}`) ch.pan = Math.max(-64, Math.min(64, v));
      else if (p === P_STRIP.MUTE) ch.mute = Boolean(v);
      else if (p === P_STRIP.SOLO) ch.solo = Boolean(v);
      else if (p === P_STRIP.FX_BYP) ch.fxBypass = Boolean(v);
      syncChannelStripDom(sc);
      syncBusCollapseDom(sc);
    } else if (sc === SCOPE.MASTER) {
      const m = state.master;
      if (p === P_STRIP.LEVEL && draggingKey !== 'mst-vol') m.vol = Math.max(0, Math.min(255, v));
      else if (p === P_STRIP.PAN && draggingKey !== 'mst-pan') m.pan = Math.max(-64, Math.min(64, v));
      else if (p === P_STRIP.MUTE) m.mute = Boolean(v);
      else if (p === P_STRIP.MST_TRIM && draggingKey !== 'mst-trim') m.trim = Math.max(0, Math.min(255, v));
      else if (p === P_STRIP.MST_LIM && draggingKey !== 'mst-lim') m.lim = Math.max(0, Math.min(255, v));
      else if (p === P_STRIP.MST_MONO) m.mono = Boolean(v);
      else if (p === P_STRIP.MST_DAC) m.dacEnabled = Boolean(v);
      else if (p === P_STRIP.MST_ROOT) m.songRoot = Math.max(0, Math.min(11, v));
      else if (p === P_STRIP.MST_SCALE) m.songScale = Math.max(0, Math.min(7, v));
      else if (p === P_STRIP.MST_BPM) m.bpm = Math.max(40, Math.min(240, v));
      else if (p === P_STRIP.FX_BYP) m.fxBypass = Boolean(v);
      else if (p === P_STRIP.MST_FADE) m.fadeOut = Boolean(v);
      syncMasterStripDom();
      renderHeaderState();
      syncBusCollapseDom(SCOPE.MASTER);
      if (p === P_STRIP.MST_ROOT || p === P_STRIP.MST_SCALE) {
        for (let k = 0; k < 4; k++) syncEffectiveKeyPills(k);
      }
    }
  } else if (g === PARAM_GROUP.IN && sc >= 0 && sc < 4) {
    const ch = state.ch[sc];
    if (p === P_IN.PRE_DB && draggingKey !== `pre-${sc}`) ch.preDb = Math.max(-12, Math.min(18, v));
    else if (p === P_IN.MODE) ch.inMode = Math.max(0, Math.min(3, v));
    else if (p === P_IN.PHASE) ch.phaseInv = Boolean(v);
    else if (p === P_IN.LOWCUT) ch.lowCut = Math.max(0, Math.min(3, v));
    syncChannelStripDom(sc);
  } else if (g === PARAM_GROUP.FX) {
    const maxFx = sc < 0 ? 13 : 16;
    if (d.slot < maxFx && p < 4) {
      const key = `fx-${sc}-${d.slot}-${p}`;
      if (draggingKey !== key) {
        const arr = getBusFxArray(sc);
        arr[d.slot][p] = Math.max(0, Math.min(255, v));
        if (p === 0 && v > 0) lastNonZeroAmt[busIdx(sc)][d.slot] = v;
        syncFxPillsDom(sc);
        renderBusFxCards(sc);
        syncBusCollapseDom(sc);
      }
    }
  } else if (g === PARAM_GROUP.VOC && sc >= 0 && sc < 4) {
    const voc = state.ch[sc].voc;
    if (p === P_VOC.ENABLE) state.vocCh = v ? sc : (state.vocCh === sc ? -1 : state.vocCh);
    else if (p === P_VOC.MIX && draggingKey !== `voc-mix-${sc}`) voc.mix = v;
    else if (p === P_VOC.CARRIER) voc.carrier = v;
    else if (p === P_VOC.ROOT) voc.root = v;
    else if (p === P_VOC.SCALE) voc.scale = v;
    else if (p === P_VOC.CHORD) voc.chord = v;
    else if (p === P_VOC.OCTAVE) voc.octave = v;
    else if (p === P_VOC.FORMANT) voc.formant = v;
    else if (p === P_VOC.RELEASE && draggingKey !== `voc-rel-${sc}`) voc.release = v;
    else if (p === P_VOC.KEY_OVR) voc.keyOvr = Boolean(v);
    else if (p === P_VOC.HOLD) state.vocHold = Boolean(v);
    for (let k = 0; k < 4; k++) {
      syncChannelStripDom(k);
      renderChannelVocoder(k);
    }
    syncEffectiveKeyPills(sc);
    syncBusCollapseDom(sc);
  } else if (g === PARAM_GROUP.EQ) {
    const eq = sc === SCOPE.MASTER ? state.master.eq : (sc >= 0 && sc < 4 ? state.ch[sc].eq : null);
    if (eq) {
      if (p === P_EQ.LOW && draggingKey !== `eq-lo-${sc}`) eq.low = Math.max(-12, Math.min(12, v));
      else if (p === P_EQ.MID && draggingKey !== `eq-md-${sc}`) eq.mid = Math.max(-12, Math.min(12, v));
      else if (p === P_EQ.FRQ && draggingKey !== `eq-fq-${sc}`) eq.frq = Math.max(0, Math.min(255, v));
      else if (p === P_EQ.HI && draggingKey !== `eq-hi-${sc}`) eq.hi = Math.max(-12, Math.min(12, v));
      if (sc === SCOPE.MASTER) syncMasterStripDom();
      else syncChannelStripDom(sc);
    }
  } else if (g === PARAM_GROUP.DUCK && sc === SCOPE.MASTER) {
    const dk = state.master.duck;
    if (p === P_DUCK.SRC) dk.src = Math.max(0, Math.min(4, v));
    else if (p === P_DUCK.DEP && draggingKey !== 'dk-dep') dk.dep = Math.max(0, Math.min(255, v));
    else if (p === P_DUCK.THR && draggingKey !== 'dk-thr') dk.thr = Math.max(0, Math.min(255, v));
    else if (p === P_DUCK.REL && draggingKey !== 'dk-rel') dk.rel = Math.max(0, Math.min(255, v));
    syncMasterStripDom();
  } else if (g === PARAM_GROUP.MIDI) {
    const mm = state.midi;
    if (p === P_MIDI.LAYER_ALL) {
      mm.layerAll = Boolean(v);
      mm.ports.forEach((pt, idx) => { pt.armed = mm.layerAll ? pt.connected : (idx === mm.activePort); });
    } else if (p === P_MIDI.ACTIVE_PORT) {
      mm.activePort = Math.max(0, Math.min(3, v));
      mm.layerAll = false;
      mm.ports.forEach((pt, idx) => { pt.armed = (idx === mm.activePort); });
    } else if (p === P_MIDI.BANK) {
      mm.bank = Math.max(0, Math.min(3, v));
    } else if (sc >= 0 && sc < 4) {
      const mp = mm.ports[sc];
      if (p === P_MIDI.CH) mp.ch = Math.max(0, Math.min(15, v));
      else if (p === P_MIDI.CABLE) mp.cable = Math.max(0, Math.min(15, v));
      else if (p === P_MIDI.VEL) mp.vel = Math.max(1, Math.min(127, v));
      else if (p === P_MIDI.OCT) mp.oct = Math.max(-3, Math.min(3, v));
      else if (p === P_MIDI.KEY_MODE) mp.keyMode = v ? 1 : 0;
      else if (p === P_MIDI.CLK_EN) mp.clkEn = Boolean(v);
      else if (p === P_MIDI.PGM) mp.pgm = Math.max(0, Math.min(127, v));
      else if (p === P_MIDI.HOLD) mp.holdOn = Boolean(v);
      else if (p === P_MIDI.LAYER_BIT) mp.armed = Boolean(v);
      else if (p === P_MIDI.MULTI_IDX) mp.multiCcIdx = Math.max(0, Math.min(11, v));
      else if (p === P_MIDI.CC_NUM && d.slot < 12) mp.ccNum[d.slot] = Math.max(0, Math.min(127, v));
      else if (p === P_MIDI.CC_VAL && d.slot < 12) {
        if (draggingKey === `midi-cc-${sc}-${d.slot}`) return;
        mp.ccVal[d.slot] = Math.max(0, Math.min(127, v));
      } else if (p === P_MIDI.RESET) {
        Object.assign(mp, {
          holdOn: false, ch: 0, cable: 0, vel: 100, oct: 0, keyMode: 0, clkEn: true, pgm: 255, multiCcIdx: 0,
          ccNum: [...MIDI_DEF_CC_NUM], ccVal: [...MIDI_DEF_CC_VAL], ccLbl: [...MIDI_DEF_CC_LBL],
        });
      }
    }
    syncMidiTopDot();
    if (midiDeckOpen) renderMidiDeck();
  }
}

function handleIncomingPacket(pkt) {
  if (pkt.type === PKT_TYPE.METERS) {
    const m = pkt.data;
    const oldVoc = state.vocCh;
    for (let i = 0; i < 4; i++) {
      const wasActive = prevChActive[i];
      state.ch[i].active = m.chActive[i];
      prevChActive[i] = m.chActive[i];
      if (!wasActive && m.chActive[i]) busManualCollapse[i] = null;
      state.ch[i].mute = m.chMute[i];
      state.ch[i].solo = m.chSolo[i];
      if (m.chPeakL[i] > dispPeaks.chL[i]) dispPeaks.chL[i] = m.chPeakL[i];
      if (m.chPeakR[i] > dispPeaks.chR[i]) dispPeaks.chR[i] = m.chPeakR[i];
      state.ch[i].peakL = m.chPeakL[i];
      state.ch[i].peakR = m.chPeakR[i];
      syncChannelBadgesOnly(i);
      syncBusCollapseDom(i);
    }
    if (m.masterPeakL > dispPeaks.mstL) dispPeaks.mstL = m.masterPeakL;
    if (m.masterPeakR > dispPeaks.mstR) dispPeaks.mstR = m.masterPeakR;
    state.master.peakL = m.masterPeakL;
    state.master.peakR = m.masterPeakR;
    state.master.clip = m.masterClip;
    state.master.bpmRunning = m.bpmRunning;
    state.master.dacEnabled = m.dacEnabled;
    state.master.mute = m.masterMute;
    state.master.mono = m.masterMono;
    state.master.bpm = m.bpm;
    state.master.beatPhase = m.beatPhase;
    state.vocCh = m.vocCh;
    state.vocHold = m.vocHold;
    state.vocNotes = m.vocNotes;
    state.tuner = m.tuner || null;
    state.saveDirty = m.saveDirty;
    state.sys.batteryPct = m.batteryPct;
    state.sys.usbRole = m.usbRole;
    state.sys.wifiMode = m.wifiMode;
    state.sys.wifiLink = m.wifiLink;
    state.sys.midiClkOn = m.midiClkOn;
    state.sys.wifiRssi = m.wifiRssi;
    state.sys.usbInHost = m.usbInHost;
    if (m.selectedCh !== state.selectedScope) selectScope(m.selectedCh);
    syncMasterBadgesOnly();
    renderHeaderState();
    if (oldVoc !== state.vocCh) {
      for (let k = 0; k < 4; k++) {
        syncChannelBadgesOnly(k);
        renderChannelVocoder(k);
      }
    } else if (state.vocCh >= 0) {
      updateVocNotesDisplay(state.vocCh);
    }
    updateTunerDisplay();
    return;
  }

  if (pkt.type === PKT_TYPE.BUS_SNAPSHOT) {
    const s = pkt.data;
    if (s.busId === -1) {
      const m = state.master;
      m.mute = s.masterMute;
      m.dacEnabled = s.dacEnabled;
      m.mono = s.masterMono;
      m.fxBypass = Boolean(s.fxBypass);
      m.fadeOut = Boolean(s.fadeOut);
      m.bpmRunning = s.bpmRunning;
      m.vol = s.vol;
      m.trim = s.trim;
      m.pan = s.pan;
      m.lim = s.lim;
      m.songRoot = s.songRoot;
      m.songScale = s.songScale;
      m.bpm = s.bpm;
      if (s.eq) m.eq = s.eq;
      if (s.duck) m.duck = s.duck;
      m.fx = s.fx;
      for (let i = 0; i < 13; i++) {
        if (s.fx[i][0] > 0) lastNonZeroAmt[4][i] = s.fx[i][0];
      }
      state.saveDirty = s.saveDirty;
      state.sys.usbRole = s.usbRole;
      state.sys.pollMode = s.pollMode;
      state.sys.wifiMode = s.wifiMode;
      state.sys.midiClkOn = s.midiClkOn;
      state.sys.bleEnabled = s.bleEnabled;
      syncMasterStripDom();
      syncFxPillsDom(SCOPE.MASTER);
      renderBusFxCards(SCOPE.MASTER);
      renderHeaderState();
      syncGloModalControls();
      syncBusCollapseDom(SCOPE.MASTER);
      if (state.vocCh >= 0) renderChannelVocoder(state.vocCh);
    } else if (s.busId >= 0 && s.busId < 4) {
      const ch = state.ch[s.busId];
      const wasActive = prevChActive[s.busId];
      ch.active = s.active;
      prevChActive[s.busId] = s.active;
      if (!wasActive && s.active) busManualCollapse[s.busId] = null;
      ch.mute = s.mute;
      ch.solo = s.solo;
      ch.fxBypass = Boolean(s.fxBypass);
      ch.phaseInv = s.phaseInv;
      ch.lowCut = s.lowCut;
      ch.inMode = s.inMode;
      ch.level = s.level;
      ch.pan = s.pan;
      ch.preDb = s.preDb;
      ch.srcChannels = s.srcChannels;
      ch.srcSubframe = s.srcSubframe;
      ch.hubPort = s.hubPort;
      ch.srcRate = s.srcRate;
      ch.voc = s.voc;
      if (s.eq) ch.eq = s.eq;
      ch.fx = s.fx;
      for (let i = 0; i < 16; i++) {
        if (s.fx[i][0] > 0) lastNonZeroAmt[s.busId][i] = s.fx[i][0];
      }
      syncChannelStripDom(s.busId);
      syncFxPillsDom(s.busId);
      renderBusFxCards(s.busId);
      renderChannelVocoder(s.busId);
      syncBusCollapseDom(s.busId);
    }
    return;
  }

  if (pkt.type === PKT_TYPE.PARAM_SET) {
    applyRemoteParam(pkt.data);
    return;
  }

  if (pkt.type === PKT_TYPE.SYS_DIAG) {
    state.diag = pkt.data;
    renderSysDiagTable();
    return;
  }

  if (pkt.type === PKT_TYPE.MIDI_SNAPSHOT) {
    const s = pkt.data;
    const mm = state.midi;
    mm.activePort = s.activePort;
    mm.bank = s.bank;
    mm.layerAll = s.layerAll;
    mm.ports[s.port] = {
      connected: s.connected,
      name: s.name,
      armed: s.armed,
      holdOn: s.holdOn,
      ch: s.ch,
      cable: s.cable,
      vel: s.vel,
      oct: s.oct,
      keyMode: s.keyMode,
      clkEn: s.clkEn,
      pgm: s.pgm,
      multiCcIdx: s.multiCcIdx,
      ccNum: s.ccNum,
      ccVal: s.ccVal,
      ccLbl: s.ccLbl,
    };
    syncMidiTopDot();
    if (midiDeckOpen) renderMidiDeck();
    return;
  }

  if (pkt.type === PKT_TYPE.MIDI_LABEL) {
    const d = pkt.data;
    state.midi.ports[d.port].ccLbl[d.ccIdx] = d.lbl || MIDI_DEF_CC_LBL[d.ccIdx];
    if (midiDeckOpen) renderMidiDeck();
  }
}

function selectScope(scope) {
  state.selectedScope = scope;
  for (let i = 0; i < 4; i++) {
    const row = $(`strip-ch-${i}`);
    if (row) row.classList.toggle('selected', scope === i);
  }
  const mstRow = $('strip-master');
  if (mstRow) mstRow.classList.toggle('selected', scope === SCOPE.MASTER);
}

function toggleBusCollapse(scope) {
  const bi = busIdx(scope);
  busManualCollapse[bi] = !isBusCollapsed(scope);
  syncBusCollapseDom(scope);
}

function toggleFxCardOpen(scope, fxId) {
  if (scope < 0 && fxId >= 13) return;
  const bi = busIdx(scope);
  const arr = getBusFxArray(scope);
  state.selectedScope = scope;
  state.focusedFx = fxId;
  selectScope(scope);

  if (arr[fxId][0] === 0 && !busShowAllFx[bi]) {
    if (busOpenFx[bi].has(fxId)) busOpenFx[bi].delete(fxId);
    else busOpenFx[bi].add(fxId);
  } else {
    busOpenFx[bi].add(fxId);
  }
  if (scope >= 0 && fxId === 13) {
    const tnOpen = busShowAllFx[bi] || arr[fxId][0] > 0 || busOpenFx[bi].has(fxId);
    state.kMode = tnOpen ? 1 : 0;
  }
  syncFxPillsDom(scope);
  renderBusFxCards(scope);
  transport.sendParam(scope, PARAM_GROUP.ACTION, fxId, P_ACT.FOCUS, state.kMode);
}

function toggleFxBypass(scope, fxId) {
  if (scope < 0 && fxId >= 13) return;
  const arr = getBusFxArray(scope);
  const bi = busIdx(scope);
  const cur = arr[fxId][0];
  if (cur > 0) {
    lastNonZeroAmt[bi][fxId] = cur;
    arr[fxId][0] = 0;
  } else {
    arr[fxId][0] = lastNonZeroAmt[bi][fxId] || 128;
    busOpenFx[bi].add(fxId);
  }
  markDirtyLocal();
  syncFxPillsDom(scope);
  renderBusFxCards(scope);
  syncBusCollapseDom(scope);
  transport.sendParam(scope, PARAM_GROUP.FX, fxId, 0, arr[fxId][0]);
}

function resetFxSlot(scope, fxId) {
  if (scope < 0 && fxId >= 13) return;
  const arr = getBusFxArray(scope);
  arr[fxId] = [...FX_META[fxId].defaults];
  markDirtyLocal();
  syncFxPillsDom(scope);
  renderBusFxCards(scope);
  syncBusCollapseDom(scope);
  transport.sendParam(scope, PARAM_GROUP.ACTION, fxId, P_ACT.RESET_FX, 0);
}

function buildChannelStrips() {
  const host = $('mixer-strips');
  host.innerHTML = '';

  // Master Strip (top, matching FM-1 screen layout)
  const mst = document.createElement('section');
  mst.className = 'bus-strip master-strip' + (state.selectedScope === SCOPE.MASTER ? ' selected' : '');
  mst.id = 'strip-master';
  mst.innerHTML = `
    <div class="bus-collapsed-bar" id="bus-cbar-m">
      <div class="row">
        <span class="collapse-btn">&#9656;</span>
        <span class="bus-name mst-name">MASTER</span>
        <span id="bus-sum-m" class="muted"></span>
      </div>
      <div class="collapsed-right">
        <div class="collapsed-meter">
          <div class="meter-track"><div id="cm-mst-l" class="meter-fill"></div></div>
          <div class="meter-track"><div id="cm-mst-r" class="meter-fill"></div></div>
        </div>
        <button id="cm-mute-m" class="mini-btn mute-btn" title="Mute Master Output">M</button>
        <button class="mini-btn">Expand</button>
      </div>
    </div>
    <div class="bus-body">
      <div class="bus-main-row">
        <div class="bus-id">
          <div class="bus-title-row">
            <div class="bus-name-wrap">
              <button id="bus-col-btn-m" class="collapse-btn" title="Collapse MASTER">&#9662;</button>
              <span class="bus-name mst-name">MASTER</span>
            </div>
            <span id="mst-clip-pill" class="pill clip-pill hidden">CLIP</span>
          </div>
          <div class="bus-btn-row">
            <button id="mst-mute" class="mini-btn mute-btn" title="Mute Master Output">Mute</button>
            <button id="mst-dac" class="mini-btn active" title="Toggle 3.5 mm CS4344 DAC output">3.5mm Out [DAC]</button>
            <button id="mst-mono" class="mini-btn" title="Sum Master output to Mono">Mono [MONO]</button>
            <button id="mst-fxbyp" class="mini-btn" title="Bypass all Master FX">FX Byp</button>
            <button id="mst-fade" class="mini-btn" title="Smooth Master Fade Out / In">Fade</button>
            <button id="mst-rst" class="mini-btn" title="Reset Master bus">Reset &#8634;</button>
          </div>
        </div>

        <div class="bus-fader-col">
          <div class="fader-top">
            <label for="mst-vol">Output [OUT] <b id="mst-vol-val">78%</b></label>
            <div class="fader-wrap">
              <input id="mst-vol" type="range" min="0" max="255" value="200">
              <span class="unity-tick" title="200"></span>
            </div>
            <label for="mst-pan" class="pan-lbl">Balance [BAL] <b id="mst-pan-val">C</b></label>
            <input id="mst-pan" class="pan-slider" type="range" min="-64" max="64" value="0" title="Master Balance (double-click to center)">
          </div>
          <div class="meters-dual">
            <div class="meter-row"><span>L</span><div class="meter-track"><div id="m-mst-l" class="meter-fill"></div><div id="mh-mst-l" class="meter-hold"></div></div></div>
            <div class="meter-row"><span>R</span><div class="meter-track"><div id="m-mst-r" class="meter-fill"></div><div id="mh-mst-r" class="meter-hold"></div></div></div>
          </div>
        </div>

        <div class="bus-in-strip mst-extra">
          <div class="in-cell">
            <label for="mst-trim">Trim [TRM] <b id="mst-trim-val">100%</b></label>
            <input id="mst-trim" type="range" min="0" max="255" value="200">
          </div>
          <div class="in-cell">
            <label for="mst-lim">Limiter [LIM] <b id="mst-lim-val">0%</b></label>
            <input id="mst-lim" type="range" min="0" max="255" value="0">
          </div>
        </div>
      </div>

      <div class="bus-eq-row">
        <div class="in-cell"><label for="eq-lo-m">EQ Low <b id="eq-lo-val-m">0dB</b></label><input id="eq-lo-m" type="range" min="-12" max="12" value="0"></div>
        <div class="in-cell"><label for="eq-md-m">EQ Mid <b id="eq-md-val-m">0dB</b></label><input id="eq-md-m" type="range" min="-12" max="12" value="0"></div>
        <div class="in-cell"><label for="eq-fq-m">Mid Frq <b id="eq-fq-val-m">1.1K</b></label><input id="eq-fq-m" type="range" min="0" max="255" value="128"></div>
        <div class="in-cell"><label for="eq-hi-m">EQ High <b id="eq-hi-val-m">0dB</b></label><input id="eq-hi-m" type="range" min="-12" max="12" value="0"></div>
      </div>

      <div class="bus-eq-row duck-row" id="mst-duck-row">
        <div class="in-cell"><label for="dk-src">Talkover Ducker</label><select id="dk-src"><option value="0">OFF</option><option value="1">CH1</option><option value="2">CH2</option><option value="3">CH3</option><option value="4">CH4</option></select></div>
        <div class="in-cell duck-param"><label for="dk-dep">Depth <b id="dk-dep-val">-12dB</b></label><input id="dk-dep" type="range" min="0" max="255" value="128"></div>
        <div class="in-cell duck-param"><label for="dk-thr">Thresh <b id="dk-thr-val">38%</b></label><input id="dk-thr" type="range" min="0" max="255" value="96"></div>
        <div class="in-cell duck-param"><label for="dk-rel">Release <b id="dk-rel-val">596ms</b></label><input id="dk-rel" type="range" min="0" max="255" value="96"></div>
      </div>

      <div class="bus-fx-section" id="fx-sec-m">
        <div class="bus-fx-toolbar">
          <div class="row">
            <span class="bus-fx-lbl">Master Effects</span>
            <span id="fx-cnt-m" class="pill">0 active</span>
            <span id="fx-byp-pill-m" class="pill warn hidden">BYPASSED</span>
          </div>
          <div class="row">
            <button id="fx-all-m" class="mini-btn">Show All (13)</button>
            <button id="fx-rst-m" class="mini-btn">Reset FX</button>
          </div>
        </div>
        <div class="bus-fx-row" id="fx-row-mst"></div>
        <div class="bus-fx-cards" id="fx-cards-m"></div>
      </div>
    </div>
  `;
  mst.addEventListener('pointerdown', (e) => {
    if (!e.target.closest('button,input,select,.fx-pill,.bus-collapsed-bar')) selectScope(SCOPE.MASTER);
  });
  host.appendChild(mst);
  $('bus-cbar-m').onclick = () => toggleBusCollapse(SCOPE.MASTER);
  $('bus-col-btn-m').onclick = () => toggleBusCollapse(SCOPE.MASTER);
  buildFxPills(SCOPE.MASTER, 13);
  wireMasterControls();
  syncMasterStripDom();
  renderBusFxCards(SCOPE.MASTER);

  for (let i = 0; i < 4; i++) {
    const el = document.createElement('section');
    el.className = 'bus-strip ch-strip' + (state.selectedScope === i ? ' selected' : '');
    el.id = `strip-ch-${i}`;
    el.innerHTML = `
      <div class="bus-collapsed-bar" id="bus-cbar-${i}">
        <div class="row">
          <span class="collapse-btn">&#9656;</span>
          <span class="bus-name">CH${i + 1}</span>
          <span id="ch-src-col-${i}" class="pill">EMPTY</span>
          <span id="bus-sum-${i}" class="muted"></span>
        </div>
        <div class="collapsed-right">
          <div class="collapsed-meter">
            <div class="meter-track"><div id="cm-ch-${i}-l" class="meter-fill"></div></div>
            <div class="meter-track"><div id="cm-ch-${i}-r" class="meter-fill"></div></div>
          </div>
          <button id="cm-mute-${i}" class="mini-btn mute-btn" title="Mute CH${i + 1}">M</button>
          <button id="cm-solo-${i}" class="mini-btn solo-btn" title="Solo CH${i + 1}">S</button>
          <button class="mini-btn">Expand</button>
        </div>
      </div>
      <div class="bus-body">
        <div class="bus-main-row">
          <div class="bus-id">
            <div class="bus-title-row">
              <div class="bus-name-wrap">
                <button id="bus-col-btn-${i}" class="collapse-btn" title="Collapse CH${i + 1}">&#9662;</button>
                <span class="bus-name">CH${i + 1}</span>
                <span id="ch-clip-${i}" class="pill clip-pill hidden">CLIP</span>
              </div>
              <span id="ch-src-${i}" class="pill src-pill">EMPTY</span>
            </div>
            <div class="bus-btn-row">
              <button id="ch-mute-${i}" class="mini-btn mute-btn" title="Mute CH${i + 1}">Mute</button>
              <button id="ch-solo-${i}" class="mini-btn solo-btn" title="Solo CH${i + 1}">Solo</button>
              <button id="ch-voc-${i}" class="mini-btn voc-btn" title="Vocoder [VOC] on CH${i + 1}">Vocoder</button>
              <button id="ch-fxbyp-${i}" class="mini-btn" title="Bypass creative FX on CH${i + 1}">FX Byp</button>
              <button id="ch-rst-${i}" class="mini-btn" title="Reset CH${i + 1}">Reset &#8634;</button>
            </div>
          </div>

          <div class="bus-fader-col">
            <div class="fader-top">
              <label for="ch-lvl-${i}">Volume [VOL] <b id="ch-lvl-val-${i}">100%</b></label>
              <div class="fader-wrap">
                <input id="ch-lvl-${i}" type="range" min="0" max="255" value="200" title="Channel Volume (200 = 0 dB)">
                <span class="unity-tick" title="0 dB Unity (200)"></span>
              </div>
              <label for="ch-pan-${i}" class="pan-lbl">Pan [PAN] <b id="ch-pan-val-${i}">C</b></label>
              <input id="ch-pan-${i}" class="pan-slider" type="range" min="-64" max="64" value="0" title="Pan (double-click to center)">
            </div>
            <div class="meters-dual">
              <div class="meter-row"><span>L</span><div class="meter-track"><div id="m-ch-${i}-l" class="meter-fill"></div><div id="mh-ch-${i}-l" class="meter-hold"></div></div></div>
              <div class="meter-row"><span>R</span><div class="meter-track"><div id="m-ch-${i}-r" class="meter-fill"></div><div id="mh-ch-${i}-r" class="meter-hold"></div></div></div>
            </div>
          </div>

          <div class="bus-in-strip">
            <div class="in-cell">
              <label for="ch-pre-${i}">Pre-Gain [PRE] <b id="ch-pre-val-${i}">0dB</b></label>
              <input id="ch-pre-${i}" type="range" min="-12" max="18" value="0">
            </div>
            <div class="in-btns">
              <button id="ch-inmode-${i}" class="chip-btn" title="Input Stereo/L/R/Mono routing">Input [IN]: ST</button>
              <button id="ch-phase-${i}" class="chip-btn" title="Invert input polarity">Phase [PHS]: NRM</button>
              <button id="ch-lc-${i}" class="chip-btn" title="Input High-Pass Low-Cut">Low-Cut [LC]: OFF</button>
              <button id="ch-keyovr-${i}" class="chip-btn" title="Key link: GLB follows Song Key, CH overrides">Key Link [KEY]: GLB</button>
              <select id="ch-root-${i}" class="in-sel hidden" title="Channel Root Key"></select>
              <select id="ch-scale-${i}" class="in-sel hidden" title="Channel Scale"></select>
              <select id="ch-rng-${i}" class="in-sel" title="Vocal Pitch / Vocoder Octave Range">
                <option value="-1">Rng: BAS</option>
                <option value="0" selected>Rng: ALT</option>
                <option value="1">Rng: SOP</option>
              </select>
            </div>
          </div>
        </div>

        <div id="voc-slot-${i}" class="bus-voc-slot hidden"></div>

        <div class="bus-eq-row">
          <div class="in-cell"><label for="eq-lo-${i}">EQ Low <b id="eq-lo-val-${i}">0dB</b></label><input id="eq-lo-${i}" type="range" min="-12" max="12" value="0"></div>
          <div class="in-cell"><label for="eq-md-${i}">EQ Mid <b id="eq-md-val-${i}">0dB</b></label><input id="eq-md-${i}" type="range" min="-12" max="12" value="0"></div>
          <div class="in-cell"><label for="eq-fq-${i}">Mid Frq <b id="eq-fq-val-${i}">1.1K</b></label><input id="eq-fq-${i}" type="range" min="0" max="255" value="128"></div>
          <div class="in-cell"><label for="eq-hi-${i}">EQ High <b id="eq-hi-val-${i}">0dB</b></label><input id="eq-hi-${i}" type="range" min="-12" max="12" value="0"></div>
        </div>

        <div class="bus-fx-section" id="fx-sec-${i}">
          <div class="bus-fx-toolbar">
            <div class="row">
              <span class="bus-fx-lbl">Channel Effects</span>
              <span id="fx-cnt-${i}" class="pill">0 active</span>
              <span id="fx-byp-pill-${i}" class="pill warn hidden">BYPASSED</span>
            </div>
            <div class="row">
              <button id="fx-all-${i}" class="mini-btn">Show All (16)</button>
              <button id="fx-rst-${i}" class="mini-btn">Reset FX</button>
            </div>
          </div>
          <div class="bus-fx-row" id="fx-row-${i}"></div>
          <div class="bus-fx-cards" id="fx-cards-${i}"></div>
        </div>
      </div>
    `;

    el.addEventListener('pointerdown', (e) => {
      if (!e.target.closest('button,input,select,.fx-pill,.bus-collapsed-bar')) selectScope(i);
    });
    host.appendChild(el);
    $(`bus-cbar-${i}`).onclick = () => toggleBusCollapse(i);
    $(`bus-col-btn-${i}`).onclick = () => toggleBusCollapse(i);
    $(`cm-mute-${i}`).onclick = (e) => { e.stopPropagation(); $(`ch-mute-${i}`)?.click(); };
    $(`cm-solo-${i}`).onclick = (e) => { e.stopPropagation(); $(`ch-solo-${i}`)?.click(); };
    buildFxPills(i, 16);
    wireChannelControls(i);
    syncChannelStripDom(i);
    renderBusFxCards(i);
  }
  $('cm-mute-m').onclick = (e) => { e.stopPropagation(); $('mst-mute')?.click(); };

  meterDom = {
    ch: Array.from({ length: 4 }, (_, i) => ({
      fillL: $(`m-ch-${i}-l`),
      fillR: $(`m-ch-${i}-r`),
      holdL: $(`mh-ch-${i}-l`),
      holdR: $(`mh-ch-${i}-r`),
      cFillL: $(`cm-ch-${i}-l`),
      cFillR: $(`cm-ch-${i}-r`),
      clip: $(`ch-clip-${i}`),
    })),
    mst: {
      fillL: $('m-mst-l'),
      fillR: $('m-mst-r'),
      holdL: $('mh-mst-l'),
      holdR: $('mh-mst-r'),
      cFillL: $('cm-mst-l'),
      cFillR: $('cm-mst-r'),
    },
    modalGlo: $('modal-glo'),
  };

  syncAllBusCollapse();
}

function buildFxPills(scope, count) {
  const row = $(scope < 0 ? 'fx-row-mst' : `fx-row-${scope}`);
  const pfx = busPrefix(scope);
  row.innerHTML = '';
  for (let f = 0; f < count; f++) {
    const meta = FX_META[f];
    const pill = document.createElement('div');
    pill.id = `fxp-${pfx}-${f}`;
    pill.className = 'fx-pill';
    pill.title = `${meta.fullName} [${meta.tag}] — ${meta.desc}\nClick: expand/collapse sliders | Dot or dbl-click: toggle on/off`;
    pill.innerHTML = `
      <button class="fx-dot" title="Toggle ${meta.fullName} [${meta.tag}]"></button>
      <span class="fx-tag">${meta.shortName} [${meta.tag}]</span>
      <span class="fx-bar"><i></i></span>
    `;
    pill.querySelector('.fx-dot').addEventListener('click', (e) => {
      e.stopPropagation();
      toggleFxBypass(scope, f);
    });
    pill.addEventListener('click', () => toggleFxCardOpen(scope, f));
    pill.addEventListener('dblclick', (e) => {
      e.preventDefault();
      toggleFxBypass(scope, f);
    });
    row.appendChild(pill);
  }
  syncFxPillsDom(scope);
}

function wireRangeDrag(el, key, onVal, defaultVal = undefined) {
  el.addEventListener('pointerdown', () => { draggingKey = key; });
  const endDrag = () => {
    if (draggingKey === key) {
      draggingKey = null;
      onVal(Number(el.value), true);
    }
  };
  el.addEventListener('pointerup', endDrag);
  el.addEventListener('change', endDrag);
  el.addEventListener('input', () => onVal(Number(el.value), false));
  if (defaultVal !== undefined) {
    el.addEventListener('dblclick', () => {
      el.value = String(defaultVal);
      onVal(defaultVal, true);
    });
  }
}

function wireConfirmAction(btn, onConfirm, confirmText = 'Confirm?') {
  if (!btn) return;
  const origText = btn.textContent;
  let armed = false;
  let timer = null;
  const disarm = () => {
    armed = false;
    clearTimeout(timer);
    timer = null;
    btn.textContent = origText;
    btn.classList.remove('confirm-danger');
  };
  btn.onclick = () => {
    if (!armed) {
      armed = true;
      btn.textContent = confirmText;
      btn.classList.add('confirm-danger');
      timer = setTimeout(disarm, 2500);
      return;
    }
    disarm();
    onConfirm();
  };
}

function formatEffectiveKeyPill(ch, fxId) {
  const voc = state.ch[ch].voc;
  const r = VOC_ROOTS[voc.keyOvr ? voc.root : state.master.songRoot] || 'C';
  const s = VOC_SCALES[voc.keyOvr ? voc.scale : state.master.songScale] || 'MAJ';
  if (fxId === 13) {
    const rng = voc.octave < 0 ? 'BAS' : (voc.octave > 0 ? 'SOP' : 'ALT');
    return `${r} ${s} · ${rng}`;
  }
  return `${r} ${s}`;
}

function syncEffectiveKeyPills(ch) {
  const tn = $(`fx-key-pill-${ch}-13`);
  if (tn) tn.textContent = formatEffectiveKeyPill(ch, 13);
  const cho = $(`fx-key-pill-${ch}-14`);
  if (cho) cho.textContent = formatEffectiveKeyPill(ch, 14);
}

function wireChannelControls(ch) {
  const c = state.ch[ch];
  const fillSelect = (sel, arr) => {
    if (!sel) return;
    sel.innerHTML = arr.map((lbl, idx) => `<option value="${idx}">${lbl}</option>`).join('');
  };
  fillSelect($(`ch-root-${ch}`), VOC_ROOTS);
  fillSelect($(`ch-scale-${ch}`), VOC_SCALES);

  wireRangeDrag($(`ch-lvl-${ch}`), `lvl-${ch}`, (val, fin) => {
    c.level = val;
    $(`ch-lvl-val-${ch}`).textContent = `${Math.floor((val * 100 + 100) / 200)}%`;
    markDirtyLocal();
    sendParamThrottled(`lvl-${ch}`, ch, PARAM_GROUP.STRIP, 0, P_STRIP.LEVEL, val, fin);
  }, 200);

  wireRangeDrag($(`ch-pan-${ch}`), `pan-${ch}`, (val, fin) => {
    c.pan = val;
    $(`ch-pan-val-${ch}`).textContent = formatPan(val);
    markDirtyLocal();
    sendParamThrottled(`pan-${ch}`, ch, PARAM_GROUP.STRIP, 0, P_STRIP.PAN, val, fin);
  }, 0);

  wireRangeDrag($(`ch-pre-${ch}`), `pre-${ch}`, (val, fin) => {
    c.preDb = val;
    $(`ch-pre-val-${ch}`).textContent = `${val > 0 ? '+' : ''}${val}dB`;
    markDirtyLocal();
    sendParamThrottled(`pre-${ch}`, ch, PARAM_GROUP.IN, 0, P_IN.PRE_DB, val, fin);
  }, 0);

  $(`ch-mute-${ch}`).onclick = () => {
    c.mute = !c.mute;
    markDirtyLocal();
    syncChannelBadgesOnly(ch);
    syncBusCollapseDom(ch);
    transport.sendParam(ch, PARAM_GROUP.STRIP, 0, P_STRIP.MUTE, c.mute ? 1 : 0);
  };
  $(`ch-solo-${ch}`).onclick = () => {
    c.solo = !c.solo;
    markDirtyLocal();
    syncChannelBadgesOnly(ch);
    syncBusCollapseDom(ch);
    transport.sendParam(ch, PARAM_GROUP.STRIP, 0, P_STRIP.SOLO, c.solo ? 1 : 0);
  };
  $(`ch-voc-${ch}`).onclick = () => {
    const next = state.vocCh === ch ? -1 : ch;
    state.vocCh = next;
    for (let k = 0; k < 4; k++) {
      syncChannelBadgesOnly(k);
      renderChannelVocoder(k);
      syncBusCollapseDom(k);
    }
    transport.sendParam(ch, PARAM_GROUP.VOC, 0, P_VOC.ENABLE, next === ch ? 1 : 0);
  };
  $(`ch-fxbyp-${ch}`).onclick = () => {
    c.fxBypass = !c.fxBypass;
    syncChannelBadgesOnly(ch);
    transport.sendParam(ch, PARAM_GROUP.STRIP, 0, P_STRIP.FX_BYP, c.fxBypass ? 1 : 0);
  };
  wireConfirmAction($(`ch-rst-${ch}`), () => {
    const def = createDefaultState().ch[0];
    def.active = c.active;
    def.srcRate = c.srcRate;
    def.srcChannels = c.srcChannels;
    def.srcSubframe = c.srcSubframe;
    def.hubPort = c.hubPort;
    state.ch[ch] = def;
    busOpenFx[ch].clear();
    if (state.vocCh === ch) state.vocCh = -1;
    markDirtyLocal();
    syncChannelStripDom(ch);
    syncFxPillsDom(ch);
    renderBusFxCards(ch);
    renderChannelVocoder(ch);
    syncBusCollapseDom(ch);
    transport.sendParam(ch, PARAM_GROUP.ACTION, 0, P_ACT.RESET_BUS, 0);
    showToast(`CH${ch + 1} reset`);
  });
  $(`ch-inmode-${ch}`).onclick = () => {
    c.inMode = (c.inMode + 1) % 4;
    markDirtyLocal();
    syncChannelStripDom(ch);
    transport.sendParam(ch, PARAM_GROUP.IN, 0, P_IN.MODE, c.inMode);
  };
  $(`ch-phase-${ch}`).onclick = () => {
    c.phaseInv = !c.phaseInv;
    markDirtyLocal();
    syncChannelStripDom(ch);
    transport.sendParam(ch, PARAM_GROUP.IN, 0, P_IN.PHASE, c.phaseInv ? 1 : 0);
  };
  $(`ch-lc-${ch}`).onclick = () => {
    c.lowCut = (c.lowCut + 1) % 4;
    markDirtyLocal();
    syncChannelStripDom(ch);
    transport.sendParam(ch, PARAM_GROUP.IN, 0, P_IN.LOWCUT, c.lowCut);
  };
  $(`ch-keyovr-${ch}`).onclick = () => {
    c.voc.keyOvr = !c.voc.keyOvr;
    markDirtyLocal();
    syncChannelStripDom(ch);
    renderChannelVocoder(ch);
    syncEffectiveKeyPills(ch);
    transport.sendParam(ch, PARAM_GROUP.VOC, 0, P_VOC.KEY_OVR, c.voc.keyOvr ? 1 : 0);
  };
  $(`ch-root-${ch}`).onchange = (e) => {
    c.voc.root = Number(e.target.value);
    markDirtyLocal();
    renderChannelVocoder(ch);
    syncEffectiveKeyPills(ch);
    transport.sendParam(ch, PARAM_GROUP.VOC, 0, P_VOC.ROOT, c.voc.root);
  };
  $(`ch-scale-${ch}`).onchange = (e) => {
    c.voc.scale = Number(e.target.value);
    markDirtyLocal();
    renderChannelVocoder(ch);
    syncEffectiveKeyPills(ch);
    transport.sendParam(ch, PARAM_GROUP.VOC, 0, P_VOC.SCALE, c.voc.scale);
  };
  $(`ch-rng-${ch}`).onchange = (e) => {
    c.voc.octave = Number(e.target.value);
    markDirtyLocal();
    renderChannelVocoder(ch);
    syncEffectiveKeyPills(ch);
    transport.sendParam(ch, PARAM_GROUP.VOC, 0, P_VOC.OCTAVE, c.voc.octave);
  };

  wireRangeDrag($(`eq-lo-${ch}`), `eq-lo-${ch}`, (val, fin) => {
    c.eq.low = val;
    $(`eq-lo-val-${ch}`).textContent = `${val > 0 ? '+' : ''}${val}dB`;
    markDirtyLocal();
    sendParamThrottled(`eq-lo-${ch}`, ch, PARAM_GROUP.EQ, 0, P_EQ.LOW, val, fin);
  }, 0);
  wireRangeDrag($(`eq-md-${ch}`), `eq-md-${ch}`, (val, fin) => {
    c.eq.mid = val;
    $(`eq-md-val-${ch}`).textContent = `${val > 0 ? '+' : ''}${val}dB`;
    markDirtyLocal();
    sendParamThrottled(`eq-md-${ch}`, ch, PARAM_GROUP.EQ, 0, P_EQ.MID, val, fin);
  }, 0);
  wireRangeDrag($(`eq-fq-${ch}`), `eq-fq-${ch}`, (val, fin) => {
    c.eq.frq = val;
    $(`eq-fq-val-${ch}`).textContent = formatEqFrq(val);
    markDirtyLocal();
    sendParamThrottled(`eq-fq-${ch}`, ch, PARAM_GROUP.EQ, 0, P_EQ.FRQ, val, fin);
  }, 128);
  wireRangeDrag($(`eq-hi-${ch}`), `eq-hi-${ch}`, (val, fin) => {
    c.eq.hi = val;
    $(`eq-hi-val-${ch}`).textContent = `${val > 0 ? '+' : ''}${val}dB`;
    markDirtyLocal();
    sendParamThrottled(`eq-hi-${ch}`, ch, PARAM_GROUP.EQ, 0, P_EQ.HI, val, fin);
  }, 0);

  $(`fx-all-${ch}`).onclick = () => {
    busShowAllFx[ch] = !busShowAllFx[ch];
    $(`fx-all-${ch}`).classList.toggle('active', busShowAllFx[ch]);
    $(`fx-all-${ch}`).textContent = busShowAllFx[ch] ? 'Active Only' : 'Show All (16)';
    renderBusFxCards(ch);
  };
  wireConfirmAction($(`fx-rst-${ch}`), () => {
    for (let f = 0; f < 16; f++) {
      state.ch[ch].fx[f] = [...FX_META[f].defaults];
      transport.sendParam(ch, PARAM_GROUP.ACTION, f, P_ACT.RESET_FX, 0);
    }
    busOpenFx[ch].clear();
    markDirtyLocal();
    syncFxPillsDom(ch);
    renderBusFxCards(ch);
    syncBusCollapseDom(ch);
    showToast(`CH${ch + 1} effects reset`);
  });
}

function wireMasterControls() {
  const m = state.master;
  wireRangeDrag($('mst-vol'), 'mst-vol', (val, fin) => {
    m.vol = val;
    $('mst-vol-val').textContent = `${Math.floor((val * 100 + 127) / 255)}%`;
    markDirtyLocal();
    sendParamThrottled('mst-vol', SCOPE.MASTER, PARAM_GROUP.STRIP, 0, P_STRIP.LEVEL, val, fin);
  }, 200);

  wireRangeDrag($('mst-pan'), 'mst-pan', (val, fin) => {
    m.pan = val;
    $('mst-pan-val').textContent = formatPan(val);
    markDirtyLocal();
    sendParamThrottled('mst-pan', SCOPE.MASTER, PARAM_GROUP.STRIP, 0, P_STRIP.PAN, val, fin);
  }, 0);

  wireRangeDrag($('mst-trim'), 'mst-trim', (val, fin) => {
    m.trim = val;
    $('mst-trim-val').textContent = `${Math.floor((val * 100 + 100) / 200)}%`;
    markDirtyLocal();
    sendParamThrottled('mst-trim', SCOPE.MASTER, PARAM_GROUP.STRIP, 0, P_STRIP.MST_TRIM, val, fin);
  }, 200);

  wireRangeDrag($('mst-lim'), 'mst-lim', (val, fin) => {
    m.lim = val;
    $('mst-lim-val').textContent = `${Math.floor((val * 100 + 127) / 255)}%`;
    markDirtyLocal();
    sendParamThrottled('mst-lim', SCOPE.MASTER, PARAM_GROUP.STRIP, 0, P_STRIP.MST_LIM, val, fin);
  }, 0);

  wireRangeDrag($('eq-lo-m'), 'eq-lo--1', (val, fin) => {
    m.eq.low = val;
    $('eq-lo-val-m').textContent = `${val > 0 ? '+' : ''}${val}dB`;
    markDirtyLocal();
    sendParamThrottled('eq-lo--1', SCOPE.MASTER, PARAM_GROUP.EQ, 0, P_EQ.LOW, val, fin);
  }, 0);
  wireRangeDrag($('eq-md-m'), 'eq-md--1', (val, fin) => {
    m.eq.mid = val;
    $('eq-md-val-m').textContent = `${val > 0 ? '+' : ''}${val}dB`;
    markDirtyLocal();
    sendParamThrottled('eq-md--1', SCOPE.MASTER, PARAM_GROUP.EQ, 0, P_EQ.MID, val, fin);
  }, 0);
  wireRangeDrag($('eq-fq-m'), 'eq-fq--1', (val, fin) => {
    m.eq.frq = val;
    $('eq-fq-val-m').textContent = formatEqFrq(val);
    markDirtyLocal();
    sendParamThrottled('eq-fq--1', SCOPE.MASTER, PARAM_GROUP.EQ, 0, P_EQ.FRQ, val, fin);
  }, 128);
  wireRangeDrag($('eq-hi-m'), 'eq-hi--1', (val, fin) => {
    m.eq.hi = val;
    $('eq-hi-val-m').textContent = `${val > 0 ? '+' : ''}${val}dB`;
    markDirtyLocal();
    sendParamThrottled('eq-hi--1', SCOPE.MASTER, PARAM_GROUP.EQ, 0, P_EQ.HI, val, fin);
  }, 0);

  $('dk-src').onchange = (e) => {
    m.duck.src = Number(e.target.value);
    markDirtyLocal();
    syncMasterStripDom();
    transport.sendParam(SCOPE.MASTER, PARAM_GROUP.DUCK, 0, P_DUCK.SRC, m.duck.src);
  };
  wireRangeDrag($('dk-dep'), 'dk-dep', (val, fin) => {
    m.duck.dep = val;
    const db = Math.floor((val * 24 + 127) / 255);
    $('dk-dep-val').textContent = db ? `-${db}dB` : '0dB';
    markDirtyLocal();
    sendParamThrottled('dk-dep', SCOPE.MASTER, PARAM_GROUP.DUCK, 0, P_DUCK.DEP, val, fin);
  }, 128);
  wireRangeDrag($('dk-thr'), 'dk-thr', (val, fin) => {
    m.duck.thr = val;
    $('dk-thr-val').textContent = `${Math.floor((val * 100 + 127) / 255)}%`;
    markDirtyLocal();
    sendParamThrottled('dk-thr', SCOPE.MASTER, PARAM_GROUP.DUCK, 0, P_DUCK.THR, val, fin);
  }, 96);
  wireRangeDrag($('dk-rel'), 'dk-rel', (val, fin) => {
    m.duck.rel = val;
    $('dk-rel-val').textContent = formatDuckRel(val);
    markDirtyLocal();
    sendParamThrottled('dk-rel', SCOPE.MASTER, PARAM_GROUP.DUCK, 0, P_DUCK.REL, val, fin);
  }, 96);

  $('mst-mute').onclick = () => {
    m.mute = !m.mute;
    markDirtyLocal();
    syncMasterBadgesOnly();
    syncBusCollapseDom(SCOPE.MASTER);
    transport.sendParam(SCOPE.MASTER, PARAM_GROUP.STRIP, 0, P_STRIP.MUTE, m.mute ? 1 : 0);
  };
  $('mst-dac').onclick = () => {
    m.dacEnabled = !m.dacEnabled;
    markDirtyLocal();
    syncMasterBadgesOnly();
    transport.sendParam(SCOPE.MASTER, PARAM_GROUP.STRIP, 0, P_STRIP.MST_DAC, m.dacEnabled ? 1 : 0);
  };
  $('mst-mono').onclick = () => {
    m.mono = !m.mono;
    markDirtyLocal();
    syncMasterBadgesOnly();
    transport.sendParam(SCOPE.MASTER, PARAM_GROUP.STRIP, 0, P_STRIP.MST_MONO, m.mono ? 1 : 0);
  };
  $('mst-fxbyp').onclick = () => {
    m.fxBypass = !m.fxBypass;
    syncMasterBadgesOnly();
    transport.sendParam(SCOPE.MASTER, PARAM_GROUP.STRIP, 0, P_STRIP.FX_BYP, m.fxBypass ? 1 : 0);
  };
  $('mst-fade').onclick = () => {
    m.fadeOut = !m.fadeOut;
    syncMasterBadgesOnly();
    transport.sendParam(SCOPE.MASTER, PARAM_GROUP.STRIP, 0, P_STRIP.MST_FADE, m.fadeOut ? 1 : 0);
  };
  wireConfirmAction($('mst-rst'), () => {
    state.master = createDefaultState().master;
    busOpenFx[4].clear();
    markDirtyLocal();
    syncMasterStripDom();
    syncFxPillsDom(SCOPE.MASTER);
    renderBusFxCards(SCOPE.MASTER);
    renderHeaderState();
    for (let k = 0; k < 4; k++) syncEffectiveKeyPills(k);
    syncBusCollapseDom(SCOPE.MASTER);
    transport.sendParam(SCOPE.MASTER, PARAM_GROUP.ACTION, 0, P_ACT.RESET_BUS, 0);
    showToast('Master reset');
  });

  $('fx-all-m').onclick = () => {
    busShowAllFx[4] = !busShowAllFx[4];
    $('fx-all-m').classList.toggle('active', busShowAllFx[4]);
    $('fx-all-m').textContent = busShowAllFx[4] ? 'Active Only' : 'Show All (13)';
    renderBusFxCards(SCOPE.MASTER);
  };
  wireConfirmAction($('fx-rst-m'), () => {
    for (let f = 0; f < 13; f++) {
      state.master.fx[f] = [...FX_META[f].defaults];
      transport.sendParam(SCOPE.MASTER, PARAM_GROUP.ACTION, f, P_ACT.RESET_FX, 0);
    }
    busOpenFx[4].clear();
    markDirtyLocal();
    syncFxPillsDom(SCOPE.MASTER);
    renderBusFxCards(SCOPE.MASTER);
    syncBusCollapseDom(SCOPE.MASTER);
    showToast('Master effects reset');
  });
}

function syncChannelBadgesOnly(ch) {
  const c = state.ch[ch];
  const row = $(`strip-ch-${ch}`);
  if (row) row.classList.toggle('ch-active', c.active);
  const txt = c.active
    ? `${c.srcRate ? (c.srcRate / 1000).toFixed(c.srcRate % 1000 ? 1 : 0) + 'k' : 'USB'} ${c.srcChannels === 1 ? 'M' : 'ST'}`
    : 'EMPTY';
  const cls = c.active ? 'pill src-pill ok' : 'pill src-pill';
  const srcEl = $(`ch-src-${ch}`);
  if (srcEl) { srcEl.textContent = txt; srcEl.className = cls; }
  const srcCol = $(`ch-src-col-${ch}`);
  if (srcCol) { srcCol.textContent = txt; srcCol.className = cls; }

  $(`ch-mute-${ch}`)?.classList.toggle('active', c.mute);
  $(`cm-mute-${ch}`)?.classList.toggle('active', c.mute);
  $(`ch-solo-${ch}`)?.classList.toggle('active', c.solo);
  $(`cm-solo-${ch}`)?.classList.toggle('active', c.solo);
  $(`ch-voc-${ch}`)?.classList.toggle('active', state.vocCh === ch);
  $(`ch-fxbyp-${ch}`)?.classList.toggle('active', c.fxBypass);
  $(`fx-sec-${ch}`)?.classList.toggle('fx-bypassed', c.fxBypass);
  $(`fx-byp-pill-${ch}`)?.classList.toggle('hidden', !c.fxBypass);
  syncHeaderSoloButton();
}

function syncChannelStripDom(ch) {
  const c = state.ch[ch];
  syncChannelBadgesOnly(ch);
  const lvlEl = $(`ch-lvl-${ch}`);
  if (lvlEl && draggingKey !== `lvl-${ch}`) lvlEl.value = c.level;
  $(`ch-lvl-val-${ch}`).textContent = `${Math.floor((c.level * 100 + 100) / 200)}%`;

  const panEl = $(`ch-pan-${ch}`);
  if (panEl && draggingKey !== `pan-${ch}`) panEl.value = c.pan;
  $(`ch-pan-val-${ch}`).textContent = formatPan(c.pan);

  const preEl = $(`ch-pre-${ch}`);
  if (preEl && draggingKey !== `pre-${ch}`) preEl.value = c.preDb;
  $(`ch-pre-val-${ch}`).textContent = `${c.preDb > 0 ? '+' : ''}${c.preDb}dB`;

  $(`ch-inmode-${ch}`).textContent = `Input [IN]: ${IN_MODES[c.inMode] || 'ST'}`;
  const phEl = $(`ch-phase-${ch}`);
  phEl.classList.toggle('active', c.phaseInv);
  phEl.textContent = c.phaseInv ? 'Phase [PHS]: INV' : 'Phase [PHS]: NRM';

  const lcEl = $(`ch-lc-${ch}`);
  lcEl.classList.toggle('active', c.lowCut > 0);
  lcEl.textContent = `Low-Cut [LC]: ${LOW_CUTS[c.lowCut] || 'OFF'}`;

  const koEl = $(`ch-keyovr-${ch}`);
  koEl.classList.toggle('active', c.voc.keyOvr);
  koEl.textContent = c.voc.keyOvr ? 'Key Link [KEY]: CH' : 'Key Link [KEY]: GLB';

  const rtEl = $(`ch-root-${ch}`);
  const scEl = $(`ch-scale-${ch}`);
  const rngEl = $(`ch-rng-${ch}`);
  if (rtEl) {
    rtEl.classList.toggle('hidden', !c.voc.keyOvr);
    rtEl.value = String(c.voc.root);
  }
  if (scEl) {
    scEl.classList.toggle('hidden', !c.voc.keyOvr);
    scEl.value = String(c.voc.scale);
  }
  if (rngEl) rngEl.value = String(c.voc.octave);
  syncEffectiveKeyPills(ch);

  const elo = $(`eq-lo-${ch}`);
  if (elo && draggingKey !== `eq-lo-${ch}`) elo.value = c.eq.low;
  $(`eq-lo-val-${ch}`).textContent = `${c.eq.low > 0 ? '+' : ''}${c.eq.low}dB`;
  const emd = $(`eq-md-${ch}`);
  if (emd && draggingKey !== `eq-md-${ch}`) emd.value = c.eq.mid;
  $(`eq-md-val-${ch}`).textContent = `${c.eq.mid > 0 ? '+' : ''}${c.eq.mid}dB`;
  const efq = $(`eq-fq-${ch}`);
  if (efq && draggingKey !== `eq-fq-${ch}`) efq.value = c.eq.frq;
  $(`eq-fq-val-${ch}`).textContent = formatEqFrq(c.eq.frq);
  const ehi = $(`eq-hi-${ch}`);
  if (ehi && draggingKey !== `eq-hi-${ch}`) ehi.value = c.eq.hi;
  $(`eq-hi-val-${ch}`).textContent = `${c.eq.hi > 0 ? '+' : ''}${c.eq.hi}dB`;
}

function syncMasterBadgesOnly() {
  const m = state.master;
  $('mst-mute')?.classList.toggle('active', m.mute);
  $('cm-mute-m')?.classList.toggle('active', m.mute);
  $('mst-dac')?.classList.toggle('active', m.dacEnabled);
  $('mst-mono')?.classList.toggle('active', m.mono);
  $('mst-fxbyp')?.classList.toggle('active', m.fxBypass);
  $('mst-fade')?.classList.toggle('active', m.fadeOut);
  $('mst-clip-pill')?.classList.toggle('hidden', !m.clip);
  $('fx-sec-m')?.classList.toggle('fx-bypassed', m.fxBypass);
  $('fx-byp-pill-m')?.classList.toggle('hidden', !m.fxBypass);
}

function syncMasterStripDom() {
  const m = state.master;
  syncMasterBadgesOnly();
  const volEl = $('mst-vol');
  if (volEl && draggingKey !== 'mst-vol') volEl.value = m.vol;
  $('mst-vol-val').textContent = `${Math.floor((m.vol * 100 + 127) / 255)}%`;

  const panEl = $('mst-pan');
  if (panEl && draggingKey !== 'mst-pan') panEl.value = m.pan;
  $('mst-pan-val').textContent = formatPan(m.pan);

  const trimEl = $('mst-trim');
  if (trimEl && draggingKey !== 'mst-trim') trimEl.value = m.trim;
  $('mst-trim-val').textContent = `${Math.floor((m.trim * 100 + 100) / 200)}%`;

  const limEl = $('mst-lim');
  if (limEl && draggingKey !== 'mst-lim') limEl.value = m.lim;
  $('mst-lim-val').textContent = `${Math.floor((m.lim * 100 + 127) / 255)}%`;

  const elo = $('eq-lo-m');
  if (elo && draggingKey !== 'eq-lo--1') elo.value = m.eq.low;
  $('eq-lo-val-m').textContent = `${m.eq.low > 0 ? '+' : ''}${m.eq.low}dB`;
  const emd = $('eq-md-m');
  if (emd && draggingKey !== 'eq-md--1') emd.value = m.eq.mid;
  $('eq-md-val-m').textContent = `${m.eq.mid > 0 ? '+' : ''}${m.eq.mid}dB`;
  const efq = $('eq-fq-m');
  if (efq && draggingKey !== 'eq-fq--1') efq.value = m.eq.frq;
  $('eq-fq-val-m').textContent = formatEqFrq(m.eq.frq);
  const ehi = $('eq-hi-m');
  if (ehi && draggingKey !== 'eq-hi--1') ehi.value = m.eq.hi;
  $('eq-hi-val-m').textContent = `${m.eq.hi > 0 ? '+' : ''}${m.eq.hi}dB`;

  if ($('dk-src')) $('dk-src').value = String(m.duck.src);
  const duckOff = (m.duck.src === 0);
  $('mst-duck-row')?.classList.toggle('duck-off', duckOff);
  const ddep = $('dk-dep');
  if (ddep) {
    ddep.disabled = duckOff;
    if (draggingKey !== 'dk-dep') ddep.value = m.duck.dep;
  }
  const db = Math.floor((m.duck.dep * 24 + 127) / 255);
  $('dk-dep-val').textContent = db ? `-${db}dB` : '0dB';
  const dthr = $('dk-thr');
  if (dthr) {
    dthr.disabled = duckOff;
    if (draggingKey !== 'dk-thr') dthr.value = m.duck.thr;
  }
  $('dk-thr-val').textContent = `${Math.floor((m.duck.thr * 100 + 127) / 255)}%`;
  const drel = $('dk-rel');
  if (drel) {
    drel.disabled = duckOff;
    if (draggingKey !== 'dk-rel') drel.value = m.duck.rel;
  }
  $('dk-rel-val').textContent = formatDuckRel(m.duck.rel);
}

function syncFxPillsDom(scope) {
  const arr = getBusFxArray(scope);
  const maxFx = scope < 0 ? 13 : 16;
  const pfx = busPrefix(scope);
  const bi = busIdx(scope);
  let activeCnt = 0;
  for (let f = 0; f < maxFx; f++) {
    const pill = $(`fxp-${pfx}-${f}`);
    if (!pill) continue;
    const amt = arr[f][0];
    if (amt > 0) activeCnt++;
    pill.classList.toggle('on', amt > 0);
    pill.classList.toggle('open', busShowAllFx[bi] || amt > 0 || busOpenFx[bi].has(f));
    const bar = pill.querySelector('.fx-bar i');
    if (bar) bar.style.width = `${Math.round((amt * 100) / 255)}%`;
  }
  const cntEl = $(`fx-cnt-${pfx}`);
  if (cntEl) {
    cntEl.textContent = `${activeCnt} active`;
    cntEl.className = activeCnt > 0 ? 'pill ok' : 'pill';
  }
}

function renderBusFxCards(scope) {
  const pfx = busPrefix(scope);
  const bi = busIdx(scope);
  const grid = $(`fx-cards-${pfx}`);
  if (!grid) return;
  grid.innerHTML = '';

  const arr = getBusFxArray(scope);
  const maxFx = scope < 0 ? 13 : 16;
  const visible = [];
  for (let f = 0; f < maxFx; f++) {
    if (busShowAllFx[bi] || arr[f][0] > 0 || busOpenFx[bi].has(f)) visible.push(f);
  }
  grid.classList.toggle('hidden', visible.length === 0);
  if (visible.length === 0) return;

  for (const f of visible) {
    const meta = FX_META[f];
    const vals = arr[f];
    const isOn = vals[0] > 0;
    const canClose = !isOn && !busShowAllFx[bi];
    const card = document.createElement('div');
    card.className = 'fx-card' + (isOn ? ' on' : '');
    const tunerBadge = (scope >= 0 && f === 13) ? `<span id="tuner-pill-${scope}" class="pill">TUNER</span>` : '';
    const keyBadge = (scope >= 0 && (f === 13 || f === 14))
      ? `<span id="fx-key-pill-${scope}-${f}" class="pill">${formatEffectiveKeyPill(scope, f)}</span>`
      : '';
    card.innerHTML = `
      <div class="fx-card-hdr">
        <div class="fx-card-title">
          <span class="fx-code">[${meta.tag}]</span>
          <strong>${meta.fullName}</strong>
          ${keyBadge}
          ${tunerBadge}
        </div>
        <div class="row">
          <button class="mini-btn fx-toggle ${isOn ? 'active' : ''}">${isOn ? 'ON' : 'OFF'}</button>
          <button class="mini-btn fx-rst" title="Reset ${meta.fullName} [${meta.tag}]">&#8634;</button>
          ${canClose ? '<button class="mini-btn fx-close" title="Hide card">&times;</button>' : ''}
        </div>
      </div>
      <div class="fx-params"></div>
    `;
    card.querySelector('.fx-toggle').onclick = () => toggleFxBypass(scope, f);
    card.querySelector('.fx-rst').onclick = () => resetFxSlot(scope, f);
    const closeBtn = card.querySelector('.fx-close');
    if (closeBtn) {
      closeBtn.onclick = () => {
        busOpenFx[bi].delete(f);
        if (scope >= 0 && f === 13) {
          state.kMode = 0;
          transport.sendParam(scope, PARAM_GROUP.ACTION, f, P_ACT.FOCUS, 0);
        }
        syncFxPillsDom(scope);
        renderBusFxCards(scope);
      };
    }

    const pWrap = card.querySelector('.fx-params');
    for (let pi = 0; pi < 4; pi++) {
      const pRow = document.createElement('div');
      pRow.className = 'fx-param-row';
      const valTxt = formatFxParam(f, pi, vals[pi]);
      pRow.innerHTML = `
        <span class="fx-p-lbl" title="${meta.paramLabels[pi]}">${meta.paramLabels[pi]}</span>
        <input type="range" min="0" max="255" value="${vals[pi]}">
        <span class="fx-p-val">${valTxt}</span>
      `;
      const sl = pRow.querySelector('input');
      const vSpan = pRow.querySelector('.fx-p-val');
      const key = `fx-${scope}-${f}-${pi}`;
      wireRangeDrag(sl, key, (nv, fin) => {
        arr[f][pi] = nv;
        if (pi === 0 && nv > 0) {
          lastNonZeroAmt[bi][f] = nv;
          busOpenFx[bi].add(f);
        }
        vSpan.textContent = formatFxParam(f, pi, nv);
        if (pi === 0) {
          card.classList.toggle('on', nv > 0);
          const tb = card.querySelector('.fx-toggle');
          tb.classList.toggle('active', nv > 0);
          tb.textContent = nv > 0 ? 'ON' : 'OFF';
          syncBusCollapseDom(scope);
        }
        markDirtyLocal();
        syncFxPillsDom(scope);
        sendParamThrottled(key, scope, PARAM_GROUP.FX, f, pi, nv, fin);
      }, meta.defaults[pi]);
      pWrap.appendChild(pRow);
    }
    grid.appendChild(card);
  }
  if (scope >= 0) updateTunerDisplay();
}

function setVocWhiteKeyHeld(ch, k, down) {
  if (down) {
    if (heldWhiteKeyMask & (1 << k)) return;
    heldWhiteKeyMask |= (1 << k);
    vocKeysDom[k]?.classList.add('down');
  } else {
    if (!(heldWhiteKeyMask & (1 << k))) return;
    heldWhiteKeyMask &= ~(1 << k);
    vocKeysDom[k]?.classList.remove('down');
  }
  transport.sendParam(ch, PARAM_GROUP.VOC, k, P_VOC.WKEYS, heldWhiteKeyMask);
}

function releaseAllVocKeys() {
  if (!heldWhiteKeyMask) return;
  const ch = state.vocCh;
  heldWhiteKeyMask = 0;
  for (const btn of vocKeysDom) btn?.classList.remove('down');
  if (ch >= 0) transport.sendParam(ch, PARAM_GROUP.VOC, 0, P_VOC.WKEYS, 0);
}

function renderChannelVocoder(ch) {
  const slot = $(`voc-slot-${ch}`);
  if (!slot) return;
  const visible = state.vocCh === ch;
  slot.classList.toggle('hidden', !visible);
  if (!visible) {
    slot.innerHTML = '';
    if (state.vocCh < 0) {
      vocKeysDom = [];
      heldWhiteKeyMask = 0;
    }
    return;
  }

  const voc = state.ch[ch].voc;
  const optList = (arr, selIdx, offset = 0) =>
    arr.map((lbl, idx) => {
      const v = idx + offset;
      return `<option value="${v}" ${v === selIdx ? 'selected' : ''}>${lbl}</option>`;
    }).join('');
  const effRoot = voc.keyOvr ? voc.root : state.master.songRoot;
  const effScale = voc.keyOvr ? voc.scale : state.master.songScale;

  slot.innerHTML = `
    <div class="voc-hdr">
      <div class="row">
        <span class="voc-title">CH${ch + 1} Polyphonic Vocoder [VOC]</span>
        <span class="pill">${voc.keyOvr ? 'CH KEY' : 'SONG KEY'}</span>
        <span id="voc-notes-${ch}" class="pill">NO NOTES</span>
      </div>
      <div class="voc-controls">
        <label>Carrier <select id="voc-car-${ch}">${optList(VOC_CARRIERS, voc.carrier)}</select></label>
        <label>Chord <select id="voc-chd-${ch}">${optList(VOC_CHORDS, voc.chord)}</select></label>
        <label>Octave <select id="voc-oct-${ch}">${optList(['-1 Oct', '0 Oct', '+1 Oct'], voc.octave, -1)}</select></label>
        <label>Formant <select id="voc-fmt-${ch}">${optList(['-3', '-2', '-1', '0', '+1', '+2', '+3'], voc.formant, -3)}</select></label>
        <label>Root <select id="voc-rt-${ch}" ${voc.keyOvr ? '' : 'disabled'}>${optList(VOC_ROOTS, effRoot)}</select></label>
        <label>Scale <select id="voc-sc-${ch}" ${voc.keyOvr ? '' : 'disabled'}>${optList(VOC_SCALES, effScale)}</select></label>
        <label>Mix <input id="voc-mx-${ch}" type="range" min="0" max="255" value="${voc.mix}" style="width:78px"><b id="voc-mxv-${ch}">${Math.floor((voc.mix * 100 + 127) / 255)}%</b></label>
        <label>Release <input id="voc-rl-${ch}" type="range" min="0" max="255" value="${voc.release}" style="width:72px"><b id="voc-rlv-${ch}">${Math.floor((voc.release * 100 + 127) / 255)}%</b></label>
        <button id="voc-hld-${ch}" class="mini-btn ${state.vocHold ? 'active' : ''}">Hold [HOLD]</button>
      </div>
    </div>
    <div id="voc-keys-${ch}" class="voc-keys"></div>
  `;

  const sendVoc = (p, val) => {
    markDirtyLocal();
    transport.sendParam(ch, PARAM_GROUP.VOC, 0, p, val);
  };
  $(`voc-car-${ch}`).onchange = (e) => { voc.carrier = Number(e.target.value); sendVoc(P_VOC.CARRIER, voc.carrier); };
  $(`voc-chd-${ch}`).onchange = (e) => { voc.chord = Number(e.target.value); sendVoc(P_VOC.CHORD, voc.chord); };
  $(`voc-oct-${ch}`).onchange = (e) => { voc.octave = Number(e.target.value); syncChannelStripDom(ch); updateVocNotesDisplay(ch); sendVoc(P_VOC.OCTAVE, voc.octave); };
  $(`voc-fmt-${ch}`).onchange = (e) => { voc.formant = Number(e.target.value); sendVoc(P_VOC.FORMANT, voc.formant); };
  $(`voc-rt-${ch}`).onchange = (e) => { voc.root = Number(e.target.value); syncChannelStripDom(ch); updateVocNotesDisplay(ch); sendVoc(P_VOC.ROOT, voc.root); };
  $(`voc-sc-${ch}`).onchange = (e) => { voc.scale = Number(e.target.value); syncChannelStripDom(ch); renderChannelVocoder(ch); sendVoc(P_VOC.SCALE, voc.scale); };
  $(`voc-hld-${ch}`).onclick = () => {
    state.vocHold = !state.vocHold;
    $(`voc-hld-${ch}`).classList.toggle('active', state.vocHold);
    sendVoc(P_VOC.HOLD, state.vocHold ? 1 : 0);
  };
  wireRangeDrag($(`voc-mx-${ch}`), `voc-mix-${ch}`, (val, fin) => {
    voc.mix = val;
    $(`voc-mxv-${ch}`).textContent = `${Math.floor((val * 100 + 127) / 255)}%`;
    sendParamThrottled(`voc-mix-${ch}`, ch, PARAM_GROUP.VOC, 0, P_VOC.MIX, val, fin);
  }, 255);
  wireRangeDrag($(`voc-rl-${ch}`), `voc-rel-${ch}`, (val, fin) => {
    voc.release = val;
    $(`voc-rlv-${ch}`).textContent = `${Math.floor((val * 100 + 127) / 255)}%`;
    sendParamThrottled(`voc-rel-${ch}`, ch, PARAM_GROUP.VOC, 0, P_VOC.RELEASE, val, fin);
  }, 64);

  const keysRow = $(`voc-keys-${ch}`);
  const scaleLen = (VOC_SCALE_IVS[effScale] || VOC_SCALE_IVS[1]).length;
  vocKeysDom = [];
  for (let k = 0; k < 16; k++) {
    const btn = document.createElement('button');
    const isRoot = (k % scaleLen) === 0;
    btn.className = 'voc-key' + (isRoot ? ' root' : '') + ((heldWhiteKeyMask & (1 << k)) ? ' down' : '');
    btn.textContent = WHITE_KEY_LABELS[k];
    const press = (e) => {
      e.preventDefault();
      setVocWhiteKeyHeld(ch, k, true);
    };
    const rel = () => setVocWhiteKeyHeld(ch, k, false);
    btn.addEventListener('pointerdown', press);
    btn.addEventListener('pointerup', rel);
    btn.addEventListener('pointerleave', rel);
    btn.addEventListener('pointercancel', rel);
    keysRow.appendChild(btn);
    vocKeysDom.push(btn);
  }
  updateVocNotesDisplay(ch);
}

function updateVocNotesDisplay(ch) {
  const el = $(`voc-notes-${ch}`);
  if (!el) return;
  const activeNotes = state.vocNotes.filter((n) => n > 0);
  el.textContent = activeNotes.length
    ? activeNotes.map((n) => `${VOC_ROOTS[n % 12]}${Math.floor(n / 12) - 1}`).join(' ')
    : 'NO NOTES';
  if (state.vocCh === ch && vocKeysDom.length === 16) {
    const voc = state.ch[ch].voc;
    const effRoot = voc.keyOvr ? voc.root : state.master.songRoot;
    const effScale = voc.keyOvr ? voc.scale : state.master.songScale;
    const noteSet = new Set(activeNotes);
    for (let k = 0; k < 16; k++) {
      const midi = vocDegToMidi(effRoot, effScale, voc.octave, k);
      vocKeysDom[k]?.classList.toggle('remote-down', noteSet.has(midi));
    }
  }
}

function updateTunerDisplay() {
  for (let ch = 0; ch < 4; ch++) {
    const el = $(`tuner-pill-${ch}`);
    if (!el) continue;
    const t = state.tuner;
    if (t && t.ch === ch) {
      if (t.voiced && t.midi > 0) {
        const note = `${VOC_ROOTS[t.midi % 12]}${Math.floor(t.midi / 12) - 1}`;
        const sign = t.cents >= 0 ? '+' : '';
        el.textContent = `${note} ${sign}${t.cents}c`;
        el.className = Math.abs(t.cents) <= 5 ? 'pill ok' : 'pill warn';
      } else {
        el.textContent = 'TUNER READY';
        el.className = 'pill';
      }
    } else {
      el.textContent = 'TUNER';
      el.className = 'pill';
    }
  }
}

function syncHeaderSoloButton() {
  const btn = $('btn-clear-solos');
  if (!btn) return;
  const cnt = state.ch.filter((c) => c.solo).length;
  btn.classList.toggle('hidden', cnt === 0);
  if (cnt > 0) btn.textContent = `SOLO (${cnt}) \u00d7`;
}

function renderHeaderState() {
  const m = state.master;
  $('bpm-val').value = String(m.bpm);
  const clkBtn = $('btn-clk-play');
  if (clkBtn) {
    clkBtn.classList.toggle('active', m.bpmRunning);
    clkBtn.textContent = m.bpmRunning ? 'CLK: PLAY' : 'CLK: STOP';
  }
  const beatDot = $('beat-dot');
  if (beatDot) beatDot.classList.toggle('lit', m.bpmRunning && m.beatPhase < 64);
  if ($('song-root')) $('song-root').value = String(m.songRoot);
  if ($('song-scale')) $('song-scale').value = String(m.songScale);
  const saveBtn = $('btn-save');
  if (saveBtn) saveBtn.classList.toggle('warn', state.saveDirty);
  const batEl = $('bat-pill');
  if (batEl) batEl.textContent = `BAT ${state.sys.batteryPct}%`;
  syncHeaderSoloButton();
}

function syncGloModalControls() {
  if ($('glo-usb-role')) $('glo-usb-role').value = String(state.sys.usbRole);
  if ($('glo-poll-mode')) $('glo-poll-mode').value = String(state.sys.pollMode);
  if ($('glo-wifi-mode')) $('glo-wifi-mode').value = String(state.sys.wifiMode);
  if ($('glo-ble-en')) $('glo-ble-en').classList.toggle('active', state.sys.bleEnabled);
  if ($('glo-midi-clk')) $('glo-midi-clk').classList.toggle('active', state.sys.midiClkOn);
  if ($('glo-dac-out')) $('glo-dac-out').classList.toggle('active', state.master.dacEnabled);
}

function renderSysDiagTable() {
  const d = state.diag;
  const out = $('diag-summary');
  if (!out || !d) return;
  const roleStr = d.usbInHost ? 'HOST' : (d.usbDevConn ? 'PC DEV' : 'IDLE');
  let html = `
    <div class="diag-kv">
      <span>FW <b>v${d.version || '?'}</b></span>
      <span>IP <b>${d.wifiIp || '--'}</b></span>
      <span>USB <b>${roleStr}</b></span>
      <span>Hub <b>${d.hubFound ? d.hubPorts + 'P' : 'None'}</b></span>
      <span>Bus <b>${d.busLoadPct}%</b> (${d.txnsPerS} txn/s)</span>
      <span>ISR <b>${d.isrMaxUs}us</b> (${d.isrOverruns} ovr)</span>
      <span>ALNK <b>${d.alnkMaxUs}us</b></span>
      <span>Wi-Fi Clients <b>${d.wifiClients}</b></span>
    </div>
    <table><thead><tr><th>CH</th><th>Rate</th><th>Port</th><th>Deliv</th><th>Err/s</th><th>Underrun</th></tr></thead><tbody>
  `;
  for (let i = 0; i < 4; i++) {
    const ch = state.ch[i];
    const dc = d.channels[i];
    html += `<tr><td>CH${i + 1}</td><td>${ch.active ? ch.srcRate + 'Hz' : '--'}</td><td>P${ch.hubPort || '-'}</td><td>${dc.deliveryPct}%</td><td>${dc.errsPerS}</td><td>${dc.underruns}</td></tr>`;
  }
  html += '</tbody></table>';
  out.innerHTML = html;
}

function populateMidiPortSelectors() {
  const ports = transport.listMidiPorts();
  const outSel = $('midi-out-sel');
  const inSel = $('midi-in-sel');
  if (!outSel || !inSel) return;
  outSel.innerHTML = '<option value="__none__">(None)</option>' +
    ports.outputs.map((p) => `<option value="${p.id}">${p.name}</option>`).join('');
  inSel.innerHTML = '<option value="__all__">All Ports</option><option value="__none__">(None)</option>' +
    ports.inputs.map((p) => `<option value="${p.id}">${p.name}</option>`).join('');
  if (transport.midiOut) outSel.value = transport.midiOut.id;
  if (transport.midiIns.length === 1) inSel.value = transport.midiIns[0].id;
}

function updateMetersLoop() {
  const decay = (cur, target) => (target >= cur ? target : Math.max(0, cur * 0.84));
  const paint = (fillEl, holdEl, cFillEl, val, holdVal) => {
    const pct = Math.min(100, (val * 100) / 255);
    const clip = `inset(0 ${(100 - pct).toFixed(1)}% 0 0)`;
    if (fillEl) fillEl.style.clipPath = clip;
    if (cFillEl) cFillEl.style.clipPath = clip;
    if (holdEl) holdEl.style.left = `${Math.min(100, (holdVal * 100) / 255).toFixed(1)}%`;
  };
  const now = performance.now();
  const md = meterDom;
  if (md) {
    for (let i = 0; i < 4; i++) {
      dispPeaks.chL[i] = decay(dispPeaks.chL[i], state.ch[i].peakL);
      dispPeaks.chR[i] = decay(dispPeaks.chR[i], state.ch[i].peakR);
      if (dispPeaks.chL[i] >= dispPeaks.chHoldL[i]) {
        dispPeaks.chHoldL[i] = dispPeaks.chL[i];
        holdTimers.chL[i] = now + 900;
      } else if (now > holdTimers.chL[i]) {
        dispPeaks.chHoldL[i] *= 0.9;
      }
      if (dispPeaks.chR[i] >= dispPeaks.chHoldR[i]) {
        dispPeaks.chHoldR[i] = dispPeaks.chR[i];
        holdTimers.chR[i] = now + 900;
      } else if (now > holdTimers.chR[i]) {
        dispPeaks.chHoldR[i] *= 0.9;
      }
      const mc = md.ch[i];
      paint(mc.fillL, mc.holdL, mc.cFillL, dispPeaks.chL[i], dispPeaks.chHoldL[i]);
      paint(mc.fillR, mc.holdR, mc.cFillR, dispPeaks.chR[i], dispPeaks.chHoldR[i]);
      if (state.ch[i].peakL >= 250 || state.ch[i].peakR >= 250) {
        clipUntil.ch[i] = now + 500;
      }
      mc.clip?.classList.toggle('hidden', now > clipUntil.ch[i]);
    }
    dispPeaks.mstL = decay(dispPeaks.mstL, state.master.peakL);
    dispPeaks.mstR = decay(dispPeaks.mstR, state.master.peakR);
    if (dispPeaks.mstL >= dispPeaks.mstHoldL) { dispPeaks.mstHoldL = dispPeaks.mstL; holdTimers.mstL = now + 900; }
    else if (now > holdTimers.mstL) dispPeaks.mstHoldL *= 0.9;
    if (dispPeaks.mstR >= dispPeaks.mstHoldR) { dispPeaks.mstHoldR = dispPeaks.mstR; holdTimers.mstR = now + 900; }
    else if (now > holdTimers.mstR) dispPeaks.mstHoldR *= 0.9;
    paint(md.mst.fillL, md.mst.holdL, md.mst.cFillL, dispPeaks.mstL, dispPeaks.mstHoldL);
    paint(md.mst.fillR, md.mst.holdR, md.mst.cFillR, dispPeaks.mstR, dispPeaks.mstHoldR);

    if (now - lastDiagReqMs > 2000 && md.modalGlo && !md.modalGlo.classList.contains('hidden')) {
      lastDiagReqMs = now;
      transport.sendSyncReq();
    }
  }
  requestAnimationFrame(updateMetersLoop);
}

const MIDI_WHITE_KEYS = [0, 2, 4, 6, 7, 9, 11, 12, 14, 16, 18, 19, 21, 23, 24, 26];
const MIDI_BLACK_KEYS = [
  [1, 0], [3, 1], [5, 2], [8, 4], [10, 5], [13, 7], [15, 8], [17, 9], [20, 11], [22, 12], [25, 14],
];

function midiKeyToNote(portIdx, keyIdx) {
  const mp = state.midi.ports[portIdx];
  let note;
  if (mp.keyMode === 1) {
    const deg = MIDI_WHITE_KEYS.indexOf(keyIdx);
    if (deg < 0) return -1;
    note = vocDegToMidi(state.master.songRoot, state.master.songScale, mp.oct, deg);
  } else {
    note = 53 + keyIdx + mp.oct * 12;
  }
  return Math.max(0, Math.min(127, note));
}

function releaseAllMidiNotes() {
  if (!heldMidiNotes.size) return;
  const ap = state.midi.activePort;
  for (const [, note] of heldMidiNotes) {
    transport.sendParam(ap, PARAM_GROUP.MIDI, note, P_MIDI.NOTE, 0);
  }
  heldMidiNotes.clear();
  document.querySelectorAll('#midi-deck .midi-wkey.down, #midi-deck .midi-bkey.down')
    .forEach((el) => el.classList.remove('down'));
}

function syncMidiTopDot() {
  const anyConn = state.midi.ports.some((p) => p.connected);
  $('midi-top-dot')?.classList.toggle('live', anyConn);
  $('btn-midi-deck')?.classList.toggle('active', midiDeckOpen);
}

function renderMidiDeck() {
  const deck = $('midi-deck');
  if (!deck) return;
  syncMidiTopDot();
  deck.classList.toggle('hidden', !midiDeckOpen);
  if (!midiDeckOpen) return;

  const mm = state.midi;
  const ap = mm.activePort;
  const mp = mm.ports[ap];
  const esc = (s) => String(s || '').replace(/[&<>"]/g, '');
  const opt = (arr, sel, off = 0) =>
    arr.map((t, i) => `<option value="${i + off}" ${i + off === sel ? 'selected' : ''}>${t}</option>`).join('');

  const tabsHtml = mm.ports.map((p, i) => {
    const lbl = p.name ? esc(p.name) : (p.connected ? `USB P${i + 1}` : 'OPEN');
    return `<div class="midi-ptab ${i === ap ? 'active' : ''}" data-mport="${i}">
      <span class="dot ${p.connected ? 'on' : ''}"></span>
      <b>P${i + 1}</b><span>${lbl}</span>
      <span class="arm ${p.armed ? 'on' : ''}" data-marm="${i}" title="Toggle Layer target">LYR</span>
    </div>`;
  }).join('');

  const chOpts = Array.from({ length: 16 }, (_, i) => `CH ${i + 1}`);
  const cabOpts = Array.from({ length: 16 }, (_, i) => `C${i}`);
  const octOpts = ['-3 Oct', '-2 Oct', '-1 Oct', '0 Oct', '+1 Oct', '+2 Oct', '+3 Oct'];
  const tplOpts = '<option value="">Apply Template...</option>' +
    MIDI_TEMPLATES.map((t, i) => `<option value="${i}">${t.name}</option>`).join('');
  const banksHtml = MIDI_BANK_NAMES.map((bn, b) =>
    `<button class="${mm.bank === b ? 'active' : ''}" data-mbank="${b}">${b + 1}/4 ${bn}</button>`
  ).join('');

  let cardsHtml = '';
  if (mm.bank === 3) {
    cardsHtml = mm.ports.map((tp, pt) => {
      const idx = tp.multiCcIdx;
      const lbl = esc(tp.ccLbl[idx] || MIDI_DEF_CC_LBL[idx]);
      const cc = tp.ccNum[idx];
      const val = tp.ccVal[idx];
      const dname = tp.name ? esc(tp.name) : (tp.connected ? `PORT ${pt + 1}` : 'EMPTY');
      return `<div class="midi-cc-card">
        <div class="midi-cc-top">
          <span class="fx-code">P${pt + 1}</span>
          <strong style="flex:1">${dname}</strong>
          <span class="pill">${lbl} C${String(cc).padStart(3, '0')}</span>
          <span id="midi-val-m-${pt}" class="midi-cc-val">${val}</span>
        </div>
        <input type="range" min="0" max="127" value="${val}" data-mport-cc="${pt}" data-mslot="${idx}">
      </div>`;
    }).join('');
  } else {
    cardsHtml = [0, 1, 2, 3].map((k) => {
      const idx = mm.bank * 4 + k;
      const lbl = esc(mp.ccLbl[idx] || MIDI_DEF_CC_LBL[idx]);
      const cc = mp.ccNum[idx];
      const val = mp.ccVal[idx];
      const isMlt = mp.multiCcIdx === idx;
      return `<div class="midi-cc-card">
        <div class="midi-cc-top">
          <span class="fx-code">K${k + 1}</span>
          <input type="text" maxlength="4" class="midi-lbl-in" value="${lbl}" data-mlbl="${idx}" title="4-char label">
          <input type="number" min="0" max="127" class="midi-cc-num" value="${cc}" data-mccnum="${idx}" title="MIDI CC#">
          <button class="midi-mlt-btn ${isMlt ? 'on' : ''}" data-mmlt="${idx}" title="Assign to 4/4 MULTI bank">MLT</button>
          <span id="midi-val-${idx}" class="midi-cc-val">${val}</span>
        </div>
        <input type="range" min="0" max="127" value="${val}" data-mport-cc="${ap}" data-mslot="${idx}">
      </div>`;
    }).join('');
  }

  const wkeysHtml = MIDI_WHITE_KEYS.map((kIdx, wPos) => {
    const isMark = mp.keyMode === 1 ? (wPos % 7 === state.master.songRoot % 7) : (kIdx === 7 || kIdx === 19);
    const lbl = WHITE_KEY_LABELS[wPos] || '';
    return `<button type="button" class="midi-wkey ${isMark ? 'mark' : ''}" data-mkey="${kIdx}">${lbl}</button>`;
  }).join('');
  const bkeysHtml = MIDI_BLACK_KEYS.map(([kIdx, wPos]) => {
    const leftPct = (((wPos + 1) * 100) / 16 - 2.1).toFixed(2);
    return `<button type="button" class="midi-bkey" data-mkey="${kIdx}" style="left:${leftPct}%"></button>`;
  }).join('');

  const armedNames = mm.ports.map((p, i) => (p.armed ? `P${i + 1}` : '')).filter(Boolean).join('+') || `P${ap + 1}`;
  deck.innerHTML = `
    <div class="midi-hdr">
      <strong style="color:var(--cyan);margin-right:4px">USB-MIDI CTRL [SEQ]</strong>
      ${tabsHtml}
      <button id="midi-lyr-all" class="${mm.layerAll ? 'active' : ''}" title="Layer all connected MIDI ports">Layer All</button>
      <button id="midi-hold-btn" class="${mp.holdOn ? 'warn' : ''}" title="Latch active notes across target switches">Hold</button>
      <button id="midi-panic-btn" class="danger-btn" title="All Notes Off + All Sound Off on all 4 ports">Panic</button>
      <button id="midi-reset-btn" title="Reset current port CC map & routing">Reset P${ap + 1}</button>
      <span class="pill ok" style="margin-left:auto">TGT ${armedNames}</span>
    </div>
    <div class="midi-route">
      <label>CH <select id="midi-ch">${opt(chOpts, mp.ch)}</select></label>
      <label>Cable <select id="midi-cab">${opt(cabOpts, mp.cable)}</select></label>
      <label>Vel <input id="midi-vel" type="number" min="1" max="127" value="${mp.vel}"></label>
      <label>Oct <select id="midi-oct">${opt(octOpts, mp.oct, -3)}</select></label>
      <label>Keys <select id="midi-kmode"><option value="0" ${mp.keyMode === 0 ? 'selected' : ''}>CHR</option><option value="1" ${mp.keyMode === 1 ? 'selected' : ''}>SCL</option></select></label>
      <button id="midi-clk-en" class="${mp.clkEn ? 'active' : ''}">CLK ${mp.clkEn ? 'ON' : 'OFF'}</button>
      <label>PGM <input id="midi-pgm" type="number" min="0" max="127" placeholder="---" value="${mp.pgm === 255 ? '' : mp.pgm}"></label>
      <label>Preset <select id="midi-tpl">${tplOpts}</select></label>
    </div>
    <div class="midi-banks">${banksHtml}</div>
    <div class="midi-cc-grid">${cardsHtml}</div>
    <div class="midi-kbd">${wkeysHtml}${bkeysHtml}</div>`;

  deck.querySelectorAll('[data-mport]').forEach((el) => {
    el.onclick = (e) => {
      if (e.target.closest('[data-marm]')) return;
      const np = Number(el.dataset.mport);
      releaseAllMidiNotes();
      mm.activePort = np;
      mm.layerAll = false;
      mm.ports.forEach((pt, i) => { pt.armed = (i === np); });
      transport.sendParam(np, PARAM_GROUP.MIDI, 0, P_MIDI.ACTIVE_PORT, np);
      renderMidiDeck();
    };
  });
  deck.querySelectorAll('[data-marm]').forEach((el) => {
    el.onclick = (e) => {
      e.stopPropagation();
      const idx = Number(el.dataset.marm);
      const next = !mm.ports[idx].armed;
      mm.ports[idx].armed = next;
      if (!next && idx !== mm.activePort) mm.layerAll = false;
      transport.sendParam(idx, PARAM_GROUP.MIDI, 0, P_MIDI.LAYER_BIT, next ? 1 : 0);
      renderMidiDeck();
    };
  });
  $('midi-lyr-all').onclick = () => {
    mm.layerAll = !mm.layerAll;
    mm.ports.forEach((pt, idx) => { pt.armed = mm.layerAll ? pt.connected : (idx === ap); });
    transport.sendParam(ap, PARAM_GROUP.MIDI, 0, P_MIDI.LAYER_ALL, mm.layerAll ? 1 : 0);
    renderMidiDeck();
  };
  $('midi-hold-btn').onclick = () => {
    mp.holdOn = !mp.holdOn;
    transport.sendParam(ap, PARAM_GROUP.MIDI, 0, P_MIDI.HOLD, mp.holdOn ? 1 : 0);
    renderMidiDeck();
  };
  $('midi-panic-btn').onclick = () => {
    heldMidiNotes.clear();
    mm.ports.forEach((pt) => { pt.holdOn = false; });
    transport.sendParam(ap, PARAM_GROUP.MIDI, 0, P_MIDI.PANIC, 1);
    renderMidiDeck();
    showToast('MIDI Panic sent to all 4 ports');
  };
  $('midi-reset-btn').onclick = () => {
    Object.assign(mp, {
      holdOn: false, ch: 0, cable: 0, vel: 100, oct: 0, keyMode: 0, clkEn: true, pgm: 255, multiCcIdx: 0,
      ccNum: [...MIDI_DEF_CC_NUM], ccVal: [...MIDI_DEF_CC_VAL], ccLbl: [...MIDI_DEF_CC_LBL],
    });
    transport.sendParam(ap, PARAM_GROUP.MIDI, 0, P_MIDI.RESET, 1);
    renderMidiDeck();
  };
  $('midi-ch').onchange = (e) => {
    mp.ch = Number(e.target.value);
    transport.sendParam(ap, PARAM_GROUP.MIDI, 0, P_MIDI.CH, mp.ch);
  };
  $('midi-cab').onchange = (e) => {
    mp.cable = Number(e.target.value);
    transport.sendParam(ap, PARAM_GROUP.MIDI, 0, P_MIDI.CABLE, mp.cable);
  };
  $('midi-vel').onchange = (e) => {
    mp.vel = Math.max(1, Math.min(127, Number(e.target.value) || 100));
    e.target.value = String(mp.vel);
    transport.sendParam(ap, PARAM_GROUP.MIDI, 0, P_MIDI.VEL, mp.vel);
  };
  $('midi-oct').onchange = (e) => {
    mp.oct = Number(e.target.value);
    transport.sendParam(ap, PARAM_GROUP.MIDI, 0, P_MIDI.OCT, mp.oct);
  };
  $('midi-kmode').onchange = (e) => {
    mp.keyMode = Number(e.target.value);
    transport.sendParam(ap, PARAM_GROUP.MIDI, 0, P_MIDI.KEY_MODE, mp.keyMode);
    renderMidiDeck();
  };
  $('midi-clk-en').onclick = () => {
    mp.clkEn = !mp.clkEn;
    transport.sendParam(ap, PARAM_GROUP.MIDI, 0, P_MIDI.CLK_EN, mp.clkEn ? 1 : 0);
    renderMidiDeck();
  };
  $('midi-pgm').onchange = (e) => {
    if (e.target.value === '') return;
    mp.pgm = Math.max(0, Math.min(127, Number(e.target.value) | 0));
    e.target.value = String(mp.pgm);
    transport.sendParam(ap, PARAM_GROUP.MIDI, 0, P_MIDI.PGM, mp.pgm);
  };
  $('midi-tpl').onchange = (e) => {
    if (e.target.value === '') return;
    const tpl = MIDI_TEMPLATES[Number(e.target.value)];
    if (!tpl) return;
    tpl.cc.forEach((item, idx) => {
      mp.ccNum[idx] = item.cc;
      mp.ccLbl[idx] = item.lbl;
      transport.sendParam(ap, PARAM_GROUP.MIDI, idx, P_MIDI.CC_NUM, item.cc);
      transport.sendMidiLabel(ap, idx, item.lbl);
    });
    showToast(`Applied ${tpl.name} to P${ap + 1}`);
    renderMidiDeck();
  };
  deck.querySelectorAll('[data-mbank]').forEach((btn) => {
    btn.onclick = () => {
      mm.bank = Number(btn.dataset.mbank);
      transport.sendParam(ap, PARAM_GROUP.MIDI, 0, P_MIDI.BANK, mm.bank);
      renderMidiDeck();
    };
  });
  deck.querySelectorAll('[data-mlbl]').forEach((inp) => {
    inp.onchange = () => {
      const idx = Number(inp.dataset.mlbl);
      const clean = inp.value.toUpperCase().replace(/[^\x20-\x7e]/g, '').slice(0, 4) || MIDI_DEF_CC_LBL[idx];
      inp.value = clean;
      mp.ccLbl[idx] = clean;
      transport.sendMidiLabel(ap, idx, clean);
    };
  });
  deck.querySelectorAll('[data-mccnum]').forEach((inp) => {
    inp.onchange = () => {
      const idx = Number(inp.dataset.mccnum);
      const cc = Math.max(0, Math.min(127, Number(inp.value) | 0));
      inp.value = String(cc);
      mp.ccNum[idx] = cc;
      transport.sendParam(ap, PARAM_GROUP.MIDI, idx, P_MIDI.CC_NUM, cc);
    };
  });
  deck.querySelectorAll('[data-mmlt]').forEach((btn) => {
    btn.onclick = () => {
      const idx = Number(btn.dataset.mmlt);
      mp.multiCcIdx = idx;
      transport.sendParam(ap, PARAM_GROUP.MIDI, 0, P_MIDI.MULTI_IDX, idx);
      renderMidiDeck();
    };
  });
  deck.querySelectorAll('[data-mport-cc]').forEach((rng) => {
    const port = Number(rng.dataset.mportCc);
    const slot = Number(rng.dataset.mslot);
    const dkey = `midi-cc-${port}-${slot}`;
    const upd = (fin) => {
      const val = Number(rng.value);
      mm.ports[port].ccVal[slot] = val;
      const vEl = $(`midi-val-${slot}`) || $(`midi-val-m-${port}`);
      if (vEl) vEl.textContent = String(val);
      sendParamThrottled(dkey, port, PARAM_GROUP.MIDI, slot, P_MIDI.CC_VAL, val, fin);
    };
    rng.oninput = () => upd(false);
    rng.onchange = () => upd(true);
  });
  deck.querySelectorAll('[data-mkey]').forEach((keyEl) => {
    const keyIdx = Number(keyEl.dataset.mkey);
    const upFn = () => {
      const note = heldMidiNotes.get(keyIdx);
      if (note === undefined) return;
      heldMidiNotes.delete(keyIdx);
      keyEl.classList.remove('down');
      transport.sendParam(ap, PARAM_GROUP.MIDI, note, P_MIDI.NOTE, 0);
    };
    keyEl.addEventListener('pointerdown', (e) => {
      e.preventDefault();
      const note = midiKeyToNote(ap, keyIdx);
      if (note < 0 || heldMidiNotes.has(keyIdx)) return;
      heldMidiNotes.set(keyIdx, note);
      keyEl.classList.add('down');
      transport.sendParam(ap, PARAM_GROUP.MIDI, note, P_MIDI.NOTE, mp.vel);
    });
    keyEl.addEventListener('pointerup', upFn);
    keyEl.addEventListener('pointerleave', upFn);
    keyEl.addEventListener('pointercancel', upFn);
  });
}

function wireStaticControls() {
  const fillSelect = (sel, arr) => {
    sel.innerHTML = arr.map((lbl, idx) => `<option value="${idx}">${lbl}</option>`).join('');
  };
  fillSelect($('song-root'), VOC_ROOTS);
  fillSelect($('song-scale'), VOC_SCALES);

  // Connectivity
  $('btn-connect-ws').onclick = () => transport.connectWebSocket();
  $('btn-connect-midi').onclick = () => transport.connectWebMidi();
  $('btn-connect-ble').onclick = () => transport.connectBleMidi();
  window.addEventListener('online', () => transport.pokeReconnect());
  document.addEventListener('visibilitychange', () => {
    if (!document.hidden) transport.pokeReconnect();
  });
  const modalIds = ['modal-wifi', 'modal-glo', 'modal-docs'];
  const closeAllModals = (exceptId = null) => {
    for (const id of modalIds) {
      if (id !== exceptId) $(id)?.classList.add('hidden');
    }
  };
  const hasOpenModal = () => modalIds.some((id) => !$(id)?.classList.contains('hidden'));

  $('btn-wifi-open').onclick = () => {
    closeAllModals('modal-wifi');
    populateMidiPortSelectors();
    $('modal-wifi').classList.remove('hidden');
  };
  $('btn-wifi-close').onclick = () => $('modal-wifi').classList.add('hidden');
  $('btn-wifi-save').onclick = () => {
    const ssid = $('wifi-ssid').value.trim();
    const pass = $('wifi-pass').value;
    if (!ssid) return showToast('Enter Wi-Fi SSID');
    if (transport.sendWifiCreds(ssid, pass)) {
      showToast(`Sent Wi-Fi creds for "${ssid}"`);
      $('modal-wifi').classList.add('hidden');
    } else {
      showToast('Connect FM-1 first to provision Wi-Fi');
    }
  };
  $('btn-midi-apply').onclick = () => {
    transport.selectMidiPorts($('midi-out-sel').value, $('midi-in-sel').value);
  };

  // Global Header Controls
  $('btn-midi-deck').onclick = () => {
    midiDeckOpen = !midiDeckOpen;
    if (!midiDeckOpen) releaseAllMidiNotes();
    renderMidiDeck();
  };
  const setBpm = (nb) => {
    const bpm = Math.max(40, Math.min(240, nb | 0));
    state.master.bpm = bpm;
    $('bpm-val').value = String(bpm);
    markDirtyLocal();
    transport.sendParam(SCOPE.MASTER, PARAM_GROUP.STRIP, 0, P_STRIP.MST_BPM, bpm);
  };
  $('btn-bpm-dec').onclick = () => setBpm(state.master.bpm - 1);
  $('btn-bpm-inc').onclick = () => setBpm(state.master.bpm + 1);
  $('bpm-val').onchange = (e) => setBpm(Number(e.target.value));
  $('btn-tap').onclick = () => transport.sendParam(SCOPE.MASTER, PARAM_GROUP.ACTION, 0, P_ACT.TAP_TEMPO, 0);
  $('btn-clk-play').onclick = () => {
    state.master.bpmRunning = !state.master.bpmRunning;
    renderHeaderState();
    transport.sendParam(SCOPE.MASTER, PARAM_GROUP.ACTION, 0, P_ACT.MIDI_TRANSPORT, state.master.bpmRunning ? 1 : 0);
  };
  $('song-root').onchange = (e) => {
    state.master.songRoot = Number(e.target.value);
    markDirtyLocal();
    if (state.vocCh >= 0) renderChannelVocoder(state.vocCh);
    for (let k = 0; k < 4; k++) syncEffectiveKeyPills(k);
    transport.sendParam(SCOPE.MASTER, PARAM_GROUP.STRIP, 0, P_STRIP.MST_ROOT, state.master.songRoot);
  };
  $('song-scale').onchange = (e) => {
    state.master.songScale = Number(e.target.value);
    markDirtyLocal();
    if (state.vocCh >= 0) renderChannelVocoder(state.vocCh);
    for (let k = 0; k < 4; k++) syncEffectiveKeyPills(k);
    transport.sendParam(SCOPE.MASTER, PARAM_GROUP.STRIP, 0, P_STRIP.MST_SCALE, state.master.songScale);
  };
  $('btn-save').onclick = () => {
    if (transport.sendParam(SCOPE.SYS, PARAM_GROUP.ACTION, 0, P_ACT.SAVE, 0)) {
      state.saveDirty = false;
      renderHeaderState();
      showToast('Saved to FM-1 flash');
    } else {
      showToast('Not connected — connect FM-1 first');
    }
  };
  $('btn-clear-solos').onclick = () => {
    for (let k = 0; k < 4; k++) {
      if (state.ch[k].solo) {
        state.ch[k].solo = false;
        syncChannelBadgesOnly(k);
        syncBusCollapseDom(k);
        transport.sendParam(k, PARAM_GROUP.STRIP, 0, P_STRIP.SOLO, 0);
      }
    }
    markDirtyLocal();
    syncHeaderSoloButton();
    showToast('Solos cleared');
  };
  $('btn-toggle-all').onclick = () => {
    const anyOpen = !isBusCollapsed(SCOPE.MASTER) || [0, 1, 2, 3].some((i) => !isBusCollapsed(i));
    busManualCollapse.fill(anyOpen);
    syncAllBusCollapse();
  };

  // GLO & Diagnostics modal
  $('btn-glo-open').onclick = () => {
    closeAllModals('modal-glo');
    syncGloModalControls();
    transport.sendSyncReq();
    $('modal-glo').classList.remove('hidden');
  };
  $('btn-glo-close').onclick = () => $('modal-glo').classList.add('hidden');
  $('btn-diag-refresh').onclick = () => transport.sendSyncReq();
  $('glo-usb-role').onchange = (e) => {
    state.sys.usbRole = Number(e.target.value);
    transport.sendParam(SCOPE.SYS, PARAM_GROUP.GLO, 0, P_GLO.USB_ROLE, state.sys.usbRole);
  };
  $('glo-poll-mode').onchange = (e) => {
    state.sys.pollMode = Number(e.target.value);
    transport.sendParam(SCOPE.SYS, PARAM_GROUP.GLO, 0, P_GLO.POLL_MODE, state.sys.pollMode);
  };
  $('glo-wifi-mode').onchange = (e) => {
    state.sys.wifiMode = Number(e.target.value);
    transport.sendParam(SCOPE.SYS, PARAM_GROUP.GLO, 0, P_GLO.WIFI_MODE, state.sys.wifiMode);
  };
  $('glo-rescan').onclick = () => {
    transport.sendParam(SCOPE.SYS, PARAM_GROUP.ACTION, 0, P_ACT.USB_RESCAN, 0);
    showToast('USB Hub rescan triggered');
  };
  $('glo-ble-en').onclick = () => {
    state.sys.bleEnabled = !state.sys.bleEnabled;
    syncGloModalControls();
    transport.sendParam(SCOPE.SYS, PARAM_GROUP.GLO, 0, P_GLO.BLE_EN, state.sys.bleEnabled ? 1 : 0);
  };
  $('glo-midi-clk').onclick = () => {
    state.sys.midiClkOn = !state.sys.midiClkOn;
    syncGloModalControls();
    transport.sendParam(SCOPE.SYS, PARAM_GROUP.GLO, 0, P_GLO.MIDI_CLK, state.sys.midiClkOn ? 1 : 0);
  };
  $('glo-dac-out').onclick = () => {
    state.master.dacEnabled = !state.master.dacEnabled;
    syncGloModalControls();
    syncMasterBadgesOnly();
    transport.sendParam(SCOPE.MASTER, PARAM_GROUP.STRIP, 0, P_STRIP.MST_DAC, state.master.dacEnabled ? 1 : 0);
  };

  // Snapshot Export / Import JSON
  $('btn-snap-export').onclick = () => {
    const payload = { version: 1, ch: state.ch, master: state.master };
    const blob = new Blob([JSON.stringify(payload, null, 2)], { type: 'application/json' });
    const a = document.createElement('a');
    a.href = URL.createObjectURL(blob);
    a.download = `sum1-scene-${new Date().toISOString().slice(0, 19).replace(/[:T]/g, '-')}.json`;
    a.click();
    URL.revokeObjectURL(a.href);
  };
  $('btn-snap-import').onclick = () => $('file-snap-import').click();
  $('file-snap-import').onchange = async (e) => {
    const file = e.target.files?.[0];
    if (!file) return;
    const isEqDefault = (slot, f) =>
      Array.isArray(slot) && slot.length >= 4 && FX_META[f].defaults.every((d, idx) => slot[idx] === d);
    try {
      const data = JSON.parse(await file.text());
      if (!Array.isArray(data.ch) || !data.master) throw new Error('Invalid SUM-1 snapshot');
      const cmds = [];
      const queueFx = (scope, prevFx, nextFx, count) => {
        for (let f = 0; f < count; f++) {
          const prevDef = isEqDefault(prevFx[f], f);
          const nextDef = isEqDefault(nextFx[f], f);
          if (prevDef && nextDef) continue;
          if (nextDef) {
            cmds.push([scope, PARAM_GROUP.ACTION, f, P_ACT.RESET_FX, 0]);
          } else {
            for (let p = 0; p < 4; p++) {
              cmds.push([scope, PARAM_GROUP.FX, f, p, nextFx[f][p]]);
            }
          }
        }
      };

      for (let i = 0; i < 4; i++) {
        const sc = data.ch[i];
        if (!sc) continue;
        const prevFx = state.ch[i].fx.map((a) => [...a]);
        const cur = state.ch[i];
        cur.level = sc.level ?? cur.level;
        cur.pan = sc.pan ?? cur.pan;
        cur.mute = Boolean(sc.mute);
        cur.solo = Boolean(sc.solo);
        cur.fxBypass = Boolean(sc.fxBypass);
        cur.preDb = sc.preDb ?? cur.preDb;
        cur.inMode = sc.inMode ?? cur.inMode;
        cur.phaseInv = Boolean(sc.phaseInv);
        cur.lowCut = sc.lowCut ?? cur.lowCut;
        if (sc.eq) cur.eq = { ...cur.eq, ...sc.eq };
        if (sc.voc) cur.voc = { ...cur.voc, ...sc.voc };
        if (Array.isArray(sc.fx)) {
          for (let f = 0; f < 16; f++) {
            if (Array.isArray(sc.fx[f]) && sc.fx[f].length >= 4) cur.fx[f] = sc.fx[f].slice(0, 4);
          }
        }
        cmds.push([i, PARAM_GROUP.STRIP, 0, P_STRIP.LEVEL, cur.level]);
        cmds.push([i, PARAM_GROUP.STRIP, 0, P_STRIP.PAN, cur.pan]);
        cmds.push([i, PARAM_GROUP.STRIP, 0, P_STRIP.MUTE, cur.mute ? 1 : 0]);
        cmds.push([i, PARAM_GROUP.STRIP, 0, P_STRIP.SOLO, cur.solo ? 1 : 0]);
        cmds.push([i, PARAM_GROUP.STRIP, 0, P_STRIP.FX_BYP, cur.fxBypass ? 1 : 0]);
        cmds.push([i, PARAM_GROUP.IN, 0, P_IN.PRE_DB, cur.preDb]);
        cmds.push([i, PARAM_GROUP.IN, 0, P_IN.MODE, cur.inMode]);
        cmds.push([i, PARAM_GROUP.IN, 0, P_IN.PHASE, cur.phaseInv ? 1 : 0]);
        cmds.push([i, PARAM_GROUP.IN, 0, P_IN.LOWCUT, cur.lowCut]);
        cmds.push([i, PARAM_GROUP.EQ, 0, P_EQ.LOW, cur.eq.low]);
        cmds.push([i, PARAM_GROUP.EQ, 0, P_EQ.MID, cur.eq.mid]);
        cmds.push([i, PARAM_GROUP.EQ, 0, P_EQ.FRQ, cur.eq.frq]);
        cmds.push([i, PARAM_GROUP.EQ, 0, P_EQ.HI, cur.eq.hi]);
        cmds.push([i, PARAM_GROUP.VOC, 0, P_VOC.MIX, cur.voc.mix]);
        cmds.push([i, PARAM_GROUP.VOC, 0, P_VOC.CARRIER, cur.voc.carrier]);
        cmds.push([i, PARAM_GROUP.VOC, 0, P_VOC.ROOT, cur.voc.root]);
        cmds.push([i, PARAM_GROUP.VOC, 0, P_VOC.SCALE, cur.voc.scale]);
        cmds.push([i, PARAM_GROUP.VOC, 0, P_VOC.CHORD, cur.voc.chord]);
        cmds.push([i, PARAM_GROUP.VOC, 0, P_VOC.OCTAVE, cur.voc.octave]);
        cmds.push([i, PARAM_GROUP.VOC, 0, P_VOC.FORMANT, cur.voc.formant]);
        cmds.push([i, PARAM_GROUP.VOC, 0, P_VOC.RELEASE, cur.voc.release]);
        cmds.push([i, PARAM_GROUP.VOC, 0, P_VOC.KEY_OVR, cur.voc.keyOvr ? 1 : 0]);
        queueFx(i, prevFx, cur.fx, 16);
        syncChannelStripDom(i);
        syncFxPillsDom(i);
        renderBusFxCards(i);
        renderChannelVocoder(i);
        syncBusCollapseDom(i);
      }

      const prevMstFx = state.master.fx.map((a) => [...a]);
      const dm = data.master;
      const m = state.master;
      m.vol = dm.vol ?? m.vol;
      m.trim = dm.trim ?? m.trim;
      m.pan = dm.pan ?? m.pan;
      m.mute = Boolean(dm.mute);
      m.fxBypass = Boolean(dm.fxBypass);
      m.fadeOut = Boolean(dm.fadeOut);
      m.lim = dm.lim ?? m.lim;
      m.mono = Boolean(dm.mono);
      m.songRoot = dm.songRoot ?? m.songRoot;
      m.songScale = dm.songScale ?? m.songScale;
      m.bpm = dm.bpm ?? m.bpm;
      if (dm.eq) m.eq = { ...m.eq, ...dm.eq };
      if (dm.duck) m.duck = { ...m.duck, ...dm.duck };
      if (Array.isArray(dm.fx)) {
        for (let f = 0; f < 13; f++) {
          if (Array.isArray(dm.fx[f]) && dm.fx[f].length >= 4) m.fx[f] = dm.fx[f].slice(0, 4);
        }
      }
      cmds.push([SCOPE.MASTER, PARAM_GROUP.STRIP, 0, P_STRIP.LEVEL, m.vol]);
      cmds.push([SCOPE.MASTER, PARAM_GROUP.STRIP, 0, P_STRIP.PAN, m.pan]);
      cmds.push([SCOPE.MASTER, PARAM_GROUP.STRIP, 0, P_STRIP.MUTE, m.mute ? 1 : 0]);
      cmds.push([SCOPE.MASTER, PARAM_GROUP.STRIP, 0, P_STRIP.MST_TRIM, m.trim]);
      cmds.push([SCOPE.MASTER, PARAM_GROUP.STRIP, 0, P_STRIP.MST_LIM, m.lim]);
      cmds.push([SCOPE.MASTER, PARAM_GROUP.STRIP, 0, P_STRIP.MST_MONO, m.mono ? 1 : 0]);
      cmds.push([SCOPE.MASTER, PARAM_GROUP.STRIP, 0, P_STRIP.MST_ROOT, m.songRoot]);
      cmds.push([SCOPE.MASTER, PARAM_GROUP.STRIP, 0, P_STRIP.MST_SCALE, m.songScale]);
      cmds.push([SCOPE.MASTER, PARAM_GROUP.STRIP, 0, P_STRIP.MST_BPM, m.bpm]);
      cmds.push([SCOPE.MASTER, PARAM_GROUP.STRIP, 0, P_STRIP.FX_BYP, m.fxBypass ? 1 : 0]);
      cmds.push([SCOPE.MASTER, PARAM_GROUP.STRIP, 0, P_STRIP.MST_FADE, m.fadeOut ? 1 : 0]);
      cmds.push([SCOPE.MASTER, PARAM_GROUP.EQ, 0, P_EQ.LOW, m.eq.low]);
      cmds.push([SCOPE.MASTER, PARAM_GROUP.EQ, 0, P_EQ.MID, m.eq.mid]);
      cmds.push([SCOPE.MASTER, PARAM_GROUP.EQ, 0, P_EQ.FRQ, m.eq.frq]);
      cmds.push([SCOPE.MASTER, PARAM_GROUP.EQ, 0, P_EQ.HI, m.eq.hi]);
      cmds.push([SCOPE.MASTER, PARAM_GROUP.DUCK, 0, P_DUCK.SRC, m.duck.src]);
      cmds.push([SCOPE.MASTER, PARAM_GROUP.DUCK, 0, P_DUCK.DEP, m.duck.dep]);
      cmds.push([SCOPE.MASTER, PARAM_GROUP.DUCK, 0, P_DUCK.THR, m.duck.thr]);
      cmds.push([SCOPE.MASTER, PARAM_GROUP.DUCK, 0, P_DUCK.REL, m.duck.rel]);
      queueFx(SCOPE.MASTER, prevMstFx, m.fx, 13);

      markDirtyLocal();
      syncMasterStripDom();
      syncFxPillsDom(SCOPE.MASTER);
      renderBusFxCards(SCOPE.MASTER);
      renderHeaderState();
      for (let k = 0; k < 4; k++) syncEffectiveKeyPills(k);
      syncBusCollapseDom(SCOPE.MASTER);

      for (let idx = 0; idx < cmds.length; idx++) {
        const [sc, g, sl, p, v] = cmds[idx];
        transport.sendParam(sc, g, sl, p, v);
        if (transport.mode === 'BLE' && ((idx + 1) % 4 === 0)) {
          await new Promise((r) => setTimeout(r, 15));
        }
      }
      showToast('Scene snapshot loaded');
    } catch (err) {
      showToast(`Import error: ${err?.message || err}`);
    }
    e.target.value = '';
  };

  // User Guide Modal
  $('btn-docs-open').onclick = () => {
    closeAllModals('modal-docs');
    $('modal-docs').classList.remove('hidden');
  };
  $('btn-docs-close').onclick = () => $('modal-docs').classList.add('hidden');
  $('docs-search').oninput = (e) => {
    const q = e.target.value.trim().toLowerCase();
    $('docs-body').querySelectorAll('section').forEach((sec) => {
      sec.classList.toggle('hidden', q !== '' && !sec.textContent.toLowerCase().includes(q));
    });
  };
  document.addEventListener('pointerdown', (e) => {
    if (!hasOpenModal()) return;
    if (e.target.closest('.modal,.modal-docs,#btn-wifi-open,#btn-glo-open,#btn-docs-open')) return;
    closeAllModals();
  });
  window.addEventListener('blur', () => {
    releaseAllVocKeys();
    releaseAllMidiNotes();
  });
  document.addEventListener('keydown', (e) => {
    if ((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === 's') {
      e.preventDefault();
      $('btn-save')?.click();
      return;
    }
    if (e.key === 'Escape') {
      closeAllModals();
      return;
    }
    if (e.target.matches('input,select,textarea')) return;
    if (e.key === '?') {
      const opening = $('modal-docs').classList.contains('hidden');
      closeAllModals('modal-docs');
      $('modal-docs').classList.toggle('hidden', !opening);
      return;
    }
    if (e.ctrlKey || e.metaKey || e.altKey) return;
    if (e.code === 'Space') {
      e.preventDefault();
      $('btn-clk-play')?.click();
      return;
    }
    if (state.vocCh >= 0 && !hasOpenModal() && !e.repeat) {
      const vk = VOC_QWERTY[e.key.toLowerCase()];
      if (vk !== undefined) {
        e.preventDefault();
        setVocWhiteKeyHeld(state.vocCh, vk, true);
        return;
      }
    }
    if (state.vocCh < 0 && e.key.toLowerCase() === 't') {
      $('btn-tap')?.click();
      return;
    }
    if (e.key >= '0' && e.key <= '4') {
      selectScope(e.key === '0' ? SCOPE.MASTER : Number(e.key) - 1);
    }
  });
  document.addEventListener('keyup', (e) => {
    if (state.vocCh < 0 || e.target.matches('input,select,textarea')) return;
    const vk = VOC_QWERTY[e.key.toLowerCase()];
    if (vk !== undefined) setVocWhiteKeyHeld(state.vocCh, vk, false);
  });
}

function boot() {
  buildChannelStrips();
  wireStaticControls();
  renderHeaderState();
  updateMetersLoop();
  if (typeof location !== 'undefined' && /^https?:/.test(location.protocol)) {
    transport.connectWebSocket();
  }
}

if (document.readyState === 'loading') {
  document.addEventListener('DOMContentLoaded', boot);
} else {
  boot();
}
