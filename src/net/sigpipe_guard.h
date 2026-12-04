#pragma once
// OpenSSL's socket BIO may write without MSG_NOSIGNAL, even during SSL_read.
// Block SIGPIPE on this thread only and restore the caller's signal mask.
#ifdef _WIN32
namespace net { struct SigpipeGuard { SigpipeGuard() noexcept {} ~SigpipeGuard() noexcept {} }; }
#else
#include <cerrno>
#include <pthread.h>
#include <signal.h>
namespace net {
class SigpipeGuard {
public:
    SigpipeGuard() {
        sigemptyset(&set_); sigaddset(&set_, SIGPIPE);
        active_ = pthread_sigmask(SIG_BLOCK, &set_, &old_) == 0;
        sigset_t pending;
        if (active_ && sigpending(&pending) == 0) pending_ = sigismember(&pending, SIGPIPE) == 1;
    }
    ~SigpipeGuard() {
        if (!active_) return;
        const int saved = errno;
        if (!pending_ && sigismember(&old_, SIGPIPE) == 0) {
            timespec zero{};
            while (sigtimedwait(&set_, nullptr, &zero) < 0 && errno == EINTR) {}
        }
        pthread_sigmask(SIG_SETMASK, &old_, nullptr);
        errno = saved;
    }
    SigpipeGuard(const SigpipeGuard&) = delete;
    SigpipeGuard& operator=(const SigpipeGuard&) = delete;
private:
    sigset_t set_{}, old_{};
    bool active_ = false, pending_ = false;
};
}

#endif
