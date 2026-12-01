// Firmware alerts: Discord webhook (upstream) + ntfy topic (Costean 1.3), rate limited.
#include <cstdlib>
#include <cstring>
#include <string>
#include <time.h>

#include "connect.h"
#include "crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "nvs_config.h"

#include "global_state.h"
#include "macros.h"
#include "utils.h"

using costean::AlertKind;

static const char *TAG = "alerts";

#define ALERTER_QUEUE_LEN 6
#define DISCORD_TASK_PRIO 5

#ifndef DIFF_STRING_SIZE
#define DIFF_STRING_SIZE 12
#endif

static uint64_t msNow() { return (uint64_t) (esp_timer_get_time() / 1000); }

struct MxGuard {
    SemaphoreHandle_t m;
    explicit MxGuard(SemaphoreHandle_t x) : m(x) { if (m) xSemaphoreTake(m, portMAX_DELAY); }
    ~MxGuard() { if (m) xSemaphoreGive(m); }
};

Alerter::Alerter() : m_payloadBuffer(nullptr) {}

bool Alerter::init()
{
    m_payloadBuffer = (char *) MALLOC(payloadBufferSize);
    if (!m_payloadBuffer) { ESP_LOGE(TAG, "Error creating payload buffer"); return false; }
    m_msgQueue = xQueueCreate(ALERTER_QUEUE_LEN, sizeof(alerter_msg_t));
    if (!m_msgQueue) { ESP_LOGE(TAG, "Failed to create queue"); return false; }
    if (!m_mx) m_mx = xSemaphoreCreateMutex();
    loadConfig();
    return true;
}

void Alerter::loadConfig()
{
    if (!m_mx) m_mx = xSemaphoreCreateMutex();
    MxGuard g(m_mx);
    safe_free(m_webhookUrl);
    safe_free(m_host);
    m_host = Config::getHostname();
    m_webhookUrl = Config::getDiscordWebhook();
    m_wdtAlertEnabled = Config::isDiscordWatchdogAlertEnabled();
    m_blockFoundAlertEnabled = Config::isDiscordBlockFoundAlertEnabled();
    m_bestDiffAlertEnabled = Config::isDiscordBestDiffAlertEnabled();
    m_coinbaseVerifyAlertEnabled = Config::isDiscordCoinbaseVerifyAlertEnabled();
}

void Alerter::setCostean(const costean::AlertCfg &cfg, const char *ntfyUrl, const char *ntfyToken)
{
    if (!m_mx) m_mx = xSemaphoreCreateMutex();
    MxGuard g(m_mx);
    m_limiter.configure(cfg);
    snprintf(m_ntfyUrl, sizeof m_ntfyUrl, "%s", ntfyUrl ? ntfyUrl : "");
    snprintf(m_ntfyToken, sizeof m_ntfyToken, "%s", ntfyToken ? ntfyToken : "");
}

bool Alerter::hasTarget()
{
    MxGuard g(m_mx);
    return (m_webhookUrl && m_webhookUrl[0]) || m_ntfyUrl[0];
}

void Alerter::statusJson(JsonObject o)
{
    MxGuard g(m_mx);
    o["hasDiscord"] = m_webhookUrl && m_webhookUrl[0];
    o["hasNtfy"] = m_ntfyUrl[0] != 0;
    o["sent"] = m_status.sent; o["failed"] = m_status.failed; o["suppressed"] = m_limiter.suppressed();
    o["discordHttp"] = m_status.discordHttp; o["ntfyHttp"] = m_status.ntfyHttp;
    o["lastTitle"] = m_status.lastTitle; o["lastUtc"] = m_status.lastUtc;
}

bool Alerter::enqueue(AlertKind kind, const char *title, const char *body)
{
    if (!m_msgQueue) return false;
    char ip[20] = {0};
    NETWORK.getPreferredIpAddr(ip, sizeof(ip), nullptr);
    alerter_msg_t msg = {};
    msg.kind = (uint8_t) kind;
    snprintf(msg.title, sizeof msg.title, "%s", title ? title : "Miner alert");
    {
        MxGuard g(m_mx);
        snprintf(msg.message, sizeof msg.message, "%s\nMiner: %s (%s)", body ? body : "", m_host ? m_host : "miner", ip);
    }
    ESP_LOGW(TAG, "queued [%s] %s", costean::alertKindName(kind), msg.title);
    return xQueueSend(m_msgQueue, &msg, 0) == pdTRUE;
}

bool Alerter::post(AlertKind kind, const char *title, const char *body)
{
    if (!hasTarget()) return false;
    {
        MxGuard g(m_mx);
        if (!m_limiter.allow(kind, msNow())) {
            ESP_LOGW(TAG, "rate limited: [%s] %s", costean::alertKindName(kind), title ? title : "");
            return false;
        }
    }
    return enqueue(kind, title, body);
}

DiscordAlerter::DiscordAlerter() : Alerter() {}

bool DiscordAlerter::init() { return Alerter::init(); }

// JSON string escape into dst (always terminated)
static void jsonEscape(char *dst, size_t n, const char *src)
{
    size_t o = 0;
    for (; *src && o + 7 < n; src++) {
        unsigned char c = (unsigned char) *src;
        if (c == '"' || c == '\\') { dst[o++] = '\\'; dst[o++] = c; }
        else if (c == '\n') { dst[o++] = '\\'; dst[o++] = 'n'; }
        else if (c < 0x20) { o += snprintf(dst + o, n - o, "\\u%04x", c); }
        else dst[o++] = c;
    }
    dst[o] = 0;
}

static int doPost(const char *url, const char *ctype, const char *body, const char *const *hdrs)
{
    esp_http_client_config_t config = {};
    config.url = url;
    config.method = HTTP_METHOD_POST;
    config.timeout_ms = 6000;
    config.crt_bundle_attach = crt_bundle_attach;
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) return -1;
    esp_http_client_set_header(client, "Content-Type", ctype);
    for (int i = 0; hdrs && hdrs[i] && hdrs[i + 1]; i += 2) esp_http_client_set_header(client, hdrs[i], hdrs[i + 1]);
    esp_http_client_set_post_field(client, body, strlen(body));
    esp_err_t err = esp_http_client_perform(client);
    int status = err == ESP_OK ? esp_http_client_get_status_code(client) : -1;
    if (err != ESP_OK) ESP_LOGE(TAG, "HTTP POST failed: %s", esp_err_to_name(err));
    esp_http_client_cleanup(client);
    return status;
}

int DiscordAlerter::postDiscord(const alerter_msg_t &msg, const char *url)
{
    char text[ALERTER_TITLE_LEN + ALERTER_MESSAGE_LEN + 16];
    snprintf(text, sizeof text, "**%s**\n%s", msg.title, msg.message);
    char esc[700];
    jsonEscape(esc, sizeof esc, text);
    snprintf(m_payloadBuffer, payloadBufferSize, "{\"content\":\"%s\"}", esc);
    return doPost(url, "application/json", m_payloadBuffer, nullptr);
}

int DiscordAlerter::postNtfy(const alerter_msg_t &msg, const char *url, const char *token)
{
    // ntfy: plain-text body, title/priority/tags as headers (https://docs.ntfy.sh/publish/)
    AlertKind k = (AlertKind) msg.kind;
    const char *prio = (k == AlertKind::OVERHEAT || k == AlertKind::POOL_LOST || k == AlertKind::BLOCK) ? "high" : "default";
    const char *tags = k == AlertKind::OVERHEAT ? "fire" : k == AlertKind::BLOCK ? "tada" : k == AlertKind::RECOVERED ? "white_check_mark"
                     : k == AlertKind::TEST ? "test_tube" : "warning";
    char auth[96] = "";
    if (token && token[0]) snprintf(auth, sizeof auth, "Bearer %s", token);
    const char *hdrs[] = {"Title", msg.title, "Priority", prio, "Tags", tags, auth[0] ? "Authorization" : nullptr, auth, nullptr, nullptr};
    snprintf(m_payloadBuffer, payloadBufferSize, "%s", msg.message);
    return doPost(url, "text/plain; charset=utf-8", m_payloadBuffer, hdrs);
}

bool DiscordAlerter::httpPost(const alerter_msg_t &msg)
{
    if (!m_payloadBuffer) return false;
    char discord[256] = "", ntfy[160] = "", tok[80] = "";
    {
        MxGuard g(m_mx);
        if (m_webhookUrl) snprintf(discord, sizeof discord, "%s", m_webhookUrl);
        snprintf(ntfy, sizeof ntfy, "%s", m_ntfyUrl);
        snprintf(tok, sizeof tok, "%s", m_ntfyToken);
    }
    int d = 0, n = 0;
    if (discord[0]) d = postDiscord(msg, discord);
    if (ntfy[0]) n = postNtfy(msg, ntfy, tok);
    bool ok = (d >= 200 && d < 300) || (n >= 200 && n < 300);
    MxGuard g(m_mx);
    m_status.discordHttp = d; m_status.ntfyHttp = n;
    if (ok) m_status.sent++; else m_status.failed++;
    snprintf(m_status.lastTitle, sizeof m_status.lastTitle, "%s", msg.title);
    time_t t = time(nullptr);
    m_status.lastUtc = t > 1700000000 ? (int64_t) t : 0;
    ESP_LOGI(TAG, "sent '%s' discord=%d ntfy=%d", msg.title, d, n);
    return ok;
}

bool DiscordAlerter::sendWatchdogAlert()
{
    if (!m_wdtAlertEnabled) return false;
    return post(AlertKind::OTHER, "Watchdog reboot", "Device rebooted because there was no share for more than 1h!");
}

bool DiscordAlerter::sendBlockFoundAlert(double diff, double networkDiff)
{
    if (!m_blockFoundAlertEnabled) return false;
    char diffStr[DIFF_STRING_SIZE], netStr[DIFF_STRING_SIZE];
    suffixString((uint64_t) diff, diffStr, DIFF_STRING_SIZE, 0);
    suffixString((uint64_t) networkDiff, netStr, DIFF_STRING_SIZE, 0);
    char base[160];
    snprintf(base, sizeof base, "Block found! Diff: %s (network: %s)", diffStr, netStr);
    return post(AlertKind::BLOCK, "Block found", base);
}

bool DiscordAlerter::sendBestDifficultyAlert(double diff, double networkDiff)
{
    if (!m_bestDiffAlertEnabled) return false;
    char bestStr[DIFF_STRING_SIZE], netStr[DIFF_STRING_SIZE];
    suffixString((uint64_t) diff, bestStr, DIFF_STRING_SIZE, 0);
    suffixString((uint64_t) networkDiff, netStr, DIFF_STRING_SIZE, 0);
    char base[160];
    snprintf(base, sizeof base, "New best difficulty: %s (network: %s)", bestStr, netStr);
    return post(AlertKind::OTHER, "New best difficulty", base);
}

bool DiscordAlerter::sendTestMessage()
{
    if (!hasTarget()) return false;
    {
        MxGuard g(m_mx);
        if (!m_limiter.allow(AlertKind::TEST, msNow())) return false;
    }
    return enqueue(AlertKind::TEST, "Test alert", "This is a test alert from your miner. Discord and ntfy targets that are set get this message.");
}

bool DiscordAlerter::sendCoinbaseVerifyFailed(int pool, const coinbase_result_t *cb, int mode)
{
    if (!m_coinbaseVerifyAlertEnabled) return false;
    char base[192];
    if (cb->user_value_satoshis == 0) {
        snprintf(base, sizeof base, "Coinbase verification failed for pool %d: your address was not found in the coinbase transaction.", pool + 1);
    } else if (mode >= 2 && cb->total_value_satoshis > 0) {
        uint32_t fee_pct_x100 = (uint32_t) (((cb->total_value_satoshis - cb->user_value_satoshis) * 10000ULL) / cb->total_value_satoshis);
        snprintf(base, sizeof base, "Coinbase verification failed for pool %d: pool fee %lu.%02lu%% exceeds the configured limit.", pool + 1,
                 (unsigned long) (fee_pct_x100 / 100), (unsigned long) (fee_pct_x100 % 100));
    } else {
        snprintf(base, sizeof base, "Coinbase verification failed for pool %d.", pool + 1);
    }
    return post(AlertKind::OTHER, "Coinbase check failed", base);
}

void DiscordAlerter::taskWrapper(void *pv) { static_cast<DiscordAlerter *>(pv)->task(); }

void DiscordAlerter::task()
{
    ESP_LOGI(TAG, "alerter started");
    alerter_msg_t msg;
    while (1) {
        if (xQueueReceive(m_msgQueue, &msg, portMAX_DELAY) == pdTRUE) {
            if (!httpPost(msg)) {
                // one retry after 30 s (e.g. Wi-Fi blip); block-found gets three
                int tries = msg.kind == (uint8_t) AlertKind::BLOCK ? 3 : 1;
                for (int i = 0; i < tries; i++) { vTaskDelay(pdMS_TO_TICKS(30000)); if (httpPost(msg)) break; }
            }
        }
    }
}

void DiscordAlerter::start()
{
    if (!init()) { ESP_LOGE(TAG, "error init alerter!"); return; }
    xTaskCreatePSRAM(DiscordAlerter::taskWrapper, "discord_task", 8192, (void *) this, DISCORD_TASK_PRIO, NULL);
}
