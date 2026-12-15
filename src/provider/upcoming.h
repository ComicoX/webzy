// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "provider/watchlist.h"
#include "plex/plex_tv.h"
#include "platform/portable.h"

namespace provider::upcoming {
enum class Kind { Release, Theatrical, Digital, Physical, Premiere, Episode };
struct Event {
    MediaItem media; // movie or parent series; no invented provider resource
    std::string day, episode_title, summary;
    Kind kind=Kind::Release;
    int season=0, episode=0;
    bool cloud=false; // only actual Plex cloud results can be opened as such
    std::set<std::string> sources;
    std::vector<std::string> aliases; // merged catalog identities, not routing IDs
};
struct Result { std::vector<Event> events; bool incomplete=false; std::map<std::string,std::vector<size_t>> day_index; };
inline std::string today(){
    const auto now=std::time(nullptr);std::tm local{};char text[16]{};
    if(platform::local_time(&now,&local)&&std::strftime(text,sizeof(text),"%Y-%m-%d",&local)==10)return text;
    return watchlist::today();
}
inline std::string plus_days(const std::string& day,int n){
    if(watchlist::date(day)!=day||day.size()!=10)return {};
    using namespace std::chrono;
    auto d=year_month_day{sys_days{year{std::stoi(day.substr(0,4))}/month{unsigned(std::stoi(day.substr(5,2)))}/std::chrono::day{unsigned(std::stoi(day.substr(8,2)))}}+days(n)};
    auto two=[](unsigned x){auto s=std::to_string(x);if(x<10)s.insert(s.begin(),'0');return s;};
    return std::to_string(int(d.year()))+"-"+two(unsigned(d.month()))+"-"+two(unsigned(d.day()));
}
inline bool in_range(const std::string& stamp,const std::string& from,const std::string& to){const auto d=watchlist::date(stamp);return !d.empty()&&d>=from&&d<=to;}
inline bool movie(const Event& e){return e.media.type=="movie";}
inline std::string label(const Event& e){
    switch(e.kind){
    case Kind::Release:return "Release";
    case Kind::Theatrical:return "Theatrical release";
    case Kind::Digital:return "Digital release";
    case Kind::Physical:return "Physical release";
    case Kind::Premiere:return "Series premiere";
    case Kind::Episode:{
        // Avoid GCC 12 ARM's overlapping-copy diagnostic for literal + temporary string.
        std::string result{"S"};
        result.append(std::to_string(e.season));
        result.append(" E");
        result.append(std::to_string(e.episode));
        return result;
    }
    }
    return {};
}
inline bool same_event(const Event& a,const Event& b){
    if(a.day!=b.day||a.media.type!=b.media.type)return false;
    const bool premiere=(a.kind==Kind::Premiere&&b.kind==Kind::Episode&&b.season==1&&b.episode==1)||(b.kind==Kind::Premiere&&a.kind==Kind::Episode&&a.season==1&&a.episode==1);
    if(!premiere&&(a.season!=b.season||a.episode!=b.episode||!(a.kind==b.kind||(a.kind==Kind::Release&&b.kind==Kind::Theatrical)||(b.kind==Kind::Release&&a.kind==Kind::Theatrical))))return false;
    const auto aa=a.aliases.empty()?plex::catalog_ids(a.media,a.cloud):a.aliases;
    const auto bb=b.aliases.empty()?plex::catalog_ids(b.media,b.cloud):b.aliases;
    bool matched=(a.media.ref().valid()&&a.media.ref()==b.media.ref())||(a.cloud&&b.cloud&&!a.media.rating_key.empty()&&a.media.rating_key==b.media.rating_key);
    for(const auto& x:aa)for(const auto& y:bb){
        if(x==y)matched=true;
        const auto p=x.find("://"),q=y.find("://");
        if(p!=x.npos&&q!=y.npos&&x.substr(0,p)==y.substr(0,q)&&x!=y)return false;
    }
    return matched;
}
// Do not match on title, guess episode numbers, or collapse different release types/dates.
inline void add(Result& out,Event event,const std::string& from,const std::string& to){
    event.day=watchlist::date(event.day);
    if(!in_range(event.day,from,to)||event.media.title.empty()||(event.media.type!="movie"&&event.media.type!="show")||(event.kind==Kind::Episode&&(event.season<=0||event.episode<=0)))return;
    if(event.media.title.size()>512)return;
    if(event.episode_title.size()>512)event.episode_title.clear();
    if(event.summary.size()>8192)event.summary.clear();
    if(event.aliases.empty())event.aliases=plex::catalog_ids(event.media,event.cloud);
    if(out.day_index.empty()&&!out.events.empty())for(size_t n=0;n<out.events.size();++n)out.day_index[out.events[n].day].push_back(n);
    auto& indices=out.day_index[event.day];
    const auto found=std::find_if(indices.begin(),indices.end(),[&](size_t n){return same_event(out.events[n],event);});
    if(found!=indices.end()){
        auto it=out.events.begin()+*found;
        it->sources.insert(event.sources.begin(),event.sources.end());
        if(it->kind==Kind::Release&&event.kind==Kind::Theatrical)it->kind=event.kind;
        if(it->kind==Kind::Premiere&&event.kind==Kind::Episode){it->kind=event.kind;it->season=event.season;it->episode=event.episode;}
        for(const auto& alias:event.aliases)if(std::find(it->aliases.begin(),it->aliases.end(),alias)==it->aliases.end())it->aliases.push_back(alias);
        if(it->episode_title.empty())it->episode_title=std::move(event.episode_title);
        if(it->summary.empty())it->summary=std::move(event.summary);
        if((!it->media.ref().valid()&&event.media.ref().valid())||(!it->media.ref().valid()&&!it->cloud&&event.cloud)){it->media=std::move(event.media);it->cloud=event.cloud;}
        return;
    }
    if(out.events.size()>=2000){out.incomplete=true;return;}
    indices.push_back(out.events.size());out.events.push_back(std::move(event));
}
inline Event release(MediaItem item,std::string source,bool cloud=false){
    Event e;e.day=item.release_date;e.summary=item.summary;e.kind=item.type=="show"?Kind::Premiere:Kind::Release;e.media=std::move(item);e.cloud=cloud;e.sources.insert(std::move(source));return e;
}
inline Event episode(MediaItem show,const MediaItem& ep,std::string source,bool cloud=false){
    Event e;e.media=std::move(show);e.day=ep.release_date;e.episode_title=ep.title;e.summary=ep.summary;e.kind=Kind::Episode;e.season=ep.parent_index_known?ep.parent_index:0;e.episode=ep.index_known?ep.index:0;e.cloud=cloud;e.sources.insert(std::move(source));return e;
}
inline void sort(Result& out){out.day_index.clear();std::stable_sort(out.events.begin(),out.events.end(),[](const auto& a,const auto& b){return std::tuple(a.day,util::lowercase_trimmed(a.media.title),a.season,a.episode,a.kind)<std::tuple(b.day,util::lowercase_trimmed(b.media.title),b.season,b.episode,b.kind);});}
Result plex_dates(plex::PlexTv tv,const std::string& token,const std::shared_ptr<Catalog>& catalog,const std::string& from,const std::string& to,net::Cancelled);
Result emby_dates(const std::shared_ptr<Catalog>& catalog,const std::string& from,const std::string& to,net::Cancelled);
Result arr_dates(net::IHttpClient&,arr::Service,const arr::Connection&,const std::string& from,const std::string& to,net::Cancelled);
Result seerr_dates(net::IHttpClient&,const arr::Connection&,const std::string& from,const std::string& to,net::Cancelled);
}
