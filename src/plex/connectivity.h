#pragma once
#include "plex/models.h"
#include "net/http.h"
#include "util/result.h"
#include <functional>
#include <optional>

namespace plex {
// Discovery is a hint, never a source of credentials or authority.
struct LanHint { std::string id, address; int port=0; };
std::vector<LanHint> discover_lan();
std::optional<LanHint> parse_lan_reply(const std::string& reply,const std::string& address);
// Origin only; no paths, credentials, query or fragment. Manual plaintext is limited to private IPv4.
std::optional<std::string> normalize_pms_origin(std::string value,bool manual=false);
struct ConnectedPms { ServerInfo server; Connection route; std::vector<Library> libraries; };
using LanDiscovery=std::function<std::vector<LanHint>()>;
util::Result<ConnectedPms> connect_pms(net::IHttpClient&,const ClientIdentity&,const std::string& profile_token,
    const std::string& preferred,const std::optional<ServerInfo>& known,const std::string& manual,
    bool local_only,const LanDiscovery& discover={},std::optional<ServerInfo>* learned=nullptr,bool strict_preferred=false);
}
