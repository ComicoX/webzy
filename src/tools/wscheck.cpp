// webzy_wscheck: connect to an Open Watch Party relay and exercise the real protocol path
// (TLS, WebSocket, JSON). Useful before the Watch Together screens exist, and for bug reports.
//   webzy_wscheck wss://relay/v1/ws                      ping/pong round trip
//   webzy_wscheck wss://relay/v1/ws --create             also create a room, print its code, then leave
//   webzy_wscheck wss://relay/v1/ws --join CODE [--watch SECONDS]
//                                                       join a room (e.g. one Android Plezy created) and print
//                                                       every update for SECONDS (default 60): phase, position,
//                                                       participants, and any message that fails validation
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <string>

#include "net/socket_transport.h"
#include "net/websocket.h"
#include "owp/protocol.h"
#include "owp/room_code.h"

namespace {
const char* phase_name(owp::Phase p) {
    switch (p) { case owp::Phase::Idle: return "idle"; case owp::Phase::Paused: return "paused"; case owp::Phase::Waiting: return "waiting"; default: return "playing"; }
}
const char* player_name(owp::PlayerState p) {
    switch (p) { case owp::PlayerState::Idle: return "idle"; case owp::PlayerState::Loading: return "loading"; case owp::PlayerState::Ready: return "ready"; default: return "buffering"; }
}
const char* match_name(const std::optional<owp::Match>& m) {
    if (!m) return "-";
    switch (m->state) { case owp::MatchState::Searching: return "searching"; case owp::MatchState::Matched: return "matched"; case owp::MatchState::Mismatched: return "mismatched"; default: return "unavailable"; }
}
void print_room(const owp::Room& r) {
    std::printf("  room rev=%lld epoch=%lld phase=%s pos=%lldms rate=%.2f control=%s%s%s waitingOn=%zu\n", static_cast<long long>(r.rev), static_cast<long long>(r.epoch),
                phase_name(r.phase), static_cast<long long>(r.position_ms), r.rate, r.everyone_controls ? "everyone" : "host", r.locked ? " LOCKED" : "", "", r.waiting_on.size());
    for (const auto& p : r.participants)
        std::printf("    - %s%s (%s) player=%s match=%s%s client=%s\n", p.name.c_str(), p.host ? " [host]" : "", p.peer_id.c_str(), player_name(p.player), match_name(p.match),
                    p.connected ? "" : " DISCONNECTED", p.client.c_str());
}
void print_media(const owp::Media& m) {
    std::printf("  media: %s \"%s\"%s duration=%lldms ids:", m.kind.c_str(), m.title.c_str(), m.year ? (" (" + std::to_string(*m.year) + ")").c_str() : "", static_cast<long long>(m.duration_ms));
    for (const auto& [k, v] : m.ids) std::printf(" %s=%s", k.c_str(), v.c_str());
    if (m.series) std::printf(" | series \"%s\" S%lldE%lld", m.series->title.c_str(), static_cast<long long>(m.season.value_or(0)), static_cast<long long>(m.episode.value_or(0)));
    std::printf("\n");
}
}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) { std::fprintf(stderr, "usage: %s wss://host/v1/ws [--create | --join CODE [--watch SECONDS]]\n", argv[0]); return 2; }
    bool create = false;
    std::string join_code;
    int watch_secs = 60;
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--create") create = true;
        else if (a == "--join" && i + 1 < argc) join_code = argv[++i];
        else if (a == "--watch" && i + 1 < argc) watch_secs = std::atoi(argv[++i]);
    }
    std::string code;
    if (!join_code.empty()) {
        auto n = owp::format_code(join_code);
        if (!n) { std::fprintf(stderr, "'%s' is not a valid room code (six letters/digits, e.g. K7M-Q2X)\n", join_code.c_str()); return 2; }
        code = *n;
    }

    std::mutex m;
    std::condition_variable cv;
    bool opened = false, closed = false, got_pong = false, got_joined = false, got_error = false;
    std::string close_reason;
    int close_code = 0;
    int64_t epoch = 0;
    int malformed = 0, updates = 0;

    net::WebSocketClient::Events ev;
    ev.on_open = [&] { { std::lock_guard<std::mutex> l(m); opened = true; } cv.notify_all(); };
    ev.on_close = [&](int c, const std::string& r) { { std::lock_guard<std::mutex> l(m); closed = true; close_code = c; close_reason = r; } cv.notify_all(); };
    ev.on_text = [&](const std::string& t) {
        auto msg = owp::parse_relay_message(t);
        std::lock_guard<std::mutex> l(m);
        using K = owp::RelayMessage::Kind;
        // std::printf("msg %s", msg);
        if (msg.kind == K::Pong) { got_pong = true; std::printf("pong: serverTime=%lld\n", static_cast<long long>(msg.pong.server_time)); }
        else if (msg.kind == K::Joined) {
            got_joined = true;
            epoch = msg.joined.room.epoch;
            std::printf("joined room %s as %s (rev %lld)\n", msg.joined.code.c_str(), msg.joined.peer_id.c_str(), static_cast<long long>(msg.joined.room.rev));
            print_room(msg.joined.room);
            if (msg.joined.media) print_media(*msg.joined.media);
        } else if (msg.kind == K::Room) {
            ++updates;
            epoch = msg.room.room.epoch;
            std::printf("update #%d%s%s%s\n", updates, msg.room.room.action ? " action=" : "", msg.room.room.action ? msg.room.room.action->kind.c_str() : "",
                        msg.room.room.action && msg.room.room.action->by ? (" by " + *msg.room.room.action->by).c_str() : "");
            print_room(msg.room.room);
            if (msg.room.has_media) { if (msg.room.media) print_media(*msg.room.media); else std::printf("  media: %s\n", msg.room.media_malformed ? "MALFORMED" : "none"); }
        } else if (msg.kind == K::Error) { got_error = true; std::printf("relay error: %s (%s)\n", msg.error.code.c_str(), msg.error.message.c_str()); }
        else if (msg.kind == K::Closed) std::printf("room closed: %s\n", msg.closed.reason.c_str());
        else if (msg.kind == K::Malformed) { ++malformed; std::printf("MALFORMED message from the relay (fails validation): %s\n", t.substr(0, 400).c_str()); }
        else std::printf("ignored message: %s\n", t.substr(0, 200).c_str());
        cv.notify_all();
    };
    net::WebSocketClient client([] { return std::make_unique<net::SocketTransport>(); }, ev);
    client.connect(argv[1]);

    auto wait = [&](auto pred, int secs) { std::unique_lock<std::mutex> l(m); return cv.wait_for(l, std::chrono::seconds(secs), [&] { return pred() || closed; }) && pred(); };
    if (!wait([&] { return opened; }, 15)) { std::printf("FAILED to connect: %s (code %d)\n", close_reason.c_str(), close_code); return 1; }
    std::printf("connected (TLS + WebSocket handshake ok)\n");
    client.send_text(owp::msg_ping(1));
    if (!wait([&] { return got_pong; }, 10)) { std::printf("FAILED: no pong\n"); return 1; }

    if (create) {
        client.send_text(owp::msg_create("Webzy test", "Webzy/0.1"));
        if (!wait([&] { return got_joined; }, 10)) { std::printf("FAILED: no joined reply to create\n"); return 1; }
        client.send_text(owp::msg_leave());
    } else if (!code.empty()) {
        client.send_text(owp::msg_join(code, "Webzy observer", "Webzy/0.1"));
        if (!wait([&] { return got_joined || got_error; }, 10) || !got_joined) { std::printf("FAILED: could not join %s\n", code.c_str()); return 1; }
        std::printf("--- watching for %d s: use the other client now (play, pause, seek, pick media...) ---\n", watch_secs);
        const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(watch_secs);
        int64_t last_epoch;
        while (std::chrono::steady_clock::now() < end) {
            {
                std::unique_lock<std::mutex> l(m);
                if (cv.wait_for(l, std::chrono::seconds(15), [&] { return closed; })) break;
                last_epoch = epoch;
            }
            client.send_text(owp::msg_status(last_epoch, owp::PlayerState::Idle, std::nullopt, 0, std::nullopt));  // heartbeat
        }
        client.send_text(owp::msg_leave());
        std::printf("--- done: %d update(s), %d malformed ---\n", updates, malformed);
    }
    client.close();
    std::printf(malformed ? "FINISHED with %d malformed message(s)\n" : "OK\n", malformed);
    return malformed ? 3 : 0;
}
