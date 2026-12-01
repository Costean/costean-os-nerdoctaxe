#pragma once

#include "ArduinoJson.h"
#include "nvs_config.h"
#include "psram_allocator.h"

class StratumManager;
class StratumTaskBase;
class StratumTaskV1;

enum StratumProtocol {
    STRATUM_V1 = 0,
    STRATUM_V2 = 1
};

class StratumConfig {
  protected:
    bool m_primary = false;
    int m_pool = 0;             // Costean OS 2.0: 0..3 (2 and 3 are the extra split pools)
    char *m_host = nullptr;
    int m_port = 0;
    char *m_user = nullptr;
    char *m_password = nullptr;
    bool m_enonceSub = false;
    bool m_tls = false;
    StratumProtocol m_protocol = STRATUM_V1;
    bool m_tlsInsecure = false;   // Costean OS 2.0: TLS without certificate checks (self-signed pool)

  public:
    StratumConfig(int pool);

    ~StratumConfig()
    {
        safe_free(m_host);
        safe_free(m_user);
        safe_free(m_password);
    }

    void copyInto(StratumConfig *dst);
    bool reload();

    int poolIndex() { return m_pool; }

    bool isPrimary()
    {
        return m_primary;
    }

    const char *getHost()
    {
        return m_host;
    }

    int getPort()
    {
        return m_port;
    }

    const char *getUser()
    {
        return m_user;
    }

    const char *getPassword()
    {
        return m_password;
    }

    bool isEnonceSubscribeEnabled()
    {
        return m_enonceSub;
    }

    bool isTlsInsecure() { return m_tls && m_tlsInsecure; }

    bool isTLS() {
        return m_tls;
    }

    StratumProtocol getProtocol() {
        return m_protocol;
    }

    bool isSV2() {
        return m_protocol == STRATUM_V2;
    }

    //static void toLog(const StratumConfig &cfg, const char* prefix="");
};

