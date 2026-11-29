// Read-only real PMS diagnostic using the active Webzy profile, not a token in argv.
#include "app/auth_state.h"
#include "net/curl_http.h"
#include "plex/plex_tv.h"
#include "watch_together/plex_resolver.h"
#include "util/log.h"
#include <fstream>
#include <chrono>
#include <iostream>
#include <sstream>

int main(int argc, char** argv) {
    if (argc != 2) { std::cerr << "Usage: webzy_resolvecheck descriptor.json\n"; return 2; }
    std::ifstream f(argv[1]);
    std::stringstream text; text << f.rdbuf();
    auto j = util::parse_json(text.str());
    if (!j) { std::cerr << "Invalid descriptor JSON\n"; return 2; }
    std::vector<owp::Media> requests;
    if (j->is_array()) {
        for (auto& v : j->items()) {
            auto m = owp::parse_media(v);
            if (!m) { std::cerr << "Invalid media descriptor\n"; return 2; }
            requests.push_back(std::move(*m));
        }
    } else {
        auto m = owp::parse_media(*j);
        if (!m) { std::cerr << "Invalid media descriptor\n"; return 2; }
        requests.push_back(std::move(*m));
    }
    if (requests.empty()) { std::cerr << "No descriptors\n"; return 2; }
    app::FileStorage storage(app::FileStorage::default_dir());
    auto auth = app::load_auth(storage);
    if (auth.token.empty() || auth.client_id.empty()) {
        std::cerr << "Sign in to Webzy first using scripts/dev-desktop.sh run\n"; return 2;
    }
    // Suppress request URLs and server-side paths in diagnostic output.
    util::log_set_level(util::LogLevel::Error);
    net::CurlHttp http;
    plex::ClientIdentity identity; identity.client_id = auth.client_id;
    plex::PlexTv tv(http,identity);
    auto resources = tv.servers(auth.token);
    if (!resources) { std::cerr << "Plex server discovery failed\n"; return 2; }
    std::vector<watch_together::Server> servers;
    size_t online = 0;
    for (auto& r : *resources) {
        auto url = plex::pick_connection(http,identity,r);
        if (url) {
            ++online;
            servers.push_back({r.client_identifier,std::make_shared<plex::PlexServer>(http,identity,*url,r.access_token.empty()?auth.token:r.access_token,r.name)});
        } else servers.push_back({r.client_identifier,{}});
    }
    std::cout << "Accessible Plex servers: " << online << '/' << servers.size() << '\n';
    if (!online) return 2;
    watch_together::PlexResolver resolver(std::move(servers));
    int failures = 0;
    for (auto& m : requests) {
        std::cout << m.title << " — room duration " << m.duration_ms << " ms\n";
        auto copies = resolver.resolve(m);
        if (!copies) { std::cout << "  Lookup incomplete\n"; ++failures; continue; }
        std::vector<owp::Candidate> candidates;
        for (auto& c : *copies) candidates.push_back(c.candidate());
        owp::MatchWalk walk(m,std::move(candidates));
        while (auto p = walk.next_probe()) {
            auto& ref = walk.candidates()[p->index].candidate.ref;
            auto started = std::chrono::steady_clock::now();
            std::optional<int64_t> duration;
            for (auto& c : *copies) if (c.ref() == ref) { duration = resolver.probe(c); break; }
            auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-started).count();
            walk.complete_probe(duration,elapsed);
        }
        std::cout << "  Candidates: " << copies->size() << '\n';
        for (size_t i=0; i<walk.candidates().size(); ++i) {
            auto& c = walk.candidates()[i];
            std::cout << "  " << i+1 << ": duration=";
            if (c.candidate.duration_ms) std::cout << *c.candidate.duration_ms << "ms"; else std::cout << "unknown";
            if (c.delta_ms) std::cout << " delta=" << *c.delta_ms << "ms";
            if (walk.choice() == i) std::cout << " selected";
            std::cout << '\n';
        }
        auto matched = walk.result() == owp::MatchWalk::Result::Matched;
        std::cout << "  Result: " << (matched ? "MATCHED" : walk.result()==owp::MatchWalk::Result::Mismatch ? "MISMATCH" : "UNAVAILABLE") << '\n';
        if (!matched) ++failures;
    }
    return failures ? 1 : 0;
}
