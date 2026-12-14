#pragma once
#include "provider/merged.h"
#include "arr/status.h"
#include "seerr/client.h"
#include <chrono>
#include <tuple>

namespace provider::watchlist {
inline std::string key(const MediaItem& m){return m.source.legacy_plex()?"cloud:"+m.rating_key:m.ref().key();}
inline std::string date(const std::string& s){
    if(s.size()<10||s[4]!='-'||s[7]!='-')return {};
    for(size_t i=0;i<10;++i)if(i!=4&&i!=7&&(s[i]<'0'||s[i]>'9'))return {};
    using namespace std::chrono;
    const year_month_day d{year{std::stoi(s.substr(0,4))},month{unsigned(std::stoi(s.substr(5,2)))},day{unsigned(std::stoi(s.substr(8,2)))}};
    return d.ok()&&int(d.year())>0?s.substr(0,10):std::string{};
}
inline std::string today(){using namespace std::chrono;const year_month_day d{floor<days>(system_clock::now())};auto two=[](unsigned n){return (n<10?std::string("0"):std::string{})+std::to_string(n);};return std::to_string(int(d.year()))+"-"+two(unsigned(d.month()))+"-"+two(unsigned(d.day()));}
struct Local { bool known=false, present=false; int episodes=0; int64_t added=0; };
using Inventory=std::map<std::string,Local>;
// One bounded catalog scan per media type, never one remote search per poster.
inline unsigned id_mask(const std::vector<std::string>& ids){
    unsigned mask=0;for(const auto& id:ids){if(id.starts_with("plex://"))mask|=1;else if(id.starts_with("tmdb://"))mask|=2;else if(id.starts_with("tvdb://"))mask|=4;else if(id.starts_with("imdb://"))mask|=8;}return mask;
}
inline Inventory resolve(const std::shared_ptr<Catalog>& plex,const std::vector<MediaItem>& titles,net::Cancelled stop={}){
    Inventory out;
    for(const auto& item:titles)if(item.source.valid())out[key(item)]={item.playable()||item.leaf_count>0,item.playable()||item.leaf_count>0,item.leaf_count,item.added_at};
    if(!plex)return out;
    for(const std::string& type:{std::string("movie"),std::string("show")}){
        if(std::none_of(titles.begin(),titles.end(),[&](const auto& m){return m.source.legacy_plex()&&m.type==type;}))continue;
        auto collected=collect_library(plex,type,stop);
        const bool complete=collected.warning.empty()&&!(stop&&stop());
        std::map<std::string,std::vector<const MediaItem*>> by_id;
        std::set<unsigned> masks;
        for(const auto& local:collected.items){const auto ids=plex::catalog_ids(local,false);masks.insert(id_mask(ids));for(const auto& id:ids)by_id[id].push_back(&local);}
        for(const auto& item:titles){
            if(!item.source.legacy_plex()||item.type!=type)continue;
            const auto ids=plex::catalog_ids(item,true);Local local;
            const auto mask=id_mask(ids);
            local.known=complete&&mask&&std::all_of(masks.begin(),masks.end(),[mask](unsigned m){return (m&mask)!=0;});
            bool matched=false;
            for(const auto& id:ids)if(auto it=by_id.find(id);it!=by_id.end())for(const auto* candidate:it->second){
                // Reject conflicting external IDs even when a different ID matches.
                auto a=external_ids(item),b=external_ids(*candidate);bool conflict=false;
                for(const auto& x:a)for(const auto& y:b)if(x.substr(0,x.find("://"))==y.substr(0,y.find("://"))&&x!=y)conflict=true;
                if(conflict)continue;
                matched=true;local.present|=type=="movie"||candidate->leaf_count>0;
                local.episodes=std::max(local.episodes,candidate->leaf_count);local.added=std::max(local.added,candidate->added_at);
            }
            // An empty/unknown show inventory is not evidence that episodes can be played.
            if(matched)local.known=local.present;
            out[key(item)]=local;
        }
    }
    return out;
}
struct State {
    bool available=false,partial=false,downloading=false,requested=false,upcoming=false,missing=false;
    std::optional<double> progress;
    std::string release;
    int64_t added=0;
    bool matches(const std::string& filter)const{
        if(filter.empty())return true;
        if(filter=="available")return available&&!partial;
        if(filter=="partial")return partial;
        if(filter=="downloading")return downloading;
        if(filter=="requested")return requested;
        if(filter=="upcoming")return upcoming;
        if(filter=="missing")return missing;
        if(filter=="unknown")return !available&&!partial&&!downloading&&!requested&&!upcoming&&!missing;
        return false;
    }
    std::string label()const{
        if(downloading)return "Acquiring";
        if(partial)return "Partially available";
        if(available)return "Available";
        if(requested)return "Requested";
        if(upcoming)return "Upcoming";
        if(missing)return "Missing";
        return "Availability unknown";
    }
};
inline State classify(const MediaItem& item,const Local& local,const arr::Entry* acquisition,seerr::MediaStatus seerr_status,const std::string& now){
    State s;s.available=local.present;s.added=local.present?local.added:0;s.release=date(item.release_date);
    if(acquisition){s.downloading=acquisition->status.downloading;if(s.downloading)s.progress=acquisition->status.fraction;}
    s.partial=item.type=="show"&&local.present&&(acquisition&&acquisition->expected_episodes>0?acquisition->expected_episodes>local.episodes:seerr_status.status==4);
    s.requested=seerr_status.requested;
    s.upcoming=(!s.release.empty()&&s.release>now)||(acquisition&&item.type=="show"&&!date(acquisition->next_airing).empty()&&date(acquisition->next_airing)>now);
    if(s.release.empty()&&acquisition&&item.type=="movie"){s.release=date(acquisition->next_airing);s.upcoming=!s.release.empty()&&s.release>now;}
    const bool released=!s.release.empty()&&s.release<=now;
    s.missing=local.known&&!local.present&&!s.downloading&&!s.requested&&released;
    return s;
}
inline void sort(std::vector<MediaItem>& items,const std::map<std::string,State>& states,const std::string& order){
    if(order!="availableAt"&&order!="download"&&order!="release"&&order!="watchlist"){sort_merged(items,order);return;}
    std::stable_sort(items.begin(),items.end(),[&](const auto& a,const auto& b){
        const auto& x=states.at(key(a));const auto& y=states.at(key(b));
        if(order=="watchlist"){
            if(a.watchlisted_at!=b.watchlisted_at)return a.watchlisted_at>b.watchlisted_at;
            // The Plex request explicitly sorts by watchlistedAt. Retain its order
            // if individual timestamps are omitted; do not substitute file-added dates.
            if(a.source.legacy_plex()!=b.source.legacy_plex())return a.source.legacy_plex();
            if(a.source.legacy_plex())return false;
        }
        if(order=="availableAt"&&x.added!=y.added)return x.added>y.added;
        if(order=="download"&&x.progress!=y.progress)return x.progress>y.progress;
        if(order=="release"&&x.release!=y.release){if(x.release.empty())return false;if(y.release.empty())return true;return x.release>y.release;}
        return std::make_tuple(util::lowercase_trimmed(a.pretty_title()),key(a))<std::make_tuple(util::lowercase_trimmed(b.pretty_title()),key(b));
    });
}
}
