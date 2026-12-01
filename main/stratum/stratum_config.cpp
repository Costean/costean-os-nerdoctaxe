#pragma once
#include "stratum_config.h"
#include "costean/pool_url.h"
#include "ArduinoJson.h"
#include "esp_log.h"
#include "nvs_config.h"
#include "psram_allocator.h"

static const char *TAG = "StratumConfig";

static bool strEq(const char *a, const char *b)
{
    if (a == b)
        return true;
    if (!a || !b)
        return false;
    return strcmp(a, b) == 0;
}

// Costean OS 2.0: one loader for all four slots. 0 = primary, 1 = fallback / second split
// pool (the stock keys), 2 and 3 = the extra split pools (own keys; V1, V1+TLS or V2 each).
struct PoolValues {
    char *host, *user, *pass;
    int port;
    bool ensub, tls;
    StratumProtocol proto;
    bool tlsInsecure;
};

static PoolValues loadPool(int pool)
{
    PoolValues v;
    if (pool == 0) {
        v = {Config::getStratumURL(), Config::getStratumUser(), Config::getStratumPass(), Config::getStratumPortNumber(),
             Config::isStratumEnonceSubscribe(), Config::isStratumTLS(), (StratumProtocol) Config::getStratumProtocol(), false};
    } else if (pool == 1) {
        v = {Config::getStratumFallbackURL(), Config::getStratumFallbackUser(), Config::getStratumFallbackPass(),
             Config::getStratumFallbackPortNumber(), Config::isStratumFallbackEnonceSubscribe(), Config::isStratumFallbackTLS(),
             (StratumProtocol) Config::getFallbackStratumProtocol(), false};
    } else {
        v = {Config::getExtraPoolURL(pool), Config::getExtraPoolUser(pool), Config::getExtraPoolPass(pool),
             Config::getExtraPoolPort(pool), Config::isExtraPoolEnonceSub(pool), Config::isExtraPoolTLS(pool),
             (StratumProtocol) Config::getPoolProtocol(pool), false};
    }
    if (v.proto != STRATUM_V1 && v.proto != STRATUM_V2) v.proto = STRATUM_V1;
    // Costean OS 2.0: a pasted URL works too (see costean/pool_url.h); the saved setting
    // is not rewritten, only interpreted
    PoolUrl u{v.tls, v.proto == STRATUM_V2 ? 1 : 0, v.port};
    pool_url_parse(v.host, &u);
    v.tls = u.tls; v.port = u.port; v.proto = u.proto ? STRATUM_V2 : STRATUM_V1;
    v.tlsInsecure = Config::isPoolTlsInsecure(pool);
    return v;
}

StratumConfig::StratumConfig(int pool)
{
    m_pool = pool;
    m_primary = (pool == 0);
    PoolValues v = loadPool(pool);
    m_host = v.host;
    m_port = v.port;
    m_user = v.user;
    m_password = v.pass;
    m_enonceSub = v.ensub;
    m_tls = v.tls;
    m_protocol = v.proto;
    m_tlsInsecure = v.tlsInsecure;
}

bool StratumConfig::reload()
{
    // Load new values
    PoolValues v = loadPool(m_pool);
    char *newHost = v.host;
    int newPort   = v.port;
    char *newUser = v.user;
    char *newPass = v.pass;
    bool newEnsub = v.ensub;
    bool newTLS   = v.tls;
    StratumProtocol newProto = v.proto;
    bool newInsecure = v.tlsInsecure;
    // Compare
    bool same =
        strEq(m_host, newHost) &&
        m_port == newPort &&
        strEq(m_user, newUser) &&
        strEq(m_password, newPass) &&
        m_enonceSub == newEnsub &&
        m_tls == newTLS &&
        m_protocol == newProto &&
        m_tlsInsecure == newInsecure;

    if (same) {
        // Free temporary values (they were newly allocated by Config::get)
        safe_free(newHost);
        safe_free(newUser);
        safe_free(newPass);
        return false;
    }

    // Update fields: first free old values
    safe_free(m_host);
    safe_free(m_user);
    safe_free(m_password);

    m_host       = newHost;
    m_port       = newPort;
    m_user       = newUser;
    m_password   = newPass;
    m_enonceSub  = newEnsub;
    m_tls        = newTLS;
    m_protocol   = newProto;
    m_tlsInsecure = newInsecure;

    return true;
}

void StratumConfig::copyInto(StratumConfig *dst)
{
    safe_free(dst->m_host);
    safe_free(dst->m_user);
    safe_free(dst->m_password);

    dst->m_primary   = m_primary;
    dst->m_pool      = m_pool;
    dst->m_host      = m_host ? strdup(m_host) : nullptr;
    dst->m_port      = m_port;
    dst->m_user      = m_user ? strdup(m_user) : nullptr;
    dst->m_password  = m_password ? strdup(m_password) : nullptr;
    dst->m_enonceSub = m_enonceSub;
    dst->m_tls       = m_tls;
    dst->m_protocol  = m_protocol;
    dst->m_tlsInsecure = m_tlsInsecure;
}


/*
void StratumConfig::toLog(const StratumConfig &cfg, const char* prefix) {
    char c = cfg.m_primary ? 'P' : 'S';
    ESP_LOGE(TAG, "%s [%c] host: %s", prefix, c, cfg.m_host ? cfg.m_host : "null");
    ESP_LOGE(TAG, "%s [%c] port: %d", prefix, c, cfg.m_port);
    ESP_LOGE(TAG, "%s [%c] user: %s", prefix, c, cfg.m_user ? cfg.m_user : "null");
    ESP_LOGE(TAG, "%s [%c] pass: %s", prefix, c, cfg.m_password ? cfg.m_password : "null");
    ESP_LOGE(TAG, "%s [%c] esub:  %s", prefix, c, cfg.m_enonceSub ? "true" : "false");
}
*/