// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "app/storage.h"
#include "provider/identity.h"
#include <algorithm>
#include <vector>

namespace app {
struct Bookmark {int64_t position=0;std::string title;};
// Device-local, exact server/profile/item identity. Never persist URLs or credentials.
class Bookmarks {
public:
    static constexpr const char* filename="playback-bookmarks.json";
    static constexpr size_t per_item=64, total=4096, bytes=2*1024*1024;
    static std::string key(const provider::Ref& ref,const std::string& type){
        if(!ref.valid()||ref.resource!=provider::Resource::Item||(type!="movie"&&type!="episode"))return {};
        auto j=util::Json::array();j.push(util::Json::string(ref.key()));j.push(util::Json::string(type));return j.dump();
    }
    static std::vector<Bookmark> load(Storage& storage,const std::string& key){
        std::vector<Bookmark> out;if(key.empty())return out;
        const auto all=read(storage);if(!all)return out;
        for(const auto& j:all->items())if(j.get("key").as_string()==key&&j.get("position").is_integer()){
            auto at=j.get("position").as_int(-1);auto title=j.get("title").as_string();
            if(at<0||!valid_title(title)||out.size()>=per_item)continue;
            if(std::none_of(out.begin(),out.end(),[&](const auto& b){return b.position==at;}))out.push_back({at,std::move(title)});
        }
        std::sort(out.begin(),out.end(),[](const auto& a,const auto& b){return a.position<b.position;});return out;
    }
    static bool valid_title(const std::string& name){return !name.empty()&&name.size()<=160&&name.find_first_not_of(' ')!=std::string::npos&&std::none_of(name.begin(),name.end(),[](unsigned char c){return c<32||c==127;})&&util::parse_json(util::Json::string(name).dump()).has_value();}
    static bool save(Storage& storage,const std::string& key,const std::vector<Bookmark>& rows){
        if(key.empty()||rows.size()>per_item)return false;
        auto all=read(storage);if(!all)return false;auto next=util::Json::array();
        for(const auto& j:all->items())if(j.get("key").as_string()!=key)next.push(j);
        std::vector<int64_t> seen;
        for(const auto& b:rows){if(b.position<0||!valid_title(b.title)||std::find(seen.begin(),seen.end(),b.position)!=seen.end())return false;seen.push_back(b.position);auto j=util::Json::object();j.set("key",util::Json::string(key));j.set("position",util::Json::integer(b.position));j.set("title",util::Json::string(b.title));next.push(std::move(j));}
        auto data=next.dump();return next.size()<=total&&data.size()<=bytes&&storage.write(filename,data);
    }
private:
    static std::optional<util::Json> read(Storage& storage){auto text=storage.read(filename);if(!text)return util::Json::array();if(text->size()>bytes)return {};auto j=util::parse_json(*text);if(!j||!j->is_array()||j->size()>total)return {};return j;}
};
}
