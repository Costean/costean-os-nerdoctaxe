#pragma once

#include "stratum_manager.h"
#include "utils.h"
#include "../costean/pool_split.h"

// Costean OS: per-pool view for the LCD / API
struct CosteanPoolView {
    bool configured;
    bool healthy;
    int weight;        // configured split %
    int effective;     // after failover %
    float jobShare;    // fraction of jobs actually sent
    float creditedGhs; // from accepted share difficulty
    uint64_t accepted;
    uint64_t rejected;
};

class StratumManagerDualPool : public StratumManager {
    friend StratumTaskBase; ///< Allows StratumTaskBase to access private members

  protected:
    int m_balance = 50;
    int32_t m_error_accum = 0;
    costean::PoolSplit m_split;   // Costean OS multi-pool split + failover

    // Costean OS 2.0: one slot per split pool (up to four)
    uint64_t m_accepted[STRATUM_MAX_POOLS]{};
    uint64_t m_rejected[STRATUM_MAX_POOLS]{};
    uint64_t m_bestSessionDiff[STRATUM_MAX_POOLS]{};
    bool m_poolDiffErr[STRATUM_MAX_POOLS]{};
    uint32_t m_poolDifficulty[STRATUM_MAX_POOLS]{};
    double m_networkDifficulty[STRATUM_MAX_POOLS]{};
    uint8_t m_weights[STRATUM_MAX_POOLS]{255, 255, 255, 255};   // last weights given to m_split
    uint32_t m_asicPoolDiffs[STRATUM_MAX_POOLS]{0xffffffffu, 0xffffffffu, 0xffffffffu, 0xffffffffu};

    static bool validPool(int pool) { return pool >= 0 && pool < STRATUM_MAX_POOLS; }
    // the pool carrying the biggest share right now (for the single-pool compat fields)
    int leadPool() {
        int best = 0;
        for (int i = 1; i < STRATUM_MAX_POOLS; i++) if (m_split.effective(i) > m_split.effective(best)) best = i;
        return best;
    }
    uint64_t maxBestSession() {
        uint64_t m = 0;
        for (int i = 0; i < STRATUM_MAX_POOLS; i++) m = std::max(m, m_bestSessionDiff[i]);
        return m;
    }

    virtual void reconnectTimerCallback(int index);
    virtual void connectedCallback(int index);
    virtual void disconnectedCallback(int index);

    virtual bool acceptsNotifyFrom(int pool);

    virtual void setPoolDifficulty(int pool, uint32_t diff) {
        if (validPool(pool)) m_poolDifficulty[pool] = diff;
    };

    virtual void setNetworkDifficulty(int pool, uint32_t nbits) {
        if (validPool(pool) && nbits != 0) {
            m_networkDifficulty[pool] = calculateNetworkDifficulty(nbits);
        }
    }

    virtual void acceptedShare(int pool);

    virtual void rejectedShare(int pool)
    {
        if (validPool(pool)) m_rejected[pool]++;
    }

    virtual int getPoolMode() {
        return 1;
    }


  public:
    StratumManagerDualPool();

    // Costean OS 2.0: store pools 3/4 (pools[2], pools[3]: url, port, user, password, tls,
    // enonceSubscribe) and the split weights ("splitWeights": [p1..p4] or pools[i].weight).
    // Writes NVS only; loadSettings() applies it.
    static void saveSplitPools(const JsonDocument &doc);

    bool getPoolDiffErr(int i) {
        if (!validPool(i)) {
            return false;
        }
        return m_poolDiffErr[i];
    }

    virtual const char *getPoolHost(int pool);
    virtual int getPoolPort(int pool);

    virtual uint32_t selectAsicDiff(int pool, uint32_t poolDiff);

    virtual int getNextActivePool();

    bool isDualPool() const override { return true; }

    // Costean OS: snapshot of the split for the LCD and /api/costean (n <= STRATUM_MAX_POOLS)
    void getSplitView(CosteanPoolView *v, int n);
    bool isFailoverActive();

    virtual void checkForBestDiff(int pool, double diff, uint32_t nbits);

    virtual void getManagerInfoJson(JsonObject &obj, bool verbose);

    virtual void loadSettings();
    virtual void saveSettings(const JsonDocument &doc);

    virtual uint64_t getSharesAccepted(int pool);
    virtual uint64_t getSharesRejected(int pool);

    float getActivePoolHashrate(int pool);
    int getActivePoolBalance(int pool);

    // aggregated
    virtual uint64_t getSharesAccepted() {
        uint64_t n = 0;
        for (int i = 0; i < STRATUM_MAX_POOLS; i++) n += m_accepted[i];
        return n;
    }

    virtual uint64_t getSharesRejected() {
        uint64_t n = 0;
        for (int i = 0; i < STRATUM_MAX_POOLS; i++) n += m_rejected[i];
        return n;
    }

    virtual uint32_t getPoolDifficulty() {
        return m_poolDifficulty[leadPool()];
    };

    virtual double getNetworkDifficulty() {
        int l = leadPool();
        if (m_networkDifficulty[l] > 0) return m_networkDifficulty[l];
        for (int i = 0; i < STRATUM_MAX_POOLS; i++) if (m_networkDifficulty[i] > 0) return m_networkDifficulty[i];
        return 0;
    }

    virtual void resetPoolSessionStats(int pool) override {
        if (!validPool(pool)) return;
        StratumManager::resetPoolSessionStats(pool);
        m_accepted[pool] = 0;
        m_rejected[pool] = 0;
        m_bestSessionDiff[pool] = 0;
        m_split.resetStats(pool);
        suffixString(maxBestSession(), m_bestSessionDiffString, DIFF_STRING_SIZE, 0);
        if (m_stratumTasks[pool]) m_stratumTasks[pool]->m_poolErrors = 0;
    }

    virtual void resetSessionStats() override {
        PThreadGuard lock(m_mutex);
        for (int i = 0; i < STRATUM_MAX_POOLS; i++) {
            resetPoolSessionStats(i);
        }
        m_foundBlocks = 0;
    }

    virtual uint64_t getBestSessionDiff() {
        return maxBestSession();
    }

    virtual int getPoolErrors() {
        int n = 0;
        for (int i = 0; i < STRATUM_MAX_POOLS; i++) if (m_stratumTasks[i]) n += m_stratumTasks[i]->m_poolErrors;
        return n;
    }

    virtual int getCompatPingPoolIndex() {
        return leadPool();
    }
};
