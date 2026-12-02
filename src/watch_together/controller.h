#pragma once
#include <atomic>
#include <map>
#include <random>
#include "owp/party.h"
#include "net/websocket.h"
#include "util/executor.h"
#include "watch_together/plex_resolver.h"
#include "provider/catalog.h"

namespace watch_together {
// Owner-thread controller. Worker callbacks are delivered through Executor; request IDs
// and cancellation tokens prevent old searches from mutating a newer room.
class Controller final : public owp::IPartyHost, public owp::IPartyResolver {
public:
    struct Discovery { plex::ClientIdentity identity; std::string profile_token; std::string user_scope; };
    Controller(util::Executor&, net::IHttpClient&, net::WebSocketClient::TransportFactory,
               std::vector<Server>, std::string name, std::optional<Discovery> discovery = {},
               std::shared_ptr<provider::Catalog> emby = {});
    ~Controller();
    owp::Party& party() { return party_; }
    const owp::Party& party() const { return party_; }
    void tick(int dt_ms);
    std::string error;
    void remember_copy(Copy c) { auto ref=c.ref(); copies_.insert_or_assign(std::move(ref),std::move(c)); }
    const Copy* copy(const std::string& ref) const;
    std::shared_ptr<plex::PlexServer> server(const std::string& id) const;
    std::shared_ptr<PlexResolver> resolver() const { return resolver_; }
    std::shared_ptr<provider::Catalog> emby_catalog() const { return emby_; }
    bool active() const;
    void leave() { party_.leave(); }
    int open(const std::string&) override;
    void send(int, const std::string&) override;
    void close(int, int) override;
    double random() override;
    void get_relay_list(int) override;
    void cancel_relay_list(int) override;
    void resolve(int, const owp::Media&) override;
    void probe(int, const owp::Candidate&) override;
    void cancel(int) override;
private:
    struct Connection;
    using Flag = std::shared_ptr<std::atomic<bool>>;
    static Flag new_flag(std::map<int,Flag>&, int);
    static void cancel_flag(std::map<int,Flag>&, int);
    static bool consume(std::map<int,Flag>&, int, const Flag&);
    util::Executor& exec_;
    net::IHttpClient& http_;
    net::WebSocketClient::TransportFactory factory_;
    std::vector<Server> servers_;
    std::optional<Discovery> discovery_;
    std::shared_ptr<provider::Catalog> emby_;
    std::shared_ptr<PlexResolver> resolver_;
    util::Lifetime life_;
    std::map<int,std::unique_ptr<Connection>> connections_;
    std::map<int,Flag> searches_, directories_;
    std::map<std::string,Copy> copies_;
    int64_t cache_epoch_=-1;
    int connection_seq_ = 0;
    int64_t now_ = 0;
    std::mt19937 rng_{std::random_device{}()};
    owp::Party party_;
};
}
