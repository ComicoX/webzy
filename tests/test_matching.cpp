#include "check.h"
#include "owp/matching.h"
#include "owp/relay_list.h"
#include <fstream>
#include <sstream>
using namespace owp;
using J = util::Json;
namespace {
std::optional<J> load(const std::string& path) {
    std::ifstream f(path); std::stringstream s; s << f.rdbuf(); return util::parse_json(s.str(), {true, true});
}
std::optional<int64_t> integer(const J& j) { int64_t n; return json_int(j, &n) ? std::optional<int64_t>(n) : std::nullopt; }
J number(std::optional<int64_t> n) { return n ? J::integer(*n) : J(); }
}
void run_matching_tests(const std::string& dir) {
    auto m = load(dir + "/matching.json");
    CHECK(m && m->get("cases").size() > 0, "load matching vectors");
    if (m) for (const auto& c : m->get("cases").items()) {
        const auto& in = c.get("input"); const auto& expected = c.get("expect");
        auto media = parse_media(in.get("media"));
        if (!media) { CHECK(false, "matching invalid descriptor"); continue; }
        std::vector<Candidate> candidates;
        for (const auto& x : in.get("candidates").items()) candidates.push_back({x.get("id").as_string(), x.get("id").as_string(),
            integer(x.get("durationMs")), integer(x.get("sizeBytes")), x.get("oshash").as_string(), x.get("name").as_string(), x.find("probe") != nullptr});
        MatchWalk walk(*media, std::move(candidates));
        while (auto p = walk.next_probe()) {
            const auto& id = walk.candidates()[p->index].candidate.id;
            for (const auto& x : in.get("candidates").items()) if (x.get("id").as_string() == id) {
                const auto& probe = x.get("probe"); walk.complete_probe(integer(probe.get("durationMs")), probe.get("takesMs").as_int()); break;
            }
        }
        J order = J::array(), ranked = J::array(), probed = J::array();
        for (const auto& x : walk.candidates()) {
            auto id = J::string(x.candidate.id); order.push(id);
            J item = J::object(); item.set("id", id); item.set("deltaMs", number(x.delta_ms)); ranked.push(item);
        }
        for (auto i : walk.probed()) probed.push(J::string(walk.candidates()[i].candidate.id));
        auto result = walk.result() == MatchWalk::Result::Matched ? "matched" : walk.result() == MatchWalk::Result::Mismatch ? "mismatch" : "unavailable";
        J out = J::object(); out.set("order", order); out.set("candidates", ranked); out.set("probed", probed); out.set("result", J::string(result));
        out.set("choice", walk.choice() ? J::string(walk.candidates()[*walk.choice()].candidate.id) : J()); out.set("deltaMs", number(walk.delta_ms()));
        CHECK(out.dump() == expected.dump(), "matching: " + c.get("name").as_string());
    }
    auto same = load(dir + "/same-title.json");
    CHECK(same && same->get("cases").size() > 0, "load same-title vectors");
    if (same) for (const auto& c : same->get("cases").items()) {
        auto a = parse_media(c.get("input").get("a")), b = parse_media(c.get("input").get("b"));
        bool want = c.get("expect").get("same").as_bool();
        CHECK(a && b && same_title(*a, *b) == want && same_title(*b, *a) == want, "same-title: " + c.get("name").as_string());
    }
    auto relays = load(dir + "/relay-list.json");
    CHECK(relays && relays->get("cases").size() > 0, "load relay-list vectors");
    if (relays) for (const auto& c : relays->get("cases").items()) {
        auto list = parse_relay_list(c.get("input").get("list")); const auto& e = c.get("expect");
        J out = J::object();
        if (!list) out.set("error", J::string("invalid_list"));
        else { J a = J::array(); for (const auto& r : *list) { J x = J::object(); x.set("id", J::string(r.id)); x.set("name", J::string(r.name)); x.set("url", J::string(r.url)); x.set("prefixes", J::string(r.prefixes)); a.push(x); } out.set("relays", a); }
        CHECK(out.dump() == e.dump(), "relay-list: " + c.get("name").as_string());
    }
    CHECK(normalize_relay_address(" relay.example/ ")==std::optional<std::string>("wss://relay.example/v1/ws"),"relay UI supplies secure endpoint");
    CHECK(normalize_relay_address("https://relay.example:8443/base/v1/ws/")==std::optional<std::string>("wss://relay.example:8443/base/v1/ws"),"HTTPS, port and path normalize");
    CHECK(normalize_relay_address("wss://relay.example/v1/ws")==std::optional<std::string>("wss://relay.example/v1/ws"),"canonical endpoint round trips");
    CHECK(normalize_relay_address("")==std::optional<std::string>(""),"empty UI address disables relay");
    for(auto invalid:{"http://relay.example","ws://relay.example","https:///v1/ws","relay.example?token=secret","relay.example#fragment","user@relay.example","relay.example:bad","relay.example:65536","relay.example:1x","relay.example/with space"})CHECK(!normalize_relay_address(invalid),"invalid relay UI address rejected");
    CHECK(relay_url_from_base("https://relay.example/path/").value_or("") == "wss://relay.example/path/v1/ws", "custom relay base with path");
    CHECK(relay_url_from_base("http://localhost:8080").value_or("") == "ws://localhost:8080/v1/ws", "custom relay HTTP");
    CHECK(!relay_url_from_base("https:///v1/ws") && !relay_url_from_base("https://relay.example?q=1"), "invalid relay base");
}
