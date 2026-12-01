#pragma once
// Costean 1.3: read-only Stratum V2 connection status per pool slot, for the web UI.
#include <stdint.h>
#ifdef __cplusplus
#include "ArduinoJson.h"

struct Sv2Status {
    char state[20] = "idle";     // idle, handshake, setup, open-channel, ready, setup-failed, channel-rejected, disconnected
    char channel[10] = "";       // standard / extended
    char auth[12] = "";          // verified / unverified
    char lastError[48] = "";
    uint32_t channelId = 0;
    uint32_t jobs = 0;
    uint32_t ntimeRolls = 0;     // standard channel: re-sends with nTime+1
    uint32_t pdiff = 0;
    int64_t sinceUs = 0;
};

void sv2_status_set(int pool, const char *state, const char *err = nullptr);
Sv2Status &sv2_status(int pool);
void sv2_status_json(JsonArray a);
#endif
