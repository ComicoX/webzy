#pragma once
#include "app/storage.h"
#include "util/json.h"
#include <algorithm>
#include <vector>
namespace app {
// Local favorites scoped by stable server and Plex Home profile IDs. No credentials stored.
class ChannelFavorites {
public:
    void load(Storage& storage, const std::string& server, const std::string& profile,const std::string& dvr={},int group=0) {
        auto key=util::Json::array(); key.push(util::Json::string(server)); key.push(util::Json::string(profile)); if(group>0){key.push(util::Json::string(dvr));key.push(util::Json::integer(group));} scope_=key.dump();
        enabled_=!server.empty()&&(group==0||!dvr.empty()); ids_.clear();
        if(!enabled_)return;
        if(auto data=storage.read("channel-favorites.json")) if(auto root=util::parse_json(*data)) {
            const auto& values=root->get(scope_); if(values.is_array()) for(const auto& v:values.items()) if(v.is_string()&&!v.as_string().empty()) if(!contains(v.as_string())) ids_.push_back(v.as_string());
        }
    }
    bool enabled() const { return enabled_; }
    bool contains(const std::string& id) const {return rank(id)<ids_.size();}
    size_t rank(const std::string& id) const {return static_cast<size_t>(std::find(ids_.begin(),ids_.end(),id)-ids_.begin());}
    bool swap_order(Storage& storage,const std::string& a,const std::string& b) {
        if(!enabled_||!contains(a)||!contains(b))return false;
        auto next=ids_;std::swap(next[rank(a)],next[rank(b)]);return save(storage,std::move(next));
    }
    bool toggle(Storage& storage,const std::string& id) {
        if(!enabled_||id.empty())return false;
        auto next=ids_; auto it=std::find(next.begin(),next.end(),id);if(it==next.end())next.push_back(id);else next.erase(it);
        return save(storage,std::move(next));
    }
private:
    bool save(Storage& storage,std::vector<std::string> next) {
        auto root=util::Json::object();
        if(auto data=storage.read("channel-favorites.json")) if(auto parsed=util::parse_json(*data);parsed&&parsed->is_object()) root=std::move(*parsed);
        auto values=util::Json::array();for(const auto& v:next)values.push(util::Json::string(v));root.set(scope_,std::move(values));
        if(!storage.write("channel-favorites.json",root.dump()))return false;
        ids_=std::move(next);return true;
    }
    std::string scope_;bool enabled_=false;std::vector<std::string> ids_;
};
}
