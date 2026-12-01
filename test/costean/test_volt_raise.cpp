// Costean 2.0.1: opt-in "Allow voltage increase while tuning" on the NerdOctAxe Gamma envelope.
// A simulated board answers every searcher trial (clock, voltage and per-chip trims).
#include "check.h"
#include <string.h>
#include "../../main/costean/tuning.h"
using namespace costean;

static Envelope env6() { Envelope e; e.minMhz = 500; e.maxMhz = 800; e.minMv = 1100; e.maxMv = 1260; e.stepMhz = 25; return e; }
static Limits lim() { Limits l; l.chipTempC = 68; l.vrTempC = 85; l.powerW = 200; return l; }
static SearchConfig cfg(bool raise, TuneGoal g = TuneGoal::HASHRATE)
{
    SearchConfig c;
    c.enabled = true; c.goal = g;
    c.warmupMs = 100; c.windowMs = 200; c.watchMs = 400;
    c.chips = 8; c.maxClimbMhz = 750;
    c.raiseMv = raise;
    return c;
}

// Simulated NerdOctAxe: board-wide errors at >= errMhz below needMv; an optional weak chip.
struct Model {
    int errMhz = 750, needMv = 1160;
    int weakChip = -1;          // chip index with 2.69 % errors
    int fixSteps = 1;           // trim steps that fix it (99 = never)
    bool trimCostsMore = false; // trimming loses far more than its clock
    float chipT = 58, vrT = 66; // board/ASIC sensor fallback (no per-chip sensors on rev 3.1)
    float jth = 14.0f, jthPerMv = 0.0f;
    float powerScale = 1.0f;
    bool tempsMissing = false;
};

static Telemetry answer(const Model &m, const OpPoint &p, const Searcher &s)
{
    Telemetry t;
    t.mining = true;
    t.chipTempC = m.tempsMissing ? 0 : m.chipT; t.vrTempC = m.tempsMissing ? 0 : m.vrT;
    t.rejectPct = 0.1f;
    t.nChips = 8;
    float ghs = 0;
    for (int i = 0; i < 8; i++) {
        int trim = s.chipTrimSteps(i);
        float chip = (p.mhz + 25 * trim) * 2.04f * 0.985f;
        t.chipErrPct[i] = 0.3f;
        if (i == m.weakChip) {
            bool fixed = -trim >= m.fixSteps;
            t.chipErrPct[i] = fixed ? 0.6f : 2.69f;
            if (!fixed) t.weakMask |= (uint16_t) (1u << i);
            if (trim < 0 && m.trimCostsMore) chip *= 0.80f;
        }
        ghs += chip * (1 - t.chipErrPct[i] / 100);
        if (t.chipErrPct[i] > t.worstChipErrPct) t.worstChipErrPct = t.chipErrPct[i];
    }
    t.weakChips = __builtin_popcount(t.weakMask);
    t.errorPct = (p.mhz >= m.errMhz && p.mv < m.needMv) ? 1.6f : 0.4f;
    t.ghs = ghs;
    float j = m.jth + m.jthPerMv * (p.mv - 1150);
    t.powerW = j * ghs / 1000.0f * m.powerScale;
    return t;
}

struct Run {
    Searcher s; Model m; OpPoint start{700, 1150}; uint64_t t = 0; OpPoint out{};
    int maxMv = 0, minMvSeen = 9999;
    explicit Run(const SearchConfig &c, Envelope e = env6()) { s.configure(e, lim(), c); }
    void go(int ticks) {
        for (int i = 0; i < ticks; i++) {
            t += 50;
            Telemetry tel = answer(m, out.mhz ? out : start, s);
            out = s.step(start, tel, t);
            if (out.mv > maxMv) maxMv = out.mv;
            if (out.mv < minMvSeen) minMvSeen = out.mv;
        }
    }
    bool logHas(const char *x) const {
        for (int i = 0; i < s.logCount(); i++) if (strstr(s.logAt(i).result, x)) return true;
        return false;
    }
    bool everLogged(const char *x) { return logHas(x); }
};

// watch the log across a long run (it keeps the last 8 entries only)
struct Trace {
    bool seen[16] = {};
    const char *keys[16]; int n = 0;
    int add(const char *k) { keys[n] = k; return n++; }
    void scan(const Searcher &s) { for (int i = 0; i < s.logCount(); i++) for (int k = 0; k < n; k++) if (strstr(s.logAt(i).result, keys[k])) seen[k] = true; }
};
static void runTraced(Run &r, Trace &tr, int ticks) { for (int i = 0; i < ticks; i++) { r.go(1); tr.scan(r.s); } }

TEST(off_by_default) {
    SearchConfig d; CHECK(!d.raiseMv); CHECK_EQ(d.maxTuneMv, 1200); CHECK_EQ(SearchConfig::kHardMaxTuneMv, 1250);
    AutoTune a; CHECK(!a.raiseMv); CHECK_EQ(a.maxTuneMv, 1200);
}

TEST(off_never_raises_and_matches_the_2_0_searcher) {
    // the same error wall with the setting off: identical outputs with or without per-chip telemetry
    Run a(cfg(false)), b(cfg(false));
    a.m.weakChip = 1;
    b.m.weakChip = 1;
    for (int i = 0; i < 600; i++) {
        a.go(1);
        // b sees the same telemetry without the 2.0.1 per-chip fields
        b.t += 50;
        Telemetry tel = answer(b.m, b.out.mhz ? b.out : b.start, b.s);
        tel.nChips = 0; tel.weakMask = 0;
        b.out = b.s.step(b.start, tel, b.t);
        CHECK(a.out.mhz == b.out.mhz && a.out.mv == b.out.mv);
        CHECK(a.out.mv <= 1150);
        for (int c = 0; c < 8; c++) CHECK_EQ(a.s.chipTrimSteps(c), 0);
    }
    CHECK(a.s.voltCap() == 1150);
}

TEST(raises_10mv_on_error_limited_step_and_retests_same_clock) {
    Run r(cfg(true));
    Trace tr; int k = tr.add("+10 mV retest");
    runTraced(r, tr, 2000);
    CHECK(tr.seen[k]);
    CHECK_EQ(r.maxMv, 1160);                // exactly one +10 mV step was needed
    CHECK(r.s.phase() == SearchPhase::LOCKED || r.s.phase() == SearchPhase::WATCHING);
    CHECK_EQ(r.s.lock().mhz, 750);          // reached the ceiling with the extra 10 mV
    CHECK_EQ(r.s.lock().mv, 1160);          // trim to 1150 errors again -> back to 1160 (no margin past the top)
}

TEST(no_raise_when_thermal_or_power_limited) {
    {   // chip temp inside the 2 C margin of the 68 C limit: errors at 750 stop the climb, no +mV
        Run r(cfg(true)); r.m.chipT = 66.5f;
        Trace tr; int k = tr.add("+10 mV"), n = tr.add("near a limit");
        runTraced(r, tr, 2000);
        CHECK(!tr.seen[k]); CHECK(tr.seen[n]); CHECK_EQ(r.maxMv, 1150);
    }
    {   // VR inside its margin
        Run r(cfg(true)); r.m.vrT = 83.5f;
        r.go(2000);
        CHECK_EQ(r.maxMv, 1150);
    }
    {   // board power at 96 % of the 200 W limit
        Run r(cfg(true)); r.m.powerScale = 192.0f / (14.0f * 750 * 2.04f * 8 * 0.98f / 1000.0f);
        r.go(2000);
        CHECK_EQ(r.maxMv, 1150);
    }
    {   // temperatures missing: never raise
        Run r(cfg(true)); r.m.tempsMissing = true;
        r.go(2000);
        CHECK_EQ(r.maxMv, 1150);
    }
}

TEST(limit_hit_while_raised_drops_back_immediately) {
    Run r(cfg(true));
    r.m.needMv = 1180;
    // run until the trial is raised, then overheat
    int guard = 0;
    while (r.out.mv <= 1150 && guard++ < 3000) r.go(1);
    CHECK(r.out.mv > 1150);
    r.m.chipT = 69;   // over the 68 C limit
    r.go(3);
    CHECK(r.out.mv <= 1150);   // straight back to (or under) the profile voltage
    r.m.chipT = 58;
    r.go(3000);
    CHECK(r.maxMv <= 1170);
    CHECK(r.s.lock().valid());
    CHECK(r.s.lock().mv <= 1150);   // no more raises this search
    CHECK_EQ(r.s.voltCap(), 1150);
}

TEST(respects_the_cap) {
    {   // errors at every voltage: 1160 .. 1200 then stops (default cap 1200)
        Run r(cfg(true)); r.m.needMv = 9999;
        Trace tr; int k = tr.add("cap reached");
        runTraced(r, tr, 5000);
        CHECK_EQ(r.maxMv, 1200); CHECK(tr.seen[k]);
        CHECK(r.s.lock().valid() && r.s.lock().mhz < 750);   // backed off below the error wall
    }
    {   // asking for 1300 clamps to the 1250 hard ceiling
        SearchConfig c = cfg(true); c.maxTuneMv = 1300;
        Run r(c); r.m.needMv = 9999; r.go(8000);
        CHECK_EQ(r.s.voltCap(), 1250); CHECK(r.maxMv <= 1250);
    }
    {   // 4-phase board list tops out at 1200: never above the board envelope
        Envelope e = env6(); e.maxMv = 1200;
        SearchConfig c = cfg(true); c.maxTuneMv = 1250;
        Run r(c, e); r.m.needMv = 9999; r.go(6000);
        CHECK_EQ(r.s.voltCap(), 1200); CHECK(r.maxMv <= 1200);
    }
}

TEST(weak_chip_is_trimmed_before_any_voltage) {
    Run r(cfg(true));
    r.m.errMhz = 9999;        // no board-wide wall: only chip 2 errors (2.69 %) at 725+
    r.m.weakChip = 1; r.m.fixSteps = 1;
    Trace tr; int t1 = tr.add("chip 2 -25 MHz trim retest"), t2 = tr.add("chip 2 trim -25 MHz fixed it"), v = tr.add("+10 mV");
    runTraced(r, tr, 3000);
    CHECK(tr.seen[t1]); CHECK(tr.seen[t2]); CHECK(!tr.seen[v]);
    CHECK_EQ(r.maxMv, 1150);
    CHECK_EQ(r.s.chipTrimSteps(1), -1);
    CHECK(r.s.lock().valid());
    CHECK_EQ(Searcher::trimOf(r.s.lock().trims, 1), -1);   // the trim is part of the lock
}

TEST(weak_chip_trim_not_enough_then_volts) {
    Run r(cfg(true));
    r.m.errMhz = 9999; r.m.weakChip = 1; r.m.fixSteps = 99;   // trimming never fixes it
    Trace tr; int t1 = tr.add("chip 2 -25 MHz trim retest"), n = tr.add("trim not enough: undo"), v = tr.add("+10 mV retest");
    int deepest = 0;
    for (int i = 0; i < 4000; i++) { r.go(1); tr.scan(r.s); if (r.s.chipTrimSteps(1) < deepest) deepest = r.s.chipTrimSteps(1); }
    CHECK(tr.seen[t1]); CHECK(tr.seen[n]); CHECK(tr.seen[v]);
    CHECK_EQ(deepest, -3);                 // went to -75 MHz first, never further
    CHECK_EQ(r.s.chipTrimSteps(1), 0);     // undone after it did not help
    CHECK(r.maxMv > 1150 && r.maxMv <= 1200);
}

TEST(weak_chip_trim_that_costs_hashrate_goes_to_volts) {
    Run r(cfg(true));
    r.m.errMhz = 9999; r.m.weakChip = 1; r.m.fixSteps = 1; r.m.trimCostsMore = true;
    Trace tr; int w = tr.add("trim lost GH/s: undo"), v = tr.add("+10 mV retest");
    runTraced(r, tr, 3000);
    CHECK(tr.seen[w]); CHECK(tr.seen[v]);
    CHECK(r.maxMv >= 1160);
}

TEST(per_profile_lock_keeps_the_raised_voltage_and_trims) {
    AutoTune at; at.raiseMv = true;
    SearchLock L{750, 1170, 12300, 14.1f};
    int tr[16] = {0, -2};
    L.trims = Searcher::packTrims(tr, 16);
    ProfileLocks::store(at, Profile::STOCK, L);
    ProfileLocks::store(at, Profile::ECO, SearchLock{600, 1100, 9800, 13.0f});
    SearchLock g = ProfileLocks::get(at, Profile::STOCK);
    CHECK_EQ(g.mv, 1170); CHECK_EQ(Searcher::trimOf(g.trims, 1), -2); CHECK_EQ(Searcher::trimOf(g.trims, 0), 0);

    Searcher s; s.configure(env6(), lim(), cfg(true));
    ProfileLocks pl;
    pl.follow(Profile::STOCK, at, s);
    Model m; m.needMv = 1170;
    OpPoint out{};
    uint64_t t = 0;
    for (int i = 0; i < 40; i++) { t += 50; out = s.step({700, 1150}, answer(m, out.mhz ? out : OpPoint{700, 1150}, s), t); }
    CHECK_EQ(out.mhz, 750); CHECK_EQ(out.mv, 1170);   // restored above the profile voltage, not dropped
    CHECK_EQ(s.chipTrimSteps(1), -2);
    // ECO window and back: STOCK keeps 1170 mV
    pl.follow(Profile::ECO, at, s); s.step({600, 1100}, answer(m, {600, 1100}, s), t += 50);
    pl.collect(Profile::ECO, at, s);
    CHECK_EQ(s.chipTrimSteps(1), 0);
    pl.follow(Profile::STOCK, at, s);
    CHECK_EQ(ProfileLocks::get(at, Profile::STOCK).mv, 1170);
    out = s.step({700, 1150}, answer(m, {700, 1150}, s), t += 50);
    CHECK_EQ(out.mv, 1170);
    // with the setting off the same saved lock no longer fits the profile and is not used
    Searcher off; off.configure(env6(), lim(), cfg(false));
    off.switchProfile(ProfileLocks::get(at, Profile::STOCK));
    out = off.step({700, 1150}, answer(m, {700, 1150}, off), 50);
    CHECK(out.mv <= 1150);
    CHECK_EQ(off.chipTrimSteps(1), 0);
}

TEST(efficiency_keeps_extra_volts_only_when_jth_improves) {
    // errors at 750 below 1160, and +10 mV costs efficiency: lock stays at 725 / 1150-ish
    SearchConfig c = cfg(true, TuneGoal::EFFICIENCY);
    Run r(c); r.m.jthPerMv = 0.05f;   // +10 mV = +0.5 J/TH
    Trace tr; int k = tr.add("+mV: no J/TH gain");
    runTraced(r, tr, 4000);
    CHECK(tr.seen[k]);
    CHECK(r.s.lock().valid());
    CHECK(r.s.lock().mv <= 1150);
    // same wall but extra volts cost nothing and the higher clock is more efficient: keeps 1160
    Run q(c); q.m.jthPerMv = -0.08f;
    q.go(4000);
    CHECK_EQ(q.s.lock().mhz, 750); CHECK(q.s.lock().mv >= 1150 && q.s.lock().mv <= 1160);
}

TEST(trim_and_margin_after_a_raised_lock) {
    // 750 needs 1180 to pass; trimming steps down 10 mV at a time and adds the 10 mV margin back
    Run r(cfg(true)); r.m.needMv = 1180;
    r.go(4000);
    CHECK_EQ(r.s.lock().mhz, 750);
    CHECK_EQ(r.s.lock().mv, 1180);
    CHECK_EQ(r.maxMv, 1180);
}

TEST(pack_trims_roundtrip) {
    int t[16] = {0, -1, -2, -3, 0, -5, 0, 0};
    uint32_t p = Searcher::packTrims(t, 16);
    CHECK_EQ(Searcher::trimOf(p, 0), 0); CHECK_EQ(Searcher::trimOf(p, 1), -1); CHECK_EQ(Searcher::trimOf(p, 2), -2);
    CHECK_EQ(Searcher::trimOf(p, 3), -3); CHECK_EQ(Searcher::trimOf(p, 5), -3); CHECK_EQ(Searcher::trimOf(p, 20), 0);
}

TEST(turning_the_setting_off_drops_extra_volts_and_trims) {
    Run r(cfg(true)); r.m.needMv = 1170; r.m.weakChip = 1; r.m.fixSteps = 1;
    r.go(3000);
    CHECK(r.s.lock().valid() && r.s.lock().mv > 1150);
    SearchConfig off = cfg(false);
    r.s.configure(env6(), lim(), off);
    r.maxMv = 0; r.go(3000);
    CHECK(r.maxMv <= 1150);
    for (int c = 0; c < 8; c++) CHECK_EQ(r.s.chipTrimSteps(c), 0);
    // and turning it on again keeps the (now 1150 mV) lock instead of starting over
    SearchLock before = r.s.lock();
    r.s.configure(env6(), lim(), cfg(true));
    CHECK(r.s.lock().mhz == before.mhz && r.s.lock().mv == before.mv);
}

TEST(tuner_off_clears_tuner_trims) {
    Run r(cfg(true)); r.m.errMhz = 9999; r.m.weakChip = 1; r.m.fixSteps = 1;
    r.go(3000);
    CHECK_EQ(r.s.chipTrimSteps(1), -1);
    SearchConfig c = cfg(true); c.enabled = false;
    r.s.configure(env6(), lim(), c);
    CHECK_EQ(r.s.chipTrimSteps(1), 0);
}

int main() { return run_all("volt_raise"); }
