#include "watch_together/emby_resolver.h"
#include "util/strutil.h"
#include <algorithm>
#include <set>
namespace watch_together {
namespace {
bool stopped(const Cancelled& c){return c&&c();}
bool safe_id(const std::string& id){return !id.empty()&&id.size()<=512&&id.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_")==std::string::npos;}
bool conflict(const owp::IdMap& a,const owp::IdMap& b){
    for(const auto& [key,value]:a)for(const auto& [k,v]:b)if(key==k&&key!="plex"&&value!=v)return true;
    return false;
}
bool shares(const owp::IdMap& a,const owp::IdMap& b){
    for(const auto& id:a)if(std::find(b.begin(),b.end(),id)!=b.end())return true;
    return false;
}
bool identity(const owp::IdMap& wanted,const provider::MediaItem& local){
    const auto ids=catalogue_ids(local);return shares(wanted,ids)&&!conflict(wanted,ids);
}
}
Copy emby_copy(const emby::DirectPlayback& playback){
    return {playback.item.source.server,playback.item,{},playback.media_source_id,playback.duration_ms,playback.size_bytes};
}
std::optional<owp::Media> describe_emby(provider::Catalog& catalog,const Copy& copy,Cancelled cancel){
    if(stopped(cancel)||!copy.is_emby()||!catalog.owns(copy.item.ref(),provider::Resource::Item))return {};
    std::optional<provider::MediaItem> series;
    if(copy.item.type=="episode"&&safe_id(copy.item.grandparent_rating_key)){
        auto result=catalog.item({copy.item.source,provider::Resource::Item,copy.item.grandparent_rating_key},cancel);
        if(result&&result->type=="show"&&result->source==copy.item.source)series=std::move(*result);
    }
    if(stopped(cancel))return {};
    return describe(copy,series);
}
util::Result<std::vector<Copy>> resolve_emby(provider::Catalog& catalog,const owp::Media& media,Cancelled cancel){
    using R=util::Result<std::vector<Copy>>;
    if(catalog.scope().kind!=provider::Kind::Emby||!catalog.scope().valid())return R::fail("Invalid Emby connection");
    std::vector<Copy> result;std::set<std::string> seen,items;bool failed=false;
    const bool episode=media.kind=="episode";
    if(media.kind!="movie"&&!episode)return R::ok({});
    auto add=[&](const provider::Ref& ref,bool same_server,const std::string& series_key,const std::string& preferred){
        if(stopped(cancel)||result.size()>=256||!catalog.owns(ref,provider::Resource::Item)||!safe_id(ref.id)||!items.insert(ref.id).second)return;
        auto files=emby::room_files(catalog,ref,cancel);
        if(!files){failed=true;return;}
        const auto& item=files->item;
        if(item.ref()!=ref||item.type!=media.kind||conflict(media.ids,catalogue_ids(item)))return;
        if(episode){
            if(!series_key.empty()&&(item.grandparent_rating_key!=series_key||!item.episode_numbers_known))return;
            if(item.episode_numbers_known&&((media.season&&item.parent_index!=*media.season)||(media.episode&&item.index!=*media.episode)))return;
        }
        if(!same_server&&series_key.empty()&&!identity(media.ids,item))return;
        if(!preferred.empty())std::stable_partition(files->files.begin(),files->files.end(),[&](const auto& f){return f.source_id==preferred;});
        for(const auto& f:files->files){
            Copy copy{catalog.scope().server,item,{},f.source_id,f.duration_ms,f.size_bytes};
            if(result.size()<256&&seen.insert(copy.ref()).second)result.push_back(std::move(copy));
        }
    };
    // An exact same-server hint is useful for titles with no external ID. It
    // is still resolved and verified using this user's authenticated catalog.
    if(media.ext){const auto& hint=media.ext->get("app.webzy-emby");auto key=hint.get("item").as_string();
        if(hint.get("server").as_string()==catalog.scope().server&&safe_id(key))add({catalog.scope(),provider::Resource::Item,key},true,{},hint.get("version").as_string());}
    if(stopped(cancel))return R::fail("cancelled");
    // Bounded search. Cross-server/provider matches must share an external ID;
    // title-only matches are deliberately not admitted for Emby.
    auto search=[&](const std::string& query){return catalog.search(query,50,cancel);};
    std::set<std::string> hydrated;
    if(!episode||!media.ids.empty()){
        auto rows=search(media.title);if(!rows)failed=true;
        else for(const auto& hub:*rows)for(const auto& row:hub.items){
            if(stopped(cancel))return R::fail("cancelled");
            if(row.type==media.kind&&identity(media.ids,row))add(row.ref(),false,{},{});
        }
    }
    if(episode&&media.series&&media.season&&media.episode&&!media.series->ids.empty()){
        auto rows=search(media.series->title);if(!rows)failed=true;
        else for(const auto& hub:*rows)for(const auto& row:hub.items){
            if(stopped(cancel))return R::fail("cancelled");
            if(row.type!="show"||!identity(media.series->ids,row)||!catalog.owns(row.ref(),provider::Resource::Item)||!hydrated.insert(row.rating_key).second||hydrated.size()>20)continue;
            auto children=catalog.child_items(row.ref(),cancel);if(!children){failed=true;continue;}
            auto take=[&](const provider::MediaItem& e){if(e.type=="episode"&&e.episode_numbers_known&&e.parent_index==*media.season&&e.index==*media.episode&&e.grandparent_rating_key==row.rating_key)add(e.ref(),false,row.rating_key,{});};
            for(const auto& child:*children){
                if(stopped(cancel))return R::fail("cancelled");
                if(child.type=="episode"){take(child);continue;}
                if(child.type!="season"||!child.index_known||child.index!=*media.season||!catalog.owns(child.ref(),provider::Resource::Item))continue;
                auto episodes=catalog.child_items(child.ref(),cancel);if(!episodes){failed=true;continue;}for(const auto& e:*episodes){if(stopped(cancel))return R::fail("cancelled");take(e);}
            }
        }
    }
    if(stopped(cancel))return R::fail("cancelled");
    if(result.empty()&&failed)return R::fail("Emby room lookup incomplete");
    return R::ok(std::move(result));
}
}
