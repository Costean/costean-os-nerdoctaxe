#include "check.h"
#include <string.h>
#include "../../main/costean/chip_health.h"
#include "../../main/costean/tuning.h"
using namespace costean;

static void feed(ChipHealth &h, float *ghs, float *err, uint64_t from, uint64_t to, bool mining = true)
{
    ChipSample s[8];
    for (uint64_t t = from; t < to; t += 5000) {
        for (int i = 0; i < 8; i++) { s[i].ghs = ghs[i]; s[i].errGhs = err[i]; s[i].tempC = 58; }
        h.update(s, 8, mining, t);
    }
}

TEST(healthy_board_has_no_weak_chip) {
    ChipHealth h; h.configure(ChipHealthCfg{}, 8);
    float g[8] = {1430, 1425, 1440, 1410, 1420, 1435, 1428, 1431}, e[8] = {3, 4, 2, 5, 3, 2, 4, 3};
    feed(h, g, e, 0, 3600000);
    CHECK_EQ(h.weakCount(), 0); CHECK_EQ(h.worstChip(), -1);
    for (int i = 0; i < 8; i++) CHECK(h.at(i).state == ChipState::OK);
}

TEST(warmup_ignores_first_two_minutes) {
    ChipHealth h; h.configure(ChipHealthCfg{}, 8);
    float g[8] = {1430, 1425, 1440, 1410, 200, 1435, 1428, 1431}, e[8] = {0};
    feed(h, g, e, 0, 100000);
    CHECK(h.at(4).state == ChipState::WARMUP); CHECK_EQ(h.weakCount(), 0);
}

TEST(low_chip_becomes_weak_only_after_confirm_time) {
    ChipHealth h; h.configure(ChipHealthCfg{}, 8);
    float g[8] = {1430, 1425, 1440, 1410, 1420, 1435, 1428, 1431}, e[8] = {0};
    feed(h, g, e, 0, 600000);
    g[5] = 1000;   // 70 % of median
    feed(h, g, e, 600000, 700000);
    CHECK(h.at(5).state == ChipState::WATCH); CHECK_EQ(h.weakCount(), 0);
    feed(h, g, e, 700000, 1000000);
    CHECK(h.at(5).state == ChipState::WEAK); CHECK_EQ(h.worstChip(), 5);
    CHECK(!strcmp(h.at(5).reason, "low hashrate"));
}

TEST(error_chip_becomes_weak) {
    ChipHealth h; h.configure(ChipHealthCfg{}, 8);
    float g[8] = {1430, 1425, 1440, 1410, 1420, 1435, 1428, 1431}, e[8] = {0};
    e[2] = 60;   // ~4 % hardware errors
    feed(h, g, e, 0, 1200000);
    CHECK(h.at(2).state == ChipState::WEAK); CHECK(!strcmp(h.at(2).reason, "hardware errors"));
    CHECK_EQ(h.weakCount(), 1);
}

TEST(single_spike_does_not_flag) {
    ChipHealth h; h.configure(ChipHealthCfg{}, 8);
    float g[8] = {1430, 1425, 1440, 1410, 1420, 1435, 1428, 1431}, e[8] = {0};
    feed(h, g, e, 0, 600000);
    float g2[8]; memcpy(g2, g, sizeof g); g2[1] = 0;   // one bad reading (counter glitch)
    feed(h, g2, e, 600000, 605000);
    feed(h, g, e, 605000, 1500000);
    CHECK_EQ(h.weakCount(), 0);
}

TEST(weak_clears_after_ten_good_minutes) {
    ChipHealth h; h.configure(ChipHealthCfg{}, 8);
    float g[8] = {1430, 1425, 1440, 1410, 1420, 1435, 1428, 1431}, e[8] = {0};
    e[3] = 80; feed(h, g, e, 0, 1200000);
    CHECK(h.at(3).state == ChipState::WEAK);
    e[3] = 0; feed(h, g, e, 1200000, 1500000);
    CHECK(h.at(3).state == ChipState::WEAK);            // still recovering
    feed(h, g, e, 1500000, 2400000);
    CHECK(h.at(3).state == ChipState::OK);
}

TEST(trim_is_off_by_default_and_capped) {
    ChipHealth h; h.configure(ChipHealthCfg{}, 8);
    float g[8] = {1430, 1425, 1440, 1410, 1420, 1435, 1428, 1431}, e[8] = {0};
    e[6] = 80; feed(h, g, e, 0, 1200000);
    CHECK_EQ(h.trimRequest(1200000), -1);                 // trim disabled
    ChipHealthCfg c; c.trimEnabled = true; c.maxTrimSteps = 9; h.configure(c, 8);
    CHECK_EQ(h.cfg().maxTrimSteps, 2);                    // hard cap -50 MHz
    CHECK_EQ(h.trimRequest(1200000), 6);
    h.trimApplied(6, 1200000); CHECK_EQ(h.trimSteps(6), -1);
    CHECK_EQ(h.trimRequest(1300000), -1);                 // settle time
    feed(h, g, e, 1200000, 2400000);
    CHECK_EQ(h.trimRequest(2400000), 6);
    h.trimApplied(6, 2400000);
    feed(h, g, e, 2400000, 4000000);
    CHECK_EQ(h.trimRequest(4000000), -1);                 // at the cap
    CHECK_EQ(h.trimSteps(6), -2);
    c.trimEnabled = false; h.configure(c, 8); CHECK_EQ(h.trimSteps(6), 0);   // turning it off restores the clock
}

TEST(trimmed_chip_is_judged_at_its_own_clock) {
    ChipHealthCfg c; c.trimEnabled = true; ChipHealth h; h.configure(c, 8);
    float g[8] = {1430, 1425, 1440, 1410, 1420, 1435, 1428, 1431}, e[8] = {0};
    feed(h, g, e, 0, 300000);
    h.trimApplied(0, 300000);
    g[0] = 1380;   // ~-3.5 % after a -25 MHz trim is expected, not weak
    feed(h, g, e, 300000, 2000000);
    CHECK(h.at(0).state == ChipState::OK);
}

TEST(governor_backs_off_and_holds_on_weak_chip) {
    AutoTune a; a.enabled = true; a.holdMs = 60000;
    Governor g; g.configure(Envelope{}, Limits{}, a);
    Telemetry t; t.chipTempC = 52; t.vrTempC = 55; t.powerW = 150;
    OpPoint o{};
    for (uint64_t now = 0; now <= 130000; now += 5000) o = g.step({700, 1150}, t, now);
    CHECK_EQ(g.tuneSteps(), 2); CHECK_EQ(o.mhz, 750);
    t.weakChips = 1;
    o = g.step({700, 1150}, t, 135000);
    CHECK_EQ(g.tuneSteps(), 1); CHECK(g.state() == GovState::BACKED_OFF); CHECK(!strcmp(g.reason(), "weak chip"));
    for (uint64_t now = 140000; now <= 600000; now += 5000) o = g.step({700, 1150}, t, now);
    CHECK_EQ(g.tuneSteps(), 0); CHECK_EQ(o.mhz, 700);
    t.weakChips = 0;
    for (uint64_t now = 605000; now <= 1200000; now += 5000) o = g.step({700, 1150}, t, now);
    CHECK_EQ(g.tuneSteps(), 0);                          // failed steps are never retried
    CHECK_EQ(o.mv, 1150);                                // voltage never raised
}

TEST(weak_chip_never_throttles_without_autotune) {
    Governor g; g.configure(Envelope{}, Limits{}, AutoTune{});
    Telemetry t; t.chipTempC = 52; t.vrTempC = 55; t.powerW = 150; t.weakChips = 3;
    OpPoint o{};
    for (uint64_t now = 0; now < 3600000; now += 5000) o = g.step({700, 1150}, t, now);
    CHECK_EQ(o.mhz, 700); CHECK_EQ(o.mv, 1150);
}

int main() { return run_all("chip_health"); }
