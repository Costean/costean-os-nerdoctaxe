import { describe, it, expect } from 'vitest';
import { SV2_PRESETS, validateSv2Key, b58decode, applyPreset, sv2Text, chipRows, chipSummary, validateAlerts, validateChipHealth } from '../src/lib/costean13.js';

describe('SV2 helpers', () => {
  it('accepts the published pool keys', () => { for (const p of SV2_PRESETS) expect(validateSv2Key(p.key)).toBeNull(); });
  it('rejects bad keys', () => {
    expect(validateSv2Key('')).toMatch(/empty/);
    expect(validateSv2Key('0OIl')).toMatch(/base58/);
    expect(validateSv2Key(SV2_PRESETS[0].key.slice(0, 20))).toMatch(/length/);
  });
  it('base58 keeps leading zeros', () => { expect(b58decode('11')).toEqual([0, 0]); expect(b58decode('2')).toEqual([1]); });
  it('preset sets SV2 + key but keeps the worker', () => {
    const p = applyPreset({ url: 'x', port: 1, user: 'me.w', protocol: 0, tls: true, sv2ChannelType: 1 }, 'publicpool');
    expect(p).toMatchObject({ url: 'public-pool.io', port: 23330, user: 'me.w', protocol: 1, tls: false, sv2ChannelType: 1, sv2RequireAuth: true });
    expect(applyPreset({ url: 'x' }, 'nope')).toEqual({ url: 'x' });
  });
  it('status text', () => {
    expect(sv2Text(null).level).toBe('mute');
    expect(sv2Text({ state: 'ready', channel: 'standard', channelId: 7, auth: 'authenticated', jobs: 3, ntimeRolls: 2 }).text).toMatch(/standard channel #7.*3 jobs.*2 nTime/);
    const e = sv2Text({ state: 'channel-rejected', lastError: 'unknown-user' }); expect(e.level).toBe('crit'); expect(e.text).toMatch(/unknown-user/);
    expect(sv2Text({ state: 'open-channel' }).level).toBe('warn');
  });
});

describe('chip health', () => {
  const ch = { chips: [{ ghs: 1420, errPct: 0.2, state: 'ok' }, { ghs: 1150, errPct: 3.1, state: 'weak', reason: 'errors 3.1%', trimMhz: -25, appliedTrimMhz: -25 }, { ghs: 1400, state: 'watch' }] };
  it('rows', () => { const r = chipRows(ch); expect(r).toHaveLength(3); expect(r[1]).toMatchObject({ n: 2, level: 'crit', label: 'Weak', trim: -25, applied: -25 }); expect(chipRows(null)).toEqual([]); });
  it('summary', () => {
    expect(chipSummary(ch)).toMatchObject({ level: 'crit' }); expect(chipSummary(ch).text).toMatch(/Chip 2 is weak: errors/);
    expect(chipSummary({ chips: [{ state: 'ok' }, { state: 'watch' }] }).level).toBe('warn');
    expect(chipSummary({ chips: [{ state: 'ok' }, { state: 'ok' }] }).text).toBe('All 2 chips healthy');
    expect(chipSummary({ chips: [{ state: 'warmup' }] }).text).toMatch(/Warming/);
    expect(chipSummary({}).level).toBe('mute');
  });
  it('validate mirrors firmware', () => {
    expect(validateChipHealth({ maxErrPct: 2, lowPct: 85 })).toBeNull();
    expect(validateChipHealth({ maxErrPct: 0.1, lowPct: 85 })).toMatch(/0.5-10/);
    expect(validateChipHealth({ maxErrPct: 2, lowPct: 99 })).toMatch(/50-95/);
  });
});

describe('alerts', () => {
  const ok = { dropPct: 30, cooldownMin: 30, maxPerHour: 6 };
  it('defaults ok', () => expect(validateAlerts(ok)).toBeNull());
  it('ranges', () => {
    expect(validateAlerts({ ...ok, dropPct: 5 })).toMatch(/10-80/);
    expect(validateAlerts({ ...ok, cooldownMin: 1 })).toMatch(/5-720/);
    expect(validateAlerts({ ...ok, maxPerHour: 50 })).toMatch(/1-20/);
  });
  it('ntfy url', () => {
    expect(validateAlerts({ ...ok, ntfyUrl: 'https://ntfy.sh/my-topic' })).toBeNull();
    expect(validateAlerts({ ...ok, ntfyUrl: 'https://ntfy.example.org/sub/topic' })).toBeNull();
    expect(validateAlerts({ ...ok, ntfyUrl: 'https://ntfy.sh/' })).toMatch(/ntfy/);
    expect(validateAlerts({ ...ok, ntfyUrl: 'ntfy.sh/topic' })).toMatch(/ntfy/);
    expect(validateAlerts({ ...ok, ntfyUrl: '' })).toBeNull();
  });
});
