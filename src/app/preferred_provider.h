#pragma once
#include "app/storage.h"
#include "provider/identity.h"
#include "util/json.h"

namespace app {
// An explicit choice for one exact pair of authenticated items. Never persist URLs,
// credentials or a title-based match. 0 inherits the global preference; 3 means Ask, 4 means Best available.
class PreferredProvider {
public:
    static constexpr const char* filename="preferred-providers.json";
    static int choice(Storage& storage,const provider::Ref& plex,const provider::Ref& emby) {
        const auto key=pair_key(plex,emby);if(key.empty())return 0;
        auto entries=read(storage);const auto value=entries.get(key).as_int();return value>=1&&value<=4?int(value):0;
    }
    static bool remember(Storage& storage,const provider::Ref& plex,const provider::Ref& emby,int value) {
        const auto key=pair_key(plex,emby);if(key.empty()||value<0||value>4)return false;
        auto old=read(storage);auto next=util::Json::object();
        for(const auto& k:old.keys()){if(k==key)continue;if(next.size()>=1023)break;const auto v=old.get(k).as_int();if(v>=1&&v<=4)next.set(k,util::Json::integer(v));}
        if(value)next.set(key,util::Json::integer(value));
        const auto text=next.dump();return text.size()<=max_bytes&&storage.write(filename,text);
    }
private:
    static constexpr size_t max_bytes=1024*1024;
    static std::string pair_key(const provider::Ref& plex,const provider::Ref& emby){
        if(!plex.valid()||!emby.valid()||plex.scope.kind!=provider::Kind::Plex||emby.scope.kind!=provider::Kind::Emby||plex.resource!=provider::Resource::Item||emby.resource!=provider::Resource::Item)return {};
        auto pair=util::Json::array();pair.push(util::Json::string(plex.key()));pair.push(util::Json::string(emby.key()));auto key=pair.dump();return key.size()<=4096?key:std::string{};
    }
    static util::Json read(Storage& storage){if(auto raw=storage.read(filename);raw&&raw->size()<=max_bytes)if(auto j=util::parse_json(*raw);j&&j->is_object()&&j->size()<=1024)return std::move(*j);return util::Json::object();}
};
}
