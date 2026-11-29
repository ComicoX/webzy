// RFC 6455 WebSocket client over a pluggable byte transport. The transport is a socket (TLS on
// desktop) in the app and an in-memory pipe in tests. Callbacks run on the client's worker thread.
#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace net {

// Blocking byte stream. read() may be called from the worker thread while write_all() is called
// from another thread; shutdown() must unblock a pending read().
class ITransport {
public:
    virtual ~ITransport() = default;
    virtual bool connect(const std::string& host, int port, bool tls, std::string* error) = 0;
    virtual long read(uint8_t* buf, size_t n) = 0;       // > 0 bytes read, 0 = closed by peer, < 0 = error/shutdown
    virtual bool write_all(const uint8_t* data, size_t n) = 0;
    virtual void shutdown() = 0;
};

struct WsUrl { bool tls = false; std::string host, path; int port = 0; };
bool parse_ws_url(const std::string& url, WsUrl* out);  // ws://host[:port]/path or wss://...

// ---- pure pieces (unit tested)
std::string sha1(std::string_view data);                 // 20 raw bytes
std::string base64_encode(std::string_view data);
std::string ws_accept_key(const std::string& client_key);  // Sec-WebSocket-Accept value

enum class WsOpcode : uint8_t { Cont = 0, Text = 1, Binary = 2, Close = 8, Ping = 9, Pong = 10 };
struct WsFrame { bool fin = true; WsOpcode op = WsOpcode::Text; std::string payload; };

// One frame, FIN set. Client frames are masked with `mask_key` (random per frame in the client).
std::string ws_encode_frame(WsOpcode op, std::string_view payload, bool mask, uint32_t mask_key = 0);

// Incremental parser for frames sent by a server (unmasked; masked ones are accepted so the same
// parser can read a client's frames in tests).
class WsFrameParser {
public:
    enum class Status { NeedMore, Frame, Error };
    void feed(const uint8_t* data, size_t n) { buf_.append(reinterpret_cast<const char*>(data), n); }
    Status next(WsFrame* out);
    const std::string& error() const { return error_; }
    static constexpr size_t kMaxPayload = 1 << 20;  // 1 MiB: far above any protocol message
private:
    std::string buf_, error_;
};

class WebSocketClient {
public:
    struct Events {
        std::function<void()> on_open;
        std::function<void(const std::string&)> on_text;
        // code 1000 = normal close; 1006 = the connection dropped without a close frame.
        std::function<void(int code, const std::string& reason)> on_close;
    };
    using TransportFactory = std::function<std::unique_ptr<ITransport>()>;

    WebSocketClient(TransportFactory factory, Events events) : factory_(std::move(factory)), ev_(std::move(events)) {}
    ~WebSocketClient();
    WebSocketClient(const WebSocketClient&) = delete;
    WebSocketClient& operator=(const WebSocketClient&) = delete;

    void connect(const std::string& url);               // returns at once; on_open / on_close report the outcome
    bool send_text(const std::string& text);            // thread-safe; false when not open
    void close(int code = 1000, const std::string& reason = {});  // sends a close frame; the worker then ends
    bool is_open() const { return open_.load(); }

private:
    void run(std::string url);
    void fail(int code, const std::string& reason);
    bool send_frame(WsOpcode op, std::string_view payload);

    TransportFactory factory_;
    Events ev_;
    std::unique_ptr<ITransport> transport_;
    std::thread worker_;
    std::mutex write_mu_;
    std::atomic<bool> open_{false}, closing_{false}, closed_reported_{false};
};

}  // namespace net
