#include <fstream>
#include <sstream>

#include "check.h"
#include "owp/protocol.h"

using util::Json;

namespace {

std::optional<Json> load_lenient(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return std::nullopt;
    std::stringstream ss; ss << f.rdbuf();
    util::JsonParseOptions o; o.allow_lone_surrogates = true; o.allow_non_finite = true;
    return util::parse_json(ss.str(), o);
}

void run_tables(const std::string& dir) {
    if (auto d = load_lenient(dir + "/names.json")) {
        int n = 0;
        for (const Json& c : d->get("cases").items()) {
            const std::string field = c.get("input").get("field").as_string(), value = c.get("input").get("value").as_string();
            const bool ok = field == "name" ? owp::valid_name(value) : owp::valid_client(value);
            CHECK(ok == c.get("expect").get("valid").as_bool(), "names: " + c.get("name").as_string());
            ++n;
        }
        std::printf("names: %d cases\n", n);
    } else CHECK(false, "cannot load names.json");

    if (auto d = load_lenient(dir + "/room-check.json")) {
        int n = 0;
        for (const Json& c : d->get("cases").items()) {
            const bool ok = owp::parse_room(c.get("input").get("room"), true).has_value();
            CHECK(ok == c.get("expect").get("valid").as_bool(), "room-check: " + c.get("name").as_string());
            ++n;
        }
        std::printf("room-check: %d cases\n", n);
    } else CHECK(false, "cannot load room-check.json");

    if (auto d = load_lenient(dir + "/media-check.json")) {
        int n = 0;
        for (const Json& c : d->get("cases").items()) {
            const bool send = c.get("input").get("on").as_string() == "send";
            const Json& media = c.get("input").get("media");
            const bool ok = send ? owp::check_media_for_send(media) : owp::parse_media(media).has_value();
            CHECK(ok == c.get("expect").get("valid").as_bool(), "media-check: " + c.get("name").as_string());
            ++n;
        }
        std::printf("media-check: %d cases\n", n);
    } else CHECK(false, "cannot load media-check.json");
}

const char* kJoined = R"({"type":"joined","code":"K7MQ2X","you":{"peerId":"p1","token":"AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"},
 "serverTime":918273000,"media":null,
 "room":{"rev":1,"code":"K7MQ2X","epoch":0,"phase":"idle","positionMs":0,"atMs":918273000,"rate":1.0,"control":"host","locked":false,"waitingOn":[],
  "participants":[{"peerId":"p1","name":"Cosmin","client":"Webzy/0.1","host":true,"connected":true,"player":"idle","match":null,"offsetMs":0}]}})";

void run_message_tests() {
    // builders: exact compact text
    CHECK(owp::msg_create("Cosmin", "Webzy/0.1") == R"({"type":"create","name":"Cosmin","client":"Webzy/0.1"})", "create message");
    CHECK(owp::msg_join("K7MQ2X", "A", "B/1") == R"({"type":"join","code":"K7MQ2X","name":"A","client":"B/1"})", "join message");
    CHECK(owp::msg_resume("K7MQ2X", "p1", "tok") == R"({"type":"resume","code":"K7MQ2X","peerId":"p1","token":"tok"})", "resume message");
    CHECK(owp::msg_ping(7) == R"({"type":"ping","id":7})", "ping");
    CHECK(owp::msg_play() == R"({"type":"play"})" && owp::msg_pause() == R"({"type":"pause"})" && owp::msg_pause(1500) == R"({"type":"pause","positionMs":1500})", "play/pause");
    CHECK(owp::msg_seek(42000) == R"({"type":"seek","positionMs":42000})" && owp::msg_rate(1.25) == R"({"type":"rate","rate":1.25})", "seek/rate");
    CHECK(owp::msg_status(3, owp::PlayerState::Ready, owp::Match{owp::MatchState::Matched, -120}, 0, 35) ==
          R"({"type":"status","epoch":3,"player":"ready","match":{"state":"matched","deltaMs":-120},"offsetMs":0,"rttMs":35})", "status with match and rtt");
    CHECK(owp::msg_status(0, owp::PlayerState::Idle, std::nullopt, 0, std::nullopt) == R"({"type":"status","epoch":0,"player":"idle","match":null,"offsetMs":0})", "status without media");
    CHECK(owp::msg_set_control(true) == R"({"type":"setControl","mode":"everyone"})" && owp::msg_lock(true) == R"({"type":"lock","locked":true})", "control/lock");
    CHECK(owp::msg_transfer_host("p2") == R"({"type":"transferHost","peerId":"p2"})" && owp::msg_kick("p3") == R"({"type":"kick","peerId":"p3"})", "host transfer/kick");
    CHECK(owp::msg_leave() == R"({"type":"leave"})" && owp::msg_end() == R"({"type":"end"})" && owp::msg_clear_media() == R"({"type":"clearMedia"})", "leave/end/clearMedia");

    // setMedia carries the compact descriptor and it is itself valid
    owp::Media m;
    m.kind = "movie"; m.title = "Heat"; m.year = 1995; m.duration_ms = 10200000;
    m.ids = {{"imdb", "tt0113277"}};
    m.file = owp::FileHints{4700000000LL, "8e245d9679d31e12", "Heat.mkv"};
    const std::string sm = owp::msg_set_media(m, 0);
    auto sj = util::parse_json(sm);
    CHECK(sj && sj->get("type").as_string() == "setMedia" && sj->get("positionMs").as_int() == 0 && owp::check_media_for_send(sj->get("media")), "setMedia descriptor is valid and sendable");
    CHECK(sm.find("ext") == std::string::npos && sm.find("series") == std::string::npos, "absent members omitted");

    // incoming
    auto j = owp::parse_relay_message(kJoined);
    CHECK(j.kind == owp::RelayMessage::Kind::Joined && j.joined.peer_id == "p1" && j.joined.room.code == "K7MQ2X" && !j.joined.media && j.joined.server_time == 918273000, "joined parsed");
    CHECK(j.joined.room.participants.size() == 1 && j.joined.room.host() && j.joined.room.host()->name == "Cosmin" && j.joined.room.find("p1"), "participants and host");
    std::string bad = kJoined;
    bad.replace(bad.find("AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"), 43, "short");
    CHECK(owp::parse_relay_message(bad).kind == owp::RelayMessage::Kind::Malformed, "joined with a bad token is malformed");

    auto r = owp::parse_relay_message(R"({"type":"room","rev":2,"code":"K7MQ2X","epoch":1,"phase":"paused","positionMs":5000,"atMs":918273500,"rate":1,"control":"everyone","locked":true,"waitingOn":[],
      "participants":[{"peerId":"p1","name":"A","client":"X/1","host":true,"connected":true,"player":"ready","match":{"state":"matched"},"offsetMs":0}],
      "action":{"kind":"pause","by":"p1"},"media":{"kind":"movie","title":"Heat","durationMs":100000}})");
    CHECK(r.kind == owp::RelayMessage::Kind::Room && r.room.room.rev == 2 && r.room.room.everyone_controls && r.room.room.locked, "room parsed");
    CHECK(r.room.room.action && r.room.room.action->kind == "pause" && r.room.room.action->by == "p1", "room action");
    CHECK(r.room.has_media && r.room.media && r.room.media->title == "Heat" && !r.room.media_malformed, "room media");
    auto rbad = owp::parse_relay_message(R"({"type":"room","rev":0})");
    CHECK(rbad.kind == owp::RelayMessage::Kind::Malformed, "malformed room");
    auto rmed = owp::parse_relay_message(R"({"type":"room","rev":2,"code":"K7MQ2X","epoch":1,"phase":"idle","positionMs":0,"atMs":0,"rate":1,"control":"host","locked":false,"waitingOn":[],
      "participants":[{"peerId":"p1","name":"A","client":"X/1","host":true,"connected":true,"player":"idle","match":null,"offsetMs":0}],"media":{"kind":"bogus"}})");
    CHECK(rmed.kind == owp::RelayMessage::Kind::Room && rmed.room.has_media && rmed.room.media_malformed, "invalid media is flagged (new epoch must then end the party)");

    auto p = owp::parse_relay_message(R"({"type":"pong","id":7,"serverTime":918273000})");
    CHECK(p.kind == owp::RelayMessage::Kind::Pong && p.pong.id.as_int() == 7 && p.pong.server_time == 918273000, "pong");
    CHECK(owp::parse_relay_message(R"({"type":"pong","id":7,"serverTime":-1})").kind == owp::RelayMessage::Kind::Ignored, "bad pong gives no sample");
    auto e = owp::parse_relay_message(R"({"type":"error","code":"room_not_found","message":"No such room","re":"join"})");
    CHECK(e.kind == owp::RelayMessage::Kind::Error && e.error.code == "room_not_found" && e.error.re == "join", "error");
    CHECK(owp::parse_relay_message(R"({"type":"error","code":"x","message":"m"})").kind == owp::RelayMessage::Kind::Ignored, "error without `re` is ignored");
    auto c = owp::parse_relay_message(R"({"type":"closed","reason":"ended"})");
    CHECK(c.kind == owp::RelayMessage::Kind::Closed && c.closed.reason == "ended", "closed");
    CHECK(owp::parse_relay_message(R"({"type":"closed","reason":""})").kind == owp::RelayMessage::Kind::Ignored, "closed needs a reason");
    CHECK(owp::parse_relay_message(R"({"type":"future"})").kind == owp::RelayMessage::Kind::Ignored, "unknown type ignored");
    CHECK(owp::parse_relay_message("not json").kind == owp::RelayMessage::Kind::Ignored, "garbage ignored");

    // JSON lenient mode itself
    CHECK(!util::parse_json("\"\\ud800\""), "strict: lone surrogate rejected");
    util::JsonParseOptions o; o.allow_lone_surrogates = true; o.allow_non_finite = true;
    CHECK(util::parse_json("\"a\\ud800b\"", o) && util::parse_json("1e400", o), "lenient: lone surrogate and 1e400 accepted");
    CHECK(!util::parse_json("1e400"), "strict: 1e400 rejected");
}

}  // namespace

void run_protocol_tests(const std::string& vectors_dir) {
    run_tables(vectors_dir);
    run_message_tests();
    std::printf("protocol tests done\n");
}
