// SPDX-License-Identifier: GPL-3.0-or-later
#include "net/tls_identity.h"
#include "check.h"
#include <memory>
#include <algorithm>

void run_tls_identity_tests() {
    CHECK(net::native::ready(), "TLS socket runtime ready");
    const std::unique_ptr<SSL_CTX, decltype(&SSL_CTX_free)> ctx(SSL_CTX_new(TLS_client_method()), SSL_CTX_free);
    CHECK(ctx, "TLS context available");
    if (!ctx) return;
    SSL_CTX_set_verify(ctx.get(), SSL_VERIFY_PEER, nullptr);
    for (const std::string host : {"relay.example.org", "127.0.0.1", "::1"}) {
        const std::unique_ptr<SSL, decltype(&SSL_free)> ssl(SSL_new(ctx.get()), SSL_free);
        CHECK(ssl, "TLS session available");
        if (!ssl) continue;
        CHECK(!net::detail::configure_tls_identity(ssl.get(), host), "TLS identity configured: " + host);
        const auto* sni = SSL_get_servername(ssl.get(), TLSEXT_NAMETYPE_host_name);
        auto* param = SSL_get0_param(ssl.get());
        CHECK(param, "TLS verify parameters available");
        if (!param) continue;
        auto* dns = X509_VERIFY_PARAM_get0_host(param, 0);
        auto* ip = X509_VERIFY_PARAM_get1_ip_asc(param);
        if (host == "relay.example.org") {
            CHECK(dns && host == dns && !ip, "DNS certificate identity installed");
            CHECK(sni && host == sni, "DNS SNI installed");
        } else {
            CHECK(ip && !dns, "IP certificate identity installed");
            CHECK(!sni, "IP literal does not send SNI");
            if (ip) {
                unsigned char expected[16]{}, actual[16]{};
                const int family = host == "::1" ? AF_INET6 : AF_INET;
                const auto size = family == AF_INET6 ? 16u : 4u;
                CHECK(inet_pton(family, host.c_str(), expected) == 1 &&
                      inet_pton(family, ip, actual) == 1 &&
                      std::equal(expected, expected + size, actual), "Exact IP identity retained");
            }
        }
        OPENSSL_free(ip);
        CHECK((SSL_get_verify_mode(ssl.get()) & SSL_VERIFY_PEER) != 0, "Peer verification remains mandatory");
    }
    const std::unique_ptr<SSL, decltype(&SSL_free)> ssl(SSL_new(ctx.get()), SSL_free);
    CHECK(ssl, "TLS session for invalid identities");
    if (ssl) {
        CHECK(net::detail::configure_tls_identity(ssl.get(), ""), "Empty TLS identity rejected");
        CHECK(net::detail::configure_tls_identity(ssl.get(), std::string("relay\0other", 11)), "Embedded NUL identity rejected");
    }
    CHECK(net::detail::configure_tls_identity(nullptr, "relay.example.org"), "Missing TLS session rejected");
}
