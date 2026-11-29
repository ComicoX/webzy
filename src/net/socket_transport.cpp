#include "net/socket_transport.h"
#include "net/sigpipe_guard.h"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <openssl/err.h>
#include <openssl/ssl.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>

namespace net {

namespace {
bool wait_fd(int fd, short events, int timeout_ms) {
    pollfd p{fd, events, 0};
    const int r = ::poll(&p, 1, timeout_ms);
    return r > 0;
}
}  // namespace

SocketTransport::~SocketTransport() {
    shutdown();
    if (ssl_) SSL_free(ssl_);
    if (ctx_) SSL_CTX_free(ctx_);
    if (fd_ >= 0) ::close(fd_);
}

bool SocketTransport::connect(const std::string& host, int port, bool tls, std::string* error) {
    SigpipeGuard no_sigpipe;
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* res = nullptr;
    const int gai = ::getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &res);
    if (gai != 0) { if (error) *error = std::string("dns: ") + ::gai_strerror(gai); return false; }
    std::string last = "no address";
    for (addrinfo* a = res; a && fd_ < 0 && !stop_; a = a->ai_next) {
        const int fd = ::socket(a->ai_family, a->ai_socktype, a->ai_protocol);
        if (fd < 0) { last = std::strerror(errno); continue; }
        ::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
        int rc = ::connect(fd, a->ai_addr, a->ai_addrlen);
        if (rc < 0 && errno == EINPROGRESS && wait_fd(fd, POLLOUT, 10000)) {
            int soerr = 0;
            socklen_t len = sizeof soerr;
            ::getsockopt(fd, SOL_SOCKET, SO_ERROR, &soerr, &len);
            rc = soerr == 0 ? 0 : -1;
            if (soerr) errno = soerr;
        }
        if (rc == 0) fd_ = fd;
        else { last = std::strerror(errno); ::close(fd); }
    }
    ::freeaddrinfo(res);
    if (fd_ < 0) { if (error) *error = "connect: " + last; return false; }
    if (stop_) return false;
    int one = 1;
    ::setsockopt(fd_, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
    if (!tls) return true;

    ctx_ = SSL_CTX_new(TLS_client_method());
    if (!ctx_) { if (error) *error = "tls: context failed"; return false; }
    SSL_CTX_set_min_proto_version(ctx_, TLS1_2_VERSION);
    SSL_CTX_set_default_verify_paths(ctx_);
    SSL_CTX_set_verify(ctx_, SSL_VERIFY_PEER, nullptr);  // certificate chain must verify
    ssl_ = SSL_new(ctx_);
    if (!ssl_) { if (error) *error = "tls: session failed"; return false; }
    SSL_set_fd(ssl_, fd_);
    SSL_set_tlsext_host_name(ssl_, const_cast<char*>(host.c_str()));  // SNI
    SSL_set1_host(ssl_, host.c_str());                                  // the certificate must match the host name
    for (int waited = 0; waited < 15000 && !stop_;) {
        const int r = SSL_connect(ssl_);
        if (r == 1) return true;
        const int e = SSL_get_error(ssl_, r);
        if (e == SSL_ERROR_WANT_READ || e == SSL_ERROR_WANT_WRITE) {
            wait_fd(fd_, e == SSL_ERROR_WANT_READ ? POLLIN : POLLOUT, 200);
            waited += 200;
            continue;
        }
        char buf[256];
        ERR_error_string_n(ERR_get_error(), buf, sizeof buf);
        if (error) *error = std::string("tls: ") + buf;
        return false;
    }
    if (error) *error = "tls: handshake timed out";
    return false;
}

long SocketTransport::read(uint8_t* buf, size_t n) {
    SigpipeGuard no_sigpipe;
    while (!stop_.load()) {
        if (ssl_) {
            {
                std::lock_guard<std::mutex> l(ssl_mu_);
                if (SSL_pending(ssl_) > 0) {
                    const int r = SSL_read(ssl_, buf, static_cast<int>(n));
                    if (r > 0) return r;
                }
            }
            if (!wait_fd(fd_, POLLIN, 200)) continue;
            std::lock_guard<std::mutex> l(ssl_mu_);
            const int r = SSL_read(ssl_, buf, static_cast<int>(n));
            if (r > 0) return r;
            const int e = SSL_get_error(ssl_, r);
            if (e == SSL_ERROR_WANT_READ || e == SSL_ERROR_WANT_WRITE) continue;
            return e == SSL_ERROR_ZERO_RETURN ? 0 : -1;
        }
        if (!wait_fd(fd_, POLLIN, 200)) continue;
        const ssize_t r = ::recv(fd_, buf, n, 0);
        if (r > 0) return static_cast<long>(r);
        if (r == 0) return 0;
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) continue;
        return -1;
    }
    return -1;
}

bool SocketTransport::write_all(const uint8_t* data, size_t n) {
    SigpipeGuard no_sigpipe;
    size_t off = 0;
    int stalled = 0;
    while (off < n) {
        if (stop_.load() || fd_ < 0) return false;
        if (ssl_) {
            std::unique_lock<std::mutex> l(ssl_mu_);
            const int r = SSL_write(ssl_, data + off, static_cast<int>(n - off));
            if (r > 0) { off += static_cast<size_t>(r); stalled = 0; continue; }
            const int e = SSL_get_error(ssl_, r);
            l.unlock();
            if (e != SSL_ERROR_WANT_READ && e != SSL_ERROR_WANT_WRITE) return false;
            wait_fd(fd_, e == SSL_ERROR_WANT_READ ? POLLIN : POLLOUT, 200);
        } else {
            const ssize_t r = ::send(fd_, data + off, n - off, MSG_NOSIGNAL);
            if (r > 0) { off += static_cast<size_t>(r); stalled = 0; continue; }
            if (r < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) return false;
            wait_fd(fd_, POLLOUT, 200);
        }
        if (++stalled > 150) return false;  // 30 s without progress
    }
    return true;
}

void SocketTransport::shutdown() {
    stop_ = true;
    if (fd_ >= 0) ::shutdown(fd_, SHUT_RDWR);  // unblocks a pending read
}

}  // namespace net
