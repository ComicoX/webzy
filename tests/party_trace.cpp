// Replay the actual C++ Party against the immutable upstream party.json vectors.
// Reference: Open Watch Party SDK.md §17 and conformance/vectors/README.md.
// Only normalization permitted by the trace format is applied to output.
#include "owp/party.h"
#include "owp/relay_list.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
using namespace owp;
using J = util::Json;
namespace {
J S(std::string s) { return J::string(std::move(s)); }
J N(int64_t n) { return J::integer(n); }
J B(bool v) { return J::boolean(v); }
J O(std::initializer_list<std::pair<std::string, J>> v) {
    J j = J::object();
    for (const auto& [k, x] : v) j.set(k, x);
    return j;
}
J number(std::optional<int64_t> n) { return n ? N(*n) : J(); }
std::optional<int64_t> integer(const J& j) { int64_t n; return json_int(j, &n) ? std::optional<int64_t>(n) : std::nullopt; }
bool equal(const J& a, const J& b) {
    if (a.type() != b.type()) return false;
    if (a.is_number()) return a.as_double() == b.as_double();
    if (a.is_object()) {
        if (a.size() != b.size()) return false;
        for (const auto& k : a.keys()) if (!b.find(k) || !equal(a.get(k), b.get(k))) return false;
        return true;
    }
    if (a.is_array()) {
        if (a.size() != b.size()) return false;
        for (size_t i = 0; i < a.size(); ++i) if (!equal(a[i], b[i])) return false;
        return true;
    }
    return a.dump() == b.dump();
}
Candidate candidate(const J& x) {
    return {x.get("id").as_string(), x.find("ref") ? x.get("ref").as_string() : x.get("id").as_string(),
        integer(x.get("durationMs")), integer(x.get("sizeBytes")), x.get("oshash").as_string(), x.get("name").as_string(), x.get("probe").as_bool()};
}
J choice(const std::optional<Candidate>& c) { return c ? O({{"id", S(c->id)}, {"ref", S(c->ref)}}) : J(); }
void sort_channels(J& j) {
    // Order matters within each URL; completion order between calls does not.
    for (std::string key : {"net", "done"}) if (j.find(key)) {
        auto v = j.get(key).items();
        auto index = [&](const J& x) {
            return key == "done" ? x.get("id").as_string() : x.find("open") ? x.get("open").as_string()
                : x.find("close") ? x.get("close").as_string() : x.get("get").as_string();
        };
        std::stable_sort(v.begin(), v.end(), [&](const J& a, const J& b) { return index(a) < index(b); });
        J arr = J::array(); for (const auto& x : v) arr.push(x); j.set(key, arr);
    }
}
struct Blocked : std::runtime_error { using runtime_error::runtime_error; };

class Run : public IPartyHost, public IPartyResolver {
    struct Socket { std::string url; int state = 0; };
    struct Task { int64_t due; std::function<void()> run; };
    struct Request { std::string kind, name; };
    struct Player : IPlayerAdapter {
        Run& run;
        std::string id;
        int64_t pos = 0, since = 0, accuracy = 0;
        double rate = 1;
        bool paused_ = true, buffer = false, first = true, can = false, play_throws = false;
        std::optional<int64_t> duration;
        bool hold_next = false;
        std::optional<StepAction> held;
        uint64_t held_id = 0;
        Player(Run& r, std::string name) : run(r), id(std::move(name)), since(r.party.now()) {}
        int64_t position_ms() const override {
            return pos + (paused_ || buffer ? 0 : static_cast<int64_t>(std::floor((run.party.now() - since) * rate)));
        }
        bool paused() const override { return paused_; }
        bool buffering() const override { return buffer; }
        bool first_frame_shown() const override { return first; }
        bool can_set_rate() const override { return can; }
        int64_t seek_accuracy_ms() const override { return accuracy; }
        std::optional<int64_t> duration_ms() const override { return duration; }
        void snapshot() { pos = position_ms(); since = run.party.now(); }
        void set(const J& fields) {
            snapshot();
            for (const auto& k : fields.keys()) {
                const auto& v = fields.get(k);
                if (k == "positionMs") pos = v.as_int();
                else if (k == "paused") paused_ = v.as_bool();
                else if (k == "buffering") buffer = v.as_bool();
                else if (k == "firstFrameShown") first = v.as_bool();
                else if (k == "canSetRate") can = v.as_bool();
                else if (k == "seekAccuracyMs") accuracy = v.as_int();
                else if (k == "durationMs") duration = integer(v);
                else if (k == "playThrows") play_throws = v.as_bool();
                else if (k != "player") throw Blocked("unknown player field: " + k);
            }
        }
        void command(std::string name, J extra = {}) {
            J j = O({{"player", S(id)}, {"do", S(name)}});
            for (const auto& k : extra.keys()) j.set(k, extra.get(k));
            run.emit("command", j);
        }
        void apply(const StepAction& a) {
            snapshot();
            switch (a.kind) {
                case StepAction::Kind::Play: paused_ = false; break;
                case StepAction::Kind::Pause: paused_ = true; break;
                case StepAction::Kind::Seek: pos = a.position_ms; break;
                case StepAction::Kind::SetRate: rate = a.rate; break;
            }
        }
        void play() override { apply(StepAction::play()); }
        void pause() override { apply(StepAction::pause()); }
        void seek(int64_t n) override { apply(StepAction::seek(n)); }
        void set_rate(double n) override { apply(StepAction::set_rate(n)); }
        std::optional<bool> start_command(uint64_t id, const StepAction& a) override {
            switch (a.kind) {
                case StepAction::Kind::Play: command("play"); break;
                case StepAction::Kind::Pause: command("pause"); break;
                case StepAction::Kind::Seek: command("seek", O({{"positionMs", N(a.position_ms)}})); break;
                case StepAction::Kind::SetRate: command("setRate", O({{"rate", J::number(std::round(a.rate * 1e6) / 1e6)}})); break;
            }
            if (hold_next) { hold_next = false; held = a; held_id = id; return std::nullopt; }
            if (a.kind == StepAction::Kind::Play && play_throws) return false;
            apply(a);
            return true;
        }
        void finish(bool success) {
            if (!held) throw std::runtime_error("no held player command");
            auto a = *held; held.reset(); auto id = held_id;
            if (success) apply(a);
            run.party.player_command_finished(this, id, success);
        }
    };
    J setup;
    std::string base, pending, kind;
    std::map<int, Socket> sockets;
    std::map<std::string, std::string> next_open;
    std::map<std::string, J> rtts;
    J rtt, next_get;
    bool has_next_get = false;
    std::vector<Task> tasks;
    std::map<int, Request> requests;
    std::map<std::string, std::unique_ptr<Player>> players;
    std::map<std::string, J> out;
    int next = 1;
    size_t draws = 0;
    Player* attached = nullptr;
public:
    Party party;
    explicit Run(J s) : setup(std::move(s)), rtt(setup.get("rttMs")),
        party(*this, {setup.get("name").as_string(), setup.get("client").as_string()}, setup.get("resolver").as_bool() ? this : nullptr) {
        if (!setup.get("base").is_null()) {
            auto url = relay_url_from_base(setup.get("base").as_string());
            if (!url) throw std::runtime_error("invalid fixed relay base");
            base = *url;
        }
        party.advance(setup.get("startMs").as_int());
        party.on_attempt_result = [this](const std::string& error) {
            const auto& detail = party.attempt_error();
            done(pending, error, error.empty() && kind == "create" ? S(party.code()) : J(), detail.re, detail.message);
            pending.clear();
        };
        party.on_event = [this](const PartyEvent& e) {
            using T = PartyEvent::Type;
            J j;
            if (e.type == T::Action) {
                J by = e.by_peer_id ? S(*e.by_peer_id) : J();
                j = O({{"type", S("action")}, {"kind", S(e.kind)}, {"byPeerId", by},
                    {"by", e.by_peer_id && party.room() && party.room()->find(*e.by_peer_id) ? by : J()}, {"byMe", B(e.by_me)}, {"room", N(e.rev)}});
            } else if (e.type == T::ParticipantJoined || e.type == T::ParticipantLeft) {
                j = O({{"type", S(e.type == T::ParticipantJoined ? "participantJoined" : "participantLeft")}, {"peerId", S(e.peer_id)}});
            } else if (e.type == T::Error) j = O({{"type", S("error")}, {"code", S(e.error.code)}, {"re", e.error.re.empty() ? J() : S(e.error.re)}});
            else if (e.type == T::ResolveFailed) j = O({{"type", S("resolveFailed")}, {"timeout", B(e.timeout)}});
            else if (e.type == T::PlayBlocked) j = O({{"type", S("playBlocked")}});
            else j = O({{"type", S("ended")}, {"reason", S(reason())}, {"error", e.error.code.empty() ? J() : S(e.error.code)}});
            emit("event", j);
        };
    }
    void emit(const std::string& k, J j) {
        if (!out.count(k)) out[k] = J::array();
        out[k].push(std::move(j));
    }
    void schedule(int64_t d, std::function<void()> fn) { tasks.push_back({party.now() + d, std::move(fn)}); }
    std::string reason() const {
        return std::vector<std::string>{"", "left", "ended", "kicked", "expired", "replaced", "lost"}.at(static_cast<int>(party.end_reason()));
    }
    void done(const std::string& id, const std::string& error, J value = {}, std::string re = {}, std::string message = {}) {
        if (id.empty()) { if (!error.empty()) throw std::runtime_error("call without id: " + error); return; }
        J j = O({{"id", S(id)}});
        if (!error.empty()) { j.set("error", S(error)); j.set("re", re.empty() ? J() : S(re)); j.set("message", S(message)); }
        else if (!value.is_null()) j.set("value", value);
        emit("done", j);
    }
    int open(const std::string& url) override {
        int id = next++;
        sockets[id] = {url, 0};
        emit("net", O({{"open", S(url)}}));
        const auto key = next_open.count(url) ? url : "";
        auto how = next_open[key]; next_open.erase(key);
        if (how != "hang") schedule(0, [this, id, how] {
            if (sockets[id].state != 0) return;
            if (how == "fail") { sockets[id].state = 3; party.on_closed(id, 1006); }
            else { sockets[id].state = 1; party.on_open(id); }
        });
        return id;
    }
    void send(int id, const std::string& text) override {
        auto j = util::parse_json(text).value(); const auto url = sockets.at(id).url;
        if (sockets.at(id).state != 1) throw std::runtime_error("send on a closed socket");
        if (j.get("type").as_string() == "ping") {
            auto r = rtts.count(url) ? rtts[url] : rtt;
            if (!r.is_null()) {
                const auto d = r.as_int();
                auto pong = O({{"type", S("pong")}, {"id", j.get("id")}, {"serverTime", N(party.now() + d / 2 + setup.get("relayOffsetMs").as_int())}}).dump();
                schedule(d, [this, id, pong] { if (sockets[id].state == 1) party.on_text(id, pong); });
            }
        } else emit("send", O({{"on", S(url)}, {"msg", j}}));
    }
    void close(int id, int code) override {
        auto& s = sockets.at(id);
        if (s.state == 1) emit("net", O({{"close", S(s.url)}, {"code", N(code)}}));
        s.state = 3;
        schedule(0, [this, id, code] { party.on_closed(id, code); });
    }
    void get_relay_list(int id) override {
        emit("net", O({{"get", S(std::string(Party::kPublicRelaySource))}}));
        auto reply = has_next_get ? next_get : setup.get("list"); has_next_get = false;
        if (reply.as_string() == "hang") return;
        schedule(0, [this, id, reply] {
            party.on_relay_list(id, reply.is_object() ? std::optional<std::string>(reply.dump()) : std::nullopt);
        });
    }
    double random() override {
        if (draws >= setup.get("random").size()) throw std::runtime_error("unexpected random draw");
        return setup.get("random")[draws++].as_double();
    }
    void resolve(int id, const Media& media) override {
        requests[id] = {"resolve", media.title}; emit("resolver", O({{"resolve", S(media.title)}}));
    }
    void probe(int id, const Candidate& c) override {
        requests[id] = {"probe", c.id}; emit("resolver", O({{"probe", S(c.id)}}));
    }
    void cancel(int id) override {
        const auto r = requests.at(id); requests.erase(id);
        emit("resolver", O({{r.kind + "Cancelled", S(r.name)}}));
    }
    int request(std::string kind, std::string name = {}) {
        for (auto it = requests.begin(); it != requests.end(); ++it) if (it->second.kind == kind && (name.empty() || it->second.name == name)) {
            const int id = it->first; requests.erase(it); return id;
        }
        throw std::runtime_error("no pending " + kind + " " + name);
    }
    void advance(int64_t end) {
        for (int guard = 0; guard < 100000; ++guard) {
            auto it = std::min_element(tasks.begin(), tasks.end(), [](const auto& a, const auto& b) { return a.due < b.due; });
            auto due = party.next_deadline();
            if (it != tasks.end() && it->due <= end && (!due || it->due <= *due)) {
                auto t = std::move(*it); tasks.erase(it); party.advance(t.due); t.run();
            } else if (due && *due <= end) party.advance(*due);
            else { party.advance(end); return; }
        }
        throw std::runtime_error("virtual timer loop");
    }
    int socket(const J& step) {
        for (auto it = sockets.rbegin(); it != sockets.rend(); ++it)
            if (it->second.state == 1 && (!step.find("on") || it->second.url == step.get("on").as_string())) return it->first;
        throw std::runtime_error("no open socket");
    }
    Player& player(const std::string& id) { return *players.at(id); }
    void call(const J& s) {
        const auto c = s.get("call").as_string(), id = s.get("id").as_string();
        auto str = [&](auto k) { return s.get(k).as_string(); };
        auto num = [&](auto k) { return s.get(k).as_int(); };
        std::string e;
        if (c == "create" || c == "join") {
            if (s.find("create") && !s.get("create").is_bool()) throw Blocked("non-boolean join option");
            e = c == "create" ? party.create(base) : party.join(base, str("code"), s.get("create").as_bool());
            if (e.empty()) { pending = id; kind = c; } else done(id, e);
            return;
        }
        if (c == "leave" || c == "close") {
            party.leave(); attached = nullptr;
            if (c == "close") { party.released_players_settled([this, id] { done(id, ""); }); return; }
        }
        else if (c == "play") e = party.play();
        else if (c == "pause") e = party.pause();
        else if (c == "seek") e = party.seek(integer(s.get("ms")).value_or(-1));
        else if (c == "setRate") e = party.set_rate(s.get("rate").as_double());
        else if (c == "setOffset") e = party.set_offset(integer(s.get("ms")).value_or(kMaxPositionMs + 1));
        else if (c == "setControl") e = party.set_control(str("mode") == "everyone");
        else if (c == "lock") e = party.lock(s.get("locked").as_bool());
        else if (c == "kick") e = party.kick(str("peerId"));
        else if (c == "transferHost") e = party.transfer_host(str("peerId"));
        else if (c == "end") e = party.end();
        else if (c == "clearMedia") e = party.clear_media();
        else if (c == "setMedia") {
            auto m = parse_media(s.get("media"));
            e = party.set_media(m.value_or(Media{}), str("ref"), s.find("positionMs") ? integer(s.get("positionMs")).value_or(-1) : 0);
        } else if (c == "attachPlayer") {
            attached = &player(str("player")); party.attach_player(attached, str("ref"));
        } else if (c == "detachPlayer") {
            if (!s.find("player") || attached == &player(str("player"))) { party.detach_player(); attached = nullptr; }
            party.released_players_settled([this, id] { done(id, ""); }); return;
        } else if (c == "playerChanged") party.player_changed();
        else if (c == "resolveAgain") party.resolve_again();
        else if (c == "choose") { party.choose(candidate(s.get("candidate")), [this, id](bool ok) { done(id, "", B(ok)); }); return; }
        else if (c == "acceptMismatch") party.accept_mismatch();
        else if (c == "declineMismatch") party.decline_mismatch();
        else if (c == "refresh") {
            if (!base.empty()) done(id, "", B(true));
            else party.refresh_relays([this,id](bool ok) { done(id, "", B(ok)); });
            return;
        }
        else throw Blocked("SDK call " + c);
        done(id, e);
    }
    void step(const J& s) {
        auto str = [&](auto k) { return s.get(k).as_string(); };
        auto has = [&](auto k) { return s.find(k) != nullptr; };
        if (has("call")) call(s);
        else if (has("recv")) party.on_text(socket(s), s.get("recv").dump());
        else if (has("recvText")) party.on_text(socket(s), str("recvText"));
        else if (has("drop")) { int id = socket(s); sockets[id].state = 3; party.on_closed(id, s.get("drop").as_int(1005)); }
        else if (has("nextGet")) { next_get = s.get("nextGet"); has_next_get = true; }
        else if (has("nextOpen")) next_open[str("on")] = str("nextOpen");
        else if (has("rtt")) { if (has("on")) rtts[str("on")] = s.get("rtt"); else { rtt = s.get("rtt"); rtts.clear(); } }
        else if (has("advance")) { advance(party.now() + s.get("advance").as_int()); return; }
        else if (has("player")) {
            const auto id = str("player");
            if (!players.count(id)) players[id] = std::make_unique<Player>(*this, id);
            player(id).set(s);
        } else if (has("hold")) player(str("hold")).hold_next = true;
        else if (has("finish")) player(str("finish")).finish(!s.get("throws").as_bool());
        else if (has("answer") || has("answerThrows")) {
            const int id = request("resolve");
            if (has("answerThrows")) party.on_resolved(id, std::nullopt);
            else { std::vector<Candidate> v; for (const auto& x : s.get("answer").items()) v.push_back(candidate(x)); party.on_resolved(id, std::move(v)); }
        } else if (has("probeAnswer") || has("probeThrows")) {
            const int id = request("probe", str(has("probeAnswer") ? "probeAnswer" : "probeThrows"));
            party.on_probed(id, has("probeAnswer") ? integer(s.get("durationMs")) : std::nullopt);
        } else throw Blocked("unsupported step: " + s.keys().front());
        advance(party.now());
    }
    J state(const std::string& k) {
        if (k == "connection") return S(std::vector<std::string>{"idle", "connecting", "connected", "reconnecting", "ended"}.at(static_cast<int>(party.connection())));
        if (k == "peerId") return party.peer_id().empty() ? J() : S(party.peer_id());
        if (k == "room") return party.room() ? N(party.room()->rev) : J();
        if (k == "media") return party.media() ? S(party.media()->title) : J();
        if (k == "player") return S(std::vector<std::string>{"idle", "loading", "ready", "buffering"}.at(static_cast<int>(party.player_state())));
        if (k == "match") {
            if (!party.match()) return J();
            J j = O({{"state", S(std::vector<std::string>{"searching", "matched", "mismatched", "unavailable"}.at(static_cast<int>(party.match()->state)))}});
            if (party.match()->delta_ms) j.set("deltaMs", N(*party.match()->delta_ms));
            return j;
        }
        if (k == "choice") return choice(party.choice());
        if (k == "mismatch") return party.mismatch() ? O({{"id", S(party.mismatch()->candidate.id)}, {"deltaMs", number(party.mismatch()->delta_ms)}}) : J();
        if (k == "candidates") {
            J arr = J::array();
            for (const auto& r : party.candidates()) arr.push(O({{"id", S(r.candidate.id)}, {"deltaMs", number(r.delta_ms)}}));
            return arr;
        }
        if (k == "offsetMs") return N(party.offset_ms());
        if (k == "endReason") return reason().empty() ? J() : S(reason());
        if (k == "isHost") return B(party.is_host());
        if (k == "canControl") return B(party.is_controller());
        if (k == "roomPositionMs") return number(party.room_position_ms());
        throw Blocked("unknown state " + k);
    }
    J take(const J& want) {
        J got = J::object();
        for (const auto& [channel, a] : out) {
            J arr = J::array();
            for (size_t i = 0; i < a.size(); ++i) {
                J j = a[i];
                if (channel == "send" && !(i < want.get(channel).size() && want.get(channel)[i].find("on"))) j = J(j.get("msg"));
                if (channel == "done" && j.find("error")) {
                    const J* w = nullptr;
                    for (const auto& d : want.get(channel).items()) if (d.get("id").as_string() == j.get("id").as_string()) w = &d;
                    J d = O({{"id", j.get("id")}, {"error", j.get("error")}});
                    if (w && w->find("re")) d.set("re", j.get("re"));
                    if (w && w->find("message")) d.set("message", j.get("message"));
                    j = d;
                }
                arr.push(j);
            }
            got.set(channel, arr);
        }
        out.clear();
        if (want.find("state")) {
            J st = J::object(); for (const auto& k : want.get("state").keys()) st.set(k, state(k)); got.set("state", st);
        }
        sort_channels(got);
        return got;
    }
    bool used_draws() const { return draws == setup.get("random").size(); }
    void verify_finished() const {
        if (!requests.empty()) throw std::runtime_error("unanswered resolver/probe request");
        for (const auto& [id, player] : players)
            if (player->held) throw std::runtime_error("uncompleted player command on " + id);
    }
};
} // namespace
int main(int argc, char** argv) {
    if (argc != 2) { std::cerr << "usage: webzy_party_traces party.json\n"; return 2; }
    std::ifstream f(argv[1]); std::stringstream ss; ss << f.rdbuf();
    auto root = util::parse_json(ss.str(), {true, true});
    if (!root || !root->get("cases").is_array() || root->get("cases").size() == 0) return 2;
    int pass = 0, fail = 0, blocked = 0;
    for (const auto& c : root->get("cases").items()) {
        size_t i = 0; const auto name = c.get("name").as_string();
        try {
            Run r(c.get("input").get("setup"));
            const auto& steps = c.get("input").get("steps"), &outputs = c.get("expect").get("outputs");
            if (steps.size() != outputs.size()) throw std::runtime_error("step count mismatch");
            for (; i < steps.size(); ++i) {
                r.step(steps[i]);
                auto want = outputs[i]; sort_channels(want);
                auto got = r.take(want);
                if (!equal(got, want)) throw std::runtime_error("expected " + want.dump() + "\n  actual " + got.dump());
            }
            if (!r.used_draws()) throw std::runtime_error("unused random draws");
            r.verify_finished();
            ++pass; std::cout << "PASS " << name << '\n';
        } catch (const Blocked& e) { ++blocked; std::cout << "BLOCKED " << name << " step " << i << ": " << e.what() << '\n'; }
        catch (const std::exception& e) { ++fail; std::cout << "FAIL " << name << " step " << i << ": " << e.what() << '\n'; }
    }
    std::cout << "party: " << pass << " passed, " << fail << " failed, " << blocked << " blocked\n";
    return fail || blocked ? 1 : 0;
}
