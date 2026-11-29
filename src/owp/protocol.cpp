#include "owp/protocol.h"

#include <cmath>

#include "owp/room_code.h"

namespace owp {
using util::Json;

namespace {

bool id_char(char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-'; }

bool all_id_chars(std::string_view s) {
    for (char c : s) if (!id_char(c)) return false;
    return true;
}

bool valid_utf8(std::string_view s) {
    std::vector<uint32_t> cps;
    return decode_utf8(s, cps);
}

// Every string in this value, member names included, must be valid UTF-8 (no unpaired surrogates).
bool strings_valid(const Json& j) {
    if (j.is_string()) return valid_utf8(j.as_string());
    if (j.is_array()) { for (const Json& e : j.items()) if (!strings_valid(e)) return false; }
    if (j.is_object()) {
        for (size_t i = 0; i < j.size(); ++i) if (!valid_utf8(j.keys()[i]) || !strings_valid(j[i])) return false;
    }
    return true;
}

bool is_ext_name(const std::string& n) {
    // ^[a-z0-9-]+(\.[a-z0-9-]+)+$
    size_t parts = 0, len = 0;
    for (char c : n) {
        if (c == '.') { if (len == 0) return false; ++parts; len = 0; }
        else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-') ++len;
        else return false;
    }
    return len > 0 && parts >= 1;
}

bool int_in(const Json& j, int64_t lo, int64_t hi, int64_t* out = nullptr) {
    int64_t v;
    if (!json_int(j, &v) || v < lo || v > hi) return false;
    if (out) *out = v;
    return true;
}

bool read_ids(const Json& j, IdMap* out) {
    if (!j.is_object()) return false;
    for (size_t i = 0; i < j.size(); ++i) {
        if (!valid_utf8(j.keys()[i]) || !j[i].is_string() || j[i].as_string().empty() || !valid_utf8(j[i].as_string())) return false;
        if (out) out->emplace_back(j.keys()[i], j[i].as_string());
    }
    return true;
}

bool phase_of(const std::string& s, Phase* p) {
    auto ph = phase_from_string(s);
    if (!ph) return false;
    *p = *ph;
    return true;
}

}  // namespace

// ---------------------------------------------------------------- validators
bool is_forbidden_codepoint(uint32_t cp) {
    return cp <= 0x1F || (cp >= 0x7F && cp <= 0x9F) || cp == 0x061C || cp == 0x200E || cp == 0x200F ||
           (cp >= 0x202A && cp <= 0x202E) || (cp >= 0x2066 && cp <= 0x2069);
}

bool valid_text(std::string_view s, size_t min_cp, size_t max_cp) {
    std::vector<uint32_t> cps;
    if (!decode_utf8(s, cps)) return false;  // also rejects unpaired surrogates
    if (cps.size() < min_cp || cps.size() > max_cp) return false;
    for (uint32_t cp : cps) if (is_forbidden_codepoint(cp)) return false;
    return true;
}

bool valid_name(std::string_view s) { return valid_text(s, 1, 32); }

bool valid_client(std::string_view s) {
    if (!valid_text(s, 1, 64)) return false;
    const size_t slash = s.find('/');
    return slash != std::string_view::npos && slash > 0 && slash + 1 < s.size();
}

bool valid_peer_id(std::string_view s) { return s.size() >= 1 && s.size() <= 16 && all_id_chars(s); }
bool valid_token(std::string_view s) { return s.size() == 43 && all_id_chars(s); }

bool valid_room_code(std::string_view s) {
    if (s.size() != 6) return false;
    for (char c : s) if (kCodeAlphabet.find(c) == std::string_view::npos) return false;
    return true;
}

bool json_int(const Json& j, int64_t* out) {
    if (!j.is_number()) return false;
    if (j.is_integer()) {
        const int64_t v = j.as_int();
        if (v > kMaxInt || v < -kMaxInt) return false;
        if (out) *out = v;
        return true;
    }
    const double d = j.as_double();
    if (!std::isfinite(d) || std::floor(d) != d || std::fabs(d) > static_cast<double>(kMaxInt)) return false;
    if (out) *out = static_cast<int64_t>(d);
    return true;
}

// ---------------------------------------------------------------- snapshot
const Participant* Room::find(std::string_view id) const {
    for (const auto& p : participants) if (p.peer_id == id) return &p;
    return nullptr;
}
const Participant* Room::host() const {
    for (const auto& p : participants) if (p.host) return &p;
    return nullptr;
}

namespace {
bool parse_participant(const Json& j, Participant* out) {
    if (!j.is_object()) return false;
    Participant p;
    if (!j.get("peerId").is_string() || !valid_peer_id(j.get("peerId").as_string())) return false;
    p.peer_id = j.get("peerId").as_string();
    if (!j.get("name").is_string() || !valid_name(j.get("name").as_string())) return false;
    p.name = j.get("name").as_string();
    if (!j.get("client").is_string() || !valid_client(j.get("client").as_string())) return false;
    p.client = j.get("client").as_string();
    if (!j.get("host").is_bool() || !j.get("connected").is_bool()) return false;
    p.host = j.get("host").as_bool();
    p.connected = j.get("connected").as_bool();
    const std::string pl = j.get("player").is_string() ? j.get("player").as_string() : "";
    if (pl == "idle") p.player = PlayerState::Idle;
    else if (pl == "loading") p.player = PlayerState::Loading;
    else if (pl == "ready") p.player = PlayerState::Ready;
    else if (pl == "buffering") p.player = PlayerState::Buffering;
    else return false;
    const Json* m = j.find("match");
    if (!m) return false;  // present, either null or an object
    if (!m->is_null()) {
        if (!m->is_object() || !m->get("state").is_string()) return false;
        const std::string st = m->get("state").as_string();
        Match mt;
        if (st == "searching") mt.state = MatchState::Searching;
        else if (st == "matched") mt.state = MatchState::Matched;
        else if (st == "mismatched") mt.state = MatchState::Mismatched;
        else if (st == "unavailable") mt.state = MatchState::Unavailable;
        else return false;
        if (const Json* d = m->find("deltaMs")) {
            int64_t v;
            if (!json_int(*d, &v)) return false;
            mt.delta_ms = v;
        }
        p.match = mt;
    }
    if (!int_in(j.get("offsetMs"), -kMaxPositionMs, kMaxPositionMs, &p.offset_ms)) return false;
    *out = std::move(p);
    return true;
}
}  // namespace

std::optional<Room> parse_room(const Json& j, bool allow_action) {
    if (!j.is_object()) return std::nullopt;
    for (const char* k : {"rev", "code", "epoch", "phase", "positionMs", "atMs", "rate", "control", "locked", "waitingOn", "participants"})
        if (!j.find(k)) return std::nullopt;
    Room r;
    if (!int_in(j.get("rev"), 1, kMaxInt, &r.rev)) return std::nullopt;
    if (!j.get("code").is_string() || !valid_room_code(j.get("code").as_string())) return std::nullopt;
    r.code = j.get("code").as_string();
    if (!int_in(j.get("epoch"), 0, kMaxInt, &r.epoch) || !int_in(j.get("atMs"), 0, kMaxInt, &r.at_ms)) return std::nullopt;
    if (!j.get("phase").is_string() || !phase_of(j.get("phase").as_string(), &r.phase)) return std::nullopt;
    if (!int_in(j.get("positionMs"), 0, kMaxPositionMs, &r.position_ms)) return std::nullopt;
    if (r.phase == Phase::Idle && r.position_ms != 0) return std::nullopt;
    if (!j.get("rate").is_number() || !std::isfinite(j.get("rate").as_double()) || j.get("rate").as_double() < 0.5 || j.get("rate").as_double() > 2.0) return std::nullopt;
    r.rate = j.get("rate").as_double();
    if (!j.get("control").is_string() || (j.get("control").as_string() != "host" && j.get("control").as_string() != "everyone")) return std::nullopt;
    r.everyone_controls = j.get("control").as_string() == "everyone";
    if (!j.get("locked").is_bool()) return std::nullopt;
    r.locked = j.get("locked").as_bool();
    if (!j.get("waitingOn").is_array()) return std::nullopt;
    for (const Json& w : j.get("waitingOn").items()) {
        if (!w.is_string() || !valid_peer_id(w.as_string())) return std::nullopt;
        for (const auto& e : r.waiting_on) if (e == w.as_string()) return std::nullopt;  // distinct
        r.waiting_on.push_back(w.as_string());
    }
    if (!r.waiting_on.empty() && r.phase != Phase::Waiting) return std::nullopt;
    if (!j.get("participants").is_array() || j.get("participants").size() == 0) return std::nullopt;
    int hosts = 0;
    for (const Json& pj : j.get("participants").items()) {
        Participant p;
        if (!parse_participant(pj, &p)) return std::nullopt;
        hosts += p.host;
        r.participants.push_back(std::move(p));
    }
    if (hosts != 1) return std::nullopt;
    if (const Json* a = j.find("action"); a && allow_action) {
        if (!a->is_object() || !a->get("kind").is_string() || a->get("kind").as_string().empty()) return std::nullopt;
        const Json* by = a->find("by");
        if (!by) return std::nullopt;
        RoomAction ra{a->get("kind").as_string(), std::nullopt};
        if (!by->is_null()) {
            if (!by->is_string() || !valid_peer_id(by->as_string())) return std::nullopt;
            ra.by = by->as_string();
        }
        r.action = std::move(ra);
    }
    return r;
}

// ---------------------------------------------------------------- media descriptor
std::optional<Media> parse_media(const Json& j) {
    if (!j.is_object()) return std::nullopt;
    Media m;
    if (!j.get("kind").is_string()) return std::nullopt;
    m.kind = j.get("kind").as_string();
    if (m.kind != "movie" && m.kind != "episode" && m.kind != "video") return std::nullopt;
    if (!j.get("title").is_string() || !valid_text(j.get("title").as_string(), 1, static_cast<size_t>(-1))) return std::nullopt;
    m.title = j.get("title").as_string();
    if (const Json* y = j.find("year")) { int64_t v; if (!json_int(*y, &v)) return std::nullopt; m.year = v; }
    if (const Json* s = j.find("season")) { int64_t v; if (!int_in(*s, 0, kMaxInt, &v)) return std::nullopt; m.season = v; }
    if (const Json* e = j.find("episode")) { int64_t v; if (!int_in(*e, 0, kMaxInt, &v)) return std::nullopt; m.episode = v; }
    if (!int_in(j.get("durationMs"), 1, kMaxPositionMs, &m.duration_ms)) return std::nullopt;
    if (const Json* ids = j.find("ids")) { if (!read_ids(*ids, &m.ids)) return std::nullopt; }
    if (const Json* sj = j.find("series")) {
        if (!sj->is_object()) return std::nullopt;
        Series s;
        if (!sj->get("title").is_string() || !valid_text(sj->get("title").as_string(), 1, static_cast<size_t>(-1))) return std::nullopt;
        s.title = sj->get("title").as_string();
        if (const Json* y = sj->find("year")) { int64_t v; if (!json_int(*y, &v)) return std::nullopt; s.year = v; }
        if (const Json* ids = sj->find("ids")) { if (!read_ids(*ids, &s.ids)) return std::nullopt; }
        m.series = std::move(s);
    }
    if (m.kind == "episode" && !m.series) return std::nullopt;
    if (const Json* fj = j.find("file")) {
        if (!fj->is_object()) return std::nullopt;
        FileHints f;
        if (const Json* sz = fj->find("sizeBytes")) { int64_t v; if (!int_in(*sz, 0, kMaxInt, &v)) return std::nullopt; f.size_bytes = v; }
        if (const Json* h = fj->find("oshash")) {
            if (!h->is_string() || h->as_string().size() != 16) return std::nullopt;
            for (char c : h->as_string()) if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return std::nullopt;
            f.oshash = h->as_string();
        }
        if (const Json* n = fj->find("name")) {
            if (!n->is_string() || !valid_text(n->as_string(), 1, static_cast<size_t>(-1))) return std::nullopt;
            const std::string& nm = n->as_string();
            if (nm.find('/') != std::string::npos || nm.find('\\') != std::string::npos || nm == "." || nm == "..") return std::nullopt;
            f.name = nm;
        }
        m.file = std::move(f);
    }
    if (const Json* e = j.find("ext")) {
        if (!e->is_object()) return std::nullopt;
        for (size_t i = 0; i < e->size(); ++i) if (!is_ext_name(e->keys()[i])) return std::nullopt;
        if (!strings_valid(*e)) return std::nullopt;
        m.ext = *e;
    }
    return m;
}

Json media_to_json(const Media& m) {
    auto ids_json = [](const IdMap& ids) { Json o = Json::object(); for (const auto& [k, v] : ids) o.set(k, Json::string(v)); return o; };
    Json o = Json::object();
    o.set("kind", Json::string(m.kind));
    o.set("title", Json::string(m.title));
    if (m.year) o.set("year", Json::integer(*m.year));
    if (!m.ids.empty()) o.set("ids", ids_json(m.ids));
    if (m.series) {
        Json s = Json::object();
        s.set("title", Json::string(m.series->title));
        if (m.series->year) s.set("year", Json::integer(*m.series->year));
        if (!m.series->ids.empty()) s.set("ids", ids_json(m.series->ids));
        o.set("series", std::move(s));
    }
    if (m.season) o.set("season", Json::integer(*m.season));
    if (m.episode) o.set("episode", Json::integer(*m.episode));
    o.set("durationMs", Json::integer(m.duration_ms));
    if (m.file) {
        Json f = Json::object();
        if (m.file->size_bytes) f.set("sizeBytes", Json::integer(*m.file->size_bytes));
        if (!m.file->oshash.empty()) f.set("oshash", Json::string(m.file->oshash));
        if (!m.file->name.empty()) f.set("name", Json::string(m.file->name));
        o.set("file", std::move(f));
    }
    if (m.ext) o.set("ext", *m.ext);
    return o;
}

bool check_media_for_send(const Json& j) {
    auto m = parse_media(j);
    if (!m) return false;
    const Json compact = media_to_json(*m);
    if (compact.dump().size() > kMaxMediaBytes) return false;
    if (m->ext && m->ext->dump().size() > kMaxExtBytes) return false;
    return true;
}

// ---------------------------------------------------------------- outgoing messages
namespace {
Json typed(const char* type) { Json o = Json::object(); o.set("type", Json::string(type)); return o; }
const char* player_str(PlayerState p) {
    switch (p) { case PlayerState::Idle: return "idle"; case PlayerState::Loading: return "loading"; case PlayerState::Ready: return "ready"; default: return "buffering"; }
}
const char* match_str(MatchState s) {
    switch (s) { case MatchState::Searching: return "searching"; case MatchState::Matched: return "matched"; case MatchState::Mismatched: return "mismatched"; default: return "unavailable"; }
}
}  // namespace

std::string msg_create(const std::string& name, const std::string& client) {
    Json o = typed("create"); o.set("name", Json::string(name)); o.set("client", Json::string(client)); return o.dump();
}
std::string msg_join(const std::string& code, const std::string& name, const std::string& client, bool create) {
    Json o = typed("join"); o.set("code", Json::string(code)); o.set("name", Json::string(name)); o.set("client", Json::string(client));
    if (create) o.set("create", Json::boolean(true));
    return o.dump();
}
std::string msg_resume(const std::string& code, const std::string& peer_id, const std::string& token) {
    Json o = typed("resume"); o.set("code", Json::string(code)); o.set("peerId", Json::string(peer_id)); o.set("token", Json::string(token)); return o.dump();
}
std::string msg_ping(int64_t id) { Json o = typed("ping"); o.set("id", Json::integer(id)); return o.dump(); }
std::string msg_status(int64_t epoch, PlayerState player, const std::optional<Match>& match, int64_t offset_ms, std::optional<int64_t> rtt_ms) {
    Json o = typed("status");
    o.set("epoch", Json::integer(epoch));
    o.set("player", Json::string(player_str(player)));
    if (match) {
        Json m = Json::object();
        m.set("state", Json::string(match_str(match->state)));
        if (match->delta_ms) m.set("deltaMs", Json::integer(*match->delta_ms));
        o.set("match", std::move(m));
    } else o.set("match", Json::null());
    o.set("offsetMs", Json::integer(offset_ms));
    if (rtt_ms) o.set("rttMs", Json::integer(*rtt_ms));
    return o.dump();
}
std::string msg_play() { return typed("play").dump(); }
std::string msg_pause(std::optional<int64_t> pos) { Json o = typed("pause"); if (pos) o.set("positionMs", Json::integer(*pos)); return o.dump(); }
std::string msg_seek(int64_t pos) { Json o = typed("seek"); o.set("positionMs", Json::integer(pos)); return o.dump(); }
std::string msg_rate(double rate) { Json o = typed("rate"); o.set("rate", Json::number(rate)); return o.dump(); }
std::string msg_set_media(const Media& m, std::optional<int64_t> pos) {
    Json o = typed("setMedia"); o.set("media", media_to_json(m)); if (pos) o.set("positionMs", Json::integer(*pos)); return o.dump();
}
std::string msg_clear_media() { return typed("clearMedia").dump(); }
std::string msg_set_control(bool everyone) { Json o = typed("setControl"); o.set("mode", Json::string(everyone ? "everyone" : "host")); return o.dump(); }
std::string msg_transfer_host(const std::string& id) { Json o = typed("transferHost"); o.set("peerId", Json::string(id)); return o.dump(); }
std::string msg_kick(const std::string& id) { Json o = typed("kick"); o.set("peerId", Json::string(id)); return o.dump(); }
std::string msg_lock(bool locked) { Json o = typed("lock"); o.set("locked", Json::boolean(locked)); return o.dump(); }
std::string msg_leave() { return typed("leave").dump(); }
std::string msg_end() { return typed("end").dump(); }

// ---------------------------------------------------------------- incoming messages
RelayMessage parse_relay_message(std::string_view text) {
    RelayMessage out;
    util::JsonParseOptions opts;
    opts.allow_lone_surrogates = true;  // so the validators, not the parser, decide
    opts.allow_non_finite = true;
    auto j = util::parse_json(text, opts);
    if (!j || !j->is_object() || !j->get("type").is_string()) return out;  // Ignored
    const std::string type = j->get("type").as_string();
    out.type = type;

    if (type == "joined") {
        out.kind = RelayMessage::Kind::Malformed;
        Joined jd;
        if (!j->get("code").is_string() || !valid_room_code(j->get("code").as_string())) return out;
        jd.code = j->get("code").as_string();
        const Json& you = j->get("you");
        if (!you.is_object() || !you.get("peerId").is_string() || !valid_peer_id(you.get("peerId").as_string())) return out;
        if (!you.get("token").is_string() || !valid_token(you.get("token").as_string())) return out;
        jd.peer_id = you.get("peerId").as_string();
        jd.token = you.get("token").as_string();
        if (!int_in(j->get("serverTime"), 0, kMaxInt, &jd.server_time)) return out;
        auto room = parse_room(j->get("room"), false);
        if (!room) return out;
        jd.room = std::move(*room);
        const Json* media = j->find("media");
        if (!media) return out;
        if (!media->is_null()) {
            auto m = parse_media(*media);
            if (!m) return out;
            jd.media = std::move(*m);
        }
        out.joined = std::move(jd);
        out.kind = RelayMessage::Kind::Joined;
    } else if (type == "room") {
        out.kind = RelayMessage::Kind::Malformed;
        auto room = parse_room(*j, true);
        if (!room) return out;
        out.room.room = std::move(*room);
        if (const Json* media = j->find("media")) {
            out.room.has_media = true;
            if (!media->is_null()) {
                auto m = parse_media(*media);
                if (m) out.room.media = std::move(*m); else out.room.media_malformed = true;
            }
        }
        out.kind = RelayMessage::Kind::Room;
    } else if (type == "pong") {
        int64_t st;
        if (!j->find("id") || !json_int(j->get("serverTime"), &st) || st < 0) return out;  // bad pong: no clock sample
        out.pong = {j->get("id"), st};
        out.kind = RelayMessage::Kind::Pong;
    } else if (type == "error") {
        if (!j->get("code").is_string() || j->get("code").as_string().empty() || !j->get("message").is_string()) return out;
        const Json* re = j->find("re");
        if (!re || (!re->is_null() && !re->is_string())) return out;
        out.error = {j->get("code").as_string(), j->get("message").as_string(), re->is_null() ? std::nullopt : std::optional<std::string>(re->as_string())};
        out.kind = RelayMessage::Kind::Error;
    } else if (type == "closed") {
        if (!j->get("reason").is_string() || j->get("reason").as_string().empty()) return out;
        out.closed = {j->get("reason").as_string()};
        out.kind = RelayMessage::Kind::Closed;
    }
    return out;
}

}  // namespace owp
