#pragma once

#include "provider/catalog.h"
#include "plex/catalog_identity.h"
#include "util/strutil.h"
#include <algorithm>
#include <map>
#include <set>

namespace provider {
// Cross-provider identity must be a shared external identifier, not a local ID
// or a title. Conflicting IDs and ambiguous editions remain separate entries.
inline std::vector<std::string> external_ids(const MediaItem& item) {
    auto ids=plex::catalog_ids(item,false);
    std::erase_if(ids,[](const auto& id){return !id.starts_with("imdb://")&&!id.starts_with("tmdb://")&&!id.starts_with("tvdb://");});
    return ids;
}
inline bool same_external_title(const MediaItem& a,const MediaItem& b) {
    if(a.type!=b.type)return false;
    auto aa=external_ids(a),bb=external_ids(b);
    bool match=false;
    for(const auto& x:aa)for(const auto& y:bb){
        if(x==y)match=true;
        else if(x.substr(0,x.find("://"))==y.substr(0,y.find("://")))return false;
    }
    return match;
}
struct MergedLibrary {
    std::vector<MediaItem> items;
    std::map<std::string,Ref> alternatives;
    std::string warning;
};
inline MergedLibrary merge_libraries(std::vector<MediaItem> plex_items,std::vector<MediaItem> emby_items) {
    MergedLibrary result;
    std::set<std::string> seen;
    std::map<std::string,std::vector<size_t>> index;
    for(auto& item:plex_items){
        if(!item.ref().valid()||item.source.kind!=Kind::Plex||!seen.insert(item.ref().key()).second)continue;
        for(const auto& id:external_ids(item))index[item.type+":"+id].push_back(result.items.size());
        result.items.push_back(std::move(item));
    }
    std::vector<std::optional<size_t>> matches(emby_items.size());
    std::map<size_t,int> count;
    for(size_t n=0;n<emby_items.size();++n){
        auto& item=emby_items[n];if(!item.ref().valid()||item.source.kind!=Kind::Emby||!seen.insert(item.ref().key()).second){item.rating_key.clear();continue;}
        std::set<size_t> candidates;
        for(const auto& id:external_ids(item))if(auto it=index.find(item.type+":"+id);it!=index.end())for(auto i:it->second)if(same_external_title(result.items[i],item))candidates.insert(i);
        if(candidates.size()==1){matches[n]=*candidates.begin();++count[*matches[n]];}
    }
    for(size_t n=0;n<emby_items.size();++n){
        auto& item=emby_items[n];if(item.rating_key.empty())continue;
        if(matches[n]&&count[*matches[n]]==1)result.alternatives.emplace(result.items[*matches[n]].ref().key(),item.ref());
        else result.items.push_back(std::move(item));
    }
    return result;
}
inline MergedLibrary collect_library(const std::shared_ptr<Catalog>& catalog,const std::string& type,net::Cancelled cancelled={}) {
    constexpr int page_size=100,max_items=20000,max_pages=512;
    std::string warning;
    auto collect=[&](const std::shared_ptr<Catalog>& cat){
        std::vector<MediaItem> items;if(!cat)return items;
        auto incomplete=[&]{if(!warning.empty())warning+=" · ";warning+=std::string(cat->scope().kind==Kind::Plex?"Plex":"Emby")+" library incomplete";};
        if(cancelled&&cancelled())return items;
        auto libs=cat->libraries();if(!libs){incomplete();return items;}
        int requests=0;std::set<std::string> all_seen;
        bool failed=false;
        for(const auto& lib:*libs){
            if(lib.type!=type&&lib.type!="mixed")continue;
            if(!cat->owns(lib.ref(),Resource::Library)){failed=true;continue;}
            int offset=0;std::set<std::string> page_seen;
            for(;;){
                if(cancelled&&cancelled())return items;
                if(++requests>max_pages||items.size()>=max_items){incomplete();return items;}
                util::Params q;if(cat->scope().kind==Kind::Plex)q.emplace_back("includeGuids","1");
                auto page=cat->library_page(lib.ref(),offset,page_size,q);
                if(!page||page->items.size()>page_size||page->total<0){failed=true;break;}
                if(page->items.empty()){if(offset<page->total)failed=true;break;}
                bool repeated=false;
                for(auto& item:page->items){
                    if(!cat->owns(item.ref(),Resource::Item)||!page_seen.insert(item.rating_key).second){repeated=true;break;}
                    if(item.type!=type||!all_seen.insert(item.rating_key).second)continue;
                    // Details are hydrated when opened; do not retain large stream/extra payloads for a merged grid.
                    item.parts.clear();item.versions.clear();item.extras.clear();item.people.clear();item.chapters.clear();item.markers.clear();
                    items.push_back(std::move(item));
                    if(items.size()>=max_items){incomplete();return items;}
                }
                if(repeated){failed=true;break;}
                offset+=int(page->items.size());if(offset>=page->total)break;
            }
        }
        if(failed)incomplete();
        return items;
    };
    auto items=collect(catalog);
    MergedLibrary result;result.items=std::move(items);result.warning=std::move(warning);return result;
}
inline MergedLibrary combine_libraries(MergedLibrary p,MergedLibrary e) {
    auto result=merge_libraries(std::move(p.items),std::move(e.items));
    result.warning=std::move(p.warning);
    if(!e.warning.empty()){if(!result.warning.empty())result.warning+=" · ";result.warning+=e.warning;}
    return result;
}
inline void sort_merged(std::vector<MediaItem>& items,const std::string& sort) {
    // Keep sorting deterministic for equal titles.
    std::stable_sort(items.begin(),items.end(),[&](const auto& a,const auto& b){
        if(sort=="addedAt:desc"&&a.added_at!=b.added_at)return a.added_at>b.added_at;
        if(sort=="year:desc"&&a.year!=b.year)return a.year>b.year;
        if(sort=="year:asc"&&a.year!=b.year)return a.year<b.year;
        auto x=util::lowercase_trimmed(a.pretty_title()),y=util::lowercase_trimmed(b.pretty_title());
        if(x!=y)return sort=="titleSort:desc"?x>y:x<y;
        return a.ref().key()<b.ref().key();
    });
}
// Only within an already confirmed matching series. A duplicate season/episode
// number or conflicting external identity is not a safe playback alternative.
inline util::Result<std::optional<Ref>> matching_episode(Catalog& catalog,const Ref& show,const MediaItem& episode,net::Cancelled cancel={}) {
    using R=util::Result<std::optional<Ref>>;
    if(!catalog.owns(show,Resource::Item)||!episode.episode_numbers_known)return R::ok({});
    auto seasons=catalog.child_items(show,cancel);if(!seasons)return R::fail(seasons.error);
    std::optional<Ref> match;
    auto consider=[&](const MediaItem& e){
        if(e.type!="episode"||!e.episode_numbers_known||e.index!=episode.index||e.parent_index!=episode.parent_index||!catalog.owns(e.ref(),Resource::Item)||e.grandparent_rating_key!=show.id)return true;
        auto a=external_ids(episode),b=external_ids(e);
        for(const auto& x:a)for(const auto& y:b)if(x.substr(0,x.find("://"))==y.substr(0,y.find("://"))&&x!=y)return true;
        if(match)return false;
        match=e.ref();return true;
    };
    std::optional<Ref> season;
    for(const auto& s:*seasons){
        if(s.type=="episode"){if(!consider(s))return R::ok({});}
        else if(s.type=="season"&&s.index_known&&s.index==episode.parent_index&&catalog.owns(s.ref(),Resource::Item)){if(season)return R::ok({});season=s.ref();}
    }
    if(season){auto episodes=catalog.child_items(*season,cancel);if(!episodes)return R::fail(episodes.error);for(const auto& e:*episodes)if(!consider(e))return R::ok({});}
    return R::ok(match);
}
} // namespace provider
