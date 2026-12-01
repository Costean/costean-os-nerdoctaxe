// Costean OS screenshots + smoke checks against the DEMO mock (never a real miner).
import { chromium } from '/node_modules/playwright-core/index.mjs';
import { spawn } from 'node:child_process'; import fs from 'node:fs';
const OUT = process.env.SCREENS || 'screens'; fs.mkdirSync(OUT, { recursive: true });
let fail = 0; const ok = (c, m) => { console.log(c ? '  ✓' : '  ✗', m); if (!c) fail++; };
async function run(scenario, port, shots) {
  const srv = spawn('node', ['e2e/mock-server.mjs'], { stdio: 'ignore', env: { ...process.env, PORT: String(port), SCENARIO: scenario } });
  await new Promise(r => setTimeout(r, 800)); const URL = `http://127.0.0.1:${port}/`;
  const browser = await chromium.launch({ executablePath: '/usr/bin/google-chrome', args: ['--no-sandbox'] });
  try {
    const ctx = await browser.newContext({ viewport: { width: 1440, height: 960 }, deviceScaleFactor: 1 });
    const page = await ctx.newPage(); const errs = []; page.on('pageerror', e => errs.push(e.message));
    await page.goto(URL); await page.waitForSelector('[data-testid=demo]'); await page.waitForTimeout(4000);
    for (const [name, hash, check] of shots) {
      await page.goto(URL + '#/' + hash); await page.waitForTimeout(2500);
      if (check) ok(await check(page), `${scenario}: ${name}`);
      await page.screenshot({ path: `${OUT}/${name}.png`, fullPage: true });
    }
    ok(errs.length === 0, `${scenario}: no page errors ${errs.join(' | ')}`);
    const w = await (await fetch(URL + '__writes')).json(); ok(w.length === 0, `${scenario}: no writes sent`);
    await ctx.close();
  } finally { await browser.close(); srv.kill(); }
}
await run('normal', 8097, [
  ['web-01-dashboard', 'dashboard', async p => (await p.textContent('body')).includes('TH/s') && (await p.locator('.chip').count()) === 8 && (await p.locator('.chip .er').count()) === 8],
  ['web-02-profiles-limits', 'tuning', async p => (await p.locator('[data-testid=presets] .preset').count()) === 4 && (await p.textContent('[data-testid=autotune]')).includes('off (default)')],
  ['web-03-pool-split', 'split', async p => (await p.locator('[data-testid^=split-weight-]').count()) === 4 && (await p.textContent('[data-testid=split-card]')).includes('Total 100%') && (await p.locator('[data-testid^=split-pool-]').count()) === 4 && (await p.textContent('[data-testid=split-pool-2]')).includes('SV2')],
  ['web-04-schedules', 'schedules', async p => (await p.locator('.win').count()) === 4 && (await p.locator('.week .cell').count()) === 168 && !(await p.locator('[data-testid=sched-err]').count())],
  ['web-05-history', 'history', async p => (await p.textContent('[data-testid=hist-summary]')).includes('TH/s')],
  ['web-06-mining-manual', 'mining', async p => (await p.textContent('[data-testid=safe-card]')).includes('active now') && (await p.locator('[data-testid=asic-errors] .ec').count()) === 8 && (await p.textContent('[data-testid=live-err]')).includes('%')],
  ['web-07-block-found', 'block', async p => (await p.textContent('[data-testid=block-card]')).includes('HUNTING')],
  ['web-08-thermal', 'thermal', null], ['web-09-pools', 'pools', null], ['web-10-swarm', 'swarm', null],
  ['web-11-influx', 'influx', null], ['web-12-network', 'network', null], ['web-13-diagnostics', 'diagnostics', null], ['web-14-update', 'update', null],
]);
await run('failover', 8095, [['web-03b-pool-split-failover', 'split', async p => (await p.textContent('[data-testid=failover-badge]')).includes('failover') && (await p.textContent('[data-testid=split-pool-1]')).includes('down')]]);
await run('throttle', 8094, [['web-02b-profiles-throttled', 'tuning', async p => (await p.textContent('[data-testid=gov-card]')).includes('Throttling')], ['web-01b-dashboard-throttled', 'dashboard', async p => (await p.textContent('[data-testid=mode-pill]')).includes('THROTTLED')]]);
await run('block', 8096, [['web-07b-block-candidate', 'block', async p => (await p.textContent('[data-testid=block-card]')).includes('BLOCK CANDIDATE')]]);
await run('v13', 8093, [
  ['v13-01-dashboard-chip-health', 'dashboard', async p => (await p.textContent('[data-testid=chip-health]')).includes('Chip 6 is weak') && (await p.locator('.chip.bad').count()) === 1],
  ['v13-02-mining-chip-health', 'mining', async p => (await p.locator('[data-testid=chip-health-card] tbody tr').count()) === 8 && (await p.textContent('[data-testid=chip-health-card]')).includes('-25 MHz')],
  ['v13-03-pools-sv2', 'pools', async p => (await p.textContent('[data-testid=sv2-status-0]')).includes('standard channel #3632') && (await p.textContent('[data-testid=sv2-0]')).includes('format ok')],
  ['v13-04-alerts', 'influx', async p => (await p.textContent('[data-testid=alert-targets]')).includes('Discord + ntfy') && (await p.textContent('[data-testid=alert-status]')).includes('rate-limited 1')],
]);
await run('normal', 8092, [['v13-05-alerts-empty', 'influx', async p => (await p.textContent('[data-testid=alert-targets]')).includes('no target set')], ['v13-06-pools-v1-default', 'pools', async p => !(await p.locator('[data-testid=sv2-0]').count())]]);
await run('tune', 8091, [
  ['v14-01-tuning-searching', 'tuning', async p => (await p.textContent('[data-testid=tuner-pill]')).includes('SEARCHING') && (await p.textContent('[data-testid=tuner-strip]')).includes('ceiling 750 MHz') && (await p.locator('[data-testid=step-log] tbody tr').count()) === 2],
  ['v14-02-dashboard-tuner-chip', 'dashboard', async p => (await p.textContent('[data-testid=tuner-chip]')).includes('SEARCHING') && (await p.textContent('[data-testid=mode-pill]')).includes('SEARCHING')],
]);
await run('tunelock', 8090, [
  ['v14-03-tuning-locked', 'tuning', async p => (await p.textContent('[data-testid=tuner-pill]')).includes('LOCKED') && (await p.textContent('[data-testid=tuner-strip]')).includes('Locked 725 MHz @ 1130 mV') && (await p.locator('[data-testid=step-log] tbody tr').count()) === 7],
  ['v14-04-dashboard-locked', 'dashboard', async p => (await p.textContent('[data-testid=tuner-chip]')).includes('725 MHz @ 1130 mV')],
]);
await run('normal', 8089, [['v14-05-tuning-off-power-goal', 'tuning', async p => { await p.click('[data-testid=goal-power]'); await p.waitForTimeout(300);
  const ok1 = (await p.textContent('[data-testid=power-cap]')).includes('200 W board power limit') && !(await p.locator('[data-testid=tuner-strip]').count()) && !(await p.locator('[data-testid=tuner-chip]').count());
  await p.fill('[data-testid=power-cap] input', '260'); await p.waitForTimeout(300);
  const ok2 = (await p.textContent('[data-testid=tune-err]')).includes('40-200 W'); await p.fill('[data-testid=power-cap] input', '180'); await p.waitForTimeout(300); return ok1 && ok2; }]]);
// 2.0: four pools, one protocol selector each, any mix (V1 / TLS / TLS self-signed / SV2)
await run('normal', 8088, [
  ['v20-01-pools-four-mixed', 'pools', async p => {
    const protos = await Promise.all([0, 1, 2, 3].map(i => p.locator(`[data-testid=proto-${i}]`).inputValue()));
    return protos.join() === 'tls,v1,v2,tls' && (await p.locator('[data-testid=sv2-2]').count()) === 1 && await p.locator('[data-testid=tls-self-3]').isChecked()
      && (await p.textContent('[data-testid=sv2-2]')).includes('experimental') && !(await p.locator('[data-testid=pool-2] select').filter({ hasText: 'Coinbase' }).count()); }],
  ['v20-02-pools-paste-url', 'pools', async p => { await p.fill('[data-testid=pool-url-1]', 'stratum+ssl://tls-pool.example:4443'); await p.locator('[data-testid=pool-url-1]').blur(); await p.waitForTimeout(300);
    return (await p.locator('[data-testid=proto-1]').inputValue()) === 'tls' && (await p.locator('[data-testid=pool-url-1]').inputValue()) === 'tls-pool.example'; }],
  ['v20-03-split-four', 'split', async p => (await p.textContent('[data-testid=split-card]')).includes('pool 4 10%')],
]);
await run('setup', 8087, [
  ['v20-04-setup-wifi-scan', '', async p => (await p.locator('[data-testid=setup]').count()) === 1 && (await p.locator('[data-testid=net]').count()) === 4 && (await p.textContent('[data-testid=setup]')).includes('NERDOCTAXE')],
  ['v20-05-setup-password', '', async p => { await p.locator('[data-testid=net]').first().click(); await p.waitForTimeout(300); await p.fill('[data-testid=password]', 'short'); await p.click('[data-testid=connect]'); await p.waitForTimeout(300);
    return (await p.textContent('[data-testid=chosen]')).includes('DEMO-WIFI') && (await p.textContent('[data-testid=pw-err]')).includes('at least 8'); }],
]);
// 2.0.1: opt-in voltage raise while tuning + rev 3.1 boards without per-chip temperature sensors
await run('normal', 8086, [
  ['v201-01-raise-setting-off', 'tuning', async p => (await p.textContent('[data-testid=raise-mv]')).includes('off (default)') && !(await p.locator('[data-testid=max-tune-mv]').count())],
  ['v201-02-raise-setting-on', 'tuning', async p => { await p.check('[data-testid=raise-toggle]'); await p.waitForTimeout(300);
    const t = await p.textContent('[data-testid=max-tune-mv]'); const v = await p.locator('[data-testid=max-tune-mv] input').inputValue();
    await p.fill('[data-testid=max-tune-mv] input', '1300'); await p.waitForTimeout(300); const err = (await p.textContent('[data-testid=tune-err]')).includes('1100-1250 mV');
    await p.fill('[data-testid=max-tune-mv] input', '1200'); await p.waitForTimeout(300);
    return v === '1200' && t.includes('hard ceiling 1250 mV') && t.includes('Effective cap now: 1200 mV') && err && !(await p.locator('[data-testid=tune-err]').count()); }],
]);
await run('raise', 8085, [
  ['v201-03-tuning-raise-retest', 'tuning', async p => (await p.textContent('[data-testid=tuner-raise]')).includes('+10 mV retest') && (await p.textContent('[data-testid=tuner-cap]')).includes('up to 1200 mV')
    && (await p.locator('[data-testid=step-log] tr[data-kind=up]').count()) === 1 && (await p.locator('[data-testid=step-log] tr[data-kind=trim]').count()) === 4
    && (await p.textContent('[data-testid=raise-mv]')).includes('on')],
  ['v201-04-dashboard-no-chip-temps', 'dashboard', async p => { const ts = await p.locator('[data-testid=chip-temp]').allTextContents();
    return ts.length === 8 && ts.every(x => x.trim() === '— °C') && (await p.textContent('[data-testid=no-chip-temps]')).includes('board/ASIC sensor') && (await p.textContent('[data-testid=dash-raise]')).includes('+10 mV'); }],
  ['v201-05-mining-chip-health', 'mining', async p => { const b = await p.textContent('body'); return b.includes('— °C') && !b.includes('0.0 °C'); }],
]);
console.log(fail ? `FAIL ${fail}` : 'ALL OK'); process.exit(fail ? 1 : 0);
