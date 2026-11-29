#include <deque>

#include "check.h"
#include "owp/party.h"

using namespace owp;
using util::Json;

namespace {

struct FakeHost : IPartyHost {
    struct Sent { int conn; std::string text; };
    struct Open { int id; std::string url; };
    std::vector<Open> opens;
    std::vector<Sent> sent;
    std::vector<std::pair<int, int>> closes;  // conn, code
    std::vector<int> gets, cancelled_gets;
    void get_relay_list(int id) override { gets.push_back(id); }
    void cancel_relay_list(int id) override { cancelled_gets.push_back(id); }
    double rnd = 0.0;
    int next = 1;
    int open(const std::string& url) override { opens.push_back({next, url}); return next++; }
    void send(int c, const std::string& t) override { sent.push_back({c, t}); }
    void close(int c, int code) override { closes.emplace_back(c, code); }
    double random() override { return rnd; }

    static std::string type_of(const std::string& t) { auto j = util::parse_json(t); return j ? j->get("type").as_string() : "?"; }
    std::vector<std::string> types(int conn = -1) const {
        std::vector<std::string> v;
        for (auto& s : sent) if (conn < 0 || s.conn == conn) v.push_back(type_of(s.text));
        return v;
    }
    int count(const std::string& type, int conn = -1) const { int n = 0; for (auto& t : types(conn)) n += t == type; return n; }
    std::optional<Json> last(const std::string& type) const {
        for (size_t i = sent.size(); i-- > 0;) if (type_of(sent[i].text) == type) return util::parse_json(sent[i].text);
        return std::nullopt;
    }
    bool closed(int conn, int code) const { for (auto& c : closes) if (c.first == conn && c.second == code) return true; return false; }
};

struct FakeAdapter : IPlayerAdapter {
    int64_t pos = 0;
    bool is_paused = true, is_buffering = false, frame = true, rate_ok = false;
    std::optional<int64_t> dur = 600000;
    std::vector<std::string> log;
    int64_t position_ms() const override { return pos; }
    bool paused() const override { return is_paused; }
    bool buffering() const override { return is_buffering; }
    std::optional<int64_t> duration_ms() const override { return dur; }
    bool first_frame_shown() const override { return frame; }
    bool can_set_rate() const override { return rate_ok; }
    void play() override { is_paused = false; log.push_back("play"); }
    void pause() override { is_paused = true; log.push_back("pause"); }
    void seek(int64_t ms) override { pos = ms; log.push_back("seek:" + std::to_string(ms)); }
    void set_rate(double r) override { log.push_back("rate:" + std::to_string(r).substr(0, 4)); }
};

const char* kToken = "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA";

std::string participants(bool me_host, bool with_third = false) {
    std::string s = std::string(R"({"peerId":"p1","name":"Host","client":"Plezy/1","host":)") + (me_host ? "false" : "true") + R"(,"connected":true,"player":"idle","match":null,"offsetMs":0},)"
                    R"({"peerId":"p2","name":"Me","client":"Webzy/0.1","host":)" + (me_host ? "true" : "false") + R"(,"connected":true,"player":"idle","match":null,"offsetMs":0})";
    if (with_third) s += R"(,{"peerId":"p3","name":"Third","client":"Plezy/1","host":false,"connected":true,"player":"idle","match":null,"offsetMs":0})";
    return "[" + s + "]";
}
std::string room_body(int rev, int epoch, const std::string& phase, int64_t pos, int64_t at, const std::string& ctl, const std::string& parts, const std::string& waiting = "[]") {
    return "\"rev\":" + std::to_string(rev) + ",\"code\":\"K7MQ2X\",\"epoch\":" + std::to_string(epoch) + ",\"phase\":\"" + phase + "\",\"positionMs\":" + std::to_string(pos) +
           ",\"atMs\":" + std::to_string(at) + ",\"rate\":1,\"control\":\"" + ctl + "\",\"locked\":false,\"waitingOn\":" + waiting + ",\"participants\":" + parts;
}
const char* kMedia = R"({"kind":"movie","title":"Heat","year":1995,"durationMs":600000,"ids":{"imdb":"tt0113277"}})";

std::string joined(int rev = 1, int epoch = 0, bool me_host = true, const std::string& media = "null", const std::string& phase = "idle") {
    return std::string(R"({"type":"joined","code":"K7MQ2X","you":{"peerId":"p2","token":")") + kToken + R"("},"serverTime":1000000,"media":)" + media +
           ",\"room\":{" + room_body(rev, epoch, phase, 0, 1000000, "host", participants(me_host)) + "}}";
}
std::string room_msg(int rev, int epoch, const std::string& phase, int64_t pos, int64_t at, const std::string& action = "", bool me_host = false,
                     const std::string& media = "", const std::string& ctl = "host", bool third = false) {
    std::string s = "{\"type\":\"room\"," + room_body(rev, epoch, phase, pos, at, ctl, participants(me_host, third));
    if (!action.empty()) s += ",\"action\":" + action;
    if (!media.empty()) s += ",\"media\":" + media;
    return s + "}";
}
std::string pong(int id, int64_t server_time) { return "{\"type\":\"pong\",\"id\":" + std::to_string(id) + ",\"serverTime\":" + std::to_string(server_time) + "}"; }

struct Rig {
    FakeHost host;
    Party party{host, {"Cosmin", "Webzy/0.1", true}};
    std::vector<PartyEvent> events;
    std::vector<std::string> results;
    Rig() {
        party.on_event = [this](const PartyEvent& e) { events.push_back(e); };
        party.on_attempt_result = [this](const std::string& r) { results.push_back(r); };
    }
    // create, open, answer with joined, give the clock a first sample (relay time = local + 1,000,000)
    void connect(bool me_host = true, const std::string& joined_msg = "") {
        if (me_host) party.create("wss://relay.test/v1/ws"); else party.join("wss://relay.test/v1/ws", "K7M-Q2X");
        party.on_open(1);
        party.on_text(1, joined_msg.empty() ? joined(1, 0, me_host) : joined_msg);
        party.on_text(1, pong(1, 1000000));
    }
    int count_events(PartyEvent::Type t) const { int n = 0; for (auto& e : events) n += e.type == t; return n; }
};

void test_connect_and_clock() {
    Rig t;
    CHECK(t.party.create("wss://relay.test/v1/ws").empty() && t.host.opens.size() == 1 && t.host.opens[0].url == "wss://relay.test/v1/ws", "create opens the relay");
    CHECK(t.party.connection() == ConnState::Connecting && t.party.create("x") == "already_in_room", "second create refused while connecting");
    CHECK(t.party.join("u", "bogus!") == "invalid_code", "invalid code refused");
    t.party.on_open(1);
    auto ty = t.host.types();
    CHECK(ty.size() == 2 && ty[0] == "ping" && ty[1] == "create", "ping 1 and the create request at the open");
    t.party.advance(500);  CHECK(t.host.count("ping") == 2, "ping 2 at +500 ms");
    t.party.advance(1000); CHECK(t.host.count("ping") == 3, "ping 3 at +1000 ms");
    t.party.advance(4999); CHECK(t.host.count("ping") == 3, "nothing before +5 s");
    t.party.advance(5000); CHECK(t.host.count("ping") == 4, "ping 4 at +5 s");

    t.party.on_text(1, joined());   // the relay answers inside the 10 s the attempt is given
    CHECK(t.results == std::vector<std::string>{""} && t.party.connection() == ConnState::Connected, "joined completes the attempt");
    CHECK(!t.party.relay_now(), "no relay time before the first pong");
    t.party.advance(10000); CHECK(t.host.count("ping") == 5, "ping 5 at +10 s (pings continue on the member connection)");
    t.party.on_text(1, pong(5, 1000000 + 10000));   // a live relay answers pings, which also keeps the silence timer quiet
    t.party.advance(15000); CHECK(t.host.count("ping") == 6, "then every 5 s");
    CHECK(t.party.code() == "K7MQ2X" && t.party.peer_id() == "p2" && t.party.is_host(), "code, peer id, host role");
    auto st = t.host.last("status");
    CHECK(st && st->get("epoch").as_int() == 0 && st->get("player").as_string() == "idle" && st->get("match").is_null() && st->get("offsetMs").as_int() == 0, "status right after joined");
    t.party.on_text(1, pong(6, 1000000 + 15000));
    CHECK(t.party.relay_now() && *t.party.relay_now() == 1000000 + 15000, "relay time from the clock sample");
    CHECK(t.party.connection() == ConnState::Connected, "pongs kept the connection alive");
}

void test_attempt_failures() {
    {
        Rig t;
        t.party.join("wss://r/v1/ws", "K7MQ2X");
        t.party.on_open(1);
        CHECK(t.host.last("join") && t.host.last("join")->get("code").as_string() == "K7MQ2X", "join request carries the normalised code");
        t.party.on_text(1, R"({"type":"error","code":"room_not_found","message":"No such room","re":"join"})");
        CHECK(t.results == std::vector<std::string>{"room_not_found"} && t.party.connection() == ConnState::Idle && t.host.closed(1, 1000), "relay refusal fails the attempt and closes");
    }
    {
        Rig t;
        t.party.create("wss://r/v1/ws");
        t.party.on_open(1);
        t.party.on_text(1, R"({"type":"error","code":"rate_limited","message":"x","re":"ping"})");
        CHECK(t.results.empty(), "an error for another request is ignored while waiting");
        t.party.on_text(1, R"({"type":"joined","code":"K7MQ2X"})");
        CHECK(t.results == std::vector<std::string>{"invalid_message"} && t.host.count("leave") == 1 && t.host.closed(1, 1000), "malformed joined: leave, close, invalid_message");
    }
    {
        Rig t;
        t.party.create("wss://r/v1/ws");
        t.party.advance(10000);
        CHECK(t.results == std::vector<std::string>{"unreachable"} && t.party.connection() == ConnState::Idle, "no open within 10 s is unreachable");
    }
    {
        Rig t;
        t.party.create("wss://r/v1/ws");
        t.party.on_open(1);
        t.party.advance(10000);
        CHECK(t.results == std::vector<std::string>{"unreachable"}, "no answer within 10 s is unreachable");
    }
    {
        Rig t;
        t.party.create("wss://r/v1/ws");
        t.party.on_closed(1, 1006);
        CHECK(t.results == std::vector<std::string>{"unreachable"} && t.party.connection() == ConnState::Idle, "closing early fails the attempt");
        t.party.create("wss://r/v1/ws");
        t.party.leave();
        CHECK(t.results.back() == "cancelled" && t.party.connection() == ConnState::Idle, "leave while connecting cancels");
    }
}

void test_status_and_heartbeat() {
    Rig t;
    t.connect();
    const int base = t.host.count("status");
    t.party.advance(14999);
    CHECK(t.host.count("status") == base, "no heartbeat before 15 s");
    t.party.on_text(1, pong(99, 0));   // relay traffic keeps the silence timer from firing first
    t.party.advance(15000);
    CHECK(t.host.count("status") == base + 1, "heartbeat every 15 s");
    // a change is reported, and changes closer than 250 ms are spaced
    FakeAdapter ad;
    t.party.on_text(1, room_msg(2, 1, "paused", 0, 1000000, "", true, kMedia));   // new epoch with media
    CHECK(t.host.last("status") && t.host.last("status")->get("epoch").as_int() == 1 && t.host.last("status")->get("player").as_string() == "loading" &&
          t.host.last("status")->get("match").get("state").as_string() == "searching", "new epoch: loading while the local file is being matched");
    const int n0 = t.host.count("status");
    t.party.attach_player(&ad, "X");
    t.party.set_match("X", MatchState::Matched);
    CHECK(t.host.count("status") == n0 || t.host.count("status") == n0 + 1, "(spacing may hold the report)");
    t.party.advance(15000 + 400);
    CHECK(t.host.last("status")->get("match").get("state").as_string() == "matched" && t.host.last("status")->get("player").as_string() == "ready", "matched and ready reported");
}

void test_snapshots_and_events() {
    Rig t;
    t.connect(false, joined(1, 0, false));
    t.party.on_text(1, room_msg(1, 0, "idle", 0, 1000000));
    CHECK(t.count_events(PartyEvent::Type::Action) == 0, "rev not above the joined rev is dropped");
    t.party.on_text(1, room_msg(2, 0, "idle", 0, 1000000, R"({"kind":"control","by":"p1"})", false, "", "everyone", true));
    CHECK(t.party.room() && t.party.room()->rev == 2 && t.party.room()->everyone_controls, "newer snapshot accepted");
    CHECK(t.count_events(PartyEvent::Type::Action) == 1 && t.events.back().type != PartyEvent::Type::Error, "action event");
    bool third = false;
    for (auto& e : t.events) if (e.type == PartyEvent::Type::ParticipantJoined && e.peer_id == "p3") third = true;
    CHECK(third, "participant joined event from the snapshot difference");
    t.party.on_text(1, room_msg(2, 0, "idle", 0, 1000000, R"({"kind":"x","by":"p1"})"));
    CHECK(t.count_events(PartyEvent::Type::Action) == 1, "same rev again is dropped");
    t.party.on_text(1, room_msg(3, 0, "idle", 0, 1000000, R"({"kind":"lock","by":"p2"})"));
    CHECK(t.events.back().type == PartyEvent::Type::Action && t.events.back().by_me, "an action by this peer is marked as ours");
    CHECK(t.party.is_controller() == false, "control back to host: not a controller");

    // a new epoch without media ends the party and leaves
    t.party.on_text(1, room_msg(4, 1, "idle", 0, 1000000));
    CHECK(t.party.connection() == ConnState::Ended && t.party.end_reason() == EndReason::Lost && t.events.back().error.code == "invalid_message" &&
          t.host.count("leave") == 1 && t.host.closed(1, 1000), "a new epoch without media: leave and end as lost");
}

void test_following() {
    Rig t;
    t.connect(false, joined(1, 0, false));
    FakeAdapter ad;
    t.party.attach_player(&ad, "X");
    t.party.on_text(1, room_msg(2, 1, "playing", 5000, 1000000, "", false, kMedia));
    CHECK(!t.party.bound() && ad.log == std::vector<std::string>{"pause"}, "new epoch pauses the unmatched adapter once");
    ad.log.clear();
    t.party.set_match("X", MatchState::Matched);
    CHECK(t.party.bound() && ad.log == std::vector<std::string>({"seek:5250", "play"}), "bound: seek to the room position (with lead) and play");
    ad.log.clear();
    t.party.on_text(1, room_msg(3, 1, "paused", 8000, 1000200, R"({"kind":"pause","by":"p1"})", false));
    CHECK(ad.log == std::vector<std::string>({"pause"}), "room paused: pause at once, but no second seek inside the 2 s seek cooldown");
    t.party.advance(3000);   // past the cooldown
    CHECK(ad.log == std::vector<std::string>({"pause", "seek:8000"}), "after the cooldown the held position is corrected");
    // 500 ms ticks keep following
    ad.log.clear();
    ad.pos = 8000; ad.is_paused = true;
    t.party.advance(5000);
    CHECK(ad.log.empty(), "in sync and paused: nothing to do");
    // offset shifts the local position
    ad.log.clear();
    CHECK(t.party.set_offset(1000).empty(), "offset accepted");
    CHECK(ad.log == std::vector<std::string>({"seek:9000"}), "offset applied to the held position");
    CHECK(t.host.last("status")->get("offsetMs").as_int() == 1000, "offset reported in status");
    CHECK(t.party.set_offset(kMaxPositionMs + 1) == "invalid_message", "offset range checked");
    // detaching reports idle
    t.party.detach_player();
    t.party.advance(6000);
    CHECK(t.host.last("status")->get("player").as_string() == "idle", "no player: idle");
}

void test_commands() {
    {   // guest, host-controlled room
        Rig t;
        t.connect(false, joined(1, 0, false));
        CHECK(t.party.play() == "invalid_message", "no media yet");
        t.party.on_text(1, room_msg(2, 1, "paused", 0, 1000000, "", false, kMedia));
        CHECK(t.party.play() == "forbidden" && t.party.seek(1000) == "forbidden" && t.party.set_control(true) == "forbidden" && t.party.lock(true) == "forbidden" && t.party.end() == "forbidden", "guests cannot control a host-controlled room");
        t.party.on_text(1, room_msg(3, 1, "paused", 0, 1000000, R"({"kind":"control","by":"p1"})", false, "", "everyone"));
        CHECK(t.party.play().empty() && t.host.count("play") == 1, "in an everyone-controls room a guest can play");
        CHECK(t.party.seek(-1) == "invalid_message" && t.party.set_rate(3.0) == "invalid_message", "values are checked");
        CHECK(t.party.set_media(Media{}, "x") == "forbidden", "only the host sets media");
    }
    {   // host: commands with a bound player, hold
        Rig t;
        t.connect(true, joined(1, 0, true));
        FakeAdapter ad;
        t.party.attach_player(&ad, "X");
        Media m; m.kind = "movie"; m.title = "Heat"; m.year = 1995; m.duration_ms = 600000; m.ids = {{"imdb", "tt0113277"}};
        CHECK(t.party.set_media(m, "X").empty() && t.host.count("setMedia") == 1, "host sets media");
        CHECK(t.host.last("setMedia")->get("media").get("title").as_string() == "Heat", "descriptor sent");
        t.party.on_text(1, room_msg(2, 1, "paused", 0, 1000000, R"({"kind":"setMedia","by":"p2"})", true, kMedia));
        CHECK(t.party.bound() && t.party.media() && t.party.media()->title == "Heat", "own media: bound at once to the chosen file");
        ad.log.clear(); ad.pos = 12000;
        CHECK(t.party.pause().empty(), "pause");
        auto pj = t.host.last("pause");
        CHECK(pj && pj->get("positionMs").as_int() == 12000 && ad.log == std::vector<std::string>({"pause"}), "pause sends the local position and pauses the player");
        ad.log.clear();
        t.party.advance(500);
        CHECK(ad.log.empty(), "no following during the 2 s hold");
        t.party.on_text(1, room_msg(3, 1, "paused", 12000, 1000300, R"({"kind":"pause","by":"p2"})", true));
        CHECK(ad.log.empty(), "the room's answer ends the hold (already in sync)");
        CHECK(t.party.seek(30000).empty() && ad.log.back() == "seek:30000" && t.host.last("seek")->get("positionMs").as_int() == 30000, "seek moves the player and the room");
        t.party.on_text(1, R"({"type":"error","code":"forbidden","message":"x","re":"seek"})");
        CHECK(t.events.back().type == PartyEvent::Type::Error && t.events.back().error.re == "seek", "relay error surfaced and ends the hold");
        CHECK(t.party.lock(true).empty() && t.party.transfer_host("p1").empty() && t.party.kick("p1").empty() && t.party.transfer_host("nobody") == "invalid_message", "host commands");
        CHECK(t.party.end().empty() && t.host.count("end") == 1, "end the party");
    }
    {   // setMedia rejected: no longer pending
        Rig t;
        t.connect(true, joined(1, 0, true));
        FakeAdapter ad;
        t.party.attach_player(&ad, "X");
        Media m; m.kind = "movie"; m.title = "Heat"; m.duration_ms = 600000;
        t.party.set_media(m, "X");
        t.party.on_text(1, R"({"type":"error","code":"invalid_media","message":"x","re":"setMedia"})");
        t.party.on_text(1, room_msg(2, 1, "paused", 0, 1000000, "", true, kMedia));
        CHECK(!t.party.bound(), "after a refused setMedia a later epoch is matched normally, not taken as our own");
    }
}

void test_reconnect() {
    Rig t;
    t.connect(false, joined(1, 0, false));
    t.party.on_text(1, room_msg(2, 1, "paused", 4000, 1000000, "", false, kMedia));
    t.party.on_closed(1, 1006);
    CHECK(t.party.connection() == ConnState::Reconnecting && t.party.room(), "a drop starts reconnecting and keeps the room");
    t.party.advance(249);
    CHECK(t.host.opens.size() == 1, "first attempt waits ~ half of 500 ms (random 0)");
    t.party.advance(250);
    CHECK(t.host.opens.size() == 2, "attempt 1 opens the relay again");
    t.party.on_open(2);
    auto r = t.host.last("resume");
    CHECK(r && r->get("code").as_string() == "K7MQ2X" && r->get("peerId").as_string() == "p2" && r->get("token").as_string() == kToken, "resume carries the code, peer id and token");
    // early close of that attempt -> next attempt after 500 ms
    t.party.on_closed(2, 1006);
    t.party.advance(250 + 499);
    CHECK(t.host.opens.size() == 2, "attempt 2 is not early");
    t.party.advance(250 + 500);
    CHECK(t.host.opens.size() == 3, "attempt 2 after the backoff");
    t.party.on_open(3);
    t.party.on_text(3, joined(5, 1, false, kMedia, "paused"));
    CHECK(t.party.connection() == ConnState::Reconnecting, "joined alone is not enough: waiting for a first clock sample");
    t.party.on_text(3, pong(1, 1000000 + 250 + 500));
    CHECK(t.party.connection() == ConnState::Connected && t.host.closed(1, 1000) == false, "joined plus a clock sample completes the resume");
    CHECK(t.host.last("status") != std::nullopt, "status after the resume");
    CHECK(t.party.epoch() == 1 && t.party.media(), "same epoch: media kept");
    t.party.on_text(3, room_msg(6, 1, "playing", 4000, 1000900, R"({"kind":"play","by":"p1"})"));
    CHECK(t.party.room()->rev == 6, "revisions restart per connection (new connection accepts rev 6)");

    // silence for 15 s counts as a drop
    t.party.advance(250 + 500 + 15001);
    CHECK(t.party.connection() == ConnState::Reconnecting && t.host.closed(3, 1000), "15 s of silence is a drop");

    // resume refused: lost
    t.party.advance(250 + 500 + 15001 + 300);
    const int id = t.host.opens.back().id;
    t.party.on_open(id);
    t.party.on_text(id, R"({"type":"error","code":"resume_failed","message":"gone","re":"resume"})");
    CHECK(t.party.connection() == ConnState::Ended && t.party.end_reason() == EndReason::Lost && t.events.back().error.code == "resume_failed", "resume_failed ends as lost");
}

// Upstream traces exercise many asynchronous scenarios. Check C++-specific
// completion IDs, stale/duplicate delivery, and lifetime notification as well.
struct PendingAdapter : FakeAdapter {
    bool hold_next = false;
    uint64_t id = 0;
    std::optional<StepAction> running;
    int started = 0;
    std::optional<bool> start_command(uint64_t command_id, const StepAction& a) override {
        ++started;
        if (!hold_next) return IPlayerAdapter::start_command(command_id, a);
        hold_next = false; id = command_id; running = a;
        return std::nullopt;
    }
    void complete(Party& party) {
        auto a = *running; running.reset();
        IPlayerAdapter::start_command(id, a);
        party.player_command_finished(this, id, true);
    }
};

void test_async_adapter_ids() {
    Rig t;
    t.connect(true);
    PendingAdapter old, next;
    t.party.attach_player(&old, "file");
    t.party.on_text(1, room_msg(2, 1, "paused", 0, 1000000, "", true, kMedia));
    t.party.set_match("file", MatchState::Matched, 0);
    CHECK(t.party.bound() && t.party.player_state() == PlayerState::Ready, "initial async adapter bound");
    old.hold_next = true;
    CHECK(t.party.seek(1000).empty() && old.running && t.party.player_state() == PlayerState::Loading, "pending seek reports loading");
    const auto first_id = old.id;
    int started = old.started;
    CHECK(t.party.seek(2000).empty() && old.started == started, "second local seek is queued");
    t.party.player_command_finished(&old, first_id + 1, true);
    CHECK(old.started == started && t.party.player_state() == PlayerState::Loading, "wrong command id ignored");
    t.party.detach_player();
    bool settled = false;
    t.party.released_players_settled([&] { settled = true; });
    CHECK(!settled && t.party.player_state() == PlayerState::Idle, "detached adapter waits for pending command");
    t.party.attach_player(&next, "file");
    CHECK(t.party.bound() && !settled, "new adapter not blocked by released adapter");
    old.complete(t.party);
    CHECK(settled && old.started == started && old.pos == 1000, "release discards queued seek and waits for running seek");
    t.party.player_command_finished(&old, first_id, true);
    CHECK(old.started == started && t.party.bound(), "duplicate late completion is ignored");
    t.party.detach_player();
}

void test_public_directory_limits() {
    Rig t;
    const std::string list = R"({"relays":[{"id":"x","name":"Relay X","url":"wss://x.test/v1/ws","prefixes":"K"}]})";
    std::optional<bool> result;
    auto refresh = [&] { result.reset(); t.party.refresh_relays([&](bool ok) { result = ok; }); return t.host.gets.back(); };
    int id = refresh();
    t.party.on_relay_list(id, list);
    CHECK(result == true, "valid public list installed");
    id = refresh();
    t.party.on_relay_list(id, list + std::string(65536, ' '));
    CHECK(result == false, "oversized public list refused");
    id = refresh();
    t.party.on_relay_list(id, std::string("{\"relays\":\"") + char(0xff) + "\"}");
    CHECK(result == false, "non-UTF8 public list refused");
    id = refresh();
    t.party.advance(4999);
    CHECK(!result.has_value(), "GET remains pending before deadline");
    t.party.advance(5000);
    CHECK(result == false && t.host.cancelled_gets.back() == id, "GET timeout cancels driver request");
    t.party.on_relay_list(id, list);
    CHECK(result == false, "late GET completion ignored");
    CHECK(t.party.join("", "K7MQ2X").empty() && t.host.opens.back().url == "wss://x.test/v1/ws", "last good list preserved");
    t.party.leave();
    auto opens = t.host.opens.size();
    CHECK(t.party.join("", "A7MQ2X").empty(), "unrouted join refreshes directory");
    id = t.host.gets.back();
    t.party.leave();
    t.party.on_relay_list(id, R"({"relays":[{"id":"a","name":"A","url":"wss://a.test/v1/ws","prefixes":"A"}]})");
    CHECK(t.party.connection() == ConnState::Idle && t.host.opens.size() == opens, "cancelled join not revived by directory response");
}

void test_reconnect_window_and_endings() {
    {
        Rig t;
        t.connect(false, joined(1, 0, false));
        t.party.on_closed(1, 1006);
        t.party.advance(299999);
        CHECK(t.party.connection() == ConnState::Reconnecting, "still trying inside the 5 minute window");
        t.party.advance(300000);
        CHECK(t.party.connection() == ConnState::Ended && t.party.end_reason() == EndReason::Lost && t.events.back().error.code == "unreachable", "after 5 minutes: lost, unreachable");
    }
    {
        Rig t;
        t.connect(false, joined(1, 0, false));
        t.party.on_closed(1, 4000);
        CHECK(t.party.end_reason() == EndReason::Replaced, "close code 4000: this peer was replaced");
    }
    for (const auto& [reason, expect] : std::vector<std::pair<std::string, EndReason>>{{"ended", EndReason::Ended}, {"kicked", EndReason::Kicked}, {"expired", EndReason::Expired}}) {
        Rig t;
        t.connect(false, joined(1, 0, false));
        t.party.on_text(1, "{\"type\":\"closed\",\"reason\":\"" + reason + "\"}");
        CHECK(t.party.connection() == ConnState::Ended && t.party.end_reason() == expect && t.host.closed(1, 1000), "closed(" + reason + ")");
    }
    {
        Rig t;
        t.connect(false, joined(1, 0, false));
        t.party.leave();
        CHECK(t.host.count("leave") == 1 && t.host.closed(1, 1000) && t.party.end_reason() == EndReason::Left, "leave: message, close 1000, ended as left");
        CHECK(t.party.create("wss://relay.test/v1/ws").empty(), "a new session can start after the end");
    }
}

}  // namespace

void run_party_tests() {
    test_connect_and_clock();
    test_attempt_failures();
    test_status_and_heartbeat();
    test_snapshots_and_events();
    test_following();
    test_commands();
    test_reconnect();
    test_reconnect_window_and_endings();
    test_async_adapter_ids();
    test_public_directory_limits();
    std::printf("party tests done\n");
}
