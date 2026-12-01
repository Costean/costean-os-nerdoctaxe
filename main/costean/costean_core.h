#pragma once
// Costean OS runtime: tuning profiles, safety governor, auto-tune, weekly schedules and the
// long (48 h) history that survives a reboot. ESP-IDF glue around the host-tested logic in
// tuning.h / scheduler.h / rollup.h.
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
#include "ArduinoJson.h"

struct CosteanLcdInfo {
    char profile[8];     // "ECO", "STOCK", "TURBO", "MANUAL"
    char state[12];      // "HOLD", "THROTTLE", "TUNE 725", "LOCK 725"
    char window[20];     // active schedule window name, "" if none
    uint8_t lcdMode;     // 0 normal, 1 dim, 2 off
    bool throttled;
    bool scheduled;
    int tuneSteps;
    int limitChip, limitVr, limitPower;
    uint16_t weakMask, watchMask, trimMask;   // Costean 1.3 per-chip health (bit = chip index)
    // Costean 1.4 auto-tune searcher (phase: 0 off, 1 searching, 2 trimming, 3 locked, 4 watching, 5 backoff)
    uint8_t tunePhase;
    int tuneMhz, tuneMv;
    uint8_t tuneProgress;  // 0-100 of the current window
    float tuneJth;
    // Costean 2.0.1: opt-in voltage raise while tuning
    bool tuneRaiseOn;      // the setting is on
    int tuneRaiseMv;       // trial mV above the profile voltage right now (0 = not raised)
};

void costean_init();
void costean_chip_nonce(int chip);         // Costean 1.3: a valid nonce from this chip (ASIC result task)                       // after the board and STRATUM_MANAGER exist
void costean_before_restart();             // flush history (waits up to 1.5 s)
uint8_t costean_lcd_mode();                // 0 normal, 1 dim, 2 off
void costean_lcd_info(CosteanLcdInfo &out);

// HTTP (under /api/costean)
void costean_status_json(JsonObject o);
void costean_config_json(JsonObject o);
void costean_history_json(JsonObject o);
// Validates and queues a config change. Returns nullptr on success, else an error string.
const char *costean_patch_config(const JsonDocument &doc);
#endif
