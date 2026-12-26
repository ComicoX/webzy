#pragma once
#include "app/storage.h"
#include "provider/identity.h"

namespace app {
inline util::Json library_preferences(Storage& st) {
    if(auto text=st.read("library-preferences.json");text&&text->size()<1024*1024)
        if(auto j=util::parse_json(*text);j&&j->is_object())return std::move(*j);
    return util::Json::object();
}
inline bool write_library_preferences(Storage& st,const util::Json& root) {
    auto data=root.dump();return data.size()<1024*1024 && st.write("library-preferences.json",data);
}
inline util::Json without_library_preference(const util::Json& root,const std::string& key) {
    auto next=util::Json::object();for(const auto& k:root.keys())if(k!=key)next.set(k,root.get(k));return next;
}
// Migrate legacy Plex preferences on first use; never use them for another provider.
inline util::Json load_library_preferences(Storage& st,const provider::Ref& ref,const std::string& profile) {
    if(!ref.valid()||ref.resource!=provider::Resource::Library)return {};
    auto root=library_preferences(st);const auto key=ref.key();
    if(auto v=root.find(key))return *v;
    if(ref.scope.kind!=provider::Kind::Plex)return {};
    auto legacy=util::Json::array();legacy.push(util::Json::string(ref.scope.server));legacy.push(util::Json::string(profile));legacy.push(util::Json::string(ref.id));
    auto value=root.get(legacy.dump());
    if(value.is_object()){auto next=without_library_preference(root,legacy.dump());next.set(key,value);write_library_preferences(st,next);}
    return value;
}
// Old default-account entries have no user identifier. Do not carry them into a new login.
inline void clear_legacy_default_library_preferences(Storage& st) {
    auto root=library_preferences(st),next=util::Json::object();bool changed=false;
    for(const auto& k:root.keys()){
        auto j=util::parse_json(k);
        if(j&&j->is_array()&&j->size()==3&&(*j)[1].is_string()&&(*j)[1].as_string().empty()){changed=true;continue;}
        next.set(k,root.get(k));
    }
    if(changed)write_library_preferences(st,next);
}
} // namespace app
