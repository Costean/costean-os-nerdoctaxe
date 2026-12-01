// Costean 1.4 auto-tune searcher on the NerdOctAxe Gamma envelope (8x BM1370, 6-phase TPS53667).
#include "check.h"
#include <string.h>
#include "../../main/costean/tuning.h"
using namespace costean;

static Envelope env6()
{
    Envelope e;   // nerdoctaxegamma 6-phase board lists
    e.minMhz = 500; e.maxMhz = 800; e.minMv = 1100; e.maxMv = 1260; e.stepMhz = 25;
    return e;
}
static Limits lim()
{
    Limits l;
    l.chipTempC = 68; l.vrTempC = 85; l.powerW = 200; l.psuW = 0;
    return l;
}
static SearchConfig cfg()
{
    SearchConfig c;
    c.enabled = true;
    c.goal = TuneGoal::EFFICIENCY;
    c.warmupMs = 100; c.windowMs = 200; c.watchMs = 400;
    c.stepMhz = 25; c.stepMv = 10; c.trimMarginMv = 10;
    c.chips = 8; c.maxClimbMhz = 750;   // stock 700 + 50 (the Turbo point)
    return c;
}
// Stable telemetry at a trial clock: ~98.5 % of theoretical for 8 chips, cool, well under 200 W.
static Telemetry ok(int mhz, float jth = 14.0f, float err = 0.1f)
{
    Telemetry t;
    t.chipTempC = 58; t.vrTempC = 66; t.mining = true; t.errorPct = err; t.rejectPct = 0.1f;
    t.ghs = expectedGhs(mhz, 8) * 0.985f;
    t.powerW = jth * (t.ghs / 1000.0f);
    t.worstChipErrPct = err * 1.5f;
    return t;
}

struct Run {
    Searcher s;
    OpPoint start{700, 1150};
    uint64_t t = 0;
    OpPoint last{};
    Run() { s.configure(env6(), lim(), cfg()); }
    OpPoint tick(const Telemetry &tel, uint64_t dt = 50, bool throttled = false) {
        t += dt; last = s.step(start, tel, t, throttled); return last;
    }
    OpPoint window(float jth = 14.0f, float err = 0.1f, bool throttled = false) {
        SearchPhase p0 = s.phase(); int f0 = s.trial().mhz, v0 = s.trial().mv;
        if (!f0) { tick(ok(start.mhz, jth, err), 50, throttled); f0 = last.mhz; v0 = last.mv; p0 = s.phase(); }
        for (int i = 0; i < 16; i++) {
            int f = s.trial().mhz ? s.trial().mhz : start.mhz;
            tick(ok(f, jth, err), 50, throttled);
            if (s.trial().mhz != f0 || s.trial().mv != v0 || s.phase() != p0) break;
        }
        return last;
    }
    OpPoint windowTel(Telemetry tl, bool throttled = false) {
        SearchPhase p0 = s.phase(); int f0 = s.trial().mhz, v0 = s.trial().mv;
        if (!f0) { tick(tl, 50, throttled); f0 = last.mhz; v0 = last.mv; p0 = s.phase(); }
        for (int i = 0; i < 16; i++) {
            tick(tl, 50, throttled);
            if (s.trial().mhz != f0 || s.trial().mv != v0 || s.phase() != p0) break;
        }
        return last;
    }
};

TEST(expected_hashrate_is_eight_chips) {
    CHECK(expectedGhs(700, 8) > 11423 && expectedGhs(700, 8) < 11425);   // 700 * 2.04 * 8 = 11424 GH/s
}

TEST(off_by_default_and_off_holds_profile) {
    SearchConfig d; CHECK(!d.enabled); AutoTune a; CHECK(!a.enabled);
    Searcher s; SearchConfig c = cfg(); c.enabled = false; s.configure(env6(), lim(), c);
    OpPoint o{};
    for (uint64_t t = 0; t < 10000; t += 100) o = s.step({700, 1150}, ok(700), t);
    CHECK_EQ(o.mhz, 700); CHECK_EQ(o.mv, 1150); CHECK(s.phase() == SearchPhase::OFF);
}

TEST(efficiency_climbs_to_ceiling_then_trims_and_locks_with_margin) {
    Run r;
    CHECK_EQ(r.window(14.6f).mhz, 725);
    CHECK(r.s.phase() == SearchPhase::SEARCHING);
    OpPoint o = r.window(14.1f);
    CHECK_EQ(o.mhz, 750);
    o = r.window(13.9f);                     // 750 is the ceiling: no 775, trim at 750
    CHECK_EQ(o.mhz, 750); CHECK_EQ(o.mv, 1140);
    CHECK(r.s.phase() == SearchPhase::TRIMMING);
    CHECK_EQ(r.window(13.7f).mv, 1130);
    CHECK_EQ(r.window(13.6f).mv, 1120);
    o = r.window(14.0f, 5.0f);               // 1120 fails on errors -> 1130 + 10 mV margin
    CHECK_EQ(o.mhz, 750); CHECK_EQ(o.mv, 1140);
    CHECK(r.s.lock().valid()); CHECK_EQ(r.s.lock().mhz, 750); CHECK_EQ(r.s.lock().mv, 1140);
    CHECK(r.s.lockDirty());
}

TEST(efficiency_peak_before_ceiling) {
    Run r;
    r.window(14.0f);                         // 700 baseline -> 725
    CHECK_EQ(r.last.mhz, 725);
    r.window(14.4f);                         // worse, confirming -> 750
    OpPoint o = r.window(14.5f);             // second worse -> trim at 700
    CHECK_EQ(o.mhz, 700); CHECK_EQ(o.mv, 1140);
}

TEST(never_raises_voltage_and_never_passes_750) {
    Run r; float jth = 16.0f;
    for (int i = 0; i < 30; i++) {
        jth -= 0.2f; OpPoint o = r.window(jth);
        CHECK(o.mhz >= 500 && o.mhz <= 750); CHECK(o.mv >= 1100 && o.mv <= 1150);
        if (r.s.phase() == SearchPhase::LOCKED) break;
    }
    CHECK(r.s.lock().mhz <= 750);
}

TEST(hashrate_goal_stops_at_error_wall) {
    Run r; SearchConfig c = cfg(); c.goal = TuneGoal::HASHRATE; r.s.configure(env6(), lim(), c);
    CHECK_EQ(r.window().mhz, 725);
    OpPoint o = r.window(14.0f, 3.0f);       // 725 errors -> back to 700, trim
    CHECK_EQ(o.mhz, 700); CHECK(o.mv <= 1150);
}

TEST(weak_chip_makes_a_window_unstable) {
    Run r;
    r.window(14.0f); CHECK_EQ(r.last.mhz, 725);
    Telemetry t = ok(725, 13.8f); t.weakChips = 1;
    OpPoint o = r.windowTel(t);
    CHECK_EQ(o.mhz, 700);                    // the climb ends at the last good point
    CHECK(r.s.phase() == SearchPhase::TRIMMING || r.s.phase() == SearchPhase::BACKOFF);
}

TEST(one_chip_erroring_makes_a_window_unstable) {
    Run r;
    r.window(14.0f); CHECK_EQ(r.last.mhz, 725);
    Telemetry t = ok(725, 13.8f, 0.4f); t.worstChipErrPct = 2.6f;   // board total fine, one chip over 2 %
    OpPoint o = r.windowTel(t);
    CHECK_EQ(o.mhz, 700);
}

TEST(rolls_back_on_overheating_and_on_throttle) {
    Run r; r.window(14.0f); CHECK_EQ(r.last.mhz, 725);
    Telemetry hot = ok(725); hot.vrTempC = 86;
    CHECK_EQ(r.tick(hot).mhz, 700);
    Run q; q.window(14.0f); CHECK_EQ(q.last.mhz, 725);
    CHECK_EQ(q.tick(ok(725), 50, true).mhz, 700);
}

TEST(power_cap_stops_climb_and_is_bounded) {
    Run r; SearchConfig c = cfg(); c.goal = TuneGoal::POWER_CAP; c.powerCapW = 170; r.s.configure(env6(), lim(), c);
    CHECK_EQ(r.s.powerCapW(), 170);
    CHECK_EQ(r.window(14.0f).mhz, 725);      // ~158 W at 700
    Telemetry near = ok(725, 14.0f); near.powerW = 163;   // over 95 % of 170 (161.5)
    OpPoint o = r.windowTel(near);
    CHECK_EQ(o.mhz, 725);                    // did not climb to 750
    CHECK(r.s.phase() == SearchPhase::TRIMMING || r.s.phase() == SearchPhase::LOCKED);
    Searcher s; c.powerCapW = 400; Limits l = lim(); s.configure(env6(), l, c);
    CHECK_EQ(s.powerCapW(), 200);            // never above the protective power limit
    l.psuW = 180; s.configure(env6(), l, c); CHECK_EQ(s.powerCapW(), 180);
}

TEST(missing_temps_do_not_climb) {
    Run r; Telemetry t = ok(700); t.chipTempC = 0; t.vrTempC = 0;
    OpPoint o = r.windowTel(t);
    CHECK_EQ(o.mhz, 700); CHECK(r.s.phase() != SearchPhase::LOCKED);
}

TEST(low_hashrate_is_unstable) {
    Run r; Telemetry t = ok(700); t.ghs = expectedGhs(700, 8) * 0.85f;   // e.g. one chip missing
    OpPoint o = r.windowTel(t);
    CHECK(o.mhz < 700 || r.s.phase() == SearchPhase::BACKOFF);
}

TEST(restore_lock_and_watch) {
    Run r; SearchLock L; L.mhz = 725; L.mv = 1130; L.ghs = 11650; L.jth = 13.9f; r.s.setLock(L);
    OpPoint o = r.tick(ok(725, 13.9f));
    CHECK_EQ(o.mhz, 725); CHECK_EQ(o.mv, 1130);
    CHECK(r.s.phase() == SearchPhase::WATCHING || r.s.phase() == SearchPhase::LOCKED);
    o = r.window(13.9f); CHECK_EQ(o.mhz, 725); CHECK_EQ(o.mv, 1130);
}

TEST(saved_lock_that_no_longer_fits_is_dropped) {
    Run r; SearchLock L; L.mhz = 800; L.mv = 1200; r.s.setLock(L);   // above 750 ceiling and above 1150
    OpPoint o = r.tick(ok(700));
    CHECK_EQ(o.mhz, 700); CHECK_EQ(o.mv, 1150);
    CHECK(!r.s.lock().valid()); CHECK(r.s.lockDirty());
    CHECK(r.s.phase() == SearchPhase::SEARCHING);
}

TEST(watch_errors_drop_one_step) {
    Run r; SearchLock L; L.mhz = 725; L.mv = 1130; L.ghs = 11650; L.jth = 13.9f; r.s.setLock(L);
    r.window(13.9f);
    for (int i = 0; i < 20 && r.s.phase() == SearchPhase::LOCKED; i++) r.tick(ok(725, 13.9f));
    OpPoint o = r.windowTel(ok(725, 13.9f, 5.0f));
    CHECK(o.mhz == 700 || o.mhz == 725);
    if (o.mhz == 700) CHECK_EQ(r.s.lock().mhz, 700);
}

TEST(restart_and_profile_change_start_over) {
    Run r; SearchLock L; L.mhz = 725; L.mv = 1130; r.s.setLock(L); r.tick(ok(725));
    r.s.restart(); CHECK(!r.s.lock().valid()); CHECK(r.s.lockDirty());
    OpPoint o = r.tick(ok(700)); CHECK_EQ(o.mhz, 700); CHECK_EQ(o.mv, 1150);
    r.window(14.0f); CHECK_EQ(r.last.mhz, 725);
    r.start = {600, 1100};                   // switched to Eco
    o = r.tick(ok(600)); CHECK_EQ(o.mhz, 600); CHECK_EQ(o.mv, 1100);
    CHECK(r.s.phase() == SearchPhase::SEARCHING);
}

TEST(voltage_floor_is_board_minimum_1100) {
    Run r; r.start = {700, 1110};
    r.window(13.0f); r.window(14.0f); OpPoint o = r.window(14.2f);
    for (int i = 0; i < 4 && r.s.phase() == SearchPhase::TRIMMING; i++) { o = r.window(12.8f); CHECK(o.mv >= 1100); }
    CHECK(o.mv >= 1100);
    if (r.s.lock().valid()) CHECK(r.s.lock().mv >= 1100 && r.s.lock().mv <= 1110);
}

TEST(four_phase_board_only_trims) {
    // 4-phase TPS53647 board: list tops out at its 600 MHz stock -> no climb, trim only
    Envelope e = env6(); e.maxMhz = 600;
    SearchConfig c = cfg(); c.maxClimbMhz = 650;
    Run r; r.start = {600, 1150}; r.s.configure(e, lim(), c);
    OpPoint o = r.window(14.0f);
    CHECK_EQ(o.mhz, 600); CHECK_EQ(o.mv, 1140);
    CHECK(r.s.phase() == SearchPhase::TRIMMING);
}

TEST(goal_and_phase_names) {
    CHECK(strcmp(tuneGoalName(TuneGoal::EFFICIENCY), "efficiency") == 0);
    CHECK(tuneGoalFromName("hashrate") == TuneGoal::HASHRATE);
    CHECK(tuneGoalFromName("power") == TuneGoal::POWER_CAP);
    CHECK(tuneGoalFromName("nope") == TuneGoal::EFFICIENCY);
    CHECK(strcmp(searchPhaseName(SearchPhase::LOCKED), "locked") == 0);
}

int main() { return run_all("searcher"); }
