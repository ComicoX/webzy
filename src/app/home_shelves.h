#pragma once
#include <algorithm>
#include <string>
#include <vector>
#include "app/settings.h"
#include "provider/identity.h"

namespace app::home {
inline bool contains(const std::vector<std::string>& values,const std::string& key){return std::find(values.begin(),values.end(),key)!=values.end();}
inline std::string hub_key(const std::string& scope,const std::string& id){
    auto j=util::Json::array();j.push(util::Json::string(scope));j.push(util::Json::string(id));
    std::string key="hub:";key+=j.dump();return key;
}
inline std::string legacy_id(const std::string& key){
    if(!key.starts_with("hub:"))return {};
    auto j=util::parse_json(std::string_view(key).substr(4));
    return j&&j->is_array()&&j->size()==2?(*j)[1].as_string():std::string{};
}
inline bool custom(const std::string& key){return key.starts_with("custom.library:")||key.starts_with("custom.collection:");}
inline void set_visible(PlaybackSettings& s,const std::string& key,bool show){
    std::erase(s.hidden_home_hubs,key);
    if(!show)s.hidden_home_hubs.push_back(key);
    else if(custom(key)&&!contains(s.home_shelf_order,key))s.home_shelf_order.push_back(key);
}
inline bool visible(const PlaybackSettings& s,const std::string& key){
    if(contains(s.hidden_home_hubs,key))return false;
    const auto legacy=legacy_id(key);
    if(!legacy.empty()&&contains(s.hidden_home_hubs,legacy)&&!contains(s.home_shelf_order,key))return false;
    return !custom(key)||contains(s.home_shelf_order,key);
}
// Replace the slots for currently discovered rows; absent seasonal/server rows retain their positions.
inline std::vector<std::string> merge_order(const std::vector<std::string>& saved,const std::vector<std::string>& current){
    std::vector<std::string> out;size_t next=0;
    for(const auto& key:saved){if(out.size()>=512)break;if(contains(current,key)){if(next<current.size())out.push_back(current[next++]);}else out.push_back(key);}
    while(next<current.size()&&out.size()<512)out.push_back(current[next++]);
    return out;
}
inline size_t rank(const PlaybackSettings& s,const std::string& key){
    return size_t(std::find(s.home_shelf_order.begin(),s.home_shelf_order.end(),key)-s.home_shelf_order.begin());
}
inline std::string custom_key(const provider::Ref& ref,bool collection){
    if(!ref.valid())return {};
    std::string key=collection?"custom.collection:":"custom.library:";key+=ref.key();return key;
}
inline provider::Ref custom_ref(const std::string& key,const provider::Scope& scope){
    if(!custom(key))return {};
    auto j=util::parse_json(std::string_view(key).substr(key.find(':')+1));
    const auto resource=key.starts_with("custom.collection:")?provider::Resource::Item:provider::Resource::Library;
    if(!j||!j->is_array()||j->size()!=3||(*j)[0].as_string()!=scope.key()||(*j)[1].as_int(-1)!=int(resource))return {};
    provider::Ref ref{scope,resource,(*j)[2].as_string()};return ref.valid()?ref:provider::Ref{};
}
}
