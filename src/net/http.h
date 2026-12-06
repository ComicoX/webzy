// Network abstraction. The app only ever sees IHttpClient. Implementations: libcurl on
// desktop; a fake in tests; the TV transport is decided later (libcurl may not exist there).
#pragma once
#include <string>
#include <functional>
#include <utility>
#include <vector>

namespace net {

// Optional cooperative cancellation; callbacks may run on a network worker.
using Cancelled = std::function<bool()>;
using Headers = std::vector<std::pair<std::string, std::string>>;

struct HttpRequest {
    std::string method = "GET";
    std::string url;
    Headers headers;
    std::string body;
    int timeout_ms = 15000;
    Cancelled cancelled;
    bool follow_redirects = true;
    size_t max_body_bytes = 0; // zero means no explicit limit
    bool https_only = false; // updates must not follow HTTPS-to-HTTP redirects
    int sample_duration_ms = 0; // positive: count/discard body, stop after this much transfer time
};

struct HttpResponse {
    int status = 0;          // 0 when no HTTP response was received
    std::string body;
    std::string error;       // transport error text, empty when a response arrived
    std::string content_range{}; // response header, when supplied by transport
    double elapsed_seconds = 0; // total request time, including connection setup
    size_t sample_bytes = 0; // received body bytes when sampling
    double sample_seconds = 0; // first to last body callback, excluding connection setup
    bool sample_stopped = false; // deliberate time-limited body stop
    std::string content_encoding{};
    bool ok() const { return error.empty() && status >= 200 && status < 300; }
};

// Must be safe to call from multiple threads at once.
class IHttpClient {
public:
    virtual ~IHttpClient() = default;
    virtual HttpResponse send(const HttpRequest& req) = 0;
};

}  // namespace net
