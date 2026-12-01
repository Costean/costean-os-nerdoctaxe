<script>
  import { app, runAction, toast } from '../lib/store.svelte.js';
  import { ask } from '../lib/confirm.svelte.js';
  import { api } from '../lib/api.js';
  import { enableNotifications, applyCostean } from '../lib/store.svelte.js';
  import { ALERT_KINDS, validateAlerts } from '../lib/costean13.js';
  import { clone } from '../lib/form.js';
  let ac = $state(null), ntfyUrl = $state(''), ntfyToken = $state('');
  let acfg = $derived(app.costean?.config?.alerts), ast = $derived(app.costean?.status?.alerts);
  $effect(() => { if (acfg && !ac) ac = clone(acfg); });
  let aerr = $derived(ac ? validateAlerts({ ...ac, ntfyUrl, ntfyToken }) : null);
  async function saveRules(clearNtfy) {
    const a = { overheat: ac.overheat, hashDrop: ac.hashDrop, pool: ac.pool, weakChip: ac.weakChip, recovered: ac.recovered, dropPct: +ac.dropPct, cooldownMin: +ac.cooldownMin, maxPerHour: +ac.maxPerHour };
    if (clearNtfy) { a.ntfyUrl = ''; a.ntfyToken = ''; } else { if (ntfyUrl) a.ntfyUrl = ntfyUrl; if (ntfyToken) a.ntfyToken = ntfyToken; }
    if (await applyCostean({ alerts: a }, clearNtfy ? 'Remove the ntfy topic' : 'Save firmware alert rules')) { ac = null; ntfyUrl = ''; ntfyToken = ''; }
  }
  const ago = u => { if (!u) return 'never'; const s = Math.max(0, Date.now() / 1000 - u); return s < 120 ? Math.round(s) + ' s ago' : s < 7200 ? Math.round(s / 60) + ' min ago' : Math.round(s / 3600) + ' h ago'; };
  let inf = $state(null), al = $state(null), webhook = $state(''), token = $state('');
  $effect(() => { if (app.online && !inf) { api.influx().then(v => inf = v).catch(() => inf = {}); api.alert().then(v => al = v).catch(() => al = {}); } });
  async function save(kind) {
    const body = kind === 'influx' ? { ...inf, ...(token ? { token } : {}) } : { ...al, ...(webhook ? { webhookUrl: webhook } : {}) };
    delete body.hasWebhook; if (kind === 'influx' && !token) delete body.token;
    const r = await ask(kind === 'influx' ? 'Save InfluxDB settings' : 'Save alert settings', { detail: JSON.stringify({ ...body, token: body.token ? '••••' : undefined, webhookUrl: body.webhookUrl ? '••••' : undefined }, null, 2), otp: !!app.identify?.otp });
    if (!r.ok) return;
    try { kind === 'influx' ? await api.patchInflux(body, r.totp) : await api.patchAlert(body, r.totp); toast('Saved'); token = ''; webhook = ''; } catch (e) { toast('Save failed: ' + e.message, 'err'); }
  }
</script>
<h1>InfluxDB & Alerts</h1><div class="mute">Alerts are sent by the miner itself to your Discord webhook and/or ntfy topic. No Raspberry Pi, no Costean cloud.</div>
<div class="grid g2">
  <div class="card fm"><h2>Browser notifications</h2><p class="mute small">Local notifications from this tab for faults, overheating and the miner going offline. Nothing leaves your network.</p>
    <div class="row"><span class="pill"><span class="dot {app.notify ? 'ok' : ''}"></span>{app.notify ? 'On' : 'Off'}</span><button onclick={enableNotifications}>Enable</button></div></div>
  {#if al}<div class="card fm"><h2>Discord / webhook alerts (firmware)</h2>
    <label class="f"><span>Webhook URL {al.hasWebhook ? '(set — leave blank to keep)' : ''}</span><input type="password" bind:value={webhook} placeholder="https://discord.com/api/webhooks/…" /></label>
    <label class="chk"><input type="checkbox" bind:checked={al.watchdogEnable} /> Watchdog / reboot alerts</label>
    <label class="chk"><input type="checkbox" bind:checked={al.blockFoundEnable} /> Block found</label>
    <label class="chk"><input type="checkbox" bind:checked={al.bestDiffEnable} /> New best difficulty</label>
    <label class="chk"><input type="checkbox" bind:checked={al.coinbaseVerifyEnable} /> Coinbase verification failures</label>
    <label class="chk"><input type="checkbox" bind:checked={al.showBlockFoundScreen} /> Show block-found screen on device</label>
    <div class="row"><button onclick={() => runAction('Send test alert', t => api.testAlert(t))}>Send test</button><span class="sp"></span><button class="pri" onclick={() => save('alert')}>Review & save</button></div></div>{/if}
  {#if ac}<div class="card c-cyan fm" data-testid="alert-rules"><div class="row"><h2>Firmware alerts · ntfy + rules</h2><span class="sp"></span>
      <span class="pill" data-testid="alert-targets"><span class="dot {ast?.hasDiscord || ast?.hasNtfy ? 'ok' : ''}"></span>{[ast?.hasDiscord && 'Discord', ast?.hasNtfy && 'ntfy'].filter(Boolean).join(' + ') || 'no target set'}</span></div>
    <label class="f"><span>ntfy topic URL {acfg.hasNtfy ? `(set: ${acfg.ntfyHint} — leave blank to keep)` : ''}</span><input type="password" bind:value={ntfyUrl} placeholder="https://ntfy.sh/your-secret-topic" autocomplete="off" /></label>
    <label class="f"><span>ntfy access token (optional, self-hosted / protected topics) {acfg.hasNtfyToken ? '(set)' : ''}</span><input type="password" bind:value={ntfyToken} autocomplete="off" /></label>
    <div class="kinds">{#each ALERT_KINDS as [k, l]}<label class="chk"><input type="checkbox" bind:checked={ac[k]} /> {l}</label>{/each}</div>
    <div class="r3"><label class="f"><span>Hashrate drop %</span><input type="number" min="10" max="80" bind:value={ac.dropPct} /></label>
      <label class="f"><span>Repeat after (min)</span><input type="number" min="5" max="720" bind:value={ac.cooldownMin} /></label>
      <label class="f"><span>Max alerts / hour</span><input type="number" min="1" max="20" bind:value={ac.maxPerHour} /></label></div>
    <div class="mute small">Drop = 10-min average {ac.dropPct}% under the 1-hour baseline for 10 min (ignored while the governor throttles on purpose). Pool lost after 2 min with no pool; failover alerts once on the switch. Each kind repeats at most every {ac.cooldownMin} min; block-found alerts are never dropped.</div>
    {#if ast}<div class="mute small mono" data-testid="alert-status">sent {ast.sent} · failed {ast.failed} · rate-limited {ast.suppressed}{ast.discordHttp ? ' · Discord HTTP ' + ast.discordHttp : ''}{ast.ntfyHttp ? ' · ntfy HTTP ' + ast.ntfyHttp : ''} · last: {ast.lastTitle || '—'} ({ago(ast.lastUtc)}){ast.baselineGhs ? ` · baseline ${(ast.baselineGhs / 1000).toFixed(2)} TH/s` : ''}</div>{/if}
    {#if aerr}<div class="warn small" data-testid="alert-err">{aerr}</div>{/if}
    <div class="row"><button onclick={() => runAction('Send test alert to Discord and ntfy', t => api.testAlert(t))} data-testid="alert-test">Send test</button>{#if acfg.hasNtfy}<button onclick={() => saveRules(true)}>Remove ntfy</button>{/if}<span class="sp"></span><button onclick={() => { ac = clone(acfg); ntfyUrl = ''; ntfyToken = ''; }}>Revert</button><button class="pri" disabled={!!aerr} onclick={() => saveRules(false)}>Review & save</button></div></div>{/if}
  {#if inf}<div class="card fm"><h2>InfluxDB export</h2>
    <label class="chk"><input type="checkbox" bind:checked={inf.enabled} /> Enabled</label>
    <div class="row"><label class="f sp"><span>URL</span><input bind:value={inf.url} placeholder="http://192.0.2.20 or https://influx.example.com" /></label><label class="f" style="width:100px"><span>Port</span><input type="number" bind:value={inf.port} /></label></div>
    <label class="f"><span>Token (leave blank to keep)</span><input type="password" bind:value={token} /></label>
    <div class="row"><label class="f sp"><span>Org</span><input bind:value={inf.org} /></label><label class="f sp"><span>Bucket</span><input bind:value={inf.bucket} /></label><label class="f sp"><span>Prefix</span><input bind:value={inf.prefix} /></label></div>
    <div class="row"><span class="sp"></span><button class="pri" onclick={() => save('influx')}>Review & save</button></div></div>{/if}
</div>
<style>.fm{display:grid;gap:10px;align-content:start}.kinds{display:grid;grid-template-columns:1fr 1fr;gap:4px 12px}.r3{display:grid;grid-template-columns:repeat(3,1fr);gap:10px}</style>
