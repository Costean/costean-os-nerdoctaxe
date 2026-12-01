// Costean 2.0: a scheduled profile switch must not wipe the auto-tune lock.
// One saved lock per profile (ProfileLocks), driven the way costean_core's step() drives it.
#include "check.h"
#include <string.h>
#include "../../main/costean/tuning.h"
#include "../../main/costean/scheduler.h"
using namespace costean;

static Envelope env6() { Envelope e; e.minMhz = 500; e.maxMhz = 800; e.minMv = 1100; e.maxMv = 1260; e.stepMhz = 25; return e; }
static Limits lim() { Limits l; l.chipTempC = 68; l.vrTempC = 85; l.powerW = 200; l.psuW = 0; return l; }
static SearchConfig cfg() {
    SearchConfig c; c.enabled = true; c.goal = TuneGoal::EFFICIENCY;
    c.warmupMs = 100; c.windowMs = 200; c.watchMs = 400; c.stepMhz = 25; c.stepMv = 10; c.trimMarginMv = 10;
    c.chips = 8; c.maxClimbMhz = 750; return c;
}
static OpPoint preset(Profile p) {
    switch (p) { case Profile::ECO: return {600, 1100}; case Profile::TURBO: return {750, 1180}; default: return {700, 1150}; }
}
// A board where efficiency improves with clock and lower voltage, and errors appear under 1120 mV.
static Telemetry tel(OpPoint o) {
    Telemetry t; t.chipTempC = 58; t.vrTempC = 66; t.mining = true; t.rejectPct = 0.1f;
    t.ghs = expectedGhs(o.mhz, 8) * 0.985f;
    float jth = 15.0f + (o.mv - 1100) * 0.03f - (o.mhz - 600) * 0.006f;
    t.errorPct = o.mv < 1120 && o.mhz > 600 ? 5.0f : 0.1f; t.worstChipErrPct = t.errorPct * 1.5f;
    t.powerW = jth * t.ghs / 1000.0f; return t;
}

// The control loop of costean_core::step(), without hardware or NVS.
struct Rig {
    Searcher s; ProfileLocks book; AutoTune at; uint64_t now = 0; OpPoint out{}; int saves = 0;
    Rig() { s.configure(env6(), lim(), cfg()); }
    void step(Profile active, int ticks = 1) {
        for (int i = 0; i < ticks; i++) {
            book.follow(active, at, s);
            now += 50;
            OpPoint cur = out.mhz ? out : preset(active);
            out = s.step(preset(active), tel(cur), now);
            if (book.collect(active, at, s)) saves++;
        }
    }
    void untilLocked(Profile p) { for (int i = 0; i < 4000 && s.phase() != SearchPhase::LOCKED; i++) step(p); }
    SearchLock slot(Profile p) const { return ProfileLocks::get(at, p); }
};

TEST(stock_lock_survives_an_eco_window_and_comes_back) {
    Rig r; r.untilLocked(Profile::STOCK);
    CHECK(r.s.phase() == SearchPhase::LOCKED);
    SearchLock stock = r.slot(Profile::STOCK);
    CHECK(stock.valid()); CHECK_EQ(r.at.lockedMhz, stock.mhz);
    // a schedule window switches to ECO: the searcher starts ECO from scratch ...
    r.step(Profile::ECO);
    CHECK(r.book.current() == Profile::ECO);
    CHECK(!r.s.lock().valid());
    CHECK_EQ(r.at.lockedMhz, 0);                       // the running (ECO) profile has no lock yet
    // ... and the STOCK slot is untouched for the whole window
    for (int i = 0; i < 300; i++) { r.step(Profile::ECO); CHECK_EQ(r.slot(Profile::STOCK).mhz, stock.mhz); CHECK_EQ(r.slot(Profile::STOCK).mv, stock.mv); }
    // window ends: STOCK runs again from its saved lock, no new search
    r.step(Profile::STOCK);
    CHECK(r.s.lock().valid()); CHECK_EQ(r.s.lock().mhz, stock.mhz); CHECK_EQ(r.s.lock().mv, stock.mv);
    CHECK_EQ(r.out.mhz, stock.mhz); CHECK_EQ(r.out.mv, stock.mv);   // first point is the lock itself
    CHECK_EQ(r.at.lockedMhz, stock.mhz); CHECK_EQ(r.at.lockedMv, stock.mv);
    CHECK(!r.s.lockDirty());
}

TEST(each_profile_keeps_its_own_lock) {
    Rig r; r.untilLocked(Profile::STOCK); SearchLock stock = r.slot(Profile::STOCK);
    r.step(Profile::ECO); r.untilLocked(Profile::ECO); SearchLock eco = r.slot(Profile::ECO);
    CHECK(eco.valid()); CHECK(eco.mv <= 1100 + 10); CHECK(eco.mhz <= 750);
    CHECK_EQ(r.slot(Profile::STOCK).mhz, stock.mhz);
    for (int k = 0; k < 4; k++) {   // several day/night cycles
        r.step(Profile::STOCK, 40); CHECK_EQ(r.s.lock().mhz, stock.mhz);
        r.step(Profile::ECO, 40); CHECK_EQ(r.s.lock().mhz, eco.mhz); CHECK_EQ(r.s.lock().mv, eco.mv);
    }
    CHECK_EQ(r.slot(Profile::STOCK).mv, stock.mv); CHECK_EQ(r.slot(Profile::ECO).mv, eco.mv);
    CHECK(!r.slot(Profile::TURBO).valid());
}

TEST(real_schedule_night_eco_window_over_two_days) {
    Schedule sch; sch.enabled = true; sch.count = 1;
    sch.windows[0].enabled = true; sch.windows[0].days = 0x7f; sch.windows[0].start = 22 * 60; sch.windows[0].end = 7 * 60;
    sch.windows[0].profile = Profile::ECO;
    const Zone &ny = *zoneById("America/New_York");
    Rig r; SearchLock stock{}; int restores = 0, switches = 0; Profile last = Profile::NONE;
    int64_t t0 = daysFromCivil(2026, 12, 1) * 86400 + 12 * 3600;   // 07:00 EST
    for (int m = 0; m < 2 * 1440 + 120; m += 5) {   // to 09:00 on day 3
        ScheduleResult sr = sch.evaluate(t0 + m * 60, ny);
        Profile active = sr.profile != Profile::NONE ? sr.profile : Profile::STOCK;
        if (active != last) { switches++; if (active == Profile::STOCK && stock.valid()) restores++; last = active; }
        r.step(active, 8);
        if (!stock.valid() && r.slot(Profile::STOCK).valid()) stock = r.slot(Profile::STOCK);
        if (stock.valid()) { CHECK_EQ(r.slot(Profile::STOCK).mhz, stock.mhz); CHECK_EQ(r.slot(Profile::STOCK).mv, stock.mv); }
        if (active == Profile::STOCK && stock.valid() && r.s.phase() != SearchPhase::SEARCHING) CHECK_EQ(r.s.lock().mhz, stock.mhz);
    }
    CHECK(stock.valid()); CHECK(switches >= 4); CHECK(restores >= 2);
}

TEST(old_behaviour_a_changed_start_wipes_the_lock_without_follow) {
    // what 1.4 did: the searcher saw a new start point and restarted, marking the lock cleared
    Rig r; r.untilLocked(Profile::STOCK); CHECK(r.s.lock().valid());
    r.now += 50; r.s.step(preset(Profile::ECO), tel(preset(Profile::ECO)), r.now);
    CHECK(r.s.lockDirty()); CHECK(!r.s.lock().valid());
}

TEST(restart_one_profile_and_overheat_clear_all) {
    Rig r; r.untilLocked(Profile::STOCK); r.step(Profile::ECO); r.untilLocked(Profile::ECO);
    ProfileLocks::store(r.at, Profile::ECO, SearchLock{});      // "search again" on ECO only
    CHECK(!r.slot(Profile::ECO).valid()); CHECK(r.slot(Profile::STOCK).valid());
    r.at.clearLocks();                                          // board overheated
    CHECK(!r.slot(Profile::STOCK).valid()); CHECK_EQ(r.at.lockedMhz, 0);
}

TEST(legacy_single_lock_moves_into_the_saved_profile) {
    AutoTune a; a.lockedMhz = 725; a.lockedMv = 1130; a.lockedJth = 15.6f;
    CHECK(ProfileLocks::migrateLegacy(a, Profile::STOCK));
    CHECK_EQ(a.locks[(int) Profile::STOCK].mhz, 725); CHECK_EQ(a.locks[(int) Profile::ECO].mhz, 0);
    CHECK(!ProfileLocks::migrateLegacy(a, Profile::ECO));         // slots exist: nothing moves again
    AutoTune b; CHECK(!ProfileLocks::migrateLegacy(b, Profile::STOCK));
    AutoTune c; c.lockedMhz = 725; c.lockedMv = 1130; CHECK(!ProfileLocks::migrateLegacy(c, Profile::NONE));
}

TEST(invalid_profiles_are_ignored) {
    AutoTune a; ProfileLocks::store(a, Profile::NONE, SearchLock{700, 1150, 0, 0});
    CHECK(!ProfileLocks::get(a, Profile::NONE).valid()); CHECK_EQ(a.lockedMhz, 0);
}

int main() { return run_all("profile_locks"); }
