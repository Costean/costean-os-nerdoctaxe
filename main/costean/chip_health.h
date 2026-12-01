#pragma once
// Costean OS per-ASIC health (pure logic, host tested).
//
// Every 5 s the firmware feeds each chip's measured hashrate and hardware-error hashrate
// (BM1370 registers 0x90 / 0x4C, read by the hashrate monitor) and temperature. This module
// smooths them, compares every chip with the median chip, and flags a chip as WEAK only after
// the problem has lasted for a while, so a single noisy reading never trips anything.
//
// What is per-chip and what is global on the NerdOctAxe (BM1370):
//  - measured per chip: hashrate, hardware-error rate, valid nonces, temperature
//  - core voltage is GLOBAL: all 8 chips share one regulator rail
//  - clock: the PLL register can be written to one chip address, so an optional,
//    EXPERIMENTAL, down-only per-chip clock trim is offered (off by default). Everything else
//    (profiles, governor, auto-tune) is board-wide.
#include <stdint.h>

namespace costean {

enum class ChipState : uint8_t { WARMUP = 0, OK = 1, WATCH = 2, WEAK = 3 };
const char *chipStateName(ChipState s);

struct ChipHealthCfg {
    bool enabled = true;
    float maxErrPct = 2.0f;        // hardware errors above this share of the chip's work = bad
    int lowPct = 85;               // below this % of the median chip's hashrate = bad
    uint32_t confirmMs = 180000;   // bad for 3 min before WEAK
    uint32_t clearMs = 600000;     // good for 10 min before WEAK clears
    uint32_t warmupMs = 120000;    // ignore after boot / clock change
    bool trimEnabled = false;      // EXPERIMENTAL per-chip down-trim, OFF by default
    int maxTrimSteps = 2;          // at most -2 steps (-50 MHz) on one chip
    uint32_t trimSettleMs = 600000;// wait 10 min after a trim before trimming that chip again
};

struct ChipSample {
    float ghs = 0;      // valid hashrate GH/s
    float errGhs = 0;   // hardware-error hashrate GH/s
    float tempC = 0;    // 0 = unknown
};

struct ChipStat {
    float ghs = 0, errGhs = 0;   // smoothed
    float errPct = 0;            // errGhs / (ghs + errGhs)
    float relPct = 100;          // % of the median chip
    float tempC = 0;
    uint32_t nonces = 0;         // valid nonces seen from this chip (since boot)
    ChipState state = ChipState::WARMUP;
    const char *reason = "";
    int trimSteps = 0;           // 0 or negative
    uint64_t badSince = 0, goodSince = 0, lastTrim = 0;
    bool seeded = false;
};

class ChipHealth {
  public:
    static constexpr int kMax = 16;
    void configure(const ChipHealthCfg &c, int chips);
    const ChipHealthCfg &cfg() const { return m_cfg; }
    // The clock or voltage changed: restart the warm-up (keeps trims and nonce counts).
    void opChanged(uint64_t now);
    void addNonce(int chip) { if (chip >= 0 && chip < m_n) m_s[chip].nonces++; }
    void update(const ChipSample *s, int n, bool mining, uint64_t now);

    int count() const { return m_n; }
    const ChipStat &at(int i) const { return m_s[i]; }
    int weakCount() const;
    int worstChip() const;   // index of the worst WEAK chip, or -1
    // EXPERIMENTAL trim: returns the chip that should be trimmed one more step now, or -1.
    // The caller applies it and then calls trimApplied().
    int trimRequest(uint64_t now) const;
    void trimApplied(int chip, uint64_t now);
    void resetTrims();
    int trimSteps(int chip) const { return chip >= 0 && chip < m_n ? m_s[chip].trimSteps : 0; }

  private:
    ChipHealthCfg m_cfg;
    int m_n = 0;
    ChipStat m_s[kMax];
    uint64_t m_warmUntil = 0;
    bool m_started = false;
};

} // namespace costean
