#pragma once
#include "provider/catalog.h"
#include "plex/models.h"
namespace emby {
struct Session {
    std::string endpoint, server_id, server_name, user_id, user_name, token;
    provider::Scope scope() const { return {provider::Kind::Emby,server_id,user_id}; }
    bool valid() const;
    bool operator==(const Session&) const = default;
};
// Canonical HTTP(S) API base, including /emby. No credentials, query or fragment.
std::optional<std::string> normalize_address(std::string address);
// LAN discovery replies are untrusted hints; no credentials are sent by discovery.
struct LanServer { std::string address, id, name; };
std::optional<LanServer> parse_lan_reply(const std::string& reply,const std::string& sender);
std::vector<LanServer> discover_lan();
using LanDiscovery=std::function<std::vector<LanServer>()>;
bool address_allowed(const std::string& canonical,bool allow_insecure);
util::Result<Session> authenticate(net::IHttpClient&,const plex::ClientIdentity&,const std::string& address,const std::string& username,const std::string& password,bool allow_insecure=false,const std::string& expected_server={});
util::Result<Session> restore(net::IHttpClient&,const plex::ClientIdentity&,Session session,bool allow_insecure=false);
util::Result<bool> logout(net::IHttpClient&,const plex::ClientIdentity&,const Session&,bool allow_insecure=false);
// Authentication-only registry entry. All browsing operations remain unavailable
// until the library checkpoint; never fall back to Plex for an Emby reference.
std::shared_ptr<provider::Catalog> connection(const Session&);
}
