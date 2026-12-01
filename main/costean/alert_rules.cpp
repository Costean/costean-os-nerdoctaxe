#include "alert_rules.h"
#include <stdio.h>
#include <string.h>

namespace costean {

const char *alertKindName(AlertKind k)
{
    static const char *n[] = {"overheat", "hashrate-drop", "pool-lost", "pool-failover", "weak-chip", "recovered", "test", "block", "other"};
    int i = (int) k;
    return i >= 0 && i < (int) AlertKind::COUNT ? n[i] : "other";
}

bool AlertLimiter::allow(AlertKind k, uint64_t now)
{
    int i = (int) k;
    if (i < 0 || i >= (int) AlertKind::COUNT) return false;
    if (k == AlertKind::BLOCK) return true;   // never drop a found block
    if (k == AlertKind::TEST) {
        if (m_any[i] && now - m_last[i] < 10000) { m_suppressed++; return false; }
        m_any[i] = true; m_last[i] = now; return true;
    }
    if (m_any[i] && now - m_last[i] < m_cfg.cooldownMs) { m_suppressed++; return false; }
    int limit = m_cfg.maxPerHour;
    if (limit < 1) limit = 1;
    if (limit > kWindow) limit = kWindow;
    int inHour = 0;
    for (int j = 0; j < kWindow; j++) if (m_ring[j] && now - m_ring[j] < 3600000ULL) inHour++;
    if (inHour >= limit) { m_suppressed++; return false; }
    m_ring[m_head] = now ? now : 1; m_head = (m_head + 1) % kWindow;
    m_any[i] = true; m_last[i] = now;
    return true;
}

static int push(AlertEvent *out, int n, int k, AlertKind kind, const char *title, const char *body)
{
    if (k >= n) return k;
    out[k].kind = kind;
    snprintf(out[k].title, sizeof out[k].title, "%s", title);
    snprintf(out[k].body, sizeof out[k].body, "%s", body);
    return k + 1;
}

int AlertRules::evaluate(const AlertInputs &in, uint64_t now, AlertEvent *out, int n)
{
    int k = 0;
    char b[160];

    // ---- overheat: over a Costean limit or the stock protection tripped (latched, 4 C hysteresis)
    bool chipHot = in.chipLimitC > 0 && in.chipTempC >= in.chipLimitC;
    bool vrHot = in.vrLimitC > 0 && in.vrTempC >= in.vrLimitC;
    bool cool = (in.chipLimitC <= 0 || in.chipTempC < in.chipLimitC - 4) && (in.vrLimitC <= 0 || in.vrTempC < in.vrLimitC - 4) && !in.boardOverheat;
    if (!m_hot && (chipHot || vrHot || in.boardOverheat)) {
        m_hot = true;
        if (in.boardOverheat) snprintf(b, sizeof b, "Overheat protection tripped: ASICs shut down (chip %.1f C, regulator %.1f C).", in.chipTempC, in.vrTempC);
        else if (chipHot) snprintf(b, sizeof b, "Chip temperature %.1f C reached the %d C limit. Costean is lowering the clock.", in.chipTempC, in.chipLimitC);
        else snprintf(b, sizeof b, "Regulator temperature %.1f C reached the %d C limit. Costean is lowering the clock.", in.vrTempC, in.vrLimitC);
        if (m_cfg.overheat) k = push(out, n, k, AlertKind::OVERHEAT, "Overheat", b);
    } else if (m_hot && cool) {
        m_hot = false;
        snprintf(b, sizeof b, "Temperatures back to normal (chip %.1f C, regulator %.1f C).", in.chipTempC, in.vrTempC);
        if (m_cfg.overheat && m_cfg.recovered) k = push(out, n, k, AlertKind::RECOVERED, "Cooled down", b);
    }

    // ---- hashrate drop: 10 min average vs 1 h baseline (baseline frozen while dropped / throttled)
    if (in.mining) {
        if (!m_miningSince) m_miningSince = now ? now : 1;
        const float aShort = 5.0f / 600.0f, aBase = 5.0f / 3600.0f;   // 5 s tick
        if (m_short <= 0) m_short = in.ghs; else m_short += aShort * (in.ghs - m_short);
        if (m_base <= 0) m_base = in.ghs;
        else if (!m_dropped && !in.throttled && m_short >= m_base * 0.9f) m_base += aBase * (in.ghs - m_base);
        bool long_enough = now - m_miningSince >= kMinMiningMs;
        bool low = m_base > 100.0f && m_short < m_base * (1.0f - m_cfg.dropPct / 100.0f) && !in.throttled;
        if (low && long_enough) {
            if (!m_dropSince) m_dropSince = now ? now : 1;
            if (!m_dropped && now - m_dropSince >= kDropHoldMs) {
                m_dropped = true;
                snprintf(b, sizeof b, "Hashrate dropped to %.2f TH/s (usual %.2f TH/s, -%d%%) for 10 min.", m_short / 1000.0f, m_base / 1000.0f,
                         (int) (100.0f - 100.0f * m_short / m_base));
                if (m_cfg.hashDrop) k = push(out, n, k, AlertKind::HASH_DROP, "Hashrate drop", b);
            }
        } else {
            m_dropSince = 0;
            if (m_dropped && m_short >= m_base * (1.0f - m_cfg.dropPct / 200.0f)) {
                m_dropped = false;
                snprintf(b, sizeof b, "Hashrate recovered: %.2f TH/s.", m_short / 1000.0f);
                if (m_cfg.hashDrop && m_cfg.recovered) k = push(out, n, k, AlertKind::RECOVERED, "Hashrate recovered", b);
            }
        }
    } else {
        m_miningSince = 0; m_dropSince = 0;
    }

    // ---- pools
    if (!in.poolConnected) {
        if (!m_noPoolSince) m_noPoolSince = now ? now : 1;
        if (!m_poolDown && now - m_noPoolSince >= kPoolLostMs) {
            m_poolDown = true;
            if (m_cfg.pool) k = push(out, n, k, AlertKind::POOL_LOST, "Pool lost", "No pool connection for 2 minutes. The miner keeps retrying.");
        }
    } else {
        m_noPoolSince = 0;
        if (m_poolDown) {
            m_poolDown = false;
            if (m_cfg.pool && m_cfg.recovered) k = push(out, n, k, AlertKind::RECOVERED, "Pool back", "Pool connection restored.");
        }
    }
    if (in.failover && !m_failover) {
        m_failover = true;
        if (m_cfg.pool) k = push(out, n, k, AlertKind::POOL_FAILOVER, "Pool failover", "A pool stopped answering. Its hashrate moved to the backup pool.");
    } else if (!in.failover && m_failover) {
        m_failover = false;
        if (m_cfg.pool && m_cfg.recovered) k = push(out, n, k, AlertKind::RECOVERED, "Failover ended", "All configured pools are healthy again.");
    }

    // ---- weak chips (alert when the count goes up)
    if (in.weakChips > m_weak) {
        if (in.worstChip >= 0) snprintf(b, sizeof b, "Chip %d is weak (%d weak chip%s). See Mining & Tuning > Chip health.", in.worstChip + 1, in.weakChips, in.weakChips == 1 ? "" : "s");
        else snprintf(b, sizeof b, "%d weak chip%s. See Mining & Tuning > Chip health.", in.weakChips, in.weakChips == 1 ? "" : "s");
        if (m_cfg.weakChip) k = push(out, n, k, AlertKind::WEAK_CHIP, "Weak chip", b);
    }
    m_weak = in.weakChips;
    return k;
}

} // namespace costean
