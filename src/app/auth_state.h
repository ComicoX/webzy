#pragma once
#include <random>
#include <algorithm>
#include <string>

#include "app/storage.h"
#include "plex/connectivity.h"
#include "util/json.h"

namespace app {

// Persistent Plex account state. Other providers use separate auth files. The token is never logged or hardcoded; it lives only in Storage.
struct AuthState {
    std::string client_id;
    std::string token;          // token in use: the active profile's
    std::string account_token;  // the signing-in account's token; needed to switch profiles
    std::string server_id;
    bool server_pinned=false; // explicit server choice, not a preferred connection route
    std::string profile_uuid, profile_name;
    std::optional<bool> profile_admin; // cached role from the Plex Home response
    std::string account_scope; // opaque device-local namespace for an account without a profile UUID
    bool administrator() const { return !token.empty() && profile_admin.value_or(token==account_token); }
    provider::Scope scope() const {
        if(token.empty())return {};
        return {provider::Kind::Plex,server_id,profile_uuid.empty()?(account_scope.empty()?std::string{}:"account:"+account_scope):"profile:"+profile_uuid};
    }
    std::optional<plex::ServerInfo> known_server;
    std::string manual_endpoint;
    int64_t history_account=0;
    void forget_server(){known_server.reset();manual_endpoint.clear();history_account=0;server_pinned=false;}
};

inline std::string random_client_id() {
    std::random_device rd;
    static const char* hex = "0123456789abcdef";
    std::string s;
    for (int i = 0; i < 32; ++i) s.push_back(hex[rd() & 15]);
    return s;
}

inline AuthState load_auth(Storage& st) {
    AuthState a;
    if (auto txt = st.read("auth.json"))
        if (auto j = util::parse_json(*txt)) {
            a.client_id = j->get("clientId").as_string();
            a.token = j->get("token").as_string();
            a.account_token = j->get("accountToken").as_string();
            a.profile_uuid = j->get("profileUuid").as_string();
            a.profile_name = j->get("profileName").as_string();
            if(j->get("profileAdmin").is_bool() && j->get("roleProfile").as_string()==a.profile_uuid) a.profile_admin=j->get("profileAdmin").as_bool();
            a.account_scope = j->get("accountScope").as_string();
            if(a.account_scope.size()!=32||a.account_scope.find_first_not_of("0123456789abcdef")!=std::string::npos)a.account_scope.clear();
            a.server_id = j->get("serverId").as_string();
            a.server_pinned = !a.server_id.empty()&&j->get("serverPinned").as_bool(false);
            // Old auth files have no verified endpoint. Never share records across profiles.
            const auto& k=j->get("knownServer");
            if(!a.token.empty()&&k.get("id").as_string()==a.server_id&&!a.server_id.empty()&&k.get("profile").as_string()==a.profile_uuid){
                plex::ServerInfo known;known.client_identifier=a.server_id;known.name=k.get("name").as_string();known.access_token=k.get("accessToken").as_string();known.owned=k.get("owned").as_bool();
                for(const auto& c:k.get("connections").items()){if(known.connections.size()>=16)break;if(auto uri=plex::normalize_pms_origin(c.get("uri").as_string()))known.connections.push_back({*uri,c.get("local").as_bool(),c.get("relay").as_bool()});}
                if(!known.access_token.empty()){a.known_server=std::move(known);a.history_account=std::max<int64_t>(0,k.get("historyAccount").as_int());if(auto endpoint=plex::normalize_pms_origin(k.get("manualEndpoint").as_string(),true))a.manual_endpoint=*endpoint;}
            }
        }
    if (a.account_token.empty()) a.account_token = a.token;  // files from before profiles existed
    return a;
}

inline bool save_auth(Storage& st, AuthState& a) {
    if (a.client_id.empty()) a.client_id = random_client_id();
    if (!a.token.empty() && a.account_scope.empty()) a.account_scope=random_client_id();
    if (a.token.empty()) a.account_scope.clear();
    util::Json j = util::Json::object();
    j.set("accountScope",util::Json::string(a.account_scope));
    j.set("clientId", util::Json::string(a.client_id));
    j.set("token", util::Json::string(a.token));
    j.set("serverId", util::Json::string(a.server_id));
    j.set("serverPinned", util::Json::boolean(a.server_pinned));
    j.set("accountToken", util::Json::string(a.account_token));
    j.set("profileUuid", util::Json::string(a.profile_uuid));
    j.set("profileName", util::Json::string(a.profile_name));
    if(a.profile_admin){j.set("profileAdmin",util::Json::boolean(*a.profile_admin));j.set("roleProfile",util::Json::string(a.profile_uuid));}
    if(a.known_server&&a.known_server->client_identifier==a.server_id){
        const auto& s=*a.known_server;auto k=util::Json::object();k.set("id",util::Json::string(s.client_identifier));k.set("profile",util::Json::string(a.profile_uuid));k.set("name",util::Json::string(s.name));k.set("accessToken",util::Json::string(s.access_token));k.set("owned",util::Json::boolean(s.owned));k.set("manualEndpoint",util::Json::string(a.manual_endpoint));k.set("historyAccount",util::Json::integer(a.history_account));auto cs=util::Json::array();
        for(const auto& c:s.connections){auto v=util::Json::object();v.set("uri",util::Json::string(c.uri));v.set("local",util::Json::boolean(c.local));v.set("relay",util::Json::boolean(c.relay));cs.push(std::move(v));}k.set("connections",std::move(cs));j.set("knownServer",std::move(k));
    }
    return st.write("auth.json", j.dump());
}

}  // namespace app
