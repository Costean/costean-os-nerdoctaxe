#include "sv2_status.h"
#include <stdio.h>
#include <string.h>
#include "esp_timer.h"

static Sv2Status s_st[4];   // Costean OS 2.0: one per split slot (SV2 runs on slots 1-2 only)

Sv2Status &sv2_status(int pool) { return s_st[pool & 3]; }

void sv2_status_set(int pool, const char *state, const char *err)
{
    Sv2Status &s = sv2_status(pool);
    snprintf(s.state, sizeof s.state, "%s", state ? state : "");
    if (err) snprintf(s.lastError, sizeof s.lastError, "%s", err);
    s.sinceUs = esp_timer_get_time();
}

void sv2_status_json(JsonArray a)
{
    int64_t now = esp_timer_get_time();
    for (int i = 0; i < 4; i++) {
        const Sv2Status &s = s_st[i];
        JsonObject o = a.add<JsonObject>();
        o["state"] = s.state; o["channel"] = s.channel; o["auth"] = s.auth; o["lastError"] = s.lastError;
        o["channelId"] = s.channelId; o["jobs"] = s.jobs; o["ntimeRolls"] = s.ntimeRolls; o["pdiff"] = s.pdiff;
        o["forSec"] = s.sinceUs ? (int) ((now - s.sinceUs) / 1000000) : 0;
    }
}
