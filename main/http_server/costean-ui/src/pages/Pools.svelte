<script>
  import { app, applySettings, runAction } from '../lib/store.svelte.js';
  import { api } from '../lib/api.js';
  import { changes, clone } from '../lib/form.js';
  import { fmtDiff } from '../lib/format.js';
  import { PROTOCOLS, protoOf, setProto, applyPoolUrl, protoLabel } from '../lib/costean.js';
  import { SV2_PRESETS, CHANNEL_TYPES, validateSv2Key, applyPreset, sv2Text } from '../lib/costean13.js';
  let e = $state(null), orig = null;
  $effect(() => { if (app.settings && !e) { orig = clone(app.settings); e = clone(app.settings); e.pools.forEach(p => p.password = ''); } });
  let live = $derived(app.dash?.stratum || {});
  const title = i => i === 0 ? 'Pool 1 · primary' : i === 1 ? 'Pool 2 · secondary' : `Pool ${i + 1} · split only`;
  async function save() {
    const pick = ({ pools, poolMode, poolBalance, stratumDifficulty, stratumKeep, mempoolCustom, mempoolUrl }) => ({ pools, poolMode, poolBalance, stratumDifficulty, stratumKeep, mempoolCustom, mempoolUrl });
    const p = changes(pick(orig), pick(e)) || {};
    if (p.pools) p.pools = p.pools.map(x => { if (!x.password) delete x.password; return x; });
    if (!Object.keys(p).length || (p.pools && Object.keys(p).length === 1 && p.pools.every(x => !Object.keys(x).length))) return;
    // V1 <-> V2 picks a different stratum task, which the firmware creates at boot: offer the restart
    const protoChanged = (p.pools || []).some(x => 'protocol' in x);
    if (await applySettings(p, protoChanged ? 'Save pool settings (protocol change needs a restart)' : 'Save pool settings')) {
      e = null;
      if (protoChanged) await runAction('Restart miner now so the new protocol takes effect', t => api.restart(t));
    }
  }
</script>
<h1>Pools & Stratum</h1><div class="mute">Up to four pools, each with its own protocol: Stratum V1, V1 over TLS (stratum+ssl / stratum+tls) or Stratum V2. Any mix works. Pasting a full <span class="mono">stratum+ssl://host:port</span> URL fills the protocol and port for you.</div>
{#if e}
<div class="card row"><label class="f"><span>Pool mode</span><select bind:value={e.poolMode}><option value={0}>Failover (secondary is backup)</option><option value={1}>Split (share hashrate between up to 4 pools)</option></select></label>
  {#if e.poolMode === 1}<span class="mute small" style="flex:1">Percentages per pool are set on <a href="#/split">Pool Split</a>. Pools 3 and 4 only mine in split mode.</span>{/if}
  <span class="pill">{live.usingFallback ? 'Using fallback' : live.activePoolMode === 1 ? 'Dual mode active' : 'Primary active'}</span></div>
<div class="grid g2">
  {#each e.pools as pool, i}
    {@const l = live.pools?.[i]}
    <div class="card fm" data-testid="pool-{i}">
      <div class="row"><h3>{title(i)}</h3><span class="sp"></span>
        <span class="pill"><span class="dot {l?.connected ? 'ok' : 'crit'}"></span>{l?.connected ? 'connected' : pool.url ? 'offline' : 'not set'}{#if l?.connected} · {protoLabel(l)}{/if}{#if l?.encrypted} · 🔒{/if}</span></div>
      {#if l}<div class="mute small">ping {l.pingRtt?.toFixed(0)} ms · loss {l.pingLoss ?? 0}% · diff {fmtDiff(l.poolDifficulty)} · {l.accepted} acc / {l.rejected} rej · best {fmtDiff(l.bestDiff)}</div>{/if}
      <div class="r2"><label class="f" style="flex:3"><span>Stratum host</span><input bind:value={pool.url} onchange={() => e.pools[i] = applyPoolUrl(pool)} placeholder={i < 2 ? 'public-pool.io' : 'leave empty to not use'} data-testid="pool-url-{i}" /></label><label class="f" style="flex:1"><span>Port</span><input type="number" bind:value={pool.port} /></label></div>
      <label class="f"><span>Worker / user</span><input bind:value={pool.user} placeholder="bc1q….worker" /></label>
      <label class="f"><span>Password (leave blank to keep)</span><input type="password" bind:value={pool.password} autocomplete="new-password" /></label>
      <div class="r2"><label class="f"><span>Protocol</span><select value={protoOf(pool)} onchange={ev => e.pools[i] = setProto(pool, ev.currentTarget.value)} data-testid="proto-{i}">{#each PROTOCOLS as [v, l]}<option value={v}>{l}</option>{/each}</select></label>
        {#if orig?.pools?.[i] && (orig.pools[i].protocol ?? 0) !== (pool.protocol ?? 0)}<span class="tag warn" data-testid="proto-restart-{i}">applies after restart</span>{/if}
        {#if protoOf(pool) === 'tls'}<label class="chk" title="Encrypts but does not check who the server is. Only for your own pool with a self-signed certificate."><input type="checkbox" bind:checked={pool.tlsInsecure} data-testid="tls-self-{i}" /> Allow self-signed certificate</label>{/if}
        <label class="chk"><input type="checkbox" bind:checked={pool.enonceSubscribe} /> Extranonce subscribe</label></div>
      {#if pool.protocol === 1}
        {@const kerr = validateSv2Key(pool.sv2AuthorityPubkey)}
        {@const sv = sv2Text(app.costean?.status?.sv2?.[i])}
        <div class="sv2 fm" data-testid="sv2-{i}">
          <div class="row small"><span class="eyebrow">Stratum V2 · Noise encrypted · <b class="warn">experimental</b></span><span class="sp"></span><span class="mute">presets</span>
            {#each SV2_PRESETS as pr}<button class="sm" onclick={() => e.pools[i] = applyPreset(pool, pr.id)} title={pr.note}>{pr.label}</button>{/each}</div>
          <div class="row small" data-testid="sv2-status-{i}"><span class="dot {sv.level}"></span><span class={sv.level}>{sv.text}</span></div>
          <label class="f"><span>Pool authority public key {#if kerr}<b class="warn">· {kerr}</b>{:else}<b class="ok">· format ok</b>{/if}</span><input class="mono" bind:value={pool.sv2AuthorityPubkey} placeholder="9a… (from the pool's SV2 docs)" /></label>
          <div class="r2"><label class="f"><span>Channel type</span><select bind:value={pool.sv2ChannelType}>{#each CHANNEL_TYPES as [v, l]}<option value={v}>{l}</option>{/each}</select></label>
            <label class="chk"><input type="checkbox" bind:checked={pool.sv2RequireAuth} /> Refuse a pool that fails the certificate check</label></div>
          <div class="mute small">Extended: the miner rolls its own extranonce (best for a fast miner). Standard: the pool fixes the header; Costean OS rolls nTime every 10 s so 8 chips never run out of work. Experimental in this preview: not yet checked against every SV2 pool. Keep at least one V1 or TLS pool in the split so work keeps flowing if SV2 setup fails.</div>
        </div>{/if}
      {#if protoOf(pool) === 'tls'}<div class="mute small">{pool.tlsInsecure ? '⚠ Certificate not checked: traffic is encrypted, but anyone on the path could pose as this pool.' : 'Certificate checked against the built-in CA bundle (Mozilla roots).'}</div>{/if}
      {#if i < 2}<div class="r2"><label class="f"><span>Coinbase verification</span><select bind:value={pool.coinbaseVerifyMode}><option value={0}>Off</option><option value={1}>Basic (payout goes to you)</option><option value={2}>Extended (max pool fee)</option></select></label>
        {#if pool.coinbaseVerifyMode === 2}<label class="f"><span>Max fee %</span><input type="number" step="0.1" bind:value={pool.coinbaseMaxFee} /></label>{/if}
        {#if pool.coinbaseVerifyMode > 0}<label class="chk"><input type="checkbox" bind:checked={pool.coinbaseVerifyForce} /> Block work on failure</label>{/if}</div>{/if}
    </div>
  {/each}
</div>
<div class="card fm"><h3>Advanced</h3><div class="r2">
  <label class="f"><span>Suggested difficulty</span><input type="number" bind:value={e.stratumDifficulty} /></label>
  <label class="chk"><input type="checkbox" checked={!!e.stratumKeep} onchange={ev => e.stratumKeep = ev.currentTarget.checked ? 1 : 0} /> Keep stratum connection alive</label>
  <label class="chk"><input type="checkbox" bind:checked={e.mempoolCustom} /> Custom mempool API</label>
  {#if e.mempoolCustom}<label class="f" style="flex:2"><span>Mempool URL</span><input bind:value={e.mempoolUrl} /></label>{/if}</div></div>
<div class="row"><span class="sp"></span><button onclick={() => e = null}>Revert</button><button class="pri" onclick={save} data-testid="save-pools">Review & save</button></div>
{:else}<div class="card mute">Loading settings…</div>{/if}
<style>.fm{align-content:start}.sv2{border:1px solid var(--line);border-radius:12px;padding:10px 12px;background:#121418}.sm{padding:3px 8px;font-size:11px}.fm{display:grid;gap:10px;align-content:start}.r2{display:flex;gap:10px;flex-wrap:wrap;align-items:end}.r2>*{flex:1;min-width:140px}</style>
