#pragma once

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "coinbase_decoder.h"
#include "costean/alert_rules.h"

#ifdef __cplusplus
#include "ArduinoJson.h"
#endif

// Costean 1.3: one alert carries a short title and a plain-text body (real newlines).
// It is JSON-escaped for Discord and sent as-is to ntfy.
#define ALERTER_TITLE_LEN 40
#define ALERTER_MESSAGE_LEN 256

typedef struct {
    char title[ALERTER_TITLE_LEN];
    char message[ALERTER_MESSAGE_LEN];
    uint8_t kind;   // costean::AlertKind
} alerter_msg_t;

struct AlerterStatus {
    uint32_t sent = 0, failed = 0;
    int discordHttp = 0, ntfyHttp = 0;   // last HTTP status (0 = not tried, -1 = network error)
    char lastTitle[ALERTER_TITLE_LEN] = "";
    int64_t lastUtc = 0;
};

class Alerter {
  protected:
    static constexpr uint32_t payloadBufferSize = 1024;

    char *m_payloadBuffer = nullptr;
    QueueHandle_t m_msgQueue = nullptr;
    SemaphoreHandle_t m_mx = nullptr;

    char *m_webhookUrl = nullptr;   // Discord (upstream setting)
    char *m_host = nullptr;
    char m_ntfyUrl[160] = "";       // ntfy topic URL, e.g. https://ntfy.sh/my-miner-topic (Costean setting)
    char m_ntfyToken[80] = "";      // optional ntfy access token
    bool m_wdtAlertEnabled = false;
    bool m_blockFoundAlertEnabled = false;
    bool m_bestDiffAlertEnabled = false;
    bool m_coinbaseVerifyAlertEnabled = false;

    costean::AlertLimiter m_limiter;
    AlerterStatus m_status;

    virtual bool init();

    virtual bool httpPost(const alerter_msg_t &msg) = 0;
    bool enqueue(costean::AlertKind kind, const char *title, const char *body);
  public:
    Alerter();
    virtual void start() = 0;
    virtual void loadConfig();
    // Costean settings: ntfy target and the rate limiter (called by the Costean task)
    void setCostean(const costean::AlertCfg &cfg, const char *ntfyUrl, const char *ntfyToken);
    bool hasTarget();
    // Generic entry point used by the Costean alert rules. Rate limited.
    bool post(costean::AlertKind kind, const char *title, const char *body);
    void statusJson(JsonObject o);

    virtual bool sendTestMessage() = 0;
    virtual bool sendWatchdogAlert() = 0;
    virtual bool sendBlockFoundAlert(double diff, double networkDiff) = 0;
    virtual bool sendBestDifficultyAlert(double diff, double networkDiff) = 0;
    virtual bool sendCoinbaseVerifyFailed(int pool, const coinbase_result_t *cb, int mode) = 0;
};

// Name kept from upstream; posts to Discord and/or ntfy.
class DiscordAlerter : public Alerter {
  protected:
    virtual bool init();

    static void taskWrapper(void *pv);
    void task();

    virtual bool httpPost(const alerter_msg_t &msg);
    int postDiscord(const alerter_msg_t &msg, const char *url);
    int postNtfy(const alerter_msg_t &msg, const char *url, const char *token);
  public:
    DiscordAlerter();

    virtual void start();
    virtual bool sendTestMessage();
    virtual bool sendWatchdogAlert();
    virtual bool sendBlockFoundAlert(double diff, double networkDiff);
    virtual bool sendBestDifficultyAlert(double diff, double networkDiff);
    virtual bool sendCoinbaseVerifyFailed(int pool, const coinbase_result_t *cb, int mode);
};
