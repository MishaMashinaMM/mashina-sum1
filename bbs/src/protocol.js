// SUM-1 Binary Control Protocol, 7-bit SysEx Codec & Parameter Metadata
// Exact wire-compatible mirror of src/core/s1_proto.c

export const PKT_MAGIC_0 = 0x53; // 'S'
export const PKT_MAGIC_1 = 0x31; // '1'
export const PKT_VERSION = 0x01;

export const SYSEX_MFR = 0x7d;
export const SYSEX_ID_0 = 0x53; // 'S'
export const SYSEX_ID_1 = 0x31; // '1'

export const SCOPE = {
  SYS: -2,
  MASTER: -1,
};

export const PKT_TYPE = {
  METERS: 0x01,
  PARAM_SET: 0x02,
  BUS_SNAPSHOT: 0x03,
  SYNC_REQ: 0x04,
  SYS_DIAG: 0x05,
  WIFI_PROVISION: 0x06,
  PING: 0x07,
  PONG: 0x08,
  MIDI_SNAPSHOT: 0x09,
  MIDI_LABEL: 0x0a,
};

export const PARAM_GROUP = {
  STRIP: 0,
  IN: 1,
  FX: 2,
  VOC: 3,
  GLO: 4,
  ACTION: 5,
  EQ: 6,
  DUCK: 7,
  MIDI: 8,
};

export const P_STRIP = {
  LEVEL: 0,
  PAN: 1,
  MUTE: 2,
  SOLO: 3,
  MST_TRIM: 3,
  MST_LIM: 4,
  MST_MONO: 5,
  MST_DAC: 6,
  MST_ROOT: 7,
  MST_SCALE: 8,
  MST_BPM: 9,
  FX_BYP: 10,
  MST_FADE: 11,
};

export const P_IN = {
  PRE_DB: 0,
  MODE: 1,
  PHASE: 2,
  LOWCUT: 3,
};

export const P_EQ = {
  LOW: 0,
  MID: 1,
  FRQ: 2,
  HI: 3,
};

export const P_DUCK = {
  SRC: 0,
  DEP: 1,
  THR: 2,
  REL: 3,
};

export const P_VOC = {
  ENABLE: 0,
  MIX: 1,
  CARRIER: 2,
  ROOT: 3,
  SCALE: 4,
  CHORD: 5,
  OCTAVE: 6,
  FORMANT: 7,
  RELEASE: 8,
  KEY_OVR: 9,
  HOLD: 10,
  WKEYS: 11,
};

export const P_GLO = {
  USB_ROLE: 0,
  POLL_MODE: 1,
  WIFI_MODE: 2,
  MIDI_CLK: 3,
  BLE_EN: 4,
};

export const P_ACT = {
  SAVE: 0,
  USB_RESCAN: 1,
  RESET_FX: 2,
  RESET_BUS: 3,
  TAP_TEMPO: 4,
  MIDI_TRANSPORT: 5,
  FOCUS: 6,
};

export const P_MIDI = {
  CH: 0,
  CABLE: 1,
  VEL: 2,
  OCT: 3,
  KEY_MODE: 4,
  CLK_EN: 5,
  PGM: 6,
  HOLD: 7,
  LAYER_BIT: 8,
  LAYER_ALL: 9,
  ACTIVE_PORT: 10,
  BANK: 11,
  MULTI_IDX: 12,
  CC_NUM: 13,
  CC_VAL: 14,
  NOTE: 15,
  PANIC: 16,
  RESET: 17,
};

export const MIDI_BANK_NAMES = ['SYNTH', 'MOD/FX', 'MIX/USR', 'MULTI'];
export const MIDI_DEF_CC_NUM = [74, 71, 73, 72, 1, 11, 91, 93, 7, 10, 64, 75];
export const MIDI_DEF_CC_VAL = [96, 24, 16, 48, 0, 127, 32, 0, 100, 64, 0, 64];
export const MIDI_DEF_CC_LBL = ['CUT', 'RES', 'ATK', 'REL', 'MOD', 'EXP', 'REV', 'CHO', 'VOL', 'PAN', 'SUS', 'BRT'];

export const MIDI_TEMPLATES = [
  {
    name: 'Generic Synth',
    cc: [
      { cc: 74, lbl: 'CUT' }, { cc: 71, lbl: 'RES' }, { cc: 73, lbl: 'ATK' }, { cc: 72, lbl: 'REL' },
      { cc: 1,  lbl: 'MOD' }, { cc: 11, lbl: 'EXP' }, { cc: 91, lbl: 'REV' }, { cc: 93, lbl: 'CHO' },
      { cc: 7,  lbl: 'VOL' }, { cc: 10, lbl: 'PAN' }, { cc: 64, lbl: 'SUS' }, { cc: 75, lbl: 'BRT' },
    ],
  },
  {
    name: 'Roland Boutique / S-1',
    cc: [
      { cc: 74, lbl: 'CUT' }, { cc: 71, lbl: 'RES' }, { cc: 73, lbl: 'ATK' }, { cc: 72, lbl: 'REL' },
      { cc: 3,  lbl: 'LFO' }, { cc: 13, lbl: 'SUB' }, { cc: 91, lbl: 'REV' }, { cc: 92, lbl: 'DLY' },
      { cc: 7,  lbl: 'VOL' }, { cc: 75, lbl: 'DCY' }, { cc: 79, lbl: 'ENV' }, { cc: 5,  lbl: 'PRT' },
    ],
  },
  {
    name: 'Korg Volca / NTS',
    cc: [
      { cc: 43, lbl: 'CUT' }, { cc: 44, lbl: 'RES' }, { cc: 49, lbl: 'EGA' }, { cc: 50, lbl: 'EGD' },
      { cc: 41, lbl: 'LFR' }, { cc: 42, lbl: 'LFI' }, { cc: 35, lbl: 'RVB' }, { cc: 34, lbl: 'DLY' },
      { cc: 7,  lbl: 'VOL' }, { cc: 53, lbl: 'OSC' }, { cc: 54, lbl: 'SHP' }, { cc: 48, lbl: 'EGI' },
    ],
  },
  {
    name: 'Elektron Digitakt/tone',
    cc: [
      { cc: 74, lbl: 'FLT' }, { cc: 75, lbl: 'RES' }, { cc: 78, lbl: 'ATK' }, { cc: 80, lbl: 'REL' },
      { cc: 102, lbl: 'LFO' }, { cc: 85, lbl: 'DLY' }, { cc: 86, lbl: 'RVB' }, { cc: 82, lbl: 'OVR' },
      { cc: 95, lbl: 'LVL' }, { cc: 10, lbl: 'PAN' }, { cc: 70, lbl: 'TUN' }, { cc: 79, lbl: 'DCY' },
    ],
  },
  {
    name: 'GM / Organ Drawbar',
    cc: [
      { cc: 12, lbl: 'DR1' }, { cc: 13, lbl: 'DR2' }, { cc: 14, lbl: 'DR3' }, { cc: 15, lbl: 'DR4' },
      { cc: 1,  lbl: 'ROT' }, { cc: 11, lbl: 'EXP' }, { cc: 91, lbl: 'RVB' }, { cc: 93, lbl: 'CHO' },
      { cc: 7,  lbl: 'VOL' }, { cc: 10, lbl: 'PAN' }, { cc: 64, lbl: 'SUS' }, { cc: 74, lbl: 'BRT' },
    ],
  },
];

export const IN_MODES = ['ST', 'L', 'R', 'L+R'];
export const LOW_CUTS = ['OFF', '80Hz', '120Hz', '180Hz'];
export const VOC_CARRIERS = ['SAW', 'SUB', 'SUP', 'PLS', 'SQR', 'SYN', 'WHS'];
export const VOC_ROOTS = ['C', 'C#', 'D', 'D#', 'E', 'F', 'F#', 'G', 'G#', 'A', 'A#', 'B'];
export const VOC_SCALES = ['CHR', 'MAJ', 'MIN', 'DOR', 'MIX', 'PMJ', 'PMN', 'BLU'];
export const VOC_CHORDS = ['OFF', 'OCT', '5TH', 'TRI', '7TH', 'SS2', 'SS4'];
export const CHO_VOICINGS = ['UNI', 'OCT', '3RD', '5TH', 'TRI', '7TH', 'OPN', 'SUB'];
export const EQ_FRQ_LABELS = ['250H', '301H', '362H', '435H', '524H', '630H', '758H', '912H', '1.1K', '1.3K', '1.6K', '1.9K', '2.3K', '2.8K', '3.3K', '4.0K'];
export const WHITE_KEY_LABELS = ['F3', 'G3', 'A3', 'B3', 'C4', 'D4', 'E4', 'F4', 'G4', 'A4', 'B4', 'C5', 'D5', 'E5', 'F5', 'G5'];

export const FX_META = [
  { id: 0,  name: 'LPF',     shortName: 'Low-Pass',  fullName: 'Low-Pass Filter',     tag: 'LP', chOnly: false, params: ['AMT', 'RES', 'DRV', 'MIX'], paramLabels: ['Amount [AMT]', 'Resonance [RES]', 'Drive [DRV]', 'Mix [MIX]'],          defaults: [0, 48, 0, 255],    desc: 'Low-Pass Filter' },
  { id: 1,  name: 'HPF',     shortName: 'High-Pass', fullName: 'High-Pass Filter',    tag: 'HP', chOnly: false, params: ['AMT', 'SLP', 'AIR', 'MIX'], paramLabels: ['Amount [AMT]', 'Slope [SLP]', 'Air [AIR]', 'Mix [MIX]'],                defaults: [0, 64, 0, 255],    desc: 'High-Pass Filter' },
  { id: 2,  name: 'CRUSH',   shortName: 'Bitcrush',  fullName: 'Bitcrush',            tag: 'CR', chOnly: false, params: ['AMT', 'BIT', 'DEC', 'TON'], paramLabels: ['Amount [AMT]', 'Bit Depth [BIT]', 'Decimate [DEC]', 'Tone [TON]'],       defaults: [0, 150, 80, 200],  desc: 'Bitcrush & Decimate' },
  { id: 3,  name: 'DRIVE',   shortName: 'Overdrive', fullName: 'Overdrive',           tag: 'DR', chOnly: false, params: ['AMT', 'TON', 'ASY', 'MIX'], paramLabels: ['Amount [AMT]', 'Tone [TON]', 'Asymmetry [ASY]', 'Mix [MIX]'],          defaults: [0, 180, 64, 255],  desc: 'Warm Overdrive' },
  { id: 4,  name: 'GATE',    shortName: 'Gate',      fullName: 'Rhythmic Gate',       tag: 'GT', chOnly: false, params: ['AMT', 'DIV', 'DTY', 'SMH'], paramLabels: ['Amount [AMT]', 'Division [DIV]', 'Duty [DTY]', 'Smooth [SMH]'],        defaults: [0, 128, 128, 64],  desc: 'BPM Rhythmic Gate' },
  { id: 5,  name: 'TREM',    shortName: 'Tremolo',   fullName: 'Auto-Pan / Tremolo',  tag: 'TR', chOnly: false, params: ['AMT', 'DIV', 'PAN', 'SHP'], paramLabels: ['Amount [AMT]', 'Division [DIV]', 'Pan Depth [PAN]', 'Shape [SHP]'],    defaults: [0, 96, 220, 32],   desc: 'BPM Auto-Pan / Trem' },
  { id: 6,  name: 'MONO',    shortName: 'Mono',      fullName: 'Mono / Width',        tag: 'MN', chOnly: false, params: ['AMT', 'BAS', 'BAL', 'SID'], paramLabels: ['Amount [AMT]', 'Bass Mono [BAS]', 'Balance [BAL]', 'Side Width [SID]'], defaults: [0, 128, 128, 128], desc: 'Mono / Width' },
  { id: 7,  name: 'KILL',    shortName: 'Kill',      fullName: 'Band Kill',           tag: 'KL', chOnly: false, params: ['AMT', 'MOD', 'FRQ', 'MIX'], paramLabels: ['Amount [AMT]', 'Band Mode [MOD]', 'Frequency [FRQ]', 'Mix [MIX]'],      defaults: [0, 0, 128, 255],   desc: 'Band Kill / DJ Cut' },
  { id: 8,  name: 'ECHO',    shortName: 'Echo',      fullName: 'Dub Echo',            tag: 'EC', chOnly: false, params: ['SND', 'DIV', 'FBK', 'TON'], paramLabels: ['Send [SND]', 'Division [DIV]', 'Feedback [FBK]', 'Tone [TON]'],        defaults: [0, 128, 145, 150], desc: 'BPM Dub Echo Send' },
  { id: 9,  name: 'REVERB',  shortName: 'Reverb',    fullName: 'Reverb',              tag: 'RV', chOnly: false, params: ['SND', 'DEC', 'DMP', 'PRE'], paramLabels: ['Send [SND]', 'Decay [DEC]', 'Damping [DMP]', 'Pre-Delay [PRE]'],      defaults: [0, 150, 128, 48],  desc: 'Stereo Reverb Send' },
  { id: 10, name: 'COMP',    shortName: 'Comp',      fullName: 'Compressor / Pump',   tag: 'CP', chOnly: false, params: ['AMT', 'THR', 'PMP', 'MUP'], paramLabels: ['Amount [AMT]', 'Threshold [THR]', 'Pump [PMP]', 'Makeup [MUP]'],       defaults: [0, 128, 0, 64],    desc: 'Compressor / Pump' },
  { id: 11, name: 'PHASER',  shortName: 'Phaser',    fullName: 'Phaser',              tag: 'PH', chOnly: false, params: ['AMT', 'RAT', 'FBK', 'CLR'], paramLabels: ['Amount [AMT]', 'Rate [RAT]', 'Feedback [FBK]', 'Color [CLR]'],         defaults: [0, 64, 128, 128],  desc: '4-Stage Phaser' },
  { id: 12, name: 'STUT',    shortName: 'Stutter',   fullName: 'Beat Stutter',        tag: 'ST', chOnly: false, params: ['AMT', 'DIV', 'PIT', 'DEC'], paramLabels: ['Amount [AMT]', 'Division [DIV]', 'Pitch [PIT]', 'Decay [DEC]'],        defaults: [0, 128, 128, 48],  desc: 'BPM Beat Stutter' },
  { id: 13, name: 'TUNE',    shortName: 'Tune',      fullName: 'Auto-Tune',           tag: 'TN', chOnly: true,  params: ['MIX', 'SPD', 'HUM', 'FLX'], paramLabels: ['Mix [MIX]', 'Speed [SPD]', 'Humanize [HUM]', 'Flex [FLX]'],           defaults: [0, 38, 64, 96],    desc: 'Auto-Tune (Ch Only)' },
  { id: 14, name: 'CHOIR',   shortName: 'Choir',     fullName: '4-Voice Choir',       tag: 'CH', chOnly: true,  params: ['MIX', 'VOI', 'SPR', 'MOD'], paramLabels: ['Mix [MIX]', 'Voicing [VOI]', 'Spread [SPR]', 'Modulation [MOD]'],      defaults: [0, 128, 160, 96],  desc: '4-Voice Choir (Ch Only)' },
  { id: 15, name: 'ANTI-FB', shortName: 'Anti-FB',   fullName: 'Anti-Feedback',       tag: 'FB', chOnly: true,  params: ['AMT', 'GAT', 'SHF', 'HPF'], paramLabels: ['Amount [AMT]', 'Noise Gate [GAT]', 'Freq Shift [SHF]', 'High-Pass [HPF]'], defaults: [0, 96, 128, 110], desc: 'Anti-Feedback (Ch Only)' },
];

export function formatFxParam(fxId, paramIdx, val) {
  const v = Math.max(0, Math.min(255, val | 0));
  if ((fxId === 4 || fxId === 12) && paramIdx === 1) {
    return ['1/4', '1/8', '1/16', '1/32'][v >> 6];
  }
  if (fxId === 5 && paramIdx === 1) {
    return ['1/2', '1/4', '1/8', '1/16'][v >> 6];
  }
  if (fxId === 7 && paramIdx === 1) {
    return ['FULL', 'LOW', 'MID', 'HI'][v >> 6];
  }
  if (fxId === 8 && paramIdx === 1) {
    if (v < 51) return '1/16';
    if (v < 102) return '1/12';
    if (v < 153) return '1/8';
    if (v < 204) return '3/16';
    return '1/4';
  }
  if (fxId === 9 && paramIdx === 3) {
    const ms = Math.floor((v * 45 + 127) / 255);
    return `${ms}ms`;
  }
  if (fxId === 11 && paramIdx === 1) {
    const tenths = 1 + Math.floor((v * 59 + 127) / 255);
    return `${Math.floor(tenths / 10)}.${tenths % 10}H`;
  }
  if (fxId === 12 && paramIdx === 2) {
    const tenths = v < 128
      ? (5 + Math.floor((v * 5 + 64) / 128))
      : (10 + Math.floor(((v - 128) * 10 + 63) / 127));
    return `${Math.floor(tenths / 10)}.${tenths % 10}x`;
  }
  if (fxId === 13 && paramIdx === 1) {
    const ms = Math.floor((v * 100 + 127) / 255);
    return `${ms}ms`;
  }
  if (fxId === 14 && paramIdx === 1) {
    return CHO_VOICINGS[v >> 5] || 'TRI';
  }
  if (fxId === 15 && paramIdx === 2) {
    const tenths = Math.floor((v * 120 + 127) / 255);
    return `+${Math.floor(tenths / 10)}.${tenths % 10}`;
  }
  return `${Math.floor((v * 100 + 127) / 255)}%`;
}

export function formatPan(pan) {
  const p = Math.max(-64, Math.min(64, pan | 0));
  if (p === 0) return 'C';
  if (p < 0) return `L${Math.floor((-p * 100 + 32) / 64)}`;
  return `R${Math.floor((p * 100 + 32) / 64)}`;
}

export function formatEqFrq(frq) {
  const v = Math.max(0, Math.min(255, frq | 0));
  return EQ_FRQ_LABELS[v >> 4] || '1.1K';
}

export function formatDuckRel(rel) {
  const v = Math.max(0, Math.min(255, rel | 0));
  const ms = 50 + Math.floor((v * 1450 + 127) / 255);
  if (ms >= 1000) {
    const t = Math.floor((ms + 50) / 100);
    return `${Math.floor(t / 10)}.${t % 10}s`;
  }
  return `${ms}ms`;
}

export function createDefaultState() {
  const mkFx = (cnt) => Array.from({ length: cnt }, (_, i) => [...FX_META[i].defaults]);
  const mkCh = () => ({
    active: false,
    level: 200,
    pan: 0,
    mute: false,
    solo: false,
    fxBypass: false,
    preDb: 0,
    inMode: 0,
    phaseInv: false,
    lowCut: 0,
    eq: { low: 0, mid: 0, frq: 128, hi: 0 },
    srcRate: 0,
    srcChannels: 0,
    srcSubframe: 0,
    hubPort: 0,
    peakL: 0,
    peakR: 0,
    voc: {
      mix: 255,
      carrier: 0,
      root: 0,
      scale: 1,
      chord: 0,
      octave: 0,
      formant: 0,
      release: 64,
      keyOvr: false,
    },
    fx: mkFx(16),
  });
  return {
    selectedScope: SCOPE.MASTER,
    focusedFx: 0,
    kMode: 0,
    ch: [mkCh(), mkCh(), mkCh(), mkCh()],
    master: {
      vol: 200,
      trim: 200,
      pan: 0,
      mute: false,
      dacEnabled: true,
      fxBypass: false,
      fadeOut: false,
      lim: 0,
      mono: false,
      songRoot: 0,
      songScale: 1,
      bpm: 120,
      bpmRunning: false,
      beatPhase: 0,
      peakL: 0,
      peakR: 0,
      clip: false,
      eq: { low: 0, mid: 0, frq: 128, hi: 0 },
      duck: { src: 0, dep: 128, thr: 96, rel: 96 },
      fx: mkFx(13),
    },
    vocCh: -1,
    vocHold: false,
    vocNotes: [0, 0, 0, 0],
    tuner: null,
    saveDirty: false,
    sys: {
      usbRole: 0,
      pollMode: 1,
      wifiMode: 1,
      wifiLink: 0,
      wifiRssi: 0,
      midiClkOn: true,
      bleEnabled: false,
      usbInHost: true,
      batteryPct: 85,
    },
    diag: null,
    midi: {
      activePort: 0,
      bank: 0,
      layerAll: false,
      ports: Array.from({ length: 4 }, (_, i) => ({
        connected: false,
        name: '',
        armed: i === 0,
        holdOn: false,
        ch: 0,
        cable: 0,
        vel: 100,
        oct: 0,
        keyMode: 0,
        clkEn: true,
        pgm: 255,
        multiCcIdx: 0,
        ccNum: [...MIDI_DEF_CC_NUM],
        ccVal: [...MIDI_DEF_CC_VAL],
        ccLbl: [...MIDI_DEF_CC_LBL],
      })),
    },
  };
}

export function crc16(bytes, len = bytes.length) {
  let crc = 0xffff;
  for (let i = 0; i < len; i++) {
    crc ^= bytes[i] << 8;
    for (let b = 0; b < 8; b++) {
      crc = (crc & 0x8000) ? (((crc << 1) ^ 0x1021) & 0xffff) : ((crc << 1) & 0xffff);
    }
  }
  return crc;
}

export function verifyPacketCrc(buf) {
  if (!buf || buf.length < 6) return false;
  if (buf[0] !== PKT_MAGIC_0 || buf[1] !== PKT_MAGIC_1 || buf[2] !== PKT_VERSION) return false;
  const dv = new DataView(buf.buffer, buf.byteOffset, buf.byteLength);
  return crc16(buf, buf.length - 2) === dv.getUint16(buf.length - 2, true);
}

export function sysexEncode(raw) {
  const out = [0xf0, SYSEX_MFR, SYSEX_ID_0, SYSEX_ID_1];
  for (let i = 0; i < raw.length; i += 7) {
    const chunk = Math.min(7, raw.length - i);
    let msbs = 0;
    for (let j = 0; j < chunk; j++) {
      if (raw[i + j] & 0x80) msbs |= (1 << j);
    }
    out.push(msbs);
    for (let j = 0; j < chunk; j++) out.push(raw[i + j] & 0x7f);
  }
  out.push(0xf7);
  return new Uint8Array(out);
}

export function sysexDecode(sx) {
  if (!sx || sx.length < 5) return null;
  if (sx[0] !== 0xf0 || sx[1] !== SYSEX_MFR || sx[2] !== SYSEX_ID_0 || sx[3] !== SYSEX_ID_1 || sx[sx.length - 1] !== 0xf7) {
    return null;
  }
  const out = [];
  let i = 4;
  const end = sx.length - 1;
  while (i < end) {
    const msbs = sx[i++];
    const chunk = Math.min(7, end - i);
    for (let j = 0; j < chunk; j++) {
      let b = sx[i++];
      if (msbs & (1 << j)) b |= 0x80;
      out.push(b);
    }
  }
  return new Uint8Array(out);
}

export function packSimple(pktType) {
  const buf = new Uint8Array(6);
  buf[0] = PKT_MAGIC_0;
  buf[1] = PKT_MAGIC_1;
  buf[2] = PKT_VERSION;
  buf[3] = pktType & 0xff;
  new DataView(buf.buffer).setUint16(4, crc16(buf, 4), true);
  return buf;
}

export function packParamSet(scope, group, slot, param, val) {
  const buf = new Uint8Array(12);
  const dv = new DataView(buf.buffer);
  buf[0] = PKT_MAGIC_0;
  buf[1] = PKT_MAGIC_1;
  buf[2] = PKT_VERSION;
  buf[3] = PKT_TYPE.PARAM_SET;
  dv.setInt8(4, scope);
  buf[5] = group & 0xff;
  buf[6] = slot & 0xff;
  buf[7] = param & 0xff;
  dv.setInt16(8, val | 0, true);
  dv.setUint16(10, crc16(buf, 10), true);
  return buf;
}

export function parseParamSet(buf) {
  if (!buf || buf.length < 12 || buf[3] !== PKT_TYPE.PARAM_SET) return null;
  const sub = buf.subarray(0, 12);
  if (!verifyPacketCrc(sub)) return null;
  const dv = new DataView(sub.buffer, sub.byteOffset, 12);
  return {
    scope: dv.getInt8(4),
    group: sub[5],
    slot: sub[6],
    param: sub[7],
    val: dv.getInt16(8, true),
  };
}

export function parseMetersPacket(buf) {
  if (!buf || buf.length < 32 || buf[3] !== PKT_TYPE.METERS) return null;
  const sub = buf.subarray(0, 32);
  if (!verifyPacketCrc(sub)) return null;
  const dv = new DataView(sub.buffer, sub.byteOffset, 32);
  const act = sub[16];
  const ms = sub[17];
  const bfl = sub[18];
  const ufl = sub[19];
  const sfl = sub[24];
  const vcode = (bfl >> 2) & 0x07;
  const scode = (bfl >> 5) & 0x07;
  return {
    seq: dv.getUint16(4, true),
    chPeakL: [sub[6], sub[7], sub[8], sub[9]],
    chPeakR: [sub[10], sub[11], sub[12], sub[13]],
    masterPeakL: sub[14],
    masterPeakR: sub[15],
    chActive: [Boolean(act & 1), Boolean(act & 2), Boolean(act & 4), Boolean(act & 8)],
    masterClip: Boolean(act & 16),
    bpmRunning: Boolean(act & 32),
    saveDirty: Boolean(act & 64),
    dacEnabled: Boolean(act & 128),
    chMute: [Boolean(ms & 1), Boolean(ms & 2), Boolean(ms & 4), Boolean(ms & 8)],
    chSolo: [Boolean(ms & 16), Boolean(ms & 32), Boolean(ms & 64), Boolean(ms & 128)],
    masterMute: Boolean(bfl & 1),
    masterMono: Boolean(bfl & 2),
    vocCh: vcode > 0 && vcode <= 4 ? vcode - 1 : -1,
    selectedCh: scode > 0 && scode <= 4 ? scode - 1 : -1,
    focusedFx: ufl & 0x0f,
    kMode: (ufl >> 4) & 0x03,
    vocHold: Boolean(ufl & 64),
    usbInHost: Boolean(ufl & 128),
    bpm: dv.getUint16(20, true),
    beatPhase: sub[22],
    batteryPct: sub[23],
    usbRole: sfl & 0x03,
    wifiMode: (sfl >> 2) & 0x03,
    wifiLink: (sfl >> 4) & 0x07,
    midiClkOn: Boolean(sfl & 128),
    wifiRssi: dv.getInt8(25),
    vocNotes: [sub[26], sub[27], sub[28], sub[29]],
    tuner: (vcode === 0 && sub[26] >= 1 && sub[26] <= 4)
      ? { ch: sub[26] - 1, voiced: Boolean(sub[27]), midi: sub[28], cents: dv.getInt8(29) }
      : null,
  };
}

export function parseBusSnapshot(buf) {
  if (!buf || buf.length < 80 || buf[3] !== PKT_TYPE.BUS_SNAPSHOT) return null;
  const busId = buf[4];
  const dv = new DataView(buf.buffer, buf.byteOffset, buf.byteLength);
  if (busId === 0xff) {
    const sub = buf.subarray(0, 80);
    if (!verifyPacketCrc(sub)) return null;
    const fl = sub[5];
    const fx = [];
    for (let i = 0; i < 13; i++) {
      const off = 26 + i * 4;
      fx.push([sub[off], sub[off + 1], sub[off + 2], sub[off + 3]]);
    }
    return {
      busId: -1,
      masterMute: Boolean(fl & 1),
      dacEnabled: Boolean(fl & 2),
      masterMono: Boolean(fl & 4),
      bpmRunning: Boolean(fl & 8),
      midiClkOn: Boolean(fl & 16),
      saveDirty: Boolean(fl & 32),
      fxBypass: Boolean(fl & 64),
      fadeOut: Boolean(fl & 128),
      vol: sub[6],
      trim: sub[7],
      pan: dv.getInt8(8),
      lim: sub[9],
      songRoot: sub[10],
      songScale: sub[11],
      bpm: dv.getUint16(12, true),
      usbRole: sub[14],
      pollMode: sub[15],
      wifiMode: sub[16],
      bleEnabled: Boolean(sub[17]),
      eq: {
        low: dv.getInt8(18),
        mid: dv.getInt8(19),
        frq: sub[20],
        hi: dv.getInt8(21),
      },
      duck: {
        src: sub[22],
        dep: sub[23],
        thr: sub[24],
        rel: sub[25],
      },
      fx,
    };
  }
  if (busId < 4 && buf.length >= 96) {
    const sub = buf.subarray(0, 96);
    if (!verifyPacketCrc(sub)) return null;
    const fl = sub[5];
    const fx = [];
    for (let i = 0; i < 16; i++) {
      const off = 26 + i * 4;
      fx.push([sub[off], sub[off + 1], sub[off + 2], sub[off + 3]]);
    }
    return {
      busId,
      active: Boolean(fl & 1),
      mute: Boolean(fl & 2),
      solo: Boolean(fl & 4),
      fxBypass: Boolean(sub[25] & 1),
      phaseInv: Boolean(fl & 8),
      lowCut: (fl >> 4) & 0x03,
      inMode: (fl >> 6) & 0x03,
      level: sub[6],
      pan: dv.getInt8(7),
      preDb: dv.getInt8(8),
      srcChannels: sub[9],
      srcSubframe: sub[10],
      hubPort: sub[11],
      srcRate: dv.getUint32(12, true),
      voc: {
        mix: sub[16],
        carrier: sub[17],
        root: sub[18],
        scale: sub[19],
        chord: sub[20],
        octave: dv.getInt8(21),
        formant: dv.getInt8(22),
        release: sub[23],
        keyOvr: Boolean(sub[24]),
      },
      eq: {
        low: dv.getInt8(90),
        mid: dv.getInt8(91),
        frq: sub[92],
        hi: dv.getInt8(93),
      },
      fx,
    };
  }
  return null;
}

export function parseSysDiag(buf) {
  if (!buf || buf.length < 64 || buf[3] !== PKT_TYPE.SYS_DIAG) return null;
  const sub = buf.subarray(0, 64);
  if (!verifyPacketCrc(sub)) return null;
  const dv = new DataView(sub.buffer, sub.byteOffset, 64);
  const dec = new TextDecoder();
  const readStr = (start, len) => {
    let end = start;
    while (end < start + len && sub[end] !== 0) end++;
    return dec.decode(sub.subarray(start, end));
  };
  const hw = sub[21];
  const channels = [];
  for (let ch = 0; ch < 4; ch++) {
    const b = 24 + ch * 4;
    channels.push({
      deliveryPct: sub[b],
      errsPerS: sub[b + 1],
      underruns: dv.getUint16(b + 2, true),
    });
  }
  return {
    isrMaxUs: dv.getUint32(4, true),
    isrOverruns: dv.getUint32(8, true),
    alnkMaxUs: dv.getUint32(12, true),
    txnsPerS: dv.getUint32(16, true),
    busLoadPct: sub[20],
    hubFound: Boolean(hw & 1),
    hubPorts: (hw >> 1) & 0x0f,
    usbRun: Boolean(hw & 32),
    usbInHost: Boolean(hw & 64),
    usbDevConn: Boolean(hw & 128),
    wifiClients: sub[22],
    probed: sub[23],
    channels,
    wifiIp: readStr(40, 16),
    version: readStr(56, 6),
  };
}

export function packWifiCreds(ssid, pass = '') {
  const enc = new TextEncoder();
  const s = enc.encode(String(ssid || '')).subarray(0, 32);
  const p = enc.encode(String(pass || '')).subarray(0, 63);
  const n = 6 + s.length + p.length;
  const buf = new Uint8Array(n + 2);
  buf[0] = PKT_MAGIC_0;
  buf[1] = PKT_MAGIC_1;
  buf[2] = PKT_VERSION;
  buf[3] = PKT_TYPE.WIFI_PROVISION;
  buf[4] = s.length;
  buf[5] = p.length;
  buf.set(s, 6);
  buf.set(p, 6 + s.length);
  new DataView(buf.buffer).setUint16(n, crc16(buf, n), true);
  return buf;
}

export function parseMidiSnapshot(buf) {
  if (!buf || buf.length < 96 || buf[3] !== PKT_TYPE.MIDI_SNAPSHOT) return null;
  const sub = buf.subarray(0, 96);
  if (!verifyPacketCrc(sub)) return null;
  const port = sub[4];
  if (port > 3) return null;
  const dv = new DataView(sub.buffer, sub.byteOffset, 96);
  const dec = new TextDecoder();
  const readAscii = (start, len) => {
    let end = start;
    while (end < start + len && sub[end] !== 0) end++;
    return dec.decode(sub.subarray(start, end)).trim();
  };
  const fl = sub[5];
  const ccNum = [];
  const ccVal = [];
  const ccLbl = [];
  for (let i = 0; i < 12; i++) {
    ccNum.push(sub[21 + i] & 0x7f);
    ccVal.push(sub[33 + i] & 0x7f);
    ccLbl.push(readAscii(45 + i * 4, 4) || MIDI_DEF_CC_LBL[i]);
  }
  return {
    port,
    connected: Boolean(fl & 1),
    keyMode: (fl & 2) ? 1 : 0,
    clkEn: Boolean(fl & 4),
    holdOn: Boolean(fl & 8),
    layerAll: Boolean(fl & 16),
    armed: Boolean(fl & 32),
    activePort: sub[6] & 0x03,
    bank: (sub[6] >> 4) & 0x03,
    ch: sub[7] & 0x0f,
    cable: sub[8] & 0x0f,
    vel: Math.max(1, sub[9] & 0x7f),
    oct: Math.max(-3, Math.min(3, dv.getInt8(10))),
    pgm: sub[11] === 255 ? 255 : (sub[11] & 0x7f),
    multiCcIdx: Math.min(11, sub[12]),
    name: readAscii(13, 8),
    ccNum,
    ccVal,
    ccLbl,
  };
}

export function packMidiLabel(port, ccIdx, lbl) {
  const buf = new Uint8Array(12);
  buf[0] = PKT_MAGIC_0;
  buf[1] = PKT_MAGIC_1;
  buf[2] = PKT_VERSION;
  buf[3] = PKT_TYPE.MIDI_LABEL;
  buf[4] = (port | 0) & 0x03;
  buf[5] = ((ccIdx | 0) % 12 + 12) % 12;
  const clean = String(lbl || '').toUpperCase().replace(/[^\x20-\x7e]/g, '').slice(0, 4);
  for (let i = 0; i < 4; i++) {
    buf[6 + i] = i < clean.length ? clean.charCodeAt(i) : 0;
  }
  new DataView(buf.buffer).setUint16(10, crc16(buf, 10), true);
  return buf;
}

export function parseMidiLabel(buf) {
  if (!buf || buf.length < 12 || buf[3] !== PKT_TYPE.MIDI_LABEL) return null;
  const sub = buf.subarray(0, 12);
  if (!verifyPacketCrc(sub)) return null;
  const port = sub[4];
  const ccIdx = sub[5];
  if (port > 3 || ccIdx >= 12) return null;
  let end = 6;
  while (end < 10 && sub[end] !== 0) end++;
  const lbl = new TextDecoder().decode(sub.subarray(6, end)).trim();
  return { port, ccIdx, lbl };
}

export function decodePacket(buf) {
  if (!buf || buf.length < 6) return null;
  if (buf[0] !== PKT_MAGIC_0 || buf[1] !== PKT_MAGIC_1 || buf[2] !== PKT_VERSION) return null;
  const t = buf[3];
  if (t === PKT_TYPE.METERS) {
    const data = parseMetersPacket(buf);
    return data ? { type: t, data } : null;
  }
  if (t === PKT_TYPE.PARAM_SET) {
    const data = parseParamSet(buf);
    return data ? { type: t, data } : null;
  }
  if (t === PKT_TYPE.BUS_SNAPSHOT) {
    const data = parseBusSnapshot(buf);
    return data ? { type: t, data } : null;
  }
  if (t === PKT_TYPE.SYS_DIAG) {
    const data = parseSysDiag(buf);
    return data ? { type: t, data } : null;
  }
  if (t === PKT_TYPE.MIDI_SNAPSHOT) {
    const data = parseMidiSnapshot(buf);
    return data ? { type: t, data } : null;
  }
  if (t === PKT_TYPE.MIDI_LABEL) {
    const data = parseMidiLabel(buf);
    return data ? { type: t, data } : null;
  }
  if (t === PKT_TYPE.PING || t === PKT_TYPE.PONG || t === PKT_TYPE.SYNC_REQ) {
    return verifyPacketCrc(buf.subarray(0, 6)) ? { type: t, data: {} } : null;
  }
  return null;
}
