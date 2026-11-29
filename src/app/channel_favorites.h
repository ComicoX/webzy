#pragma once
#include "app/storage.h"
#include "util/json.h"
#include <set>
namespace app {
// Local favorites scoped by stable server and Plex Home profile IDs. No credentials stored.
class ChannelFavorites {
public:
    void load(Storage& storage, const std::string& server, const std::string& profile) {
        auto key=util::Json::array(); key.push(util::Json::string(server)); key.push(util::Json::string(profile)); scope_=key.dump();
        enabled_=!server.empty(); ids_.clear();
        if(!enabled_)return;
        if(auto data=storage.read("channel-favorites.json")) if(auto root=util::parse_json(*data)) {
            const auto& values=root->get(scope_); if(values.is_array()) for(const auto& v:values.items()) if(v.is_string()&&!v.as_string().empty()) ids_.insert(v.as_string());
        }
    }
    bool enabled() const { return enabled_; }
    bool contains(const std::string& id) const {return ids_.count(id)!=0;}
    bool toggle(Storage& storage,const std::string& id) {
        if(!enabled_||id.empty())return false;
        auto next=ids_; if(!next.erase(id))next.insert(id);
        auto root=util::Json::object();
        if(auto data=storage.read("channel-favorites.json")) if(auto parsed=util::parse_json(*data);parsed&&parsed->is_object()) root=std::move(*parsed);
        auto values=util::Json::array();for(const auto& v:next)values.push(util::Json::string(v));root.set(scope_,std::move(values));
        if(!storage.write("channel-favorites.json",root.dump()))return false;
        ids_=std::move(next);return true;
    }
private:
    std::string scope_;bool enabled_=false;std::set<std::string> ids_;
};
}
