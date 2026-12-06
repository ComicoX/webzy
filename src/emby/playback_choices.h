// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "app/storage.h"
#include "provider/identity.h"
#include "util/json.h"
namespace emby {
struct SavedChoice { std::string source; int audio=-1, subtitle=-1; };
inline std::optional<SavedChoice> load_choice(app::Storage& storage,const provider::Ref& ref){
    if(!ref.valid()||ref.scope.kind!=provider::Kind::Emby)return {};
    auto raw=storage.read("emby-playback-choices.json");if(!raw||raw->size()>2*1024*1024)return {};
    auto entries=util::parse_json(*raw);if(!entries||!entries->is_array()||entries->size()>2048)return {};
    for(const auto& entry:entries->items())if(entry.get("key").as_string()==ref.key()){
        auto source=entry.get("source").as_string();if(source.empty()||source.size()>512)return {};
        auto track=[&](const char* key,int min){const auto& n=entry.get(key);return n.is_integer()&&n.as_int()>=min&&n.as_int()<65536?int(n.as_int()):-1;};
        return SavedChoice{std::move(source),track("audio",-1),track("subtitle",-2)};
    }return {};
}
inline bool save_choice(app::Storage& storage,const provider::Ref& ref,const SavedChoice& choice){
    if(!ref.valid()||ref.scope.kind!=provider::Kind::Emby||choice.source.empty()||choice.source.size()>512)return false;
    auto next=util::Json::array();auto key=ref.key();
    if(auto raw=storage.read("emby-playback-choices.json");raw&&raw->size()<=2*1024*1024){
        auto entries=util::parse_json(*raw);if(entries&&entries->is_array()&&entries->size()<=2048){
            for(size_t i=entries->size()>2047?entries->size()-2047:0;i<entries->size();++i)if((*entries)[i].get("key").as_string()!=key)next.push((*entries)[i]);
        }
    }
    auto entry=util::Json::object();entry.set("key",util::Json::string(key));entry.set("source",util::Json::string(choice.source));entry.set("audio",util::Json::integer(choice.audio));entry.set("subtitle",util::Json::integer(choice.subtitle));next.push(std::move(entry));
    auto data=next.dump();return data.size()<=2*1024*1024&&storage.write("emby-playback-choices.json",data);
}
}
