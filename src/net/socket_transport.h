// ITransport over a POSIX TCP socket, with TLS (OpenSSL) for wss://. Desktop build only: the TV needs
// its own decision on a TLS library (see docs).
#pragma once
#include <atomic>
#include <mutex>
#include <string>

#include "net/websocket.h"
#include "net/native_socket.h"

typedef struct ssl_ctx_st SSL_CTX;
typedef struct ssl_st SSL;

namespace net {

class SocketTransport final : public ITransport {
public:
    SocketTransport() = default;
    ~SocketTransport() override;
    bool connect(const std::string& host, int port, bool tls, std::string* error) override;
    long read(uint8_t* buf, size_t n) override;
    bool write_all(const uint8_t* data, size_t n) override;
    void shutdown() override;
private:
    std::atomic<native::Socket> fd_{native::invalid};
    SSL_CTX* ctx_ = nullptr;
    SSL* ssl_ = nullptr;
    std::mutex ssl_mu_;  // OpenSSL objects are not safe for a concurrent read and write
    std::atomic<bool> stop_{false};
};

}  // namespace net
