#include "costean_core.h"

#include <algorithm>
#include <math.h>
#include <string.h>
#include <time.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"

#include "global_state.h"
#include "nvs_config.h"
#include "psram_allocator.h"
#include "rollup.h"
#include "scheduler.h"
#include "tuning.h"
#include "chip_health.h"
#include "alert_rules.h"
#include "../discord.h"
#include "../stratum/stratum_manager_dual_pool.h"
#include "../stratum/sv2_status.h"

using namespace costean;

static const char *TAG = "costean";
static const char *NVS_NS = "costean";
#define TICK_MS 5000

namespace {

struct Cfg {
    Profile profile = Profile::CUSTOM;   // "Manual": the saved Mining & Tuning values (stock behaviour)
    Limits limits;
    AutoTune autotune;
    Schedule schedule;
    char tz[32] = "America/New_York";
    ChipHealthCfg chip;          // Costean 1.3 per-chip health (trim OFF by default)
    AlertCfg alerts;             // Costean 1.3 firmware alerts
    char ntfyUrl[160] = "";      // Costean 1.3 ntfy topic URL ("" = off)
    char ntfyToken[80] = "";     // Costean 1.3 optional ntfy access token
};

SemaphoreHandle_t s_mx = nullptr;
Cfg s_cfg;
bool s_cfgDirty = false;            // save config to NVS from the task
Presets s_presets;
Governor s_gov;                     // Costean 1.4: safety/throttle layer only
Searcher s_search;                  // Costean 1.4: auto-tune searcher (off by default)
int s_climbCeil = 0;                // stock + 50 MHz, inside the board list
bool s_overheatSeen = false;

SearchLock slotLock(Profile p) { return ProfileLocks::get(s_cfg.autotune, p); }
void storeSlot(Profile p, const SearchLock &L) { ProfileLocks::store(s_cfg.autotune, p, L); }
ProfileLocks s_locks;               // Costean 2.0: per-profile auto-tune locks (host-tested)
Rollup s_roll;
ScheduleResult s_sched;
Profile s_active = Profile::CUSTOM;
OpPoint s_target{}, s_applied{};
Telemetry s_tel;
bool s_failover = false;
bool s_started = false;
volatile bool s_saveReq = false;
SemaphoreHandle_t s_saved = nullptr;
int64_t s_lastHistSave = 0;
uint64_t s_snapAcc = 0, s_snapRej = 0; int64_t s_snapT = 0; float s_rejPct = 0;
// Costean 1.3
ChipHealth s_chip;
AlertRules s_rules;
int s_lastF = 0, s_lastV = 0;
bool s_alertsDirty = true;
volatile uint32_t s_nonces[ChipHealth::kMax] = {0};

struct Lock {
    Lock() { if (s_mx) xSemaphoreTakeRecursive(s_mx, portMAX_DELAY); }
    ~Lock() { if (s_mx) xSemaphoreGiveRecursive(s_mx); }
};

int64_t utcNow() { time_t t = time(nullptr); return t > 1700000000 ? (int64_t) t : 0; }
uint64_t msNow() { return (uint64_t) (esp_timer_get_time() / 1000); }

const Zone &zone() { const Zone *z = zoneById(s_cfg.tz); return z ? *z : defaultZone(); }

void defaultSchedule(Schedule &s)
{
    s = Schedule();
    s.enabled = true;
    s.count = 1;
    Window &w = s.windows[0];
    w.enabled = true; w.days = 0x7f; w.start = 22 * 60; w.end = 7 * 60;
    w.profile = Profile::NONE; w.lcd = LcdMode::DIM;
    strcpy(w.name, "Night screen");
}

// ---------- JSON <-> config ----------
const char *lcdName(LcdMode m) { return m == LcdMode::DIM ? "dim" : m == LcdMode::OFF ? "off" : "normal"; }
LcdMode lcdFrom(const char *s) { return s && !strcmp(s, "dim") ? LcdMode::DIM : s && !strcmp(s, "off") ? LcdMode::OFF : LcdMode::NORMAL; }

void cfgToJson(const Cfg &c, JsonObject o, bool secrets = false)
{
    o["profile"] = profileName(c.profile);
    JsonObject l = o["limits"].to<JsonObject>();
    l["chipTemp"] = c.limits.chipTempC; l["vrTemp"] = c.limits.vrTempC; l["power"] = c.limits.powerW;
    JsonObject a = o["autotune"].to<JsonObject>();
    a["enabled"] = c.autotune.enabled;
    a["maxErrorPct"] = c.autotune.maxErrorPct; a["maxRejectPct"] = c.autotune.maxRejectPct;
    a["goal"] = tuneGoalName(c.autotune.goal); a["powerCap"] = c.autotune.powerCapW;
    a["raiseMv"] = c.autotune.raiseMv; a["maxTuneMv"] = c.autotune.maxTuneMv;   // Costean 2.0.1
    if (c.autotune.lockedMhz > 0) {
        a["lockedMhz"] = c.autotune.lockedMhz; a["lockedMv"] = c.autotune.lockedMv;
        a["lockedGhs"] = c.autotune.lockedGhs; a["lockedJth"] = c.autotune.lockedJth;
    }
    // Costean 2.0: per-profile locks {"eco":{mhz,mv,ghs,jth}, ...}
    {
        JsonObject L = a["locks"].to<JsonObject>();
        for (int p = (int) Profile::ECO; p <= (int) Profile::CUSTOM; p++) {
            const AutoTune::Slot &sl = c.autotune.locks[p];
            if (sl.mhz <= 0) continue;
            JsonObject o2 = L[profileName((Profile) p)].to<JsonObject>();
            o2["mhz"] = sl.mhz; o2["mv"] = sl.mv; o2["ghs"] = sl.ghs; o2["jth"] = sl.jth;
            if (sl.trims) o2["trims"] = sl.trims;
        }
    }
    JsonObject s = o["schedule"].to<JsonObject>();
    s["enabled"] = c.schedule.enabled; s["tz"] = c.tz;
    JsonArray w = s["windows"].to<JsonArray>();
    for (int i = 0; i < c.schedule.count; i++) {
        const Window &x = c.schedule.windows[i];
        JsonObject j = w.add<JsonObject>();
        j["on"] = x.enabled; j["days"] = x.days; j["start"] = x.start; j["end"] = x.end;
        j["profile"] = profileName(x.profile); j["lcd"] = lcdName(x.lcd); j["name"] = x.name;
    }
    JsonObject ch = o["chipHealth"].to<JsonObject>();
    ch["enabled"] = c.chip.enabled; ch["maxErrPct"] = c.chip.maxErrPct; ch["lowPct"] = c.chip.lowPct; ch["trim"] = c.chip.trimEnabled;
    JsonObject al = o["alerts"].to<JsonObject>();
    al["overheat"] = c.alerts.overheat; al["hashDrop"] = c.alerts.hashDrop; al["pool"] = c.alerts.pool;
    al["weakChip"] = c.alerts.weakChip; al["recovered"] = c.alerts.recovered; al["dropPct"] = c.alerts.dropPct;
    al["cooldownMin"] = (int) (c.alerts.cooldownMs / 60000); al["maxPerHour"] = c.alerts.maxPerHour;
    if (secrets) { al["ntfyUrl"] = c.ntfyUrl; al["ntfyToken"] = c.ntfyToken; }
    else {
        // the topic name works like a password on public ntfy servers: only show the server
        al["hasNtfy"] = c.ntfyUrl[0] != 0; al["hasNtfyToken"] = c.ntfyToken[0] != 0;
        char hint[64] = "";
        if (c.ntfyUrl[0]) { const char *p = strstr(c.ntfyUrl, "://"); p = p ? p + 3 : c.ntfyUrl; const char *sl = strchr(p, '/');
            snprintf(hint, sizeof hint, "%.*s/…", (int) (sl ? sl - c.ntfyUrl : (long) strlen(c.ntfyUrl)), c.ntfyUrl); }
        al["ntfyHint"] = hint;
    }
}

// strict: returns error string or nullptr; only touches fields present
const char *cfgFromJson(Cfg &c, JsonVariantConst o, bool fromNvs = false)
{
    if (o["profile"].is<const char *>()) {
        Profile p = profileFromName(o["profile"].as<const char *>());
        if (p == Profile::NONE) return "unknown profile";
        c.profile = p;
    }
    JsonVariantConst l = o["limits"];
    if (l.is<JsonObjectConst>()) {
        if (l["chipTemp"].is<int>()) { int v = l["chipTemp"]; if (v < 45 || v > 75) return "chip limit must be 45-75 C"; c.limits.chipTempC = v; }
        if (l["vrTemp"].is<int>()) { int v = l["vrTemp"]; if (v < 50 || v > 100) return "regulator limit must be 50-100 C"; c.limits.vrTempC = v; }
        if (l["power"].is<int>()) { int v = l["power"]; if (v < 40 || v > 280) return "power limit must be 40-280 W"; c.limits.powerW = v; }
    }
    JsonVariantConst a = o["autotune"];
    if (a.is<JsonObjectConst>()) {
        if (a["enabled"].is<bool>()) c.autotune.enabled = a["enabled"];
        if (a["maxSteps"].is<int>()) { int v = a["maxSteps"]; if (v < 1 || v > 4) return "auto-tune steps must be 1-4"; c.autotune.maxStepsUp = v; }
        if (a["maxErrorPct"].is<float>()) { float v = a["maxErrorPct"]; if (v < 0.2f || v > 3) return "error ceiling must be 0.2-3 %"; c.autotune.maxErrorPct = v; }
        if (a["maxRejectPct"].is<float>()) { float v = a["maxRejectPct"]; if (v < 0.2f || v > 5) return "reject ceiling must be 0.2-5 %"; c.autotune.maxRejectPct = v; }
        if (a["holdMin"].is<int>()) { int v = a["holdMin"]; if (v < 5 || v > 120) return "dwell must be 5-120 min"; c.autotune.holdMs = (uint32_t) v * 60000u; }
        if (a["goal"].is<const char *>()) {
            const char *g = a["goal"];
            if (strcmp(g, "efficiency") && strcmp(g, "hashrate") && strcmp(g, "power")) return "goal must be efficiency, hashrate or power";
            c.autotune.goal = tuneGoalFromName(g);
        }
        if (a["powerCap"].is<int>()) { int v = a["powerCap"]; if (v != 0 && (v < 40 || v > 280)) return "power cap must be 0 (limit) or 40-280 W"; c.autotune.powerCapW = v; }
        // Costean 2.0.1: opt-in voltage raise while tuning, cap 1100-1250 mV (board envelope applies on top)
        if (a["raiseMv"].is<bool>()) c.autotune.raiseMv = a["raiseMv"];
        if (a["maxTuneMv"].is<int>()) { int v = a["maxTuneMv"]; if (v < 1100 || v > SearchConfig::kHardMaxTuneMv) return "max tuning voltage must be 1100-1250 mV"; c.autotune.maxTuneMv = v; }
        // the locked point is written by the firmware only (NVS), never by a web patch
        if (fromNvs && a["lockedMhz"].is<int>() && a["lockedMv"].is<int>()) {
            c.autotune.lockedMhz = a["lockedMhz"]; c.autotune.lockedMv = a["lockedMv"];
            c.autotune.lockedGhs = a["lockedGhs"] | 0.0f; c.autotune.lockedJth = a["lockedJth"] | 0.0f;
        }
        if (fromNvs && a["locks"].is<JsonObjectConst>()) {
            for (JsonPairConst kv : a["locks"].as<JsonObjectConst>()) {
                Profile p = profileFromName(kv.key().c_str());
                if (p == Profile::NONE || !kv.value()["mhz"].is<int>() || !kv.value()["mv"].is<int>()) continue;
                AutoTune::Slot &sl = c.autotune.locks[(int) p];
                sl.mhz = kv.value()["mhz"]; sl.mv = kv.value()["mv"];
                sl.ghs = kv.value()["ghs"] | 0.0f; sl.jth = kv.value()["jth"] | 0.0f;
                sl.trims = kv.value()["trims"] | 0u;
            }
        }
    }
    JsonVariantConst s = o["schedule"];
    if (s.is<JsonObjectConst>()) {
        if (s["enabled"].is<bool>()) c.schedule.enabled = s["enabled"];
        if (s["tz"].is<const char *>()) {
            if (!zoneById(s["tz"].as<const char *>())) return "unknown time zone";
            strncpy(c.tz, s["tz"].as<const char *>(), sizeof(c.tz) - 1);
        }
        if (s["windows"].is<JsonArrayConst>()) {
            JsonArrayConst arr = s["windows"].as<JsonArrayConst>();
            if (arr.size() > (size_t) Schedule::kMaxWindows) return "at most 8 windows";
            Schedule ns = c.schedule; ns.count = 0;
            for (JsonVariantConst j : arr) {
                Window w;
                w.enabled = j["on"] | true;
                w.days = (uint8_t) (j["days"] | 0x7f);
                w.start = (uint16_t) (j["start"] | 0);
                w.end = (uint16_t) (j["end"] | 0);
                Profile p = Profile::NONE;
                const char *pn = j["profile"] | "none";
                if (strcmp(pn, "none")) { p = profileFromName(pn); if (p == Profile::NONE) return "unknown profile in window"; }
                w.profile = p;
                w.lcd = lcdFrom(j["lcd"] | "normal");
                strncpy(w.name, j["name"] | "", sizeof(w.name) - 1);
                const char *err = Schedule::validate(w);
                if (err) return err;
                ns.windows[ns.count++] = w;
            }
            c.schedule = ns;
        }
    }
    JsonVariantConst ch = o["chipHealth"];
    if (ch.is<JsonObjectConst>()) {
        if (ch["enabled"].is<bool>()) c.chip.enabled = ch["enabled"];
        if (ch["maxErrPct"].is<float>()) { float v = ch["maxErrPct"]; if (v < 0.5f || v > 10) return "chip error limit must be 0.5-10 %"; c.chip.maxErrPct = v; }
        if (ch["lowPct"].is<int>()) { int v = ch["lowPct"]; if (v < 50 || v > 95) return "weak-chip hashrate must be 50-95 % of the median"; c.chip.lowPct = v; }
        if (ch["trim"].is<bool>()) c.chip.trimEnabled = ch["trim"];
    }
    JsonVariantConst al = o["alerts"];
    if (al.is<JsonObjectConst>()) {
        if (al["overheat"].is<bool>()) c.alerts.overheat = al["overheat"];
        if (al["hashDrop"].is<bool>()) c.alerts.hashDrop = al["hashDrop"];
        if (al["pool"].is<bool>()) c.alerts.pool = al["pool"];
        if (al["weakChip"].is<bool>()) c.alerts.weakChip = al["weakChip"];
        if (al["recovered"].is<bool>()) c.alerts.recovered = al["recovered"];
        if (al["dropPct"].is<int>()) { int v = al["dropPct"]; if (v < 10 || v > 80) return "hashrate drop must be 10-80 %"; c.alerts.dropPct = v; }
        if (al["cooldownMin"].is<int>()) { int v = al["cooldownMin"]; if (v < 5 || v > 720) return "alert cooldown must be 5-720 min"; c.alerts.cooldownMs = (uint32_t) v * 60000u; }
        if (al["maxPerHour"].is<int>()) { int v = al["maxPerHour"]; if (v < 1 || v > 20) return "alerts per hour must be 1-20"; c.alerts.maxPerHour = v; }
        if (al["ntfyUrl"].is<const char *>()) {
            const char *u = al["ntfyUrl"];
            size_t n = strlen(u);
            if (n && (n >= sizeof(c.ntfyUrl) || (strncmp(u, "https://", 8) && strncmp(u, "http://", 7)) || strchr(u, ' ') || strchr(u, '"')))
                return "ntfy topic must be a full http(s):// URL under 160 characters";
            if (n) { const char *p = strstr(u, "://") + 3; const char *sl = strchr(p, '/'); if (!sl || !sl[1]) return "ntfy URL needs a topic, e.g. https://ntfy.sh/your-topic"; }
            snprintf(c.ntfyUrl, sizeof c.ntfyUrl, "%s", u);
        }
        if (al["ntfyToken"].is<const char *>()) {
            const char *t = al["ntfyToken"];
            if (strlen(t) >= sizeof(c.ntfyToken) || strchr(t, ' ') || strchr(t, '\r') || strchr(t, '\n')) return "ntfy token too long or invalid";
            snprintf(c.ntfyToken, sizeof c.ntfyToken, "%s", t);
        }
    }
    return nullptr;
}

// ---------- NVS (only from the Costean task: it has an internal-RAM stack) ----------
bool s_cfgLoaded = false;   // a saved config exists: never overwrite the user's limits with board defaults

void nvsLoad()
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) return;
    size_t len = 0;
    if (nvs_get_blob(h, "cfg", nullptr, &len) == ESP_OK && len > 0 && len < 4096) {
        char *buf = (char *) malloc(len + 1);
        if (buf && nvs_get_blob(h, "cfg", buf, &len) == ESP_OK) {
            buf[len] = 0;
            PSRAMAllocator al; JsonDocument d(&al);
            if (!deserializeJson(d, buf)) {
                Cfg c = s_cfg;
                const char *err = cfgFromJson(c, d.as<JsonVariantConst>(), true);
                if (!err) { s_cfg = c; s_cfgLoaded = true; } else ESP_LOGW(TAG, "saved config ignored: %s", err);
            }
        }
        free(buf);
    }
    len = Rollup::kBlobSize;
    uint8_t *hb = (uint8_t *) malloc(len);
    if (hb && nvs_get_blob(h, "hist", hb, &len) == ESP_OK) {
        if (s_roll.restore(hb, len)) ESP_LOGI(TAG, "history restored: %d points", s_roll.size());
        else ESP_LOGW(TAG, "saved history invalid, starting empty");
    }
    free(hb);
    nvs_close(h);
}

void nvsSaveCfg()
{
    PSRAMAllocator al; JsonDocument d(&al);
    { Lock l; cfgToJson(s_cfg, d.to<JsonObject>(), true); s_cfgDirty = false; }
    size_t n = measureJson(d) + 1;
    char *buf = (char *) malloc(n);
    if (!buf) return;
    serializeJson(d, buf, n);
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        if (nvs_set_blob(h, "cfg", buf, n - 1) == ESP_OK) nvs_commit(h);
        nvs_close(h);
    }
    free(buf);
}

void nvsSaveHist()
{
    uint8_t *buf = (uint8_t *) malloc(Rollup::kBlobSize);
    if (!buf) return;
    size_t n;
    { Lock l; n = s_roll.save(buf, Rollup::kBlobSize); }
    nvs_handle_t h;
    if (n && nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        if (nvs_set_blob(h, "hist", buf, n) == ESP_OK) nvs_commit(h);
        nvs_close(h);
    }
    free(buf);
}

// ---------- board envelope / presets ----------
Limits effectiveLimits();

SearchConfig searchConfig(Board *b)
{
    SearchConfig sc;
    sc.enabled = s_cfg.autotune.enabled;
    sc.goal = s_cfg.autotune.goal;
    sc.powerCapW = s_cfg.autotune.powerCapW;
    sc.maxErrorPct = s_cfg.autotune.maxErrorPct;
    sc.maxRejectPct = s_cfg.autotune.maxRejectPct;
    sc.chips = b && b->getAsicCount() > 0 ? b->getAsicCount() : 8;
    sc.maxClimbMhz = s_climbCeil;
    sc.raiseMv = s_cfg.autotune.raiseMv;
    sc.maxTuneMv = s_cfg.autotune.maxTuneMv;
    return sc;
}

void setupBoard(Board *b)
{
    Envelope e;
    const auto &fl = b->getFrequencyOptions();
    const auto &vl = b->getVoltageOptions();
    if (!fl.empty()) { e.minMhz = (int) fl.front(); e.maxMhz = (int) fl.back(); for (auto f : fl) { e.minMhz = std::min(e.minMhz, (int) f); e.maxMhz = std::max(e.maxMhz, (int) f); } }
    if (!vl.empty()) { e.minMv = (int) vl.front(); e.maxMv = (int) vl.back(); for (auto v : vl) { e.minMv = std::min(e.minMv, (int) v); e.maxMv = std::max(e.maxMv, (int) v); } }
    if (b->getAbsMaxAsicVoltageMillis()) e.maxMv = std::min(e.maxMv, b->getAbsMaxAsicVoltageMillis());
    e.stepMhz = 25;
    s_presets.stock = {b->getDefaultAsicFrequency(), b->getDefaultAsicVoltageMillis()};
    if (b->getEcoAsicFrequency() > 0) s_presets.eco = {b->getEcoAsicFrequency(), b->getEcoAsicVoltageMillis()};
    else s_presets.eco = {std::max(e.minMhz, s_presets.stock.mhz - 100), std::max(e.minMv, s_presets.stock.mv - 50)};
    s_presets.turbo = {std::min(e.maxMhz, s_presets.stock.mhz + 50), std::min(e.maxMv, s_presets.stock.mv + 30)};
    // power limit default follows the regulator (6-phase 300 W class -> 200 W, 4-phase -> 170 W)
    if (!s_cfgLoaded && b->getMaxPin() > 0 && b->getMaxPin() < 280) s_cfg.limits.powerW = 170;
    // Costean 1.4: the climb never goes past the Turbo point (stock + 50 MHz, inside the board list).
    // On the 4-phase board (list tops out at its 600 MHz stock) the searcher can only trim voltage.
    s_climbCeil = s_presets.turbo.mhz;
    s_gov.configure(e, s_cfg.limits, AutoTune{});   // safety/throttle only; the searcher owns auto-tune
    s_search.configure(e, effectiveLimits(), searchConfig(b));
    // Costean 2.0: a 1.4 config has one lock and no per-profile slots: it belonged to the
    // profile saved then, so it moves into that profile's slot.
    if (ProfileLocks::migrateLegacy(s_cfg.autotune, s_cfg.profile)) s_cfgDirty = true;
    s_locks.forget();   // the first step() loads the lock of the profile running then
}

Limits effectiveLimits()
{
    // never above the stock overheat shutdown: stay 2 C below it
    Limits l = s_cfg.limits;
    int oh0 = Config::getFanOverheatTemp(0), oh1 = Config::getFanOverheatTemp(1);
    if (oh0 > 0) l.chipTempC = std::min(l.chipTempC, oh0 - 2);
    if (oh1 > 0) l.vrTempC = std::min(l.vrTempC, oh1 - 2);
    return l;
}

// ---------- the 5 s loop ----------
void readTelemetry(Board *b)
{
    Telemetry t;
    t.chipTempC = POWER_MANAGEMENT_MODULE.getChipTempMax();
    t.vrTempC = POWER_MANAGEMENT_MODULE.getVRTemp();
    t.powerW = POWER_MANAGEMENT_MODULE.getPower();
    float ok = 0, err = 0;
    float worst = 0;
    for (int i = 0; i < b->getAsicCount(); i++) {
        float co = HASHRATE_MONITOR.getChipHashrate(i), ce = HASHRATE_MONITOR.getChipErrorRate(i);
        ok += co; err += ce;
        if (co + ce > 1) worst = std::max(worst, 100.0f * ce / (co + ce));
    }
    t.errorPct = ok + err > 1 ? 100.0f * err / (ok + err) : 0;
    t.ghs = ok;                    // Costean 1.4: sum of the 8 chips (searcher J/TH and the 92 % check)
    t.worstChipErrPct = worst;     // Costean 1.4: one bad chip makes a search window unstable
    t.mining = !POWER_MANAGEMENT_MODULE.isShutdown() && b->isInitialized() && SYSTEM_MODULE.getBoardError() == Board::Error::NONE;
    // pool reject % over ~10 min windows
    if (STRATUM_MANAGER) {
        uint64_t a = STRATUM_MANAGER->getSharesAccepted(), r = STRATUM_MANAGER->getSharesRejected();
        int64_t now = (int64_t) msNow();
        if (s_snapT == 0 || a < s_snapAcc || r < s_snapRej) { s_snapT = now; s_snapAcc = a; s_snapRej = r; }
        else if (now - s_snapT >= 600000) {
            uint64_t da = a - s_snapAcc, dr = r - s_snapRej;
            s_rejPct = da + dr >= 20 ? 100.0f * dr / (float) (da + dr) : 0;
            s_snapT = now; s_snapAcc = a; s_snapRej = r;
        }
    }
    t.rejectPct = s_rejPct;
    t.weakChips = s_chip.weakCount();
    // Costean 2.0.1: per-chip errors and WEAK flags for the weak-chip trim / voltage-raise path
    {
        int n = std::min(b->getAsicCount(), (int) Telemetry::kChips);
        n = std::min(n, s_chip.count());
        t.nChips = n;
        for (int i = 0; i < n; i++) {
            float co = HASHRATE_MONITOR.getChipHashrate(i), ce = HASHRATE_MONITOR.getChipErrorRate(i);
            t.chipErrPct[i] = co + ce > 1 ? 100.0f * ce / (co + ce) : 0;
            if (s_chip.at(i).state == ChipState::WEAK) t.weakMask |= (uint16_t) (1u << i);
        }
    }
    s_tel = t;
}

// ---------- Costean 1.3: per-chip health + alerts (runs inside step, Costean task) ----------
void chipAndAlerts(Board *b, uint64_t now)
{
    int n = b->getAsicCount();
    if (n > ChipHealth::kMax) n = ChipHealth::kMax;
    {
        Lock l;
        if (s_chip.count() != n) s_chip.configure(s_cfg.chip, n);
        int f = b->getEffectiveAsicFrequency(), v = b->getEffectiveAsicVoltageMillis();
        if (f != s_lastF || v != s_lastV) { if (s_lastF) s_chip.opChanged(now); s_lastF = f; s_lastV = v; }
        ChipSample cs[ChipHealth::kMax];
        for (int i = 0; i < n; i++) { cs[i].ghs = HASHRATE_MONITOR.getChipHashrate(i); cs[i].errGhs = HASHRATE_MONITOR.getChipErrorRate(i); cs[i].tempC = b->getChipTemp(i); }
        s_chip.update(cs, n, s_tel.mining, now);
        // EXPERIMENTAL trim (off by default): only while the auto-tune searcher is off or locked
        if (s_cfg.chip.trimEnabled && s_gov.throttleSteps() == 0 &&
            (!s_search.enabled() || s_search.phase() == SearchPhase::LOCKED)) {
            int t = s_chip.trimRequest(now);
            if (t >= 0) { s_chip.trimApplied(t, now); ESP_LOGW(TAG, "chip %d weak: trimming its clock to %d MHz below the board", t + 1, -25 * s_chip.trimSteps(t)); }
        }
        // the deeper of the chip-health trim (max -50) and the 2.0.1 tuner trim (max -75) wins
        for (int i = 0; i < n; i++) b->setChipTrimMhz(i, 25 * std::min(s_chip.trimSteps(i), s_search.chipTrimSteps(i)));
    }
    if (s_alertsDirty) {
        Lock l;
        s_rules.configure(s_cfg.alerts);
        discordAlerter.setCostean(s_cfg.alerts, s_cfg.ntfyUrl, s_cfg.ntfyToken);
        s_alertsDirty = false;
    }
    AlertInputs in;
    {
        Lock l;
        Limits lim = effectiveLimits();
        in.mining = s_tel.mining; in.chipTempC = s_tel.chipTempC; in.vrTempC = s_tel.vrTempC;
        in.chipLimitC = lim.chipTempC; in.vrLimitC = lim.vrTempC;
        in.boardOverheat = SYSTEM_MODULE.getBoardError() != Board::Error::NONE && POWER_MANAGEMENT_MODULE.isShutdown();
        in.ghs = SYSTEM_MODULE.getCurrentHashrate();
        in.throttled = s_gov.throttleSteps() > 0;
        in.poolConnected = !STRATUM_MANAGER || STRATUM_MANAGER->isAnyConnected();
        in.failover = s_failover || (STRATUM_MANAGER && STRATUM_MANAGER->isUsingFallback());
        in.weakChips = s_chip.weakCount(); in.worstChip = s_chip.worstChip();
    }
    AlertEvent ev[4];
    int k = s_rules.evaluate(in, now, ev, 4);
    for (int i = 0; i < k; i++) discordAlerter.post(ev[i].kind, ev[i].title, ev[i].body);
}

void step(Board *b)
{
    readTelemetry(b);
    uint64_t now = msNow();
    int64_t utc = utcNow();
    OpPoint out;
    {
        Lock l;
        Limits el = effectiveLimits();
        s_gov.configure(s_gov.envelope(), el, AutoTune{});   // throttle only
        s_search.configure(s_gov.envelope(), el, searchConfig(b));
        s_sched = s_cfg.schedule.evaluate(utc, zone());
        s_active = s_sched.profile != Profile::NONE ? s_sched.profile : s_cfg.profile;
        s_presets.custom = {b->getAsicFrequency(), b->getAsicVoltageMillis()};
        s_target = s_presets.of(s_active);
        // Costean 2.0: a schedule window (or a manual pick) changed the running profile.
        // The searcher hands over to that profile's own saved lock; the lock of the profile
        // we leave stays saved in its slot and comes back when that profile runs again.
        if (s_active != s_locks.current()) {
            if (s_locks.current() != Profile::NONE)
                ESP_LOGI(TAG, "profile %s -> %s: auto-tune switches to that profile's saved lock", profileName(s_locks.current()), profileName(s_active));
            s_locks.follow(s_active, s_cfg.autotune, s_search);
        }
        OpPoint want = s_search.step(s_target, s_tel, now, s_gov.throttleSteps() > 0);
        if (s_locks.collect(s_active, s_cfg.autotune, s_search)) {   // only this profile's slot changes
            s_cfgDirty = true;
            SearchLock L = s_search.lock();
            if (L.valid()) ESP_LOGI(TAG, "auto-tune locked %d MHz / %d mV for %s (%.1f J/TH)", L.mhz, L.mv, profileName(s_active), L.jth);
        }
        out = s_gov.step(want, s_tel, now);
    }
    // apply: when the clock goes down, lower it first and the voltage on the next tick;
    // when it goes up, raise the voltage first (the power task applies voltage before clock).
    int curF = b->getEffectiveAsicFrequency(), curV = b->getEffectiveAsicVoltageMillis();
    OpPoint apply = out;
    if (out.mhz < curF && out.mv < curV) apply.mv = curV;
    if (apply.mhz != curF || apply.mv != curV) {
        ESP_LOGI(TAG, "operating point %d MHz / %d mV (%s, %s%s%s, tuner %s)", apply.mhz, apply.mv, profileName(s_active),
                 govStateName(s_gov.state()), s_gov.reason()[0] ? ": " : "", s_gov.reason(), searchPhaseName(s_search.phase()));
    }
    bool isSaved = apply.mhz == b->getAsicFrequency() && apply.mv == b->getAsicVoltageMillis();
    b->setOperatingOverride(isSaved ? 0 : apply.mhz, isSaved ? 0 : apply.mv);
    s_applied = apply;

    s_failover = false;
    if (STRATUM_MANAGER && STRATUM_MANAGER->isDualPool()) s_failover = ((StratumManagerDualPool *) STRATUM_MANAGER)->isFailoverActive();

    // long history
    if (utc && s_tel.mining) {
        uint8_t fl = (s_gov.throttleSteps() > 0 ? 1 : 0) | (s_failover ? 2 : 0) | (s_sched.profile != Profile::NONE ? 4 : 0) |
                     (s_search.phase() != SearchPhase::OFF ? 8 : 0);
        Lock l;
        s_roll.add(utc, SYSTEM_MODULE.getCurrentHashrate(), s_tel.powerW, s_tel.chipTempC, s_tel.vrTempC, fl);
    }
    chipAndAlerts(b, now);
}

void task(void *)
{
    nvsLoad();
    Board *b = SYSTEM_MODULE.getBoard();
    { Lock l; setupBoard(b); }
    s_started = true;
    ESP_LOGI(TAG, "started: profile %s, auto-tune %s, limits %d C / %d C / %d W", profileName(s_cfg.profile),
             s_cfg.autotune.enabled ? "on" : "off", s_cfg.limits.chipTempC, s_cfg.limits.vrTempC, s_cfg.limits.powerW);
    while (1) {
        // Costean 1.4: the stock overheat shutdown (last line of defence) fired: back to Manual,
        // auto-tune off and its lock cleared, so the next boot starts from the saved stock values.
        bool overheat = POWER_MANAGEMENT_MODULE.isShutdown() && SYSTEM_MODULE.getBoardError() != Board::Error::NONE;
        if (overheat && !s_overheatSeen && (s_cfg.autotune.enabled || s_cfg.autotune.lockedMhz > 0)) {
            Lock l;
            ESP_LOGW(TAG, "stock overheat protection tripped: profile -> Manual, auto-tune off");
            s_cfg.profile = Profile::CUSTOM;
            s_cfg.autotune.enabled = false;
            s_search.restart();
            s_search.clearLockDirty();
            s_cfg.autotune.clearLocks();   // every profile's lock: the board overheated
            s_locks.forget();
            s_cfgDirty = true;
        }
        s_overheatSeen = overheat;
        if (!POWER_MANAGEMENT_MODULE.isShutdown()) step(b);
        else { readTelemetry(b); chipAndAlerts(b, msNow()); }   // Costean 1.3: still alert on an overheat shutdown
        if (s_cfgDirty) nvsSaveCfg();
        int64_t utc = utcNow();
        // save the long history every 30 min (about 1.5 KB) or when a restart is coming
        if (s_saveReq || (utc && utc - s_lastHistSave >= 1800 && s_roll.size() > 0)) {
            nvsSaveHist();
            s_lastHistSave = utc;
            if (s_saveReq) { s_saveReq = false; if (s_saved) xSemaphoreGive(s_saved); }
        }
        for (int i = 0; i < TICK_MS / 250 && !s_saveReq; i++) vTaskDelay(pdMS_TO_TICKS(250));
    }
}

} // namespace

void costean_chip_nonce(int chip)
{
    if (chip >= 0 && chip < ChipHealth::kMax) s_nonces[chip] = s_nonces[chip] + 1;
}

void costean_init()
{
    if (s_mx) return;
    s_mx = xSemaphoreCreateRecursiveMutex();
    s_saved = xSemaphoreCreateBinary();
    defaultSchedule(s_cfg.schedule);
    // internal-RAM stack: this task writes NVS (flash), which must not run on a PSRAM stack
    xTaskCreate(task, "costean", 6144, nullptr, 4, nullptr);
}

void costean_before_restart()
{
    if (!s_started || !s_saved) return;
    s_saveReq = true;
    xSemaphoreTake(s_saved, pdMS_TO_TICKS(1500));
}

uint8_t costean_lcd_mode() { return (uint8_t) s_sched.lcd; }

void costean_lcd_info(CosteanLcdInfo &o)
{
    memset(&o, 0, sizeof o);
    Lock l;
    const char *p = s_active == Profile::ECO ? "ECO" : s_active == Profile::STOCK ? "STOCK" : s_active == Profile::TURBO ? "TURBO" : "MANUAL";
    snprintf(o.profile, sizeof o.profile, "%s", p);
    SearchPhase ph = s_search.phase();
    OpPoint tr = s_search.trial();
    if (s_gov.throttleSteps() > 0) snprintf(o.state, sizeof o.state, "THROTTLE");
    else if (ph == SearchPhase::LOCKED || ph == SearchPhase::WATCHING) snprintf(o.state, sizeof o.state, "LOCK %d", tr.mhz % 10000);
    else if (ph != SearchPhase::OFF) snprintf(o.state, sizeof o.state, "TUNE %d", tr.mhz % 10000);
    else snprintf(o.state, sizeof o.state, "HOLD");
    o.tunePhase = (uint8_t) ph; o.tuneMhz = tr.mhz; o.tuneMv = tr.mv;
    o.tuneProgress = (uint8_t) std::max(0, std::min(100, s_search.progress()));
    o.tuneJth = s_search.liveJth();
    o.tuneRaiseOn = s_search.config().raiseMv;
    o.tuneRaiseMv = (ph != SearchPhase::OFF && s_target.mv > 0 && tr.mv > s_target.mv) ? tr.mv - s_target.mv : 0;
    if (s_sched.profileWindow >= 0) snprintf(o.window, sizeof o.window, "%s", s_cfg.schedule.windows[s_sched.profileWindow].name);
    else if (s_sched.lcdWindow >= 0) snprintf(o.window, sizeof o.window, "%s", s_cfg.schedule.windows[s_sched.lcdWindow].name);
    o.lcdMode = (uint8_t) s_sched.lcd;
    o.throttled = s_gov.throttleSteps() > 0;
    o.scheduled = s_sched.profileWindow >= 0;
    o.tuneSteps = 0;
    Limits lim = effectiveLimits();
    o.limitChip = lim.chipTempC; o.limitVr = lim.vrTempC; o.limitPower = lim.powerW;
    for (int i = 0; i < s_chip.count() && i < 16; i++) {
        ChipState st = s_chip.at(i).state;
        if (st == ChipState::WEAK) o.weakMask |= (uint16_t) (1u << i);
        else if (st == ChipState::WATCH) o.watchMask |= (uint16_t) (1u << i);
        if (s_chip.at(i).trimSteps < 0 || s_search.chipTrimSteps(i) < 0) o.trimMask |= (uint16_t) (1u << i);
    }
}

void costean_status_json(JsonObject o)
{
    Lock l;
    o["activeProfile"] = profileName(s_active);
    o["profileSource"] = s_sched.profile != Profile::NONE ? "schedule" : "user";
    JsonObject t = o["target"].to<JsonObject>(); t["mhz"] = s_target.mhz; t["mv"] = s_target.mv;
    JsonObject a = o["applied"].to<JsonObject>(); a["mhz"] = s_applied.mhz; a["mv"] = s_applied.mv;
    JsonObject g = o["governor"].to<JsonObject>();
    g["state"] = govStateName(s_gov.state()); g["reason"] = s_gov.reason();
    g["throttleSteps"] = s_gov.throttleSteps(); g["tuneSteps"] = s_gov.tuneSteps(); g["bestStableSteps"] = s_gov.bestStableSteps();
    g["errorPct"] = s_tel.errorPct; g["rejectPct"] = s_tel.rejectPct; g["mining"] = s_tel.mining;
    Limits lim = effectiveLimits();
    JsonObject el = o["effectiveLimits"].to<JsonObject>(); el["chipTemp"] = lim.chipTempC; el["vrTemp"] = lim.vrTempC; el["power"] = lim.powerW;
    JsonObject pr = o["presets"].to<JsonObject>();
    for (Profile p : {Profile::ECO, Profile::STOCK, Profile::TURBO, Profile::CUSTOM}) {
        JsonObject x = pr[profileName(p)].to<JsonObject>(); OpPoint op = s_presets.of(p); x["mhz"] = op.mhz; x["mv"] = op.mv;
    }
    JsonObject env = o["envelope"].to<JsonObject>();
    env["minMhz"] = s_gov.envelope().minMhz; env["maxMhz"] = s_gov.envelope().maxMhz; env["stepMhz"] = s_gov.envelope().stepMhz;
    JsonObject sc = o["schedule"].to<JsonObject>();
    sc["clockValid"] = s_sched.clockValid; sc["profileWindow"] = s_sched.profileWindow; sc["lcdWindow"] = s_sched.lcdWindow;
    sc["lcd"] = lcdName(s_sched.lcd); sc["profile"] = profileName(s_sched.profile);
    int64_t utc = utcNow();
    if (utc) {
        const Zone &z = zone();
        sc["localTime"] = toLocal(utc, z);
        sc["dst"] = isDst(utc, z);
        if (s_sched.nextChangeLocal) sc["nextChangeLocal"] = s_sched.nextChangeLocal;
    }
    JsonArray zs = o["zones"].to<JsonArray>();
    for (int i = 0; zoneAt(i); i++) zs.add(zoneAt(i)->id);
    o["failover"] = s_failover;
    // Costean 1.4: auto-tune searcher
    {
        JsonObject tu = o["tuner"].to<JsonObject>();
        tu["enabled"] = s_search.enabled();
        tu["goal"] = tuneGoalName(s_cfg.autotune.goal);
        tu["powerCap"] = s_search.powerCapW();
        tu["phase"] = searchPhaseName(s_search.phase());
        tu["trialMhz"] = s_search.trial().mhz; tu["trialMv"] = s_search.trial().mv;
        tu["jth"] = s_search.liveJth(); tu["ghs"] = s_search.liveGhs();
        tu["progress"] = s_search.progress(); tu["note"] = s_search.note();
        tu["climbCeilMhz"] = s_climbCeil; tu["minMv"] = s_gov.envelope().minMv;
        tu["chips"] = s_search.config().chips; tu["maxChipErrPct"] = s_search.config().maxChipErrPct;
        // Costean 2.0.1
        tu["raiseMv"] = s_search.config().raiseMv; tu["maxTuneMv"] = s_search.config().maxTuneMv;
        tu["voltCapMv"] = s_search.voltCap(); tu["hardMaxMv"] = SearchConfig::kHardMaxTuneMv;
        tu["envMaxMv"] = s_gov.envelope().maxMv; tu["startMv"] = s_target.mv; tu["raised"] = s_search.raised();
        tu["tempsValid"] = s_tel.chipTempC > 0 && s_tel.vrTempC > 0;
        {
            JsonArray tr = tu["chipTrimMhz"].to<JsonArray>();
            for (int i = 0; i < s_search.config().chips && i < Telemetry::kChips; i++) tr.add(25 * s_search.chipTrimSteps(i));
        }
        if (s_search.best().valid()) {
            JsonObject bb = tu["best"].to<JsonObject>();
            bb["mhz"] = s_search.best().mhz; bb["mv"] = s_search.best().mv; bb["ghs"] = s_search.best().ghs; bb["jth"] = s_search.best().jth;
        }
        if (s_search.lock().valid()) {
            JsonObject lk = tu["lock"].to<JsonObject>();
            lk["mhz"] = s_search.lock().mhz; lk["mv"] = s_search.lock().mv; lk["ghs"] = s_search.lock().ghs; lk["jth"] = s_search.lock().jth;
        }
        JsonArray st = tu["steps"].to<JsonArray>();
        for (int i = 0; i < s_search.logCount(); i++) {
            const SearchStep &e = s_search.logAt(i);
            JsonObject j = st.add<JsonObject>(); j["mhz"] = e.mhz; j["mv"] = e.mv; j["jth"] = e.jth; j["result"] = e.result;
        }
    }
    // Costean 1.3: per-chip health
    {
        JsonObject ch = o["chipHealth"].to<JsonObject>();
        ch["weak"] = s_chip.weakCount(); ch["worst"] = s_chip.worstChip();
        Board *b = SYSTEM_MODULE.getBoard();
        int cores = b && b->getAsics() ? b->getAsics()->getSmallCoreCount() : 0;
        ch["expectedGhs"] = cores ? (float) s_applied.mhz * cores / 1000.0f : 0;
        JsonArray arr = ch["chips"].to<JsonArray>();
        for (int i = 0; i < s_chip.count(); i++) {
            const ChipStat &c = s_chip.at(i);
            JsonObject x = arr.add<JsonObject>();
            x["ghs"] = c.ghs; x["errPct"] = c.errPct; x["relPct"] = c.relPct;
            // Costean 2.0.1: 0 = no per-chip sensor (rev 3.1 has no TMP451 mux): report null, not 0
            if (c.tempC > 0) x["temp"] = c.tempC; else x["temp"] = nullptr;
            x["nonces"] = s_nonces[i]; x["state"] = chipStateName(c.state); x["reason"] = c.reason;
            x["trimMhz"] = 25 * c.trimSteps; x["appliedTrimMhz"] = b ? b->getChipTrimMhz(i) : 0;
        }
        {
            bool any = false;
            for (int i = 0; i < s_chip.count(); i++) if (b && b->getChipTemp(i) > 0) any = true;
            ch["tempSource"] = any ? "chip" : "board";   // board = per-chip sensors absent; limits use the board/ASIC sensor
            ch["boardTemp"] = s_tel.chipTempC;
        }
        ch["perChip"] = "hashrate, errors, nonces, temperature (when the board has per-chip sensors), optional clock trim";
        ch["global"] = "core voltage (one rail), profiles, governor, auto-tune";
    }
    discordAlerter.statusJson(o["alerts"].to<JsonObject>());
    o["alerts"]["baselineGhs"] = s_rules.baselineGhs(); o["alerts"]["shortGhs"] = s_rules.shortGhs();
    sv2_status_json(o["sv2"].to<JsonArray>());
    o["poolMode"] = Config::getPoolMode();
    o["maxPools"] = kMaxPools; o["designMaxPools"] = kMaxPools;
}

void costean_config_json(JsonObject o) { Lock l; cfgToJson(s_cfg, o); }

void costean_history_json(JsonObject o)
{
    Lock l;
    o["slotSec"] = Rollup::kSlotSec;
    o["start"] = s_roll.size() ? s_roll.slotTime(0) : 0;
    JsonArray gh = o["ghs"].to<JsonArray>(), w = o["watts"].to<JsonArray>(), c = o["chipTemp"].to<JsonArray>(),
              v = o["vrTemp"].to<JsonArray>(), e = o["jth"].to<JsonArray>(), f = o["flags"].to<JsonArray>();
    for (int i = 0; i < s_roll.size(); i++) {
        const RollupPoint &p = s_roll.at(i);
        if (p.ghs == 0xFFFF) { gh.add(nullptr); w.add(nullptr); c.add(nullptr); v.add(nullptr); e.add(nullptr); f.add(0); continue; }
        gh.add(p.ghs); w.add(p.watts10 / 10.0f); c.add(p.chip2 / 2.0f); v.add(p.vr2 / 2.0f);
        if (p.eff == 255) e.add(nullptr); else e.add(p.eff);
        f.add(p.flags);
    }
}

const char *costean_patch_config(const JsonDocument &doc)
{
    Lock l;
    Cfg c = s_cfg;
    const char *err = cfgFromJson(c, doc.as<JsonVariantConst>());
    if (err) return err;
    bool tuneWasOn = s_cfg.autotune.enabled;
    Profile oldProf = s_cfg.profile;
    TuneGoal oldGoal = s_cfg.autotune.goal;
    int oldCap = s_cfg.autotune.powerCapW;
    s_cfg = c;
    bool reset = doc["autotune"]["reset"].is<bool>() && doc["autotune"]["reset"].as<bool>();
    bool again = doc["autotune"]["restart"].is<bool>() && doc["autotune"]["restart"].as<bool>();
    if (reset) s_gov.resetTune();
    // Costean 2.0: a profile change alone keeps every saved lock (step() loads the new
    // profile's own slot). A new goal or power cap makes all saved locks meaningless; "reset"
    // clears them all; "restart" searches the running profile again.
    if (reset || oldGoal != s_cfg.autotune.goal || oldCap != s_cfg.autotune.powerCapW) {
        s_search.restart();
        s_search.clearLockDirty();
        s_cfg.autotune.clearLocks();
        s_locks.forget();
    } else if (again) {
        s_search.restart();
        s_search.clearLockDirty();
        storeSlot(s_active, SearchLock{});
        s_locks.forget();
    }
    (void) oldProf;
    s_chip.configure(s_cfg.chip, s_chip.count());
    if (doc["chipHealth"]["resetTrims"].is<bool>() && doc["chipHealth"]["resetTrims"].as<bool>()) s_chip.resetTrims();
    s_alertsDirty = true;
    if (tuneWasOn != s_cfg.autotune.enabled) ESP_LOGW(TAG, "auto-tune %s", s_cfg.autotune.enabled ? "ENABLED" : "disabled");
    s_cfgDirty = true;
    return nullptr;
}
