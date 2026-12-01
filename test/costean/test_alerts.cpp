#include "check.h"
#include <string.h>
#include "../../main/costean/alert_rules.h"
using namespace costean;

static AlertInputs base() { AlertInputs i; i.mining = true; i.chipTempC = 58; i.vrTempC = 62; i.chipLimitC = 66; i.vrLimitC = 78; i.ghs = 11300; return i; }

TEST(limiter_cooldown_and_hourly_cap) {
    AlertCfg c; c.cooldownMs = 30 * 60000; c.maxPerHour = 3; AlertLimiter l; l.configure(c);
    CHECK(l.allow(AlertKind::OVERHEAT, 1000));
    CHECK(!l.allow(AlertKind::OVERHEAT, 60000));          // cooldown
    CHECK(l.allow(AlertKind::POOL_LOST, 61000));
    CHECK(l.allow(AlertKind::WEAK_CHIP, 62000));
    CHECK(!l.allow(AlertKind::HASH_DROP, 63000));         // 3 per hour
    CHECK(l.allow(AlertKind::BLOCK, 64000));              // a block is never dropped
    CHECK(l.allow(AlertKind::HASH_DROP, 3700000));        // window moved on
    CHECK(l.allow(AlertKind::TEST, 3701000)); CHECK(!l.allow(AlertKind::TEST, 3705000)); CHECK(l.allow(AlertKind::TEST, 3712000));
    CHECK_EQ(l.suppressed(), 3);
}

TEST(overheat_edge_and_recovery_with_hysteresis) {
    AlertRules r; AlertEvent ev[4]; AlertInputs i = base();
    CHECK_EQ(r.evaluate(i, 5000, ev, 4), 0);
    i.chipTempC = 66.2f; int n = r.evaluate(i, 10000, ev, 4);
    CHECK_EQ(n, 1); CHECK(ev[0].kind == AlertKind::OVERHEAT); CHECK(strstr(ev[0].body, "66.2") != nullptr);
    CHECK_EQ(r.evaluate(i, 15000, ev, 4), 0);              // latched
    i.chipTempC = 63; CHECK_EQ(r.evaluate(i, 20000, ev, 4), 0);   // inside hysteresis
    i.chipTempC = 61; n = r.evaluate(i, 25000, ev, 4); CHECK_EQ(n, 1); CHECK(ev[0].kind == AlertKind::RECOVERED);
    i.boardOverheat = true; n = r.evaluate(i, 30000, ev, 4); CHECK_EQ(n, 1); CHECK(strstr(ev[0].body, "shut down") != nullptr);
}

TEST(hashrate_drop_needs_time_and_ignores_throttle) {
    AlertRules r; AlertEvent ev[4]; AlertInputs i = base();
    uint64_t t = 0;
    for (; t < 3600000; t += 5000) CHECK_EQ(r.evaluate(i, t, ev, 4), 0);
    i.ghs = 6000; i.throttled = true;                      // governor throttling on purpose: no alert
    for (; t < 5400000; t += 5000) CHECK_EQ(r.evaluate(i, t, ev, 4), 0);
    i.throttled = false; i.ghs = 11300;
    for (; t < 9000000; t += 5000) r.evaluate(i, t, ev, 4);
    i.ghs = 7000; int got = 0; uint64_t first = 0;
    for (; t < 11000000; t += 5000) { int n = r.evaluate(i, t, ev, 4); if (n && ev[0].kind == AlertKind::HASH_DROP) { got++; if (!first) first = t; } }
    CHECK_EQ(got, 1); CHECK(first > 9000000 + 600000);
    i.ghs = 11300; int rec = 0;
    for (; t < 13000000; t += 5000) { int n = r.evaluate(i, t, ev, 4); if (n && ev[0].kind == AlertKind::RECOVERED) rec++; }
    CHECK_EQ(rec, 1);
}

TEST(pool_lost_after_two_minutes_and_failover_edge) {
    AlertRules r; AlertEvent ev[4]; AlertInputs i = base();
    i.poolConnected = false;
    CHECK_EQ(r.evaluate(i, 1000, ev, 4), 0);
    CHECK_EQ(r.evaluate(i, 100000, ev, 4), 0);
    int n = r.evaluate(i, 125000, ev, 4); CHECK_EQ(n, 1); CHECK(ev[0].kind == AlertKind::POOL_LOST);
    CHECK_EQ(r.evaluate(i, 200000, ev, 4), 0);
    i.poolConnected = true; i.failover = true; n = r.evaluate(i, 205000, ev, 4);
    CHECK_EQ(n, 2); CHECK(ev[0].kind == AlertKind::RECOVERED); CHECK(ev[1].kind == AlertKind::POOL_FAILOVER);
}

TEST(weak_chip_alert_on_increase_only) {
    AlertRules r; AlertEvent ev[4]; AlertInputs i = base();
    i.weakChips = 1; i.worstChip = 5; int n = r.evaluate(i, 1000, ev, 4);
    CHECK_EQ(n, 1); CHECK(ev[0].kind == AlertKind::WEAK_CHIP); CHECK(strstr(ev[0].body, "Chip 6") != nullptr);
    CHECK_EQ(r.evaluate(i, 6000, ev, 4), 0);
    i.weakChips = 0; CHECK_EQ(r.evaluate(i, 11000, ev, 4), 0);
}

TEST(disabled_kinds_stay_silent) {
    AlertCfg c; c.overheat = false; c.pool = false; c.weakChip = false; AlertRules r; r.configure(c); AlertEvent ev[4]; AlertInputs i = base();
    i.chipTempC = 70; i.poolConnected = false; i.weakChips = 2;
    CHECK_EQ(r.evaluate(i, 1000, ev, 4), 0); CHECK_EQ(r.evaluate(i, 200000, ev, 4), 0);
}

int main() { return run_all("alerts"); }
