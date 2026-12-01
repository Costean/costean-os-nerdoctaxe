import { describe, it, expect } from 'vitest';
import { validateTune, tunePatch, effectiveTuneCap, stepKind, raiseText, chipTemp, TUNE_MV_DEFAULT, TUNE_MV_HARD_MAX } from '../src/lib/costean.js';
import { chipRows } from '../src/lib/costean13.js';

describe('2.0.1 voltage raise while tuning', () => {
  const base = { goal: 'hashrate', maxErrorPct: 1, maxRejectPct: 1 };
  it('is off by default and the patch says so', () => {
    expect(TUNE_MV_DEFAULT).toBe(1200); expect(TUNE_MV_HARD_MAX).toBe(1250);
    expect(tunePatch(base, true).autotune.raiseMv).toBe(false);
    expect(tunePatch(base, true).autotune.maxTuneMv).toBeUndefined();
    expect(tunePatch({ ...base, raiseMv: true, maxTuneMv: '1190' }, true).autotune).toMatchObject({ raiseMv: true, maxTuneMv: 1190 });
  });
  it('validates the cap like the firmware (1100-1250 mV)', () => {
    expect(validateTune({ ...base, raiseMv: true, maxTuneMv: 1200 }, 200)).toBeNull();
    expect(validateTune({ ...base, raiseMv: true, maxTuneMv: 1260 }, 200)).toMatch(/1100-1250/);
    expect(validateTune({ ...base, raiseMv: true, maxTuneMv: 1090 }, 200)).toMatch(/1100-1250/);
    expect(validateTune({ ...base, raiseMv: false, maxTuneMv: 9999 }, 200)).toBeNull();
  });
  it('effective cap is never above 1250, the board list, or below the profile', () => {
    expect(effectiveTuneCap(1200, 1260, 1150)).toBe(1200);
    expect(effectiveTuneCap(1300, 1260, 1150)).toBe(1250);
    expect(effectiveTuneCap(1250, 1200, 1150)).toBe(1200);
    expect(effectiveTuneCap(1100, 1260, 1150)).toBe(1150);
  });
  it('classifies step-log rows', () => {
    expect(stepKind('+10 mV retest')).toBe('up');
    expect(stepKind('chip 2 -25 MHz trim retest')).toBe('trim');
    expect(stepKind('chip 2 trim not enough: undo')).toBe('trim');
    expect(stepKind('+mV cap reached')).toBe('limit');
    expect(stepKind('near a limit: no +mV')).toBe('limit');
    expect(stepKind('limit hit: volts back to profile')).toBe('limit');
    expect(stepKind('better J/TH')).toBe('');
  });
  it('strip text only when the trial is above the profile voltage', () => {
    expect(raiseText({ raiseMv: true, startMv: 1150, trialMv: 1160, phase: 'searching' })).toBe('+10 mV retest');
    expect(raiseText({ raiseMv: true, startMv: 1150, trialMv: 1170, phase: 'locked' })).toBe('+20 mV over profile');
    expect(raiseText({ raiseMv: true, startMv: 1150, trialMv: 1150, phase: 'searching' })).toBe('');
    expect(raiseText({ raiseMv: false, startMv: 1150, trialMv: 1160 })).toBe('');
  });
});

describe('2.0.1 per-chip temperatures', () => {
  it('0 / null / missing means no sensor, not 0 °C', () => {
    expect(chipTemp(0)).toBeNull(); expect(chipTemp(null)).toBeNull(); expect(chipTemp(undefined)).toBeNull(); expect(chipTemp(55.2)).toBe(55.2);
    const r = chipRows({ chips: [{ ghs: 1430, errPct: 2.69, temp: 0 }, { ghs: 1475, errPct: 0.3, temp: null }, { ghs: 1475, errPct: 0.3, temp: 54.1 }] });
    expect(r.map(x => x.temp)).toEqual([null, null, 54.1]);
  });
});
