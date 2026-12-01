#pragma once
#include "app/auth_state.h"
#include "plex/media_versions.h"

namespace app {
// Device-local explicit choices. Never persist tokens, URLs, filenames or array indices.
class PreferredVersions {
public:
    static constexpr const char* filename="preferred-versions.json";
    static bool remember(Storage& storage,const AuthState& auth,const plex::MediaItem& item) {
        auto key=scope(auth,item);
        if(key.empty()||!item.explicit_version||item.media_index>=item.versions.size())return false;
        auto identity=source(item.versions[item.media_index]);
        if(identity.empty())return false;
        auto entries=read(storage);auto next=util::Json::array();
        for(const auto& entry:entries.items())if(entry.get("key").as_string()!=key)next.push(entry);
        auto entry=util::Json::object();entry.set("key",util::Json::string(key));entry.set("source",util::Json::string(identity));
        auto bounded=util::Json::array();
        for(size_t i=next.size()>2047?next.size()-2047:0;i<next.size();++i)bounded.push(next[i]);
        bounded.push(std::move(entry));
        auto text=bounded.dump();return text.size()<=max_bytes&&storage.write(filename,text);
    }
    static std::string choice(Storage& storage,const AuthState& auth,const plex::MediaItem& item) {
        auto key=scope(auth,item);if(key.empty())return {};
        auto entries=read(storage);
        for(auto it=entries.items().rbegin();it!=entries.items().rend();++it)if(it->get("key").as_string()==key)return it->get("source").as_string();
        return {};
    }
    static bool restore(plex::MediaItem& item,const std::string& wanted) {
        if(wanted.empty()||item.explicit_version||!plex::supports_version_selection(item))return false;
        std::optional<size_t> index;
        for(size_t i=0;i<item.versions.size();++i)if(source(item.versions[i])==wanted){if(index)return false;index=i;}
        if(!index)return false;
        if(auto selected=plex::select_media_version(item,*index)){item=std::move(*selected);return true;}
        return false;
    }
    static bool restore(Storage& storage,const AuthState& auth,plex::MediaItem& item) {return restore(item,choice(storage,auth,item));}
private:
    static constexpr size_t max_bytes=2*1024*1024;
    static util::Json read(Storage& storage) {
        if(auto data=storage.read(filename);data&&data->size()<=max_bytes)if(auto j=util::parse_json(*data);j&&j->is_array()&&j->size()<=2048)return std::move(*j);
        return util::Json::array();
    }
    static std::string scope(const AuthState& auth,const plex::MediaItem& item) {
        if(!item.source.legacy_plex()&&item.source!=auth.scope())return {};
        if(auth.token.empty()||auth.server_id.empty()||!plex::supports_version_selection(item)||item.rating_key.empty())return {};
        auto key=util::Json::array();for(const auto* s:{&auth.server_id,&auth.profile_uuid,&item.type,&item.rating_key}){if(s->size()>256)return {};key.push(util::Json::string(*s));}return key.dump();
    }
    static std::string source(const plex::MediaVersion& v) {
        if(!plex::selectable_version(v)||v.parts.size()>64||v.id.size()>256)return {};
        auto identity=util::Json::array();identity.push(util::Json::string(v.id));
        for(const auto& p:v.parts){
            std::string id;
            if(p.id>0)id=std::to_string(p.id);
            else if(p.key.starts_with("/library/parts/")){
                constexpr size_t prefix=15; // length of /library/parts/
                auto end=p.key.find('/',prefix);id=p.key.substr(prefix,end==std::string::npos?end:end-prefix);
                if(id.empty()||id.size()>20||id.find_first_not_of("0123456789")!=std::string::npos)return {};
            }
            if(id.empty())return {};
            identity.push(util::Json::string(id));
        }
        return identity.dump();
    }
};
}
