<script>
  // Profiles, protective limits and the careful auto-tune. Every write goes through the confirm dialog.
  import { app, applyCostean } from '../lib/store.svelte.js';
  import { PROFILES, profileLabel, governorText, TUNER_GOALS, tunerPhase, validateTune, tunePatch } from '../lib/costean.js';
  import { clone } from '../lib/form.js';
  let st = $derived(app.costean?.status), cfg = $derived(app.costean?.config);
  let g = $derived(governorText(st));
  let tu = $derived(st?.tuner), tp = $derived(tunerPhase(st));
  let tuneErr = $derived(at ? validateTune(at, cfg?.limits?.power) : null);
  const goalMeta = $derived(TUNER_GOALS.find(x => x.id === (at?.goal || tu?.goal)) || TUNER_GOALS[0]);
  let lim = $state(null), at = $state(null);
  $effect(() => { if (cfg && !lim) { lim = clone(cfg.limits); at = clone({ maxErrorPct: 1, maxRejectPct: 1, goal: 'efficiency', ...cfg.autotune, powerCap: cfg.autotune.powerCap || Math.min(180, cfg.limits.power) }); } });
  let d = $derived(app.dash), t = $derived(d?.thermal || {}), pw = $derived(d?.power || {});
  async function pick(id) {
    const turbo = id === 'turbo';
    await applyCostean({ profile: id }, `Switch to ${profileLabel(id)} profile`, turbo ? { danger: true, phrase: 'TURBO', warn: 'Turbo runs above the board maker\'s stock point. The limits below still throttle it, and the stock overheat shutdown stays on.' } : {});
  }
  async function saveLimits() { if (await applyCostean({ limits: lim }, 'Save protective limits')) lim = null; }
  async function saveTune(enable) {
    if (tuneErr) return;
    const p = tunePatch(at, enable ?? cfg.autotune.enabled);
    const on = p.autotune.enabled && !cfg.autotune.enabled;
    const ceil = tu?.climbCeilMhz || st?.presets?.turbo?.mhz;
    if (await applyCostean(p, on ? 'Turn on auto-tune' : 'Save auto-tune settings', on ? { danger: true, phrase: 'AUTO-TUNE', warn: `Auto-tune tests your 8 chips from the active profile: 25 MHz steps up to ${ceil} MHz at most, never above the profile voltage, then trims voltage in 10 mV steps (not below ${tu?.minMv || 1100} mV) and keeps a 10 mV margin. A window fails on heat, power, errors over the ceiling, any chip over 2 % errors or a weak chip. The limits still throttle first and the stock overheat shutdown turns auto-tune off.` } : {})) at = null;
  }
  const bar = (v, l) => Math.min(100, Math.max(0, (v || 0) / (l || 1) * 100));
</script>
<h1>Profiles & Limits</h1><div class="mute">Pick how hard the miner works. Costean OS throttles the clock before a limit is crossed instead of shutting down.</div>
{#if st && cfg}
<section class="card c-cyan live" data-testid="gov-card">
  <div class="cell"><div class="eyebrow">Running</div><div class="big">{profileLabel(st.activeProfile)}</div><div class="mute small">{st.profileSource === 'schedule' ? 'set by a schedule window' : 'your choice'}</div></div>
  <div class="cell"><div class="eyebrow">Target → applied</div><div class="big mono">{st.applied.mhz}<small> MHz</small></div><div class="mute small mono">target {st.target.mhz} MHz / {st.target.mv} mV · applied {st.applied.mv} mV</div></div>
  <div class="cell grow"><div class="eyebrow">Governor</div><div class="row"><span class="dot {g.level}"></span><b class={g.level}>{g.text}</b></div>
    <div class="mute small">chip errors {st.governor.errorPct?.toFixed(2)}% · rejects {st.governor.rejectPct?.toFixed(2)}% · auto-tune {cfg.autotune.enabled ? `on (${tp.pill.toLowerCase()})` : 'off'}</div></div>
</section>
{#if tu?.enabled}
<section class="card c-gold tuner-strip" data-testid="tuner-strip">
  <div class="cell">
    <div class="eyebrow">Auto-tune</div>
    <div class="row"><span class="tag {tp.level === 'warn' ? 'warn' : 'ok'}" data-testid="tuner-pill">{tp.pill}</span><span class="mute small">{goalMeta.label}</span></div>
    <div class="mute small">{tp.text}</div>
  </div>
  <div class="cell"><div class="eyebrow">Trial point</div><div class="big mono">{tu.trialMhz}<small> MHz</small></div><div class="mute small mono">{tu.trialMv} mV · ceiling {tu.climbCeilMhz} MHz</div></div>
  <div class="cell"><div class="eyebrow">Live efficiency</div><div class="big mono" style="color:var(--acc2)">{tu.jth ? tu.jth.toFixed(1) : '—'}<small> J/TH</small></div><div class="mute small">{tu.ghs ? (tu.ghs / 1000).toFixed(2) + ' TH/s, 8 chips' : ''}</div></div>
  <div class="cell grow">
    <div class="row"><div class="eyebrow">Window</div><span class="sp"></span><span class="mono small">{tu.progress ?? 0}%</span></div>
    <div class="tbar" data-testid="tuner-progress"><i style:width="{(tu.progress ?? 0)}%"></i></div>
    <div class="mute small">{#if tu.lock}Locked {tu.lock.mhz} MHz @ {tu.lock.mv} mV · {(tu.lock.ghs / 1000).toFixed(2)} TH/s · {tu.lock.jth?.toFixed(1)} J/TH{:else if tu.best}Best {tu.best.mhz} MHz @ {tu.best.mv} mV · {(tu.best.ghs / 1000).toFixed(2)} TH/s · {tu.best.jth?.toFixed(1)} J/TH{:else}No stable point yet{/if}</div>
  </div>
</section>
{#if tu.note}<p class="tuner-note mute small" data-testid="tuner-note">{tu.note}</p>{/if}
{/if}
<section class="grid g4" data-testid="presets">
  {#each PROFILES as p}
    {@const op = st.presets[p.id]}
    <button class="card preset" class:on={cfg.profile === p.id} onclick={() => pick(p.id)} disabled={cfg.profile === p.id} data-testid="preset-{p.id}">
      <div class="row"><b>{p.label}</b><span class="sp"></span>{#if cfg.profile === p.id}<span class="tag acc">selected</span>{:else if p.id === 'turbo'}<span class="tag">above stock</span>{/if}</div>
      <div class="pt mono">{op?.mhz}<small> MHz</small> · {op?.mv}<small> mV</small></div>
      <div class="mute small">{p.blurb}</div>
    </button>
  {/each}
</section>
<div class="grid g2">
  <div class="card c-gold fm" data-testid="limits">
    <div class="row"><h2>Protective limits</h2><span class="sp"></span><span class="tag ok">throttle, not crash</span></div>
    {#if lim}
    {#each [['chipTemp', 'Hottest chip', '°C', t.asicTemp, 45, 75], ['vrTemp', 'Voltage regulator', '°C', t.vrTemp, 50, 100], ['power', 'Board power', 'W', pw.watts, 40, 280]] as [k, l, u, now, mn, mx]}
      <div class="lim"><div class="row small"><b>{l}</b><span class="sp"></span><span class="mute mono">now {now?.toFixed(1) ?? '—'} {u} · effective {st.effectiveLimits[k]} {u}</span></div>
        <div class="row"><input type="range" min={mn} max={mx} bind:value={lim[k]} /><span class="mono val">{lim[k]} {u}</span></div>
        <div class="meter"><i style:width="{bar(now, st.effectiveLimits[k])}%" class:hot={now >= st.effectiveLimits[k] - 3}></i></div></div>
    {/each}
    <div class="mute small">Over a limit the clock drops 25 MHz every 20 s down to {st.envelope.minMhz} MHz, then climbs back 25 MHz every 2 min once there is room. The stock overheat shutdown ({d?.system?.overheatTemp ?? 70} °C) stays on as the last line of defence; chip limits are capped 2 °C below it.</div>
    <div class="row"><span class="sp"></span><button onclick={() => lim = clone(cfg.limits)}>Revert</button><button class="pri" onclick={saveLimits}>Review & save</button></div>
    {/if}
  </div>
  <div class="card c-blue fm" data-testid="autotune">
    <div class="row"><h2>Auto-tune</h2><span class="sp"></span><span class="tag {cfg.autotune.enabled ? 'ok' : ''}">{cfg.autotune.enabled ? 'on' : 'off (default)'}</span></div>
    <div class="small">Searches from the <b>active profile</b> on <b>your</b> 8 chips. It never raises voltage and never climbs past the Turbo clock ({tu?.climbCeilMhz ?? st.presets.turbo?.mhz} MHz on this board). Then it trims voltage down and keeps a 10 mV margin. The protective limits still throttle first.</div>
    {#if at}
    <div class="f">
      <span style="font-weight:600">Goal</span>
      <div class="seg wrap" data-testid="tuner-goal">
        {#each TUNER_GOALS as gg}<button type="button" class:on={at.goal === gg.id} onclick={() => at.goal = gg.id} data-testid="goal-{gg.id}">{gg.label}</button>{/each}
      </div>
      <div class="mute small">{goalMeta.blurb}</div>
    </div>
    {#if at.goal === 'power'}
    <label class="f" data-testid="power-cap"><span>Power cap (W, 12 V input)</span>
      <input type="number" min="40" max={cfg.limits.power} bind:value={at.powerCap} />
      <span class="mute small">Cannot exceed the {cfg.limits.power} W board power limit. The search stops 5 % early.</span>
    </label>
    {/if}
    <div class="r2">
      <label class="f"><span>Window fails above chip errors %</span><input type="number" step="0.1" min="0.2" max="3" bind:value={at.maxErrorPct} /></label>
      <label class="f"><span>Window fails above rejects %</span><input type="number" step="0.1" min="0.2" max="5" bind:value={at.maxRejectPct} /></label>
    </div>
    <div class="mute small">25 MHz steps, 2-minute settle + 5-minute measurement, then a 10-minute recheck of the lock. A window also fails if any one chip is over {tu?.maxChipErrPct ?? 2} % errors, a chip is marked weak, or hashrate is under 92 % of the 8-chip core math. The locked point is saved and rechecked after a restart.</div>
    {#if tuneErr}<div class="warn small" data-testid="tune-err">{tuneErr}</div>{/if}
    {#if tu?.steps?.length}
    <div class="slog" data-testid="step-log">
      <div class="eyebrow">Step log</div>
      <table>
        <thead><tr><th>Point</th><th>J/TH</th><th>Result</th></tr></thead>
        <tbody>{#each tu.steps as s}<tr><td class="mono">{s.mhz} / {s.mv}</td><td class="mono">{s.jth?.toFixed(1)}</td><td>{s.result}</td></tr>{/each}</tbody>
      </table>
    </div>
    {/if}
    <div class="row">
      <button onclick={() => applyCostean({ autotune: { restart: true } }, 'Forget the locked point and start a new search')} data-testid="tune-restart">Restart search</button>
      <button onclick={() => applyCostean({ autotune: { reset: true } }, 'Forget auto-tune results and start over')}>Reset results</button>
      <span class="sp"></span>
      {#if cfg.autotune.enabled}<button onclick={() => saveTune(false)} data-testid="tune-off">Turn off</button><button class="pri" onclick={() => saveTune()} disabled={!!tuneErr}>Save</button>
      {:else}<button onclick={() => saveTune(false)} disabled={!!tuneErr}>Save</button><button class="pri" onclick={() => saveTune(true)} disabled={!!tuneErr} data-testid="tune-on">Turn on…</button>{/if}
    </div>
    {/if}
  </div>
</div>
{:else}<div class="card mute">Loading Costean OS status…</div>{/if}
<style>.live{display:flex;gap:28px;flex-wrap:wrap;align-items:end}.cell{display:grid;gap:3px}.grow{flex:1;min-width:260px}.big small{font:600 13px var(--ui);color:var(--mute)}
.preset{text-align:left;display:grid;gap:6px;padding:14px 16px;border-radius:14px;cursor:pointer}.preset.on{border-color:var(--acc);box-shadow:0 0 0 1px var(--acc) inset}.preset:disabled{opacity:1;cursor:default}
.preset b{font-size:16px}.pt{font-size:20px;font-weight:800}.pt small{font-size:11px;color:var(--mute)}
.fm{display:grid;gap:12px;align-content:start}.r2{display:grid;grid-template-columns:1fr 1fr;gap:10px}
.lim{display:grid;gap:4px}.lim input{flex:1;accent-color:var(--acc)}.val{min-width:60px;text-align:right}
.tuner-strip{display:flex;gap:24px;flex-wrap:wrap;align-items:end}.tuner-strip .cell{display:grid;gap:3px}.tuner-note{margin:-6px 4px 0}
.tbar{height:6px;border-radius:4px;background:#0e1013;overflow:hidden;border:1px solid var(--line)}.tbar i{display:block;height:100%;background:linear-gradient(90deg,var(--acc),var(--acc2))}
.slog{display:grid;gap:6px}.slog table{font-size:12px}.slog td,.slog th{padding:5px 6px;text-align:left}.seg.wrap{flex-wrap:wrap}
@media (max-width:700px){.r2{grid-template-columns:1fr}.tuner-strip{gap:14px}}
.meter{height:5px;border-radius:3px;background:#0e1013;overflow:hidden}.meter i{display:block;height:100%;background:var(--acc2)}.meter i.hot{background:var(--warn)}</style>
