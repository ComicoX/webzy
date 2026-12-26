// plex.tv account side: PIN sign-in (user enters the code at plex.tv/link) and server
// discovery. Reference: Plezy lib/services/plex_auth_service.dart.
#pragma once
#include <string>
#include <vector>
#include <chrono>
#include <map>
#include <memory>
#include <mutex>

#include "net/http.h"
#include "plex/models.h"
#include "util/result.h"
#include "util/json.h"
#include "util/strutil.h"

namespace plex {

net::Headers common_headers(const ClientIdentity& id, const std::string& token = {});

enum class PinState { Pending, Claimed, Expired };
struct PinStatus { PinState state = PinState::Pending; std::string token; };

class PlexTv {
public:
    PlexTv(net::IHttpClient& http, ClientIdentity id) : http_(http), id_(std::move(id)) {}
    util::Result<Pin> create_pin();
    util::Result<PinStatus> check_pin(int64_t pin_id);
    util::Result<std::vector<ServerInfo>> servers(const std::string& token, net::Cancelled cancelled = {});
    util::Result<int64_t> history_account(const std::string& token,const std::string& server_id,const std::string& profile_uuid);
    // Plex Home profiles. Both use the account (admin) token. A wrong PIN comes back as an
    // unauthorized() result.
    util::Result<std::vector<HomeUser>> home_users(const std::string& account_token);
    util::Result<std::string> switch_user(const std::string& account_token, const std::string& uuid, const std::string& pin = {});
    util::Result<std::vector<MediaItem>> cloud_search(const std::string& token,const std::string& query,net::Cancelled cancelled={});
    util::Result<MediaItem> cloud_metadata(const std::string& token,const std::string& key);
    // Bounded metadata-provider season/episode reads; cloud IDs only.
    util::Result<Page> cloud_children(const std::string& token,const std::string& key,int offset,net::Cancelled cancelled={});
    util::Result<bool> watchlist_contains(const std::string& token,const std::string& key);
    util::Result<Page> watchlist(const std::string& token,int offset=0,const std::string& sort={},net::Cancelled cancel={});
    util::Result<std::vector<Hub>> discover(const std::string& token,bool eager=true,net::Cancelled cancel={});
    util::Result<Page> discover_page(const std::string& token,const std::string& path,int offset,const util::Params& filters={},net::Cancelled cancel={});
    util::Result<std::vector<Hub>> discover_sources(const std::string& token,int type,const std::string& genre,int sort,net::Cancelled cancel={});
    util::Result<bool> set_watchlist(const std::string& token,const std::string& cloud_key,bool add);
    util::Result<MediaItem> discover_match(const std::string& token,const MediaItem& item);
private:
    // PlexTv is copied into network jobs; keep a single bounded membership
    // cache shared by those copies, never shared across different tokens.
    struct WatchlistCache {
        std::mutex mutex;
        std::string token;
        struct Entry { Page page; std::chrono::steady_clock::time_point fetched; };
        std::map<int,Entry> pages;
    };
    std::shared_ptr<WatchlistCache> membership_cache_=std::make_shared<WatchlistCache>();
    util::Result<Page> membership_page(const std::string& token,int offset);
    util::Result<util::Json> cloud_request(const std::string& token,const std::string& path,const util::Params& params={},const std::string& method="GET",net::Cancelled cancelled={});
    net::IHttpClient& http_;
    ClientIdentity id_;
};

}  // namespace plex
