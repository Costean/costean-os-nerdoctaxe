#include "handler_wifi_scan.h"

#include <string.h>

#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_timer.h"

#include "ArduinoJson.h"

#include "connect.h"
#include "global_state.h"
#include "http_cors.h"
#include "http_utils.h"
#include "psram_allocator.h"
#include "network_manager.h"

static const char *TAG = "http_wifi_scan";

/* Wi-Fi scan for the Costean OS setup page (same flow as the Costean Bitaxe firmware).
 * GET /api/v2/wifi/scan            -> cached list if it is under 15 s old, else a fresh scan
 * GET /api/v2/wifi/scan?refresh=1  -> always a fresh scan
 * Answer: {"networks":[{"ssid","rssi","authmode"}], "cached":bool, "ageMs":n}
 * One row per network name (strongest radio kept, hidden names dropped), strongest first.
 * Only while the setup hotspot is up: a scan briefly stops the station from joining. */
#define WIFI_SCAN_CACHE_US (15LL * 1000 * 1000)
static wifi_ap_record_simple_t s_cache[WIFI_SCAN_MAX_APS];
static uint16_t s_cacheCount = 0;
static int64_t s_cacheTime = 0;

static uint16_t dedupe(wifi_ap_record_simple_t *r, uint16_t n)
{
    uint16_t out = 0;
    for (uint16_t i = 0; i < n; i++) {
        if (!r[i].ssid[0]) continue;   // hidden network
        int found = -1;
        for (uint16_t k = 0; k < out; k++) {
            if (!strcmp(r[k].ssid, r[i].ssid)) { found = k; break; }
        }
        if (found >= 0) {
            if (r[i].rssi > r[found].rssi) r[found] = r[i];
            continue;
        }
        r[out++] = r[i];
    }
    // strongest first (insertion sort, at most WIFI_SCAN_MAX_APS rows)
    for (uint16_t i = 1; i < out; i++) {
        wifi_ap_record_simple_t t = r[i];
        int k = i - 1;
        while (k >= 0 && r[k].rssi < t.rssi) { r[k + 1] = r[k]; k--; }
        r[k + 1] = t;
    }
    return out;
}

static bool wantsRefresh(httpd_req_t *req)
{
    char q[32] = {0}, v[8] = {0};
    if (httpd_req_get_url_query_str(req, q, sizeof q) != ESP_OK) return false;
    if (httpd_query_key_value(q, "refresh", v, sizeof v) != ESP_OK) return false;
    return v[0] == '1' || v[0] == 't';
}

esp_err_t GET_wifi_scan(httpd_req_t *req)
{
    ConGuard g(http_server, req);

    if (is_network_allowed(req) != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_401_UNAUTHORIZED, "Unauthorized");
    }

    if (!NETWORK.isApActive()) {
        return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "WiFi scan only available while AP is active");
    }

    httpd_resp_set_type(req, "application/json");
    if (set_cors_headers(req) != ESP_OK) {
        httpd_resp_send_500(req);
        return ESP_FAIL;
    }

    int64_t now = esp_timer_get_time();
    bool cached = !wantsRefresh(req) && s_cacheTime != 0 && (now - s_cacheTime) < WIFI_SCAN_CACHE_US;
    if (!cached) {
        static wifi_ap_record_simple_t fresh[WIFI_SCAN_MAX_APS];   // not on the httpd stack
        uint16_t n = 0;
        esp_err_t err = wifi_scan(fresh, &n);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "wifi_scan failed: %s", esp_err_to_name(err));
            if (s_cacheTime == 0) {
                // nothing to fall back on: the page retries by itself
                return httpd_resp_sendstr(req, "{\"error\":\"scan busy, try again\",\"networks\":[]}");
            }
            cached = true;   // serve the last good list
        } else {
            s_cacheCount = dedupe(fresh, n);
            memcpy(s_cache, fresh, s_cacheCount * sizeof(wifi_ap_record_simple_t));
            s_cacheTime = esp_timer_get_time();
        }
    }

    PSRAMAllocator allocator;
    JsonDocument doc(&allocator);
    JsonArray networks = doc["networks"].to<JsonArray>();
    for (uint16_t i = 0; i < s_cacheCount; i++) {
        JsonObject n = networks.add<JsonObject>();
        n["ssid"]     = (const char *) s_cache[i].ssid;
        n["rssi"]     = s_cache[i].rssi;
        n["authmode"] = (int) s_cache[i].authmode;
    }
    doc["cached"] = cached;
    doc["ageMs"] = (double) ((esp_timer_get_time() - s_cacheTime) / 1000);

    return sendJsonResponse(req, doc);
}
