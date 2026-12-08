#include "net/websocket.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdlib>
#include <cstring>
#include <random>

#include "owp/room_code.h"  // decode_utf8

namespace net {

// ---------------------------------------------------------------- SHA-1 / base64
namespace {
uint32_t rol(uint32_t v, int b) { return (v << b) | (v >> (32 - b)); }
}

std::string sha1(std::string_view data) {
    uint32_t h0 = 0x67452301, h1 = 0xEFCDAB89, h2 = 0x98BADCFE, h3 = 0x10325476, h4 = 0xC3D2E1F0;
    std::string msg(data);
    const uint64_t bits = static_cast<uint64_t>(data.size()) * 8;
    msg.push_back(static_cast<char>(0x80));
    while (msg.size() % 64 != 56) msg.push_back(0);
    for (int i = 7; i >= 0; --i) msg.push_back(static_cast<char>((bits >> (i * 8)) & 0xFF));
    for (size_t off = 0; off < msg.size(); off += 64) {
        uint32_t w[80];
        for (int i = 0; i < 16; ++i)
            w[i] = (static_cast<uint32_t>(static_cast<uint8_t>(msg[off + i * 4])) << 24) | (static_cast<uint32_t>(static_cast<uint8_t>(msg[off + i * 4 + 1])) << 16) |
                   (static_cast<uint32_t>(static_cast<uint8_t>(msg[off + i * 4 + 2])) << 8) | static_cast<uint32_t>(static_cast<uint8_t>(msg[off + i * 4 + 3]));
        for (int i = 16; i < 80; ++i) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        uint32_t a = h0, b = h1, c = h2, d = h3, e = h4;
        for (int i = 0; i < 80; ++i) {
            uint32_t f, k;
            if (i < 20) { f = (b & c) | (~b & d); k = 0x5A827999; }
            else if (i < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1; }
            else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDC; }
            else { f = b ^ c ^ d; k = 0xCA62C1D6; }
            const uint32_t t = rol(a, 5) + f + e + k + w[i];
            e = d; d = c; c = rol(b, 30); b = a; a = t;
        }
        h0 += a; h1 += b; h2 += c; h3 += d; h4 += e;
    }
    std::string out;
    for (uint32_t h : {h0, h1, h2, h3, h4})
        for (int i = 3; i >= 0; --i) out.push_back(static_cast<char>((h >> (i * 8)) & 0xFF));
    return out;
}

std::string base64_encode(std::string_view in) {
    static const char* tbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    size_t i = 0;
    for (; i + 2 < in.size(); i += 3) {
        const uint32_t v = (static_cast<uint8_t>(in[i]) << 16) | (static_cast<uint8_t>(in[i + 1]) << 8) | static_cast<uint8_t>(in[i + 2]);
        out += tbl[(v >> 18) & 63]; out += tbl[(v >> 12) & 63]; out += tbl[(v >> 6) & 63]; out += tbl[v & 63];
    }
    if (i + 1 == in.size()) {
        const uint32_t v = static_cast<uint8_t>(in[i]) << 16;
        out += tbl[(v >> 18) & 63]; out += tbl[(v >> 12) & 63]; out += "==";
    } else if (i + 2 == in.size()) {
        const uint32_t v = (static_cast<uint8_t>(in[i]) << 16) | (static_cast<uint8_t>(in[i + 1]) << 8);
        out += tbl[(v >> 18) & 63]; out += tbl[(v >> 12) & 63]; out += tbl[(v >> 6) & 63]; out += '=';
    }
    return out;
}

std::string ws_accept_key(const std::string& key) { return base64_encode(sha1(key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11")); }

bool parse_ws_url(const std::string& url, WsUrl* out) {
    if (!out || std::any_of(url.begin(),url.end(),[](unsigned char c){return c<=32||c==127||c=='\\'||c=='#';}))return false;
    WsUrl u;
    size_t p;
    if (url.rfind("wss://", 0) == 0) { u.tls = true; p = 6; }
    else if (url.rfind("ws://", 0) == 0) { u.tls = false; p = 5; }
    else return false;
    const auto end=url.find_first_of("/?",p);
    const auto authority=std::string_view(url).substr(p,end==url.npos?url.npos:end-p);
    if(authority.empty()||authority.find('@')!=authority.npos)return false;
    if (end == url.npos || url[end] == '?') u.path.push_back('/');
    if (end != url.npos) u.path.append(url, end, std::string::npos);
    u.port=u.tls?443:80;
    std::string_view host,port;
    bool explicit_port=false;
    if(authority.front()=='['){
        const auto close=authority.find(']');
        if(close==authority.npos||close==1)return false;
        host=authority.substr(1,close-1);
        if(host.find(':')==host.npos||host.find_first_of("[]%")!=host.npos)return false;
        if(close+1<authority.size()){
            if(authority[close+1]!=':')return false;
            explicit_port=true;port=authority.substr(close+2);
        }
    }else{
        const auto colon=authority.find(':');host=authority.substr(0,colon);
        if(host.find_first_of("[]%")!=host.npos)return false;
        if(colon!=authority.npos){explicit_port=true;port=authority.substr(colon+1);}
    }
    if(host.empty())return false;
    if(explicit_port){
        if(port.empty())return false;
        const auto parsed=std::from_chars(port.data(),port.data()+port.size(),u.port);
        if(parsed.ec!=std::errc{}||parsed.ptr!=port.data()+port.size()||u.port<1||u.port>65535)return false;
    }
    u.host=host;
    *out = std::move(u);
    return true;
}

// ---------------------------------------------------------------- framing
std::string ws_encode_frame(WsOpcode op, std::string_view payload, bool mask, uint32_t key) {
    std::string f;
    f.push_back(static_cast<char>(0x80 | static_cast<uint8_t>(op)));
    const uint8_t mbit = mask ? 0x80 : 0;
    if (payload.size() < 126) f.push_back(static_cast<char>(mbit | payload.size()));
    else if (payload.size() <= 0xFFFF) { f.push_back(static_cast<char>(mbit | 126)); f.push_back(static_cast<char>(payload.size() >> 8)); f.push_back(static_cast<char>(payload.size() & 0xFF)); }
    else { f.push_back(static_cast<char>(mbit | 127)); for (int i = 7; i >= 0; --i) f.push_back(static_cast<char>((static_cast<uint64_t>(payload.size()) >> (i * 8)) & 0xFF)); }
    if (mask) {
        const uint8_t k[4] = {static_cast<uint8_t>(key >> 24), static_cast<uint8_t>(key >> 16), static_cast<uint8_t>(key >> 8), static_cast<uint8_t>(key)};
        for (uint8_t b : k) f.push_back(static_cast<char>(b));
        for (size_t i = 0; i < payload.size(); ++i) f.push_back(static_cast<char>(static_cast<uint8_t>(payload[i]) ^ k[i & 3]));
    } else f.append(payload);
    return f;
}

WsFrameParser::Status WsFrameParser::next(WsFrame* out) {
    if (!error_.empty()) return Status::Error;
    if (buf_.size() < 2) return Status::NeedMore;
    const uint8_t b0 = static_cast<uint8_t>(buf_[0]), b1 = static_cast<uint8_t>(buf_[1]);
    if (b0 & 0x70) { error_ = "reserved bits set"; return Status::Error; }
    const uint8_t op = b0 & 0x0F;
    if (!(op <= 2 || (op >= 8 && op <= 10))) { error_ = "unknown opcode"; return Status::Error; }
    const bool masked = b1 & 0x80;
    uint64_t len = b1 & 0x7F;
    size_t hdr = 2;
    if (len == 126) { if (buf_.size() < 4) return Status::NeedMore; len = (static_cast<uint8_t>(buf_[2]) << 8) | static_cast<uint8_t>(buf_[3]); hdr = 4; }
    else if (len == 127) {
        if (buf_.size() < 10) return Status::NeedMore;
        len = 0;
        for (int i = 0; i < 8; ++i) len = (len << 8) | static_cast<uint8_t>(buf_[2 + i]);
        hdr = 10;
    }
    if (len > kMaxPayload) { error_ = "frame too large"; return Status::Error; }
    if (op >= 8 && (len > 125 || !(b0 & 0x80))) { error_ = "bad control frame"; return Status::Error; }
    const size_t mask_len = masked ? 4 : 0;
    if (buf_.size() < hdr + mask_len + len) return Status::NeedMore;
    out->fin = b0 & 0x80;
    out->op = static_cast<WsOpcode>(op);
    out->payload.assign(buf_, hdr + mask_len, static_cast<size_t>(len));
    if (masked) for (size_t i = 0; i < out->payload.size(); ++i) out->payload[i] = static_cast<char>(static_cast<uint8_t>(out->payload[i]) ^ static_cast<uint8_t>(buf_[hdr + (i & 3)]));
    buf_.erase(0, hdr + mask_len + static_cast<size_t>(len));
    return Status::Frame;
}

// ---------------------------------------------------------------- client
WebSocketClient::~WebSocketClient() {
    closing_ = true;
    { std::lock_guard<std::mutex> l(write_mu_); if (transport_) transport_->shutdown(); }
    if (worker_.joinable()) worker_.join();
}

void WebSocketClient::connect(const std::string& url) {
    if (worker_.joinable()) return;
    worker_ = std::thread([this, url] { run(url); });
}

bool WebSocketClient::send_frame(WsOpcode op, std::string_view payload) {
    static thread_local std::mt19937 rng{std::random_device{}()};
    std::lock_guard<std::mutex> l(write_mu_);
    if (!transport_) return false;
    const std::string f = ws_encode_frame(op, payload, true, static_cast<uint32_t>(rng()));
    return transport_->write_all(reinterpret_cast<const uint8_t*>(f.data()), f.size());
}

bool WebSocketClient::send_text(const std::string& text) { return open_.load() && send_frame(WsOpcode::Text, text); }

void WebSocketClient::close(int code, const std::string& reason) {
    if (closing_.exchange(true)) return;
    if (open_.load()) {
        std::string p;
        p.push_back(static_cast<char>(code >> 8)); p.push_back(static_cast<char>(code & 0xFF));
        p += reason.substr(0, 123);
        send_frame(WsOpcode::Close, p);
    }
}

void WebSocketClient::fail(int code, const std::string& reason) {
    open_ = false;
    if (!closed_reported_.exchange(true) && ev_.on_close) ev_.on_close(code, reason);
}

void WebSocketClient::run(std::string url) {
    WsUrl u;
    if (!parse_ws_url(url, &u)) { fail(1006, "bad url"); return; }
    {
        std::lock_guard<std::mutex> l(write_mu_);
        if (closing_) return;
        transport_ = factory_();
    }
    std::string err;
    if (!transport_ || !transport_->connect(u.host, u.port, u.tls, &err)) { fail(1006, "connect failed: " + err); return; }

    // ---- handshake
    std::mt19937 rng{std::random_device{}()};
    std::string raw_key;
    for (int i = 0; i < 16; ++i) raw_key.push_back(static_cast<char>(rng() & 0xFF));
    const std::string key = base64_encode(raw_key);
    const bool default_port = (u.tls && u.port == 443) || (!u.tls && u.port == 80);
    std::string req = "GET ";
    req.append(u.path);
    req.append(" HTTP/1.1\r\nHost: ");
    const bool ipv6 = u.host.find(':') != u.host.npos;
    if (ipv6) req.push_back('[');
    req.append(u.host);
    if (ipv6) req.push_back(']');
    if (!default_port) {
        req.push_back(':');
        req.append(std::to_string(u.port));
    }
    req.append("\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: ");
    req.append(key);
    req.append("\r\nSec-WebSocket-Version: 13\r\n\r\n");
    {
        std::lock_guard<std::mutex> l(write_mu_);
        if (!transport_->write_all(reinterpret_cast<const uint8_t*>(req.data()), req.size())) { fail(1006, "handshake write failed"); return; }
    }
    std::string head;
    uint8_t buf[4096];
    size_t body_start = std::string::npos;
    while (body_start == std::string::npos) {
        const long n = transport_->read(buf, sizeof buf);
        if (n <= 0) { fail(1006, "closed during handshake"); return; }
        head.append(reinterpret_cast<char*>(buf), static_cast<size_t>(n));
        const size_t end = head.find("\r\n\r\n");
        if (end != std::string::npos) body_start = end + 4;
        if ((body_start==std::string::npos?head.size():body_start)>16384) { fail(1006, "handshake response too large"); return; }
    }
    auto header_value = [&](const std::string& name) {
        std::string lower = head.substr(0, body_start), lname = name;
        std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return std::tolower(c); });
        std::transform(lname.begin(), lname.end(), lname.begin(), [](unsigned char c) { return std::tolower(c); });
        const size_t p = lower.find("\r\n" + lname + ":");
        if (p == std::string::npos) return std::string();
        const size_t vs = p + 2 + lname.size() + 1, ve = lower.find("\r\n", vs);
        std::string v = head.substr(vs, ve - vs);
        while (!v.empty() && v.front() == ' ') v.erase(0, 1);
        while (!v.empty() && (v.back() == ' ' || v.back() == '\r')) v.pop_back();
        return v;
    };
    if (head.compare(0, 13, "HTTP/1.1 101 ") != 0) {
        std::string reason = "upgrade refused: ";
        reason.append(head, 0, head.find("\r\n"));
        fail(1006, reason);
        return;
    }
    if (header_value("Sec-WebSocket-Accept") != ws_accept_key(key)) { fail(1006, "bad Sec-WebSocket-Accept"); return; }

    open_ = true;
    if (ev_.on_open) ev_.on_open();

    // ---- frames
    WsFrameParser parser;
    if (head.size() > body_start) parser.feed(reinterpret_cast<const uint8_t*>(head.data()) + body_start, head.size() - body_start);
    std::string message;
    bool in_message = false;
    for (;;) {
        WsFrame f;
        WsFrameParser::Status st;
        while ((st = parser.next(&f)) == WsFrameParser::Status::Frame) {
            if (f.op == WsOpcode::Ping) { send_frame(WsOpcode::Pong, f.payload); continue; }
            if (f.op == WsOpcode::Pong) continue;
            if (f.op == WsOpcode::Close) {
                int code = 1005;
                std::string reason;
                if (f.payload.size() >= 2) { code = (static_cast<uint8_t>(f.payload[0]) << 8) | static_cast<uint8_t>(f.payload[1]); reason = f.payload.substr(2); }
                if (!closing_.exchange(true)) send_frame(WsOpcode::Close, f.payload.substr(0, 2));  // echo the close
                fail(code == 1005 ? 1000 : code, reason);
                transport_->shutdown();
                return;
            }
            // data frame(s)
            if (f.op == WsOpcode::Cont) { if (!in_message) { fail(1002, "unexpected continuation"); transport_->shutdown(); return; } }
            else if (in_message) { fail(1002, "new message inside a fragmented one"); transport_->shutdown(); return; }
            else { message.clear(); in_message = true; if (f.op == WsOpcode::Binary) { /* protocol is text only */ } }
            message += f.payload;
            if (message.size() > WsFrameParser::kMaxPayload) { fail(1009, "message too big"); transport_->shutdown(); return; }
            if (f.fin) {
                in_message = false;
                std::vector<uint32_t> cps;
                if (!owp::decode_utf8(message, cps)) {  // text must be UTF-8
                    send_frame(WsOpcode::Close, std::string("\x03\xEF", 2));  // 1007
                    fail(1007, "invalid UTF-8"); transport_->shutdown(); return;
                }
                if (ev_.on_text) ev_.on_text(message);
            }
        }
        if (st == WsFrameParser::Status::Error) { send_frame(WsOpcode::Close, std::string("\x03\xEA", 2)); fail(1002, parser.error()); transport_->shutdown(); return; }
        const long n = transport_->read(buf, sizeof buf);
        if (n <= 0) { fail(closing_.load() ? 1000 : 1006, closing_.load() ? "closed" : "connection lost"); return; }
        parser.feed(buf, static_cast<size_t>(n));
    }
}

}  // namespace net
