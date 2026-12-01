#include "chip_health.h"
#include <string.h>

namespace costean {

const char *chipStateName(ChipState s)
{
    switch (s) {
    case ChipState::OK: return "ok";
    case ChipState::WATCH: return "watch";
    case ChipState::WEAK: return "weak";
    default: return "warmup";
    }
}

void ChipHealth::configure(const ChipHealthCfg &c, int chips)
{
    m_cfg = c;
    if (m_cfg.maxTrimSteps < 0) m_cfg.maxTrimSteps = 0;
    if (m_cfg.maxTrimSteps > 2) m_cfg.maxTrimSteps = 2;   // hard cap: -50 MHz
    if (chips < 0) chips = 0;
    if (chips > kMax) chips = kMax;
    if (chips != m_n) {
        m_n = chips;
        for (int i = 0; i < kMax; i++) m_s[i] = ChipStat();
        m_started = false;
    }
    if (!m_cfg.trimEnabled) resetTrims();
}

void ChipHealth::opChanged(uint64_t now)
{
    m_warmUntil = now + m_cfg.warmupMs;
    for (int i = 0; i < m_n; i++) { m_s[i].badSince = 0; }
}

static float median(float *v, int n)
{
    for (int i = 1; i < n; i++) { float k = v[i]; int j = i; while (j > 0 && v[j - 1] > k) { v[j] = v[j - 1]; j--; } v[j] = k; }
    if (n == 0) return 0;
    return n % 2 ? v[n / 2] : 0.5f * (v[n / 2 - 1] + v[n / 2]);
}

void ChipHealth::update(const ChipSample *s, int n, bool mining, uint64_t now)
{
    if (n > m_n) n = m_n;
    if (!m_started) { m_started = true; m_warmUntil = now + m_cfg.warmupMs; }
    if (!mining) { m_warmUntil = now + m_cfg.warmupMs; }
    // EMA with ~1 min time constant at a 5 s tick
    const float a = 0.08f;
    for (int i = 0; i < n; i++) {
        ChipStat &c = m_s[i];
        float g = s[i].ghs < 0 ? 0 : s[i].ghs, e = s[i].errGhs < 0 ? 0 : s[i].errGhs;
        if (!c.seeded) { c.ghs = g; c.errGhs = e; c.seeded = true; }
        else { c.ghs += a * (g - c.ghs); c.errGhs += a * (e - c.errGhs); }
        c.tempC = s[i].tempC;
        c.errPct = c.ghs + c.errGhs > 1.0f ? 100.0f * c.errGhs / (c.ghs + c.errGhs) : 0;
    }
    // compare with the median chip, scaled for trimmed chips (a trimmed chip is expected to be slower)
    float norm[kMax], tmp[kMax];
    int m = 0;
    for (int i = 0; i < n; i++) {
        // nominal 700 MHz class: one 25 MHz step is ~3.5 %; use a conservative 4 % per step
        float scale = 1.0f + 0.04f * (float) m_s[i].trimSteps;
        norm[i] = scale > 0.5f ? m_s[i].ghs / scale : m_s[i].ghs;
        tmp[m++] = norm[i];
    }
    float med = median(tmp, m);
    bool warm = now < m_warmUntil;
    for (int i = 0; i < n; i++) {
        ChipStat &c = m_s[i];
        c.relPct = med > 1.0f ? 100.0f * norm[i] / med : 100.0f;
        if (!m_cfg.enabled || !mining || warm || med <= 1.0f) {
            if (c.state != ChipState::WEAK) c.state = ChipState::WARMUP;
            c.reason = !m_cfg.enabled ? "off" : !mining ? "not mining" : "warming up";
            c.badSince = 0;
            continue;
        }
        bool errBad = c.errPct > m_cfg.maxErrPct;
        bool lowBad = c.relPct < (float) m_cfg.lowPct;
        bool watch = c.errPct > m_cfg.maxErrPct * 0.5f || c.relPct < (float) m_cfg.lowPct + 7.0f;
        if (errBad || lowBad) {
            c.goodSince = 0;
            if (!c.badSince) c.badSince = now ? now : 1;
            c.reason = errBad ? "hardware errors" : "low hashrate";
            if (now - c.badSince >= m_cfg.confirmMs) c.state = ChipState::WEAK;
            else if (c.state != ChipState::WEAK) c.state = ChipState::WATCH;
        } else {
            c.badSince = 0;
            if (c.state == ChipState::WEAK) {
                if (!c.goodSince) c.goodSince = now ? now : 1;
                if (now - c.goodSince >= m_cfg.clearMs) { c.state = ChipState::OK; c.goodSince = 0; }
                c.reason = "recovering";
            } else {
                c.state = watch ? ChipState::WATCH : ChipState::OK;
                c.reason = watch ? (c.errPct > m_cfg.maxErrPct * 0.5f ? "errors rising" : "slightly low") : "";
            }
        }
    }
}

int ChipHealth::weakCount() const
{
    int k = 0;
    for (int i = 0; i < m_n; i++) k += m_s[i].state == ChipState::WEAK;
    return k;
}

int ChipHealth::worstChip() const
{
    int w = -1; float worst = 1e9f;
    for (int i = 0; i < m_n; i++) {
        if (m_s[i].state != ChipState::WEAK) continue;
        float score = m_s[i].relPct - 10.0f * m_s[i].errPct;
        if (score < worst) { worst = score; w = i; }
    }
    return w;
}

int ChipHealth::trimRequest(uint64_t now) const
{
    if (!m_cfg.enabled || !m_cfg.trimEnabled) return -1;
    int w = worstChip();
    if (w < 0) return -1;
    const ChipStat &c = m_s[w];
    if (c.trimSteps <= -m_cfg.maxTrimSteps) return -1;
    if (c.lastTrim && now - c.lastTrim < m_cfg.trimSettleMs) return -1;
    // never trim more than 2 chips at once: a board-wide problem is the governor's job
    int trimmed = 0;
    for (int i = 0; i < m_n; i++) trimmed += m_s[i].trimSteps < 0 && i != w;
    if (trimmed >= 2) return -1;
    return w;
}

void ChipHealth::trimApplied(int chip, uint64_t now)
{
    if (chip < 0 || chip >= m_n) return;
    ChipStat &c = m_s[chip];
    c.trimSteps--;
    c.lastTrim = now ? now : 1;
    c.state = ChipState::WATCH;   // re-earn OK / WEAK at the new clock
    c.badSince = 0; c.goodSince = 0;
    c.reason = "trimmed";
}

void ChipHealth::resetTrims()
{
    for (int i = 0; i < kMax; i++) { m_s[i].trimSteps = 0; m_s[i].lastTrim = 0; }
}

} // namespace costean
