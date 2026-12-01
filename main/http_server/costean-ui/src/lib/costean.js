// Costean OS 1.2 helpers: profiles, schedules, pool split and rollup history. Pure functions, unit tested.
export const PROFILES = [
  { id: 'eco', label: 'Eco', blurb: 'Lower clock and voltage. Quieter, cooler, best J/TH.' },
  { id: 'stock', label: 'Stock', blurb: 'The board maker\'s default operating point.' },
  { id: 'turbo', label: 'Turbo', blurb: 'A modest step above stock. Still inside the safety limits.' },
  { id: 'custom', label: 'Manual', blurb: 'Your own frequency and voltage from Mining & Tuning.' },
];
export const profileLabel = id => PROFILES.find(p => p.id === id)?.label || (id === 'none' ? 'No change' : id || '-');
export const LCD_MODES = [['normal', 'Normal'], ['dim', 'Dim'], ['off', 'Screen off']];
export const DAYS = ['Sun', 'Mon', 'Tue', 'Wed', 'Thu', 'Fri', 'Sat'];
export const ALL_DAYS = 0x7f, WEEKDAYS = 0x3e, WEEKEND = 0x41;

export const hhmm = m => `${String(Math.floor(m / 60) % 24).padStart(2, '0')}:${String(m % 60).padStart(2, '0')}`;
export function parseHHMM(s) {
  const m = /^\s*(\d{1,2}):(\d{2})\s*$/.exec(s || ''); if (!m) return null;
  const h = +m[1], mi = +m[2]; return h < 24 && mi < 60 ? h * 60 + mi : null;
}
export function daysLabel(mask) {
  mask &= 0x7f;
  if (mask === ALL_DAYS) return 'Every day'; if (mask === WEEKDAYS) return 'Weekdays'; if (mask === WEEKEND) return 'Weekends'; if (!mask) return 'Never';
  return DAYS.filter((_, i) => mask & (1 << i)).join(', ');
}
export const toggleDay = (mask, i) => (mask ^ (1 << i)) & 0x7f;
export const windowMinutes = w => (w.end > w.start ? w.end - w.start : 1440 - w.start + w.end);
export const allDay = w => w.start === w.end;
export const crossesMidnight = w => w.end <= w.start;

/** Mirrors firmware Schedule::validate. Returns an error string or null. */
export function validateWindow(w) {
  if (!Number.isInteger(w.start) || !Number.isInteger(w.end) || w.start < 0 || w.start >= 1440 || w.end < 0 || w.end >= 1440) return 'times must be 00:00-23:59';
  if (!(w.days & 0x7f)) return 'pick at least one day';
  if ((!w.profile || w.profile === 'none') && (!w.lcd || w.lcd === 'normal')) return 'window changes nothing: pick a profile or a screen mode';
  if ((w.name || '').length > 19) return 'name is at most 19 characters';
  return null;
}
export function validateSchedule(windows) {
  if (windows.length > 8) return 'at most 8 windows';
  for (let i = 0; i < windows.length; i++) { const e = validateWindow(windows[i]); if (e) return `Window ${i + 1}: ${e}`; }
  return null;
}
/** Is the window active at local weekday (0=Sun) and minute? Overnight windows belong to the day they start. */
export function activeAt(w, wd, min) {
  if (!w.on) return false; const d = b => !!(w.days & (1 << ((b + 7) % 7)));
  if (w.end > w.start) return d(wd) && min >= w.start && min < w.end;
  return (d(wd) && min >= w.start) || (d(wd - 1) && min < w.end);
}
/** 7x24 coverage grid for the week preview: cell = {profile, lcd} of the winning window or null. */
const RANK = { eco: 1, stock: 2, custom: 3, turbo: 4 }, LRANK = { off: 2, dim: 1, normal: 0 };
export function weekGrid(windows) {
  const g = [];
  for (let d = 0; d < 7; d++) { const row = []; for (let h = 0; h < 24; h++) {
    let p = null, l = null; for (const w of windows) if (activeAt(w, d, h * 60 + 30)) {
      if (w.profile && w.profile !== 'none' && (p == null || RANK[w.profile] < RANK[p])) p = w.profile;
      if (w.lcd && w.lcd !== 'normal' && (l == null || LRANK[w.lcd] > LRANK[l])) l = w.lcd;
    } row.push(p || l ? { profile: p, lcd: l } : null); } g.push(row); }
  return g;
}
export const blankWindow = () => ({ on: true, days: ALL_DAYS, start: 23 * 60, end: 6 * 60, profile: 'eco', lcd: 'dim', name: 'Quiet night' });

/** Mirrors firmware PoolSplit effective weights: dead pools give their share to healthy ones in proportion. */
export function effectiveSplit(weights, healthy) {
  const n = weights.length; const live = weights.map((w, i) => healthy[i] ? w : 0); const sum = live.reduce((a, b) => a + b, 0);
  if (sum > 0) return largestRemainder(live.map(w => w * 100 / sum));
  const backups = healthy.map((h, i) => h ? i : -1).filter(i => i >= 0);
  if (!backups.length) return Array(n).fill(0);
  const e = Array(n).fill(0); backups.forEach(i => e[i] = 100 / backups.length); return largestRemainder(e);
}
export function largestRemainder(v) {
  const f = v.map(Math.floor); let rest = 100 - f.reduce((a, b) => a + b, 0);
  if (v.every(x => x === 0)) return f;
  const order = v.map((x, i) => [x - Math.floor(x), i]).sort((a, b) => b[0] - a[0] || a[1] - b[1]);
  for (let k = 0; rest > 0 && k < order.length; k++, rest--) f[order[k][1]]++;
  return f;
}
export const rejectPct = (acc, rej) => (acc + rej) ? rej * 100 / (acc + rej) : 0;
/** Pool rows for the split page from dashboard stratum data. */
export function poolRows(stratum, settings) {
  const pools = stratum?.pools || [];
  const sw = settings?.splitWeights;
  return pools.slice(0, 4).map((p, i) => ({
    i, host: p.host || settings?.pools?.[i]?.url || '', port: p.port, configured: !!(p.host || settings?.pools?.[i]?.url),
    connected: !!p.connected, healthy: p.splitHealthy ?? !!p.connected,
    weight: p.splitWeight ?? sw?.[i] ?? (i === 0 ? settings?.poolBalance ?? 100 : i === 1 ? 100 - (settings?.poolBalance ?? 100) : 0),
    proto: protoLabel(p),
    effective: p.splitEffective ?? null, jobShare: p.jobShare ?? null,
    assigned: p.assignedHashrate ?? null, credited: p.creditedHashrate ?? null,
    accepted: p.accepted || 0, rejected: p.rejected || 0, rej: rejectPct(p.accepted || 0, p.rejected || 0), diff: p.poolDifficulty, ping: p.pingRtt,
  }));
}

/** Rollup history (15-minute points that survive a reboot) -> chart series. */
export function decodeRollup(h) {
  if (!h || !Array.isArray(h.ghs)) return { points: [], gaps: 0 };
  const step = (h.slotSec || 900) * 1000, t0 = (h.start || 0) * 1000; let gaps = 0;
  const points = h.ghs.map((g, i) => { if (g == null) gaps++; const fl = h.flags?.[i] || 0;
    return { t: t0 + i * step, ths: g == null ? null : g / 1000, w: h.watts?.[i] ?? null, chip: h.chipTemp?.[i] ?? null, vr: h.vrTemp?.[i] ?? null, jth: h.jth?.[i] ?? null,
      throttled: !!(fl & 1), failover: !!(fl & 2), scheduled: !!(fl & 4), tuned: !!(fl & 8) }; });
  return { points, gaps };
}
export function rollupSummary(points) {
  const ok = points.filter(p => p.ths != null); if (!ok.length) return null;
  const avg = k => ok.reduce((a, p) => a + (p[k] ?? 0), 0) / ok.filter(p => p[k] != null).length || 0;
  return { hours: ok.length / 4, avgThs: avg('ths'), avgW: avg('w'), avgJth: avg('jth'), maxChip: Math.max(...ok.map(p => p.chip ?? 0)),
    kwh: ok.reduce((a, p) => a + (p.w || 0) * 0.25, 0) / 1000, throttledH: ok.filter(p => p.throttled).length / 4, failoverH: ok.filter(p => p.failover).length / 4 };
}
/** Plain-language governor state. */
export function governorText(s) {
  if (!s) return { level: 'mute', text: 'Waiting for the miner' };
  const g = s.governor || {};
  if (!g.mining) return { level: 'mute', text: 'Not mining right now' };
  switch (g.state) {
    case 'throttled': return { level: 'warn', text: `Throttling: ${g.reason || 'over a limit'}. Clock lowered ${g.throttleSteps * (s.envelope?.stepMhz || 25)} MHz.` };
    case 'backed-off': return { level: 'warn', text: `Auto-tune backed off: ${g.reason || 'errors or heat'}. It will not retry that step.` };
    case 'tuning': return { level: 'ok', text: `Auto-tune testing +${g.tuneSteps * (s.envelope?.stepMhz || 25)} MHz.` };
    default: return { level: 'ok', text: g.reason ? g.reason[0].toUpperCase() + g.reason.slice(1) : 'Holding target. Headroom OK.' };
  }
}

// ---------- Costean 1.4: auto-tune searcher ----------
export const TUNER_GOALS = [
  { id: 'efficiency', label: 'Best efficiency', blurb: 'Holds voltage, climbs only while J/TH keeps falling, then trims voltage down.' },
  { id: 'hashrate', label: 'Most hashrate', blurb: 'Climbs until a heat, power or error wall (or the Turbo clock), then trims voltage down.' },
  { id: 'power', label: 'Hashrate under a power cap', blurb: 'Same climb, but stops before your power cap (measured at the 12 V input).' },
];
export function tunerPhase(st) {
  const t = st?.tuner;
  if (!t || !t.enabled) return { id: 'off', pill: 'OFF', level: 'mute', text: 'Auto-tune is off' };
  const map = {
    searching: { pill: 'SEARCHING', level: 'ok', text: 'Measuring a candidate point on all 8 chips' },
    trimming: { pill: 'TRIMMING', level: 'warn', text: 'Lowering voltage at the best clock' },
    locked: { pill: 'LOCKED', level: 'ok', text: 'Stable point found' },
    watching: { pill: 'WATCHING', level: 'ok', text: 'Re-checking the locked point' },
    backoff: { pill: 'BACKING OFF', level: 'warn', text: 'The last point was not stable' },
  };
  return { id: t.phase || 'off', ...(map[t.phase] || { pill: String(t.phase || 'OFF').toUpperCase(), level: 'mute', text: '' }) };
}
/** Validate the auto-tune form before it is sent. Returns an error string or null. */
export function validateTune(at, powerLimit) {
  if (!TUNER_GOALS.some(g => g.id === at.goal)) return 'Pick a goal';
  const e = Number(at.maxErrorPct), r = Number(at.maxRejectPct);
  if (!(e >= 0.2 && e <= 3)) return 'Chip error ceiling must be 0.2-3 %';
  if (!(r >= 0.2 && r <= 5)) return 'Reject ceiling must be 0.2-5 %';
  if (at.raiseMv) {
    const m = Number(at.maxTuneMv);
    if (!Number.isInteger(m) || m < 1100 || m > TUNE_MV_HARD_MAX) return `Max tuning voltage must be 1100-${TUNE_MV_HARD_MAX} mV`;
  }
  if (at.goal === 'power') {
    const c = Number(at.powerCap);
    if (!Number.isInteger(c) || c < 40 || c > (powerLimit || 280)) return `Power cap must be 40-${powerLimit || 280} W (not above the board power limit)`;
  }
  return null;
}
/** The PATCH body for the auto-tune card (never sends the firmware-owned lock). */
export function tunePatch(at, enabled) {
  const p = { enabled: !!enabled, goal: at.goal, maxErrorPct: Number(at.maxErrorPct), maxRejectPct: Number(at.maxRejectPct) };
  if (at.goal === 'power') p.powerCap = Number(at.powerCap);
  p.raiseMv = !!at.raiseMv;
  if (at.raiseMv) p.maxTuneMv = Number(at.maxTuneMv);
  return { autotune: p };
}

// ---------- Costean 2.0.1: opt-in voltage raise while tuning ----------
export const TUNE_MV_DEFAULT = 1200, TUNE_MV_HARD_MAX = 1250;
/** The cap the firmware will really use: min(your cap, 1250 mV, board list max), never below the profile. */
export function effectiveTuneCap(maxTuneMv, envMaxMv, profileMv) {
  let c = Math.min(Number(maxTuneMv) || TUNE_MV_DEFAULT, TUNE_MV_HARD_MAX, envMaxMv || TUNE_MV_HARD_MAX);
  return profileMv && c < profileMv ? profileMv : c;
}
/** Step-log row kind: 'up' (+mV), 'trim' (per-chip trim), 'limit' (limit / cap), '' otherwise. */
export function stepKind(result = '') {
  if (/\+\d+ mV|\+mV/.test(result) && !/no J\/TH|cap reached|no \+mV/.test(result)) return 'up';
  if (/^chip \d+ /.test(result)) return 'trim';
  if (/cap reached|no \+mV|limit hit|near a limit|no J\/TH/.test(result)) return 'limit';
  return '';
}
/** Strip text for a raised trial: '+10 mV retest' etc. ('' when not raised). */
export function raiseText(tu) {
  if (!tu?.raiseMv || !tu.startMv || !(tu.trialMv > tu.startMv)) return '';
  return `+${tu.trialMv - tu.startMv} mV ${tu.phase === 'searching' || tu.phase === 'backoff' ? 'retest' : 'over profile'}`;
}
/** Per-chip temperature: null when the board has no per-chip sensor (reported as 0 / null). */
export const chipTemp = v => (typeof v === 'number' && v > 0 ? v : null);

/* Costean OS 2.0: one protocol selector per pool. 'v1' = Stratum V1, 'tls' = V1 over TLS,
 * 'v2' = Stratum V2 (Noise). Maps to the firmware's { protocol, tls } pair. */
export const PROTOCOLS = [['v1', 'Stratum V1'], ['tls', 'Stratum V1 + TLS'], ['v2', 'Stratum V2 (experimental)']];
export const protoOf = p => p?.protocol === 1 ? 'v2' : p?.tls ? 'tls' : 'v1';
export function setProto(p, v) {
  // switching a pool to SV2 starts it on a standard channel (header-only work, what Costean OS tests against)
  if (v === 'v2' && p.protocol !== 1) p.sv2ChannelType = 1;
  p.protocol = v === 'v2' ? 1 : 0; p.tls = v === 'tls';
  if (v !== 'tls') p.tlsInsecure = false;
  return p;
}
/** Same reading of a pasted URL as the firmware (main/costean/pool_url.h). */
export function parsePoolUrl(raw) {
  let h = (raw || '').trim(); const out = {};
  const m = h.match(/^(stratum\+ssl|stratum\+tls|stratum\+tcp|stratum2\+tcp|stratum2):\/\//i);
  if (m) { const s = m[1].toLowerCase(); h = h.slice(m[0].length); out.proto = s.startsWith('stratum2') ? 'v2' : s === 'stratum+tcp' ? 'v1' : 'tls'; }
  h = h.split('/')[0];
  const c = h.indexOf(':');
  if (c > 0 && c === h.lastIndexOf(':')) { const port = h.slice(c + 1); if (/^\d+$/.test(port) && +port > 0 && +port < 65536) { out.port = +port; h = h.slice(0, c); } }
  out.host = h; return out;
}
/** A pasted URL in the host box: split it into host, port and protocol. */
export function applyPoolUrl(p) {
  const r = parsePoolUrl(p.url); if (r.host === p.url && !r.proto) return p;
  p.url = r.host; if (r.port) p.port = r.port; if (r.proto) setProto(p, r.proto);
  return p;
}
/** Short label for a pool's live protocol, from dashboard stratum data. */
export function protoLabel(l) {
  if (!l) return '';
  if (l.activeProtocol === 1) return 'SV2';
  if (l.encrypted) return l.tlsSelfSigned ? 'TLS (self-signed)' : 'TLS';
  return 'V1';
}
