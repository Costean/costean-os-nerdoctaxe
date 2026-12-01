<script>
  // Pool split: share hashrate between up to four pools by percentage, with automatic failover.
  import { app, applySettings, runAction } from '../lib/store.svelte.js';
  import { api } from '../lib/api.js';
  import { poolRows, effectiveSplit, largestRemainder } from '../lib/costean.js';
  import { fmtDiff } from '../lib/format.js';
  let rows = $derived(poolRows(app.dash?.stratum, app.settings));
  let mode = $derived(app.settings?.poolMode);
  let st = $derived(app.costean?.status);
  const saved = () => { const w = app.settings?.splitWeights; return Array.isArray(w) && w.length === 4 ? [...w] : [app.settings?.poolBalance ?? 50, 100 - (app.settings?.poolBalance ?? 50), 0, 0]; };
  let w = $state(null);
  $effect(() => { if (app.settings && w == null) w = saved(); });
  let sum = $derived(w ? w.reduce((a, b) => a + (+b || 0), 0) : 0);
  let configured = $derived([0, 1, 2, 3].map(i => !!app.settings?.pools?.[i]?.url));
  // preview as shares of 100 (weights are relative; the firmware normalises them the same way)
  let preview = $derived(w == null ? [] : effectiveSplit(w.map((x, i) => configured[i] ? +x || 0 : 0), [0, 1, 2, 3].map(i => configured[i] && (rows[i]?.healthy ?? true))));
  let dirty = $derived(w != null && JSON.stringify(w.map(Number)) !== JSON.stringify(saved()));
  const ths = gh => gh == null ? '—' : (gh / 1000).toFixed(2);
  const name = r => r.host || `Pool ${r.i + 1} (not set)`;
  function even() { const n = configured.filter(Boolean).length || 1; const v = largestRemainder(configured.map(c => c ? 100 / n : 0)); w = v; }
  function normalise() { if (sum > 0) w = largestRemainder(w.map(x => (+x || 0) * 100 / sum)); }
  async function save() {
    const sw = w.map(x => Math.max(0, Math.min(100, Math.round(+x || 0))));
    // the two-pool balance stays in step for older tools that only read poolBalance
    const pb = sw[0] + sw[1] > 0 ? Math.round(sw[0] * 100 / (sw[0] + sw[1])) : 50;
    if (await applySettings({ splitWeights: sw, poolBalance: pb }, `Set pool split to ${sw.join(' / ')}`)) w = null;
  }
  async function switchMode(m) {
    if (await applySettings({ poolMode: m }, m === 1 ? 'Turn on pool split (needs a restart)' : 'Back to failover only (needs a restart)'))
      await runAction('Restart miner now to apply the pool mode', t => api.restart(t));
  }
</script>
<h1>Pool Split</h1><div class="mute">Share your hashrate between pools by percentage. If a pool goes down, its share moves to the others automatically and comes back 30 s after the pool recovers.</div>
{#if app.settings && w != null}
{#if mode !== 1}
<div class="card c-gold row" data-testid="split-off"><div><b>Split is off.</b> <span class="mute">The miner is in failover mode: pool 1 gets all the work and pool 2 is only a backup. Pools 3 and 4 need split mode.</span></div><span class="sp"></span>
  <button class="pri" onclick={() => switchMode(1)}>Turn on split…</button></div>
{/if}
<section class="card c-cyan fm" data-testid="split-card">
  <div class="row"><h2>Split</h2><span class="sp"></span>
    {#if st?.failover}<span class="tag warn" data-testid="failover-badge">failover active</span>{:else if mode === 1}<span class="tag ok">all pools healthy</span>{/if}</div>
  <div class="wgrid">
    {#each w as _, i}
      <div class="wrow" class:off={!configured[i]} data-testid="split-weight-{i}">
        <span class="dot p{i}"></span><span class="mono nm">{name(rows[i] || { i, host: app.settings?.pools?.[i]?.url })}{#if rows[i]?.proto} <small class="mute" style="margin-left:6px">{rows[i].proto}</small>{/if}</span>
        <input type="range" min="0" max="100" step="1" bind:value={w[i]} disabled={mode !== 1 || !configured[i]} />
        <input class="num mono" type="number" min="0" max="100" bind:value={w[i]} disabled={mode !== 1 || !configured[i]} /><span class="mute">%</span>
      </div>
    {/each}
  </div>
  <div class="splitbar tall">{#each preview as x, i}<i class="p{i}" style:width="{x}%"></i>{/each}</div>
  <div class="row small"><span class="mute">Total {sum}%{sum !== 100 && sum > 0 ? ' (shares are relative, so it still works)' : ''} · effective now: {preview.map((x, i) => `pool ${i + 1} ${x}%`).join(' · ')}</span><span class="sp"></span>
    <button onclick={even} disabled={mode !== 1}>Even split</button>{#if sum !== 100 && sum > 0}<button onclick={normalise}>Make it 100%</button>{/if}
    {#if dirty}<button onclick={() => w = saved()}>Revert</button><button class="pri" onclick={save} data-testid="save-split">Review & save</button>{/if}</div>
  <div class="mute small">A pool set to 0% is a backup only: it gets work just when every weighted pool is down. A pool without a host is ignored. Changes apply live, no restart. Hosts and protocols (V1, TLS, SV2) are set on <a href="#/pools">Pools & Stratum</a>.</div>
</section>
<section class="grid g2">
  {#each rows as r}
    <div class="card pool c-{['cyan', 'blue', 'gold', 'ice'][r.i]}" data-testid="split-pool-{r.i}">
      <div class="row"><span class="dot p{r.i}"></span><h3 class="mono">{name(r)}{r.port ? ':' + r.port : ''}</h3><span class="sp"></span>
        {#if r.proto}<span class="tag">{r.proto}</span>{/if}<span class="pill"><span class="dot {r.healthy ? 'ok' : 'crit'}"></span>{r.healthy ? 'healthy' : r.configured ? 'down' : 'not set'}</span></div>
      <div class="nums">
        <div><div class="eyebrow">Weight</div><div class="n mono">{r.weight}%</div></div>
        <div><div class="eyebrow">Getting</div><div class="n mono" class:warn={r.effective != null && r.effective !== r.weight}>{r.effective ?? '—'}%</div></div>
        <div><div class="eyebrow">Hashrate</div><div class="n mono">{ths(r.assigned)}<small> TH/s</small></div></div>
        <div><div class="eyebrow">Pool credit</div><div class="n mono">{ths(r.credited)}<small> TH/s</small></div></div>
      </div>
      <div class="row small mono"><span class="ok">{r.accepted} accepted</span><span class={r.rejected ? 'warn' : 'mute'}>{r.rejected} rejected ({r.rej.toFixed(2)}%)</span><span class="sp"></span>
        <span class="mute">diff {fmtDiff(r.diff)} · ping {r.ping ? r.ping.toFixed(0) + ' ms' : '—'}</span></div>
      <div class="mute small">Job share {r.jobShare != null ? (r.jobShare * 100).toFixed(1) + '%' : '—'} of work sent. Pool credit is accepted share difficulty over the last 10 min, so it is noisy at low difficulty.</div>
    </div>
  {/each}
</section>
<section class="card fm">
  <h2>How failover works</h2>
  <ol class="small how">
    <li>Each new job goes to a pool picked by weighted round robin, so a 70 / 30 split is exact over time, not random.</li>
    <li>A pool that disconnects, has no work or is blocked by coinbase checks drops out at once. Its share goes to the healthy pools in proportion.</li>
    <li>When it comes back it must stay up for 30 s before it rejoins, so a flapping pool cannot steal work.</li>
    <li>Pool settings (hosts, workers, TLS) live on <a href="#/pools">Pools & Stratum</a>. {mode === 1 ? '' : 'Split needs the dual pool mode.'}</li>
  </ol>
  <div class="row small"><span class="sp"></span>{#if mode === 1}<button onclick={() => switchMode(0)}>Back to failover only…</button>{/if}</div>
</section>
{:else}<div class="card mute">Loading settings…</div>{/if}
<style>.fm{display:grid;gap:12px}.wgrid{display:grid;gap:8px}.wrow{display:grid;grid-template-columns:14px minmax(160px,1fr) 2fr 64px 14px;gap:10px;align-items:center}.wrow.off{opacity:.45}
.wrow .dot{width:12px;height:12px;animation:none;box-shadow:none}.nm{overflow:hidden;text-overflow:ellipsis;white-space:nowrap}.num{width:64px}input[type=range]{accent-color:var(--acc)}.tall{height:22px;border-radius:9px}
.pool{display:grid;gap:10px}.pool h3{margin:0;font-size:14px}.pool .dot.p0,.pool .dot.p1,.pool .dot.p2,.pool .dot.p3{animation:none;box-shadow:none}
.nums{display:grid;grid-template-columns:repeat(4,1fr);gap:10px}.n{font-size:22px;font-weight:800}.n small{font-size:11px;color:var(--mute)}
.how{margin:0;padding-left:18px;display:grid;gap:4px}
@media (max-width:800px){.wrow{grid-template-columns:14px 1fr 64px 14px}.wrow input[type=range]{display:none}.nums{grid-template-columns:1fr 1fr}}</style>
