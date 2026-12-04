// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "net/native_socket.h"
#include <openssl/ssl.h>
#include <openssl/x509_vfy.h>
#include <string>

namespace net::detail {
// Return a diagnostic on failure. The caller must not start a TLS handshake
// unless this succeeds; the peer chain is verified independently by SSL.
inline const char* configure_tls_identity(SSL* ssl, const std::string& host) {
    if (!ssl || host.empty() || host.find('\0') != std::string::npos)
        return "tls: certificate identity setup failed";
    unsigned char address[16]{};
    const bool ip = inet_pton(AF_INET, host.c_str(), address) == 1 ||
                    inet_pton(AF_INET6, host.c_str(), address) == 1;
    auto* param = SSL_get0_param(ssl);
    if (!param || (ip ? X509_VERIFY_PARAM_set1_ip_asc(param, host.c_str())
                      : X509_VERIFY_PARAM_set1_host(param, host.c_str(), host.size())) != 1)
        return "tls: certificate identity setup failed";
    // SNI contains a DNS hostname, never an IP literal.
    if (!ip && SSL_set_tlsext_host_name(ssl, host.c_str()) != 1)
        return "tls: SNI setup failed";
    return nullptr;
}
}  // namespace net::detail
