#pragma once
// Costean OS firmware alerts: when to alert and how often (pure logic, host tested).
// The miner itself posts to the user's Discord webhook and/or ntfy topic. Nothing runs on a
// computer or cloud service of ours.
#include <stdint.h>

namespace costean {

enum class AlertKind : uint8_t { OVERHEAT = 0, HASH_DROP, POOL_LOST, POOL_FAILOVER, WEAK_CHIP, RECOVERED, TEST, BLOCK, OTHER, COUNT };
const char *alertKindName(AlertKind k);

struct AlertCfg {
    bool overheat = true;
    bool hashDrop = true;
    bool pool = true;          // pool lost + failover
    bool weakChip = true;
    bool recovered = true;     // "back to normal" follow-ups
    int dropPct = 30;          // alert when the 10 min hashrate is this % below the 1 h baseline
    uint32_t cooldownMs = 30 * 60000;   // same kind at most every 30 min
    int maxPerHour = 6;        // all kinds together (block-found alerts are never dropped)
};

// Sliding one-hour window + per-kind cooldown.
class AlertLimiter {
  public:
    static constexpr int kWindow = 20;
    void configure(const AlertCfg &c) { m_cfg = c; }
    // true = send now (and records it). TEST only has a 10 s anti-double-click guard.
    bool allow(AlertKind k, uint64_t now);
    uint32_t suppressed() const { return m_suppressed; }
  private:
    AlertCfg m_cfg;
    uint64_t m_last[(int) AlertKind::COUNT] = {};
    bool m_any[(int) AlertKind::COUNT] = {};
    uint64_t m_ring[kWindow] = {};
    int m_head = 0;
    uint32_t m_suppressed = 0;
};

struct AlertInputs {
    bool mining = false;
    float chipTempC = 0, vrTempC = 0;
    int chipLimitC = 0, vrLimitC = 0;      // effective Costean limits
    bool boardOverheat = false;            // stock overheat protection tripped
    float ghs = 0;                         // current hashrate
    bool throttled = false;                // governor is holding the clock down on purpose
    bool poolConnected = true;             // at least one pool is up
    bool failover = false;                 // a pool's share is carried by the backup
    int weakChips = 0, worstChip = -1;
};

struct AlertEvent {
    AlertKind kind = AlertKind::OTHER;
    char title[40] = {0};
    char body[160] = {0};
};

class AlertRules {
  public:
    static constexpr uint32_t kPoolLostMs = 120000;   // 2 min without any pool
    static constexpr uint32_t kDropHoldMs = 600000;   // drop must last 10 min
    static constexpr uint32_t kMinMiningMs = 1200000; // and the miner must have mined 20 min
    void configure(const AlertCfg &c) { m_cfg = c; }
    // Returns the number of events written to out (max n).
    int evaluate(const AlertInputs &in, uint64_t now, AlertEvent *out, int n);
    float baselineGhs() const { return m_base; }
    float shortGhs() const { return m_short; }
  private:
    AlertCfg m_cfg;
    bool m_hot = false, m_dropped = false, m_poolDown = false, m_failover = false;
    int m_weak = 0;
    uint64_t m_noPoolSince = 0, m_dropSince = 0, m_miningSince = 0;
    float m_base = 0, m_short = 0;
};

} // namespace costean
