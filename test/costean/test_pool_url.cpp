#include "check.h"
#include "../../main/costean/pool_url.h"
static PoolUrl parse(char *h, bool tls = false, int proto = 0, int port = 3333) { PoolUrl u{tls, proto, port}; pool_url_parse(h, &u); return u; }
TEST(plain_host_keeps_selector) { char h[] = "pool.example.com"; PoolUrl u = parse(h, true, 0, 4333); CHECK(!strcmp(h, "pool.example.com")); CHECK(u.tls); CHECK_EQ(u.port, 4333); CHECK_EQ(u.proto, 0); }
TEST(tcp_scheme_and_port) { char h[] = "stratum+tcp://pool.example.com:3334"; PoolUrl u = parse(h); CHECK(!strcmp(h, "pool.example.com")); CHECK(!u.tls); CHECK_EQ(u.port, 3334); }
TEST(ssl_scheme_turns_on_tls) { char h[] = "stratum+ssl://pool.example.com:4333"; PoolUrl u = parse(h); CHECK(!strcmp(h, "pool.example.com")); CHECK(u.tls); CHECK_EQ(u.port, 4333); CHECK_EQ(u.proto, 0); }
TEST(tls_scheme_case_insensitive) { char h[] = "STRATUM+TLS://p.io"; PoolUrl u = parse(h); CHECK(!strcmp(h, "p.io")); CHECK(u.tls); CHECK_EQ(u.port, 3333); }
TEST(sv2_scheme) { char h[] = "stratum2+tcp://sv2.example.org:34254/abc"; PoolUrl u = parse(h, true); CHECK(!strcmp(h, "sv2.example.org")); CHECK_EQ(u.proto, 1); CHECK(!u.tls); CHECK_EQ(u.port, 34254); }
TEST(sv2_selector_drops_tls) { char h[] = "sv2.example.org"; PoolUrl u = parse(h, true, 1); CHECK(!u.tls); CHECK_EQ(u.proto, 1); }
TEST(bad_port_left_alone) { char h[] = "host:99999"; PoolUrl u = parse(h); CHECK(!strcmp(h, "host:99999")); CHECK_EQ(u.port, 3333); }
TEST(ipv6_left_alone) { char h[] = "fe80::1"; PoolUrl u = parse(h); CHECK(!strcmp(h, "fe80::1")); CHECK_EQ(u.port, 3333); }
TEST(null_host) { PoolUrl u{false, 0, 1}; pool_url_parse(nullptr, &u); CHECK_EQ(u.port, 1); }
int main() { return run_all("pool_url"); }
