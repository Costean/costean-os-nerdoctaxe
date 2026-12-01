// Costean OS 1.3 helpers: Stratum V2 pool presets + status text, per-chip health, firmware alerts. Pure functions, unit tested.

/** Public SV2 endpoints we tested the handshake against (keys are the pools' published authority keys). */
export const SV2_PRESETS = [
  { id: 'braiins', label: 'Braiins Pool (SV2)', url: 'stratum.braiins.com', port: 3333, key: '9awtMD5KQgvRUh2yFbjVeT7b6hjipWcAsQHd6wEhgtDT9soosna', note: 'Needs a Braiins account name as the worker user.' },
  { id: 'publicpool', label: 'Public Pool (SV2)', url: 'public-pool.io', port: 23330, key: '9c4zpyJ2ndm4e8sP2uNc1VNCGxYjqaxWS6wUCjk8zFj6njFquH6', note: 'Solo pool: user is your BTC address.worker.' },
];
export const CHANNEL_TYPES = [[0, 'Extended (default)'], [1, 'Standard']];

const B58 = '123456789ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz';
/** Base58 decode to a byte array, or null on a bad character. */
export function b58decode(s) {
  let n = 0n;
  for (const ch of s) { const v = B58.indexOf(ch); if (v < 0) return null; n = n * 58n + BigInt(v); }
  const out = []; while (n > 0n) { out.unshift(Number(n & 255n)); n >>= 8n; }
  for (const ch of s) { if (ch !== '1') break; out.unshift(0); }
  return out;
}
/** SV2 authority key = base58check(2-byte version + 32-byte x-only key) = 38 bytes. The firmware also checks the checksum. */
export function validateSv2Key(k) {
  k = (k || '').trim();
  if (!k) return 'empty: the pool certificate will not be checked';
  const b = b58decode(k);
  if (!b) return 'not base58 (no 0, O, I or l)';
  if (b.length !== 38) return `wrong length: decodes to ${b.length} bytes, expected 38`;
  return null;
}
/** Apply a preset to a pool form row (keeps the user's worker name). */
export function applyPreset(pool, id) {
  const p = SV2_PRESETS.find(x => x.id === id); if (!p) return pool;
  return { ...pool, url: p.url, port: p.port, protocol: 1, tls: false, sv2AuthorityPubkey: p.key, sv2ChannelType: pool.sv2ChannelType ?? 0, sv2RequireAuth: true };
}
/** One-line SV2 connection status from /api/costean status.sv2[slot]. */
export function sv2Text(s) {
  if (!s || !s.state) return { level: 'mute', text: 'SV2 not active on this pool' };
  const ch = s.channel ? `${s.channel} channel` : 'channel';
  switch (s.state) {
    case 'ready': return { level: 'ok', text: `Mining over SV2 · ${ch} #${s.channelId} · ${s.auth || 'unauthenticated'} · ${s.jobs} jobs${s.ntimeRolls ? ` · ${s.ntimeRolls} nTime rolls` : ''}` };
    case 'connecting': case 'handshake': case 'setup': case 'open-channel': return { level: 'warn', text: `SV2 ${s.state.replace('-', ' ')}…` };
    case 'setup-failed': case 'channel-rejected': return { level: 'crit', text: `SV2 ${s.state.replace('-', ' ')}: ${s.lastError || 'unknown'} · falls back to the other pool if one is set` };
    default: return { level: 'mute', text: `SV2 ${s.state}${s.lastError ? ' · last error ' + s.lastError : ''}` };
  }
}

/** Per-chip rows for the health table, from status.chipHealth. */
export const CHIP_STATE = { ok: ['ok', 'OK'], watch: ['warn', 'Watch'], weak: ['crit', 'Weak'], warmup: ['mute', 'Warm-up'] };
export function chipRows(ch) {
  return (ch?.chips || []).map((c, i) => ({ i, n: i + 1, ghs: c.ghs || 0, errPct: c.errPct || 0, relPct: c.relPct || 0, temp: typeof c.temp === 'number' && c.temp > 0 ? c.temp : null, nonces: c.nonces || 0,
    state: c.state || 'warmup', level: (CHIP_STATE[c.state] || CHIP_STATE.warmup)[0], label: (CHIP_STATE[c.state] || CHIP_STATE.warmup)[1],
    reason: c.reason || '', trim: c.trimMhz || 0, applied: c.appliedTrimMhz || 0 }));
}
export function chipSummary(ch) {
  const r = chipRows(ch); const weak = r.filter(x => x.state === 'weak'), watch = r.filter(x => x.state === 'watch');
  if (!r.length) return { level: 'mute', text: 'Waiting for chip data' };
  if (weak.length) return { level: 'crit', text: `${weak.length === 1 ? 'Chip ' + weak[0].n + ' is weak' : weak.length + ' weak chips (' + weak.map(x => x.n).join(', ') + ')'}: ${weak[0].reason || 'below the others'}` };
  if (watch.length) return { level: 'warn', text: `Watching chip ${watch.map(x => x.n).join(', ')}` };
  if (r.every(x => x.state === 'warmup')) return { level: 'mute', text: 'Warming up: chip health starts after 2 minutes of mining' };
  return { level: 'ok', text: `All ${r.length} chips healthy` };
}

/** Mirrors firmware cfgFromJson for alerts. Returns an error string or null. */
export function validateAlerts(a) {
  if (!Number.isInteger(a.dropPct) || a.dropPct < 10 || a.dropPct > 80) return 'hashrate drop must be 10-80 %';
  if (!Number.isInteger(a.cooldownMin) || a.cooldownMin < 5 || a.cooldownMin > 720) return 'alert cooldown must be 5-720 min';
  if (!Number.isInteger(a.maxPerHour) || a.maxPerHour < 1 || a.maxPerHour > 20) return 'alerts per hour must be 1-20';
  if (a.ntfyUrl != null && a.ntfyUrl !== '' && !/^https?:\/\/[^/\s"]+\/[^\s"]+$/.test(a.ntfyUrl)) return 'ntfy URL must look like https://ntfy.sh/your-topic';
  if (a.ntfyUrl && a.ntfyUrl.length > 159) return 'ntfy URL is too long';
  if (a.ntfyToken && a.ntfyToken.length > 79) return 'ntfy token is too long';
  return null;
}
/** Mirrors firmware cfgFromJson for chip health. */
export function validateChipHealth(c) {
  if (typeof c.maxErrPct !== 'number' || c.maxErrPct < 0.5 || c.maxErrPct > 10) return 'chip error limit must be 0.5-10 %';
  if (!Number.isInteger(c.lowPct) || c.lowPct < 50 || c.lowPct > 95) return 'weak-chip hashrate must be 50-95 % of the median';
  return null;
}
export const ALERT_KINDS = [['overheat', 'Overheat (chip or VR over its limit, and the stock overheat shutdown)'], ['hashDrop', 'Hashrate drop'], ['pool', 'Pool lost / failover'], ['weakChip', 'Weak chip found'], ['recovered', 'Recovered (all clear)']];
