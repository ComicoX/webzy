// plex.tv account side: PIN sign-in (user enters the code at plex.tv/link) and server
// discovery. Reference: Plezy lib/services/plex_auth_service.dart.
#pragma once
#include <string>
#include <vector>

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
    util::Result<bool> watchlist_contains(const std::string& token,const std::string& key);
    util::Result<Page> watchlist(const std::string& token,int offset=0);
    util::Result<std::vector<Hub>> discover(const std::string& token,bool eager=true);
    util::Result<Page> discover_page(const std::string& token,const std::string& path,int offset,const util::Params& filters={});
    util::Result<std::vector<Hub>> discover_sources(const std::string& token,int type,const std::string& genre,int sort);
    util::Result<bool> set_watchlist(const std::string& token,const std::string& cloud_key,bool add);
    util::Result<MediaItem> discover_match(const std::string& token,const MediaItem& item);
private:
    util::Result<util::Json> cloud_request(const std::string& token,const std::string& path,const util::Params& params={},const std::string& method="GET",net::Cancelled cancelled={});
    net::IHttpClient& http_;
    ClientIdentity id_;
};

}  // namespace plex
