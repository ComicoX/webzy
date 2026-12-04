#include "net/socket_transport.h"
#include "net/sigpipe_guard.h"
#include "net/tls_identity.h"

#include <openssl/err.h>
#include <openssl/ssl.h>

#include <cerrno>
#include <cstring>
#include <cstdlib>

namespace net {

namespace {
bool wait_fd(native::Socket fd, short events, int timeout_ms) {
    native::Poll p{fd, events, 0};
    const int r = native::poll(&p, timeout_ms);
    return r > 0;
}
}  // namespace

SocketTransport::~SocketTransport() {
    shutdown();
    if (ssl_) SSL_free(ssl_);
    if (ctx_) SSL_CTX_free(ctx_);
    if (fd_ != native::invalid) native::close(fd_);
}

bool SocketTransport::connect(const std::string& host, int port, bool tls, std::string* error) {
    SigpipeGuard no_sigpipe;
    if (!native::ready()) { if(error) *error="socket initialization failed"; return false; }
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* res = nullptr;
    const int gai = ::getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &res);
    if (gai != 0) { if (error) *error = std::string("dns: ") + ::gai_strerror(gai); return false; }
    std::string last = "no address";
    for (addrinfo* a = res; a && fd_ == native::invalid && !stop_; a = a->ai_next) {
        const auto fd = ::socket(a->ai_family, a->ai_socktype, a->ai_protocol);
        if (fd == native::invalid) { last = native::error_text(native::error()); continue; }
        if (!native::nonblocking(fd)) { last=native::error_text(native::error()); native::close(fd); continue; }
        int rc = ::connect(fd, a->ai_addr, static_cast<native::Length>(a->ai_addrlen));
        if (rc < 0) {
            const int initial_error=native::error();
            last=native::error_text(initial_error);
            if(native::pending(initial_error)){
                if(wait_fd(fd,POLLOUT,10000)){
                    int soerr=0;
                    if(native::get_error(fd,soerr)==0){rc=soerr==0?0:-1;if(soerr)last=native::error_text(soerr);}
                    else last=native::error_text(native::error());
                }else last="connect timed out";
            }
        }
        if (rc == 0) fd_ = fd;
        else native::close(fd);
    }
    ::freeaddrinfo(res);
    if (fd_ == native::invalid) { if (error) *error = "connect: " + last; return false; }
    if (stop_) return false;
    int one = 1;
    native::option(fd_, IPPROTO_TCP, TCP_NODELAY, one);
    if (!tls) return true;

    ctx_ = SSL_CTX_new(TLS_client_method());
    if (!ctx_) { if (error) *error = "tls: context failed"; return false; }
    SSL_CTX_set_min_proto_version(ctx_, TLS1_2_VERSION);
    if(const char* ca=std::getenv("SSL_CERT_FILE");ca&&*ca){
        if(SSL_CTX_load_verify_locations(ctx_,ca,nullptr)!=1){if(error)*error="tls: CA bundle unavailable";return false;}
    }else if(SSL_CTX_set_default_verify_paths(ctx_)!=1){if(error)*error="tls: trust store unavailable";return false;}
    SSL_CTX_set_verify(ctx_, SSL_VERIFY_PEER, nullptr);  // certificate chain must verify
    ssl_ = SSL_new(ctx_);
    if (!ssl_) { if (error) *error = "tls: session failed"; return false; }
#ifdef _WIN32
    // OpenSSL socket BIO accepts int; reject rather than truncate a SOCKET.
    if(fd_.load()>static_cast<native::Socket>(INT_MAX)){if(error)*error="tls: socket handle out of range";return false;}
#endif
    if(SSL_set_fd(ssl_,static_cast<int>(fd_.load()))!=1){if(error)*error="tls: socket setup failed";return false;}
    if (const char* setup_error = detail::configure_tls_identity(ssl_, host)) {
        if (error) *error = setup_error;
        return false;
    }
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
        const long r = native::receive(fd_, buf, n);
        if (r > 0) return static_cast<long>(r);
        if (r == 0) return 0;
        if (native::retry(native::error())) continue;
        return -1;
    }
    return -1;
}

bool SocketTransport::write_all(const uint8_t* data, size_t n) {
    SigpipeGuard no_sigpipe;
    size_t off = 0;
    int stalled = 0;
    while (off < n) {
        if (stop_.load() || fd_ == native::invalid) return false;
        if (ssl_) {
            std::unique_lock<std::mutex> l(ssl_mu_);
            const int r = SSL_write(ssl_, data + off, static_cast<int>(n - off));
            if (r > 0) { off += static_cast<size_t>(r); stalled = 0; continue; }
            const int e = SSL_get_error(ssl_, r);
            l.unlock();
            if (e != SSL_ERROR_WANT_READ && e != SSL_ERROR_WANT_WRITE) return false;
            wait_fd(fd_, e == SSL_ERROR_WANT_READ ? POLLIN : POLLOUT, 200);
        } else {
            const long r = native::send(fd_, data + off, n - off);
            if (r > 0) { off += static_cast<size_t>(r); stalled = 0; continue; }
            if (r < 0 && !native::retry(native::error())) return false;
            wait_fd(fd_, POLLOUT, 200);
        }
        if (++stalled > 150) return false;  // 30 s without progress
    }
    return true;
}

void SocketTransport::shutdown() {
    stop_ = true;
    if (fd_ != native::invalid) native::shutdown(fd_);  // unblocks a pending read
}

}  // namespace net
