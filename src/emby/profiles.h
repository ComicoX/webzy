#pragma once
#include "emby/auth.h"
#include "app/auth_state.h"
#include "util/json.h"
#include <algorithm>
#include <map>
#include <utility>

namespace emby {
// Credentials belong to authenticated Emby users, not to the current Plex session.
// A link names an exact Emby server/user and a Plex account namespace/profile UUID.
struct ProfileEntry {
    Session session;
    bool standalone=false;
    std::string key() const { return session.scope().key(); }
};
inline std::string plex_profile_key(const app::AuthState& auth,const std::string& uuid) {
    if(auth.account_scope.empty())return {};
    auto j=util::Json::array();j.push(util::Json::string(auth.account_scope));j.push(util::Json::string(uuid));return j.dump();
}
struct Profiles {
    std::vector<ProfileEntry> entries;
    std::map<std::string,std::string> links;
    std::string standalone_selected;
    const ProfileEntry* find(const std::string& key) const {
        if(key.empty())return nullptr;
        for(const auto& e:entries)if(e.key()==key)return &e;
        return nullptr;
    }
    ProfileEntry* find(const std::string& key) {return const_cast<ProfileEntry*>(std::as_const(*this).find(key));}
    std::string linked(const std::string& profile) const {
        auto it=links.find(profile);return it!=links.end()&&find(it->second)?it->second:std::string{};
    }
    const ProfileEntry* selected(const app::AuthState& auth) const {
        if(!standalone_selected.empty()){auto e=find(standalone_selected);return e&&e->standalone?e:nullptr;}
        if(auth.token.empty())return nullptr;
        return find(linked(plex_profile_key(auth,auth.profile_uuid)));
    }
    bool put(const Session& s,bool standalone=false) {
        if(!s.valid())return false;
        if(auto e=find(s.scope().key())){e->session=s;e->standalone=e->standalone||standalone;return true;}
        if(entries.size()>=32)return false;
        entries.push_back({s,standalone});return true;
    }
    void remove(const std::string& key) {
        std::erase_if(entries,[&](const auto& e){return e.key()==key;});
        std::erase_if(links,[&](const auto& link){return link.second==key;});
        // Keep standalone selection mode even when its credential is revoked.
        // Never fall through to a previously selected Plex profile.
    }
    bool save(app::Storage& storage) const {
        if(entries.empty()&&standalone_selected.empty()){storage.remove("emby-auth.json");return true;}
        auto root=util::Json::object();auto list=util::Json::array();auto mappings=util::Json::object();
        for(const auto& e:entries){const auto& s=e.session;auto j=util::Json::object();
            j.set("endpoint",util::Json::string(s.endpoint));j.set("serverId",util::Json::string(s.server_id));j.set("serverName",util::Json::string(s.server_name));j.set("userId",util::Json::string(s.user_id));j.set("userName",util::Json::string(s.user_name));j.set("token",util::Json::string(s.token));if(!s.connect_key.empty()){j.set("connectUser",util::Json::string(s.connect_user));j.set("connectKey",util::Json::string(s.connect_key));j.set("localEndpoint",util::Json::string(s.local_endpoint));j.set("remoteEndpoint",util::Json::string(s.remote_endpoint));}j.set("standalone",util::Json::boolean(e.standalone));j.set("admin",util::Json::boolean(s.admin));list.push(std::move(j));}
        // An empty value is an explicit Plex-only choice, not an unreviewed match.
        for(const auto& [profile,key]:links)if(key.empty()||find(key))mappings.set(profile,util::Json::string(key));
        root.set("profiles",std::move(list));root.set("links",std::move(mappings));root.set("standaloneSelected",util::Json::string(standalone_selected));return storage.write("emby-auth.json",root.dump());
    }
    static Profiles load(app::Storage& storage,const app::AuthState& auth) {
        Profiles p;auto raw=storage.read("emby-auth.json");if(!raw||raw->size()>1024*1024)return p;
        auto root=util::parse_json(*raw);if(!root)return p;
        auto parse_session=[](const util::Json& j){return Session{j.get("endpoint").as_string(),j.get("serverId").as_string(),j.get("serverName").as_string(),j.get("userId").as_string(),j.get("userName").as_string(),j.get("token").as_string(),j.get("admin").as_bool(),j.get("connectUser").as_string(),j.get("connectKey").as_string(),j.get("localEndpoint").as_string(),j.get("remoteEndpoint").as_string()};};
        if(!root->get("profiles").is_array()){
            auto s=parse_session(*root);if(s.valid()){p.put(s,auth.token.empty());if(auth.token.empty())p.standalone_selected=s.scope().key();}return p;
        }
        for(const auto& j:root->get("profiles").items())p.put(parse_session(j),j.get("standalone").as_bool());
        const auto& mappings=root->get("links");for(const auto& key:mappings.keys()){if(p.links.size()>=256)break;auto value=mappings.get(key).as_string();if(key.size()<=2048&&mappings.get(key).is_string()&&(value.empty()||p.find(value)))p.links.emplace(key,value);}
        auto selected=root->get("standaloneSelected").as_string();if(selected.size()<=2048)p.standalone_selected=selected;
        return p;
    }
};
}
