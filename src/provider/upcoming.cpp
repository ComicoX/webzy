// SPDX-License-Identifier: GPL-3.0-or-later
#include "provider/upcoming.h"
#include "emby/auth.h"
#include "util/strutil.h"

namespace provider::upcoming {
namespace {
net::Cancelled bounded(net::Cancelled cancel,int seconds){const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(seconds);return [cancel=std::move(cancel),deadline]{return (cancel&&cancel())||std::chrono::steady_clock::now()>=deadline;};}
int id(const util::Json& j){return j.is_integer()&&j.as_int()>0&&j.as_int()<=2147483647?int(j.as_int()):0;}
void external(MediaItem& m,const util::Json& j){
    if(auto n=id(j.get("tmdbId")))m.guids.push_back("tmdb://"+std::to_string(n));
    if(m.type=="show")if(auto n=id(j.get("tvdbId")))m.guids.push_back("tvdb://"+std::to_string(n));
    auto imdb=j.get("imdbId").as_string();if(imdb.starts_with("tt")&&imdb.size()>2&&imdb.size()<33&&imdb.find_first_not_of("0123456789",2)==imdb.npos)m.guids.push_back("imdb://"+imdb);
}
std::string plex_key(const MediaItem& m){
    const auto prefix="plex://"+m.type+"/";
    for(const auto& guid:plex::catalog_ids(m,m.source.legacy_plex()))if(guid.starts_with(prefix)){
        auto key=guid.substr(prefix.size());if(key.size()==24&&key.find_first_not_of("0123456789abcdefABCDEF")==key.npos)return key;
    }return {};
}
std::optional<util::Json> service_get(net::IHttpClient& http,const arr::Connection& c,const std::string& path,net::Cancelled stop){
    if(!c.configured()||arr::normalize_url(c.url)!=std::optional<std::string>(c.url)||!arr::valid_key(c.key)||(stop&&stop()))return {};
    net::HttpRequest req;req.url=c.url+path;req.headers={{"Accept","application/json"},{"X-Api-Key",c.key}};req.follow_redirects=false;req.https_only=c.url.starts_with("https://");req.timeout_ms=5000;req.max_body_bytes=8*1024*1024;req.cancelled=stop;
    auto res=http.send(req);if(!res.ok()||res.body.size()>req.max_body_bytes||(stop&&stop()))return {};return util::parse_json(res.body);
}
}
Result plex_dates(plex::PlexTv tv,const std::string& token,const std::shared_ptr<Catalog>& catalog,const std::string& from,const std::string& to,net::Cancelled cancelled){
    Result out;auto stop=bounded(std::move(cancelled),60);std::vector<std::pair<MediaItem,bool>> shows;std::set<std::string> seen_shows;
    auto ingest=[&](MediaItem item,bool cloud,bool track){
        if(item.type!="movie"&&item.type!="show")return;
        if(in_range(item.release_date,from,to))add(out,release(item,"Plex",cloud),from,to);
        if(track&&item.type=="show")if(auto key=plex_key(item);!key.empty()&&seen_shows.insert(key).second)shows.emplace_back(std::move(item),cloud);
    };
    std::set<std::string> seen;
    int offset=0;
    for(int page=0;page<40&&!stop();++page){
        auto result=tv.watchlist(token,offset);if(!result||result->items.size()>25||result->total<0){out.incomplete=true;break;}
        bool repeat=false;for(auto& item:result->items){if(item.rating_key.empty()||!seen.insert(item.rating_key).second){repeat=true;break;}ingest(std::move(item),true,true);}
        if(repeat){out.incomplete=true;break;}
        offset+=int(result->items.size());if(offset>=result->total)break;
        if(result->items.empty()||page==39){out.incomplete=true;break;}
    }
    if(!stop()){
        auto hubs=tv.discover(token,false);if(!hubs)out.incomplete=true;
        else{
            int requests=0;
            for(auto& hub:*hubs){
                if(stop())break;
                const auto name=util::lowercase_trimmed(hub.identifier+" "+hub.title);
                const bool upcoming=name.find("upcoming")!=name.npos||name.find("coming soon")!=name.npos;
                for(auto& item:hub.items)ingest(std::move(item),true,false);
                if(upcoming&&!hub.page_path.empty()){
                    int start=hub.page_offset;
                    for(int n=0;n<3&&!stop()&&requests<12;++n,++requests){
                        auto p=tv.discover_page(token,hub.page_path,start,hub.page_params);if(!p){out.incomplete=true;break;}
                        start+=int(p->items.size());for(auto& item:p->items)ingest(std::move(item),true,false);
                        if(p->items.empty()||start>=p->total)break;
                        if(n==2)out.incomplete=true;
                    }
                }
            }
        }
    }
    // Prioritize saved series, then recently watched local series. Never send local PMS IDs to the cloud.
    if(catalog&&!stop()){
        auto scan_stop=bounded(stop,12);auto library=collect_library(catalog,"show",scan_stop);if(!library.warning.empty()||scan_stop())out.incomplete=true;
        std::stable_sort(library.items.begin(),library.items.end(),[](const auto& a,const auto& b){return std::tuple(a.last_viewed_at,a.added_at)>std::tuple(b.last_viewed_at,b.added_at);});
        for(auto& item:library.items)ingest(std::move(item),false,true);
    }
    if(shows.size()>48){shows.resize(48);out.incomplete=true;}
    for(auto& [show,cloud]:shows){
        if(stop())break;
        const auto key=plex_key(show);std::vector<MediaItem> seasons;
        std::set<std::string> season_keys;
        int start=0;
        for(int p=0;p<5&&!stop();++p){
            auto page=tv.cloud_children(token,key,start,stop);if(!page){out.incomplete=true;break;}
            bool repeated=false;for(auto& s:page->items){if(s.rating_key.empty()||!season_keys.insert(s.rating_key).second){repeated=true;break;}if(s.type=="season"&&s.index_known&&s.index>0&&(s.parent_rating_key.empty()||s.parent_rating_key==key))seasons.push_back(std::move(s));}
            if(repeated){out.incomplete=true;break;}
            start+=int(page->items.size());if(start>=page->total)break;if(p==4)out.incomplete=true;
        }
        std::stable_sort(seasons.begin(),seasons.end(),[](const auto& a,const auto& b){return a.index>b.index;});
        // Last two regular seasons plus explicitly future-dated older seasons.
        for(size_t n=0;n<seasons.size()&&!stop();++n){
            const auto& season=seasons[n];if(n>=2&&!in_range(season.release_date,from,to))continue;
            std::set<std::string> eps;int pos=0;
            for(int p=0;p<5&&!stop();++p){
                auto page=tv.cloud_children(token,season.rating_key,pos,stop);if(!page){out.incomplete=true;break;}
                bool repeated=false;for(auto& ep:page->items){
                    if(ep.rating_key.empty()||!eps.insert(ep.rating_key).second){repeated=true;break;}
                    if(ep.type!="episode"||(!ep.parent_rating_key.empty()&&ep.parent_rating_key!=season.rating_key)||(!ep.grandparent_rating_key.empty()&&ep.grandparent_rating_key!=key)||(ep.parent_index_known&&ep.parent_index!=season.index))continue;
                    ep.parent_index=season.index;ep.parent_index_known=true;add(out,episode(show,ep,"Plex",cloud),from,to);
                }
                if(repeated){out.incomplete=true;break;}pos+=int(page->items.size());if(pos>=page->total)break;if(p==4)out.incomplete=true;
            }
        }
    }
    out.incomplete|=stop();sort(out);return out;
}
Result emby_dates(const std::shared_ptr<Catalog>& catalog,const std::string& from,const std::string& to,net::Cancelled cancelled){
    Result out;if(!catalog)return out;auto stop=bounded(std::move(cancelled),30);
    auto eps=emby::upcoming(*catalog,stop);if(!eps)out.incomplete=true;
    else{
        // Verify series in the authenticated catalog before making any navigable target.
        std::map<std::string,MediaItem> shows;
        for(const auto& ep:*eps){
            if(stop())break;
            if(!in_range(ep.release_date,from,to)||ep.grandparent_rating_key.empty()||ep.grandparent_title.empty())continue;
            auto it=shows.find(ep.grandparent_rating_key);
            if(it==shows.end()){
                MediaItem show;show.type="show";show.title=ep.grandparent_title;
                if(shows.size()<60){auto result=catalog->item({catalog->scope(),Resource::Item,ep.grandparent_rating_key},stop);if(result&&result->type=="show"&&result->rating_key==ep.grandparent_rating_key&&catalog->owns(result->ref(),Resource::Item))show=std::move(*result);else out.incomplete=true;}
                else out.incomplete=true;
                // No fabricated source reference on failure; retain the genuine schedule title.
                it=shows.emplace(ep.grandparent_rating_key,std::move(show)).first;
            }
            add(out,episode(it->second,ep,"Emby"),from,to);
        }
    }
    if(!stop()){
        auto saved=emby::browse(*catalog,emby::Browse::Favorites,{},stop);if(!saved)out.incomplete=true;
        else for(auto& item:*saved)if(item.type=="movie"||item.type=="show")add(out,release(std::move(item),"Emby"),from,to);
    }
    out.incomplete|=stop();sort(out);return out;
}
Result arr_dates(net::IHttpClient& http,arr::Service service,const arr::Connection& c,const std::string& from,const std::string& to,net::Cancelled cancelled){
    Result out;auto stop=bounded(std::move(cancelled),20);const bool sonarr=service==arr::Service::Sonarr;
    if(!sonarr&&service!=arr::Service::Radarr)return out;
    const auto path=std::string(sonarr?"/api/v5/calendar":"/api/v3/calendar")+"?start="+from+"&end="+plus_days(to,1)+(sonarr?"&includeSubresources=Series&includeUnmonitored=true&includeSpecials=false":"&unmonitored=true");
    auto data=service_get(http,c,path,stop);if(!data||!data->is_array()||data->size()>10000){out.incomplete=true;return out;}
    for(const auto& row:data->items()){
        if(stop())break;
        if(sonarr){
            const auto& series=row.get("series");MediaItem show;show.type="show";show.title=series.get("title").as_string();external(show,series);
            if(!id(row.get("id"))||!id(row.get("seriesId"))||id(series.get("id"))!=id(row.get("seriesId"))||show.guids.empty()){out.incomplete=true;continue;}
            MediaItem ep;ep.title=row.get("title").as_string();ep.summary=row.get("overview").as_string();ep.index=id(row.get("episodeNumber"));ep.parent_index=id(row.get("seasonNumber"));ep.index_known=ep.parent_index_known=true;
            ep.release_date=row.get("airDate").as_string();if(ep.release_date.empty())ep.release_date=row.get("airDateUtc").as_string();
            add(out,episode(std::move(show),ep,"Sonarr"),from,to);
        }else{
            MediaItem item;item.type="movie";item.title=row.get("title").as_string();item.summary=row.get("overview").as_string();external(item,row);
            if(!id(row.get("id"))||item.guids.empty()){out.incomplete=true;continue;}
            for(const auto& [field,kind]:std::vector<std::pair<const char*,Kind>>{{"inCinemas",Kind::Theatrical},{"digitalRelease",Kind::Digital},{"physicalRelease",Kind::Physical}}){
                item.release_date=row.get(field).as_string();auto e=release(item,"Radarr");e.kind=kind;add(out,std::move(e),from,to);
            }
        }
    }
    out.incomplete|=stop();sort(out);return out;
}
Result seerr_dates(net::IHttpClient& http,const arr::Connection& c,const std::string& from,const std::string& to,net::Cancelled cancelled){
    Result out;auto stop=bounded(std::move(cancelled),30);
    for(const std::string type:{"movies","tv"}){
        std::set<int> seen;
        for(int page=1;page<=4&&!stop();++page){
            auto data=service_get(http,c,"/api/v1/discover/"+type+"/upcoming?page="+std::to_string(page),stop);
            if(!data||!data->get("results").is_array()||data->get("results").size()>100){out.incomplete=true;break;}
            bool repeated=false;for(const auto& row:data->get("results").items()){
                const auto tmdb=id(row.get("id"));if(!tmdb||!seen.insert(tmdb).second){repeated=true;break;}
                MediaItem item;item.type=type=="tv"?"show":"movie";item.title=row.get(type=="tv"?"name":"title").as_string();item.release_date=row.get(type=="tv"?"firstAirDate":"releaseDate").as_string();item.summary=row.get("overview").as_string();item.guids.push_back("tmdb://"+std::to_string(tmdb));
                add(out,release(std::move(item),"Seerr"),from,to);
            }
            if(repeated){out.incomplete=true;break;}
            if(data->get("results").size()==0||page>=data->get("totalPages").as_int(1))break;
            if(page==4)out.incomplete=true;
        }
    }
    // Known/requested Seerr series can supply their next actual episode without Arr.
    if(!stop()){
        const auto tracked=seerr::fetch_media(http,c,stop);if(!tracked.available)out.incomplete=true;
        else{
            int count=0;
            for(const auto& [key,index]:tracked.index){
                if(!key.starts_with("tv:tmdb://")||index>=tracked.records.size())continue;
                if(stop()||count++>=32){out.incomplete=true;break;}
                const auto tmdb=tracked.records[index].tmdb;auto data=service_get(http,c,"/api/v1/tv/"+std::to_string(tmdb),stop);
                if(!data||id(data->get("id"))!=tmdb){out.incomplete=true;continue;}
                MediaItem show;show.type="show";show.title=data->get("name").as_string();show.summary=data->get("overview").as_string();show.guids.push_back("tmdb://"+std::to_string(tmdb));external(show,data->get("externalIds"));
                const auto& next=data->get("nextEpisodeToAir");if(!next.is_object())continue;
                MediaItem ep;ep.title=next.get("name").as_string();ep.summary=next.get("overview").as_string();ep.release_date=next.get("airDate").as_string();ep.index=id(next.get("episodeNumber"));ep.parent_index=id(next.get("seasonNumber"));ep.index_known=ep.parent_index_known=true;
                add(out,episode(std::move(show),ep,"Seerr"),from,to);
            }
        }
    }
    out.incomplete|=stop();sort(out);return out;
}
}
