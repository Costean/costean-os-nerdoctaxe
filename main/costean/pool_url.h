#pragma once
// Costean OS 2.0: read a pasted pool URL. Pure C so the host tests can check it.
//   stratum+tcp://host:port   -> plain Stratum V1
//   stratum+ssl:// or stratum+tls://host:port -> Stratum V1 over TLS
//   stratum2+tcp:// or stratum2://host:port   -> Stratum V2 (Noise; TLS is switched off)
// A bare "host" or "host:port" keeps the selector's protocol/TLS choice. A ":port" suffix
// overrides the port field; a trailing "/path" is dropped. The host is edited in place.
#include <stdlib.h>
#include <string.h>
#include <strings.h>

struct PoolUrl { bool tls; int proto; int port; };   // proto: 0 = V1, 1 = V2

static inline void pool_url_parse(char *host, PoolUrl *u)
{
    if (!host) return;
    static const struct { const char *pre; int tls; int proto; } kSchemes[] = {
        {"stratum+ssl://", 1, 0}, {"stratum+tls://", 1, 0}, {"stratum+tcp://", 0, 0},
        {"stratum2+tcp://", 0, 1}, {"stratum2://", 0, 1}};
    for (const auto &sc : kSchemes) {
        size_t n = strlen(sc.pre);
        if (strncasecmp(host, sc.pre, n) == 0) {
            memmove(host, host + n, strlen(host + n) + 1);
            if (sc.tls) u->tls = true;
            if (sc.proto) u->proto = 1;
            break;
        }
    }
    char *slash = strchr(host, '/');
    if (slash) *slash = 0;
    char *colon = strchr(host, ':');
    if (colon && colon != host && strrchr(host, ':') == colon) {   // one colon: host:port (not IPv6)
        char *end = nullptr;
        long port = strtol(colon + 1, &end, 10);
        if (end && *end == 0 && port > 0 && port < 65536) { u->port = (int) port; *colon = 0; }
    }
    if (u->proto == 1) u->tls = false;   // SV2 brings its own Noise encryption
}
