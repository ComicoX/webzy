#include "arr/status.h"
#include "plex/catalog_identity.h"
#include "plex/connectivity.h"
#include "util/json.h"
#include <algorithm>
#include <cmath>
#include <chrono>
#include <limits>
#include <set>
#include <tuple>

namespace arr {
namespace {
constexpr size_t kMaxEntries=10000,kMaxQueuePages=20,kPageSize=100;
constexpr auto kFile="arr-integrations.json";
const char* name(Service s){return s==Service::Sonarr?"sonarr":s==Service::Radarr?"radarr":"seerr";}
std::optional<util::Json> read_config(app::Storage& storage){
    auto raw=storage.read(kFile);if(!raw)return util::Json::object();
    if(raw->size()>65536)return {};
    auto j=util::parse_json(*raw);if(!j||!j->is_object())return {};return j;
}
std::optional<util::Json> request(net::IHttpClient& http,const Connection& c,const std::string& path,const net::Cancelled& cancel){
    if(cancel&&cancel())return {};
    net::HttpRequest req;req.url=c.url+path;req.headers={{"Accept","application/json"},{"X-Api-Key",c.key}};
    req.follow_redirects=false;req.https_only=c.url.starts_with("https://");req.timeout_ms=5000;req.max_body_bytes=8*1024*1024;req.cancelled=cancel;
    auto response=http.send(req);if((cancel&&cancel())||!response.ok()||response.body.size()>req.max_body_bytes)return {};
    return util::parse_json(response.body);
}
int64_t positive_id(const util::Json& j){return j.is_integer()&&j.as_int()>0&&j.as_int()<=2147483647?j.as_int():0;}
void add_id(Entry& e,const char* prefix,const util::Json& id){if(auto value=positive_id(id)){std::string key(prefix);key+=std::to_string(value);e.ids.push_back(std::move(key));}}
void add_imdb(Entry& e,const util::Json& id){const auto& value=id.as_string();if(value.size()>2&&value.size()<=32&&value.starts_with("tt")&&value.find_first_not_of("0123456789",2)==value.npos){std::string key="imdb://";key+=value;e.ids.push_back(std::move(key));}}
struct Queue {double size=0,left=0;bool complete_sizes=true,active=false,importing=false,warning=false,paused=false,transferring=false;};
void merge_queue(Queue& q,const util::Json& record,bool duplicate){
    q.active=true;
    const auto& status=record.get("status").as_string();const auto& tracked=record.get("trackedDownloadState").as_string();const auto& health=record.get("trackedDownloadStatus").as_string();
    q.warning=q.warning||status=="failed"||status=="warning"||health=="error"||health=="warning"||tracked=="importBlocked";
    q.importing=q.importing||status=="completed"||tracked=="importPending"||tracked=="importing";
    q.paused=q.paused||status=="paused";q.transferring=q.transferring||status=="downloading";
    if(duplicate)return;
    const auto& size=record.get("size");const auto& left=record.get("sizeLeft");
    const double n=size.as_double(),l=left.as_double();
    if(size.is_number()&&left.is_number()&&std::isfinite(n)&&std::isfinite(l)&&n>0&&n<=1e16&&l>=0&&l<=n){q.size+=n;q.left+=l;}else q.complete_sizes=false;
}
Status queue_status(const Queue& q){
    Status s;s.downloading=true;
    if(q.complete_sizes&&q.size>0)s.fraction=std::clamp(1.0-q.left/q.size,0.,1.);
    s.label=q.warning?"Download issue":q.importing?"Importing":q.paused?"Paused":q.transferring?"Downloading":"Queued";
    if(!q.warning&&!q.importing&&!q.paused&&q.transferring&&s.fraction){s.label.push_back(' ');s.label+=std::to_string(std::lround(*s.fraction*100));s.label.push_back('%');}
    return s;
}
Status availability(const util::Json& stats,bool monitored){
    const auto& count=stats.get("episodeCount");const auto& files=stats.get("episodeFileCount");
    if(count.is_integer()&&files.is_integer()&&count.as_int()>0&&files.as_int()>=0&&files.as_int()<=count.as_int()){
        Status s;s.fraction=double(files.as_int())/double(count.as_int());s.label=std::to_string(files.as_int())+"/"+std::to_string(count.as_int())+" episodes";
        if(files.as_int()<count.as_int()){
            s.label=std::to_string(count.as_int()-files.as_int());s.label+=" missing · ";s.label+=std::to_string(files.as_int());s.label+='/';s.label+=std::to_string(count.as_int());
        }return s;
    }
    return {monitored?"Monitored":"Unmonitored",{},false};
}
std::optional<int> episode_number(const util::Json& j){if(!j.is_integer()||j.as_int()<0||j.as_int()>100000)return {};return int(j.as_int());}
// Sonarr publishes airDateUtc as an ISO UTC timestamp. Do not mark an unknown
// or future air time missing. Date-only fallback is conservative (prior day).
bool aired(const util::Json& row){
    using namespace std::chrono;
    auto stamp=row.get("airDateUtc").as_string();if(stamp.empty())stamp=row.get("airDate").as_string();
    if(stamp.size()<10||stamp[4]!='-'||stamp[7]!='-')return false;
    auto number=[&](size_t pos,size_t len){int n=0;for(size_t i=pos;i<pos+len;++i){if(stamp[i]<'0'||stamp[i]>'9')return -1;n=n*10+stamp[i]-'0';}return n;};
    const int yy=number(0,4),mm=number(5,2),dd=number(8,2);if(yy<1||mm<1||dd<1)return false;
    const year_month_day date{year{yy},month{unsigned(mm)},day{unsigned(dd)}};if(!date.ok())return false;
    const auto base=sys_days{date};const auto now=system_clock::now();
    if(stamp.size()==10)return base<floor<days>(now);
    if(stamp.size()<20||stamp[10]!='T'||stamp[13]!=':'||stamp[16]!=':')return false;
    const auto zone=stamp.find_first_of("Z+-",19);if(zone==stamp.npos||(stamp.substr(zone)!="Z"&&stamp.substr(zone)!="+00:00"))return false;
    if(zone>19&&(stamp[19]!='.'||zone==20||stamp.find_first_not_of("0123456789",20)<zone))return false;
    const int h=number(11,2),m=number(14,2),sec=number(17,2);if(h<0||h>23||m<0||m>59||sec<0||sec>59)return false;
    return base+hours(h)+minutes(m)+seconds(sec)<=floor<seconds>(now);
}
}
std::optional<std::string> normalize_url(std::string url){
    if(url.empty()||url.size()>512||std::any_of(url.begin(),url.end(),[](unsigned char c){return c<=32||c>=127;})||url.find_first_of("@?#\\%")!=url.npos)return {};
    if(url.find("://")==url.npos)url.insert(0,"http://");
    if(url.size()>512||(!url.starts_with("https://")&&!url.starts_with("http://")))return {};
    while(url.ends_with('/'))url.pop_back();
    const auto p=url.find('/',url.starts_with("https://")?8:7);auto origin=plex::normalize_pms_origin(url.substr(0,p));if(!origin)return {};
    const auto path=p==url.npos?std::string{}:url.substr(p);
    for(size_t i=0;i<path.size();){auto end=path.find('/',i+1);if(end==path.npos)end=path.size();auto segment=path.substr(i+1,end-i-1);if(segment.empty()||segment=="."||segment==".."||segment.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_.~")!=segment.npos)return {};i=end;}
    return *origin+path;
}
bool valid_key(const std::string& key){return !key.empty()&&key.size()<=128&&key.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_")==key.npos;}
Connection load(app::Storage& storage,const std::string& profile,Service service){
    if(profile.empty())return {};
    auto j=read_config(storage);if(!j)return {};
    const auto& c=j->get(profile).get(name(service));Connection result{c.get("url").as_string(),c.get("key").as_string()};
    if(normalize_url(result.url)!=std::optional<std::string>(result.url))result.url.clear();
    if(!valid_key(result.key))result.key.clear();
    return result;
}
bool save(app::Storage& storage,const std::string& profile,Service service,const Connection& c){
    if(profile.empty()||profile.size()>2048||(!c.url.empty()&&normalize_url(c.url)!=std::optional<std::string>(c.url))||(!c.key.empty()&&!valid_key(c.key)))return false;
    auto j=read_config(storage);if(!j)return false;
    auto entry=j->get(profile);if(!entry.is_object())entry=util::Json::object();
    auto record=util::Json::object();record.set("url",util::Json::string(c.url));record.set("key",util::Json::string(c.key));entry.set(name(service),std::move(record));j->set(profile,std::move(entry));
    auto encoded=j->dump();return encoded.size()<=65536&&storage.write(kFile,encoded);
}
const Entry* Snapshot::find(const provider::MediaItem& item) const {
    if(!available)return nullptr;
    size_t found=entries.size();
    for(const auto& id:plex::catalog_ids(item,false)){
        auto it=index.find(id);if(it==index.end())continue;
        if(it->second>=entries.size()||(found!=entries.size()&&found!=it->second))return nullptr;
        found=it->second;
    }
    return found<entries.size()?&entries[found]:nullptr;
}
const Status* Snapshot::match(const provider::MediaItem& item)const{const auto* e=find(item);return e?&e->status:nullptr;}
Snapshot fetch(net::IHttpClient& http,Service service,const Connection& c,net::Cancelled cancel,const std::optional<provider::MediaItem>& focus){
    Snapshot out;if(service==Service::Seerr||!c.configured()||normalize_url(c.url)!=std::optional<std::string>(c.url)||!valid_key(c.key))return out;
    // Bound a complete polling operation, not just each individual request.
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(20);
    net::Cancelled bounded=[cancel,deadline]{return (cancel&&cancel())||std::chrono::steady_clock::now()>=deadline;};
    const bool sonarr=service==Service::Sonarr;const std::string api=sonarr?"/api/v5":"/api/v3";
    auto library=request(http,c,api+(sonarr?"/series":"/movie"),bounded);
    if(!library||!library->is_array()||library->size()>kMaxEntries)return out;
    std::set<int64_t> focus_ids;
    if(sonarr&&focus&&focus->type=="show"){
        const auto ids=plex::catalog_ids(*focus,false);
        for(const auto& row:library->items()){
            Entry candidate;candidate.id=positive_id(row.get("id"));if(!candidate.id)continue;
            add_id(candidate,"tmdb://",row.get("tmdbId"));add_id(candidate,"tvdb://",row.get("tvdbId"));add_imdb(candidate,row.get("imdbId"));
            if(std::any_of(candidate.ids.begin(),candidate.ids.end(),[&](const auto& id){return std::find(ids.begin(),ids.end(),id)!=ids.end();}))focus_ids.insert(candidate.id);
        }
    }
    const auto focused_id=focus_ids.size()==1?*focus_ids.begin():0;
    std::map<int64_t,Queue> queue;
    std::map<std::pair<int64_t,int64_t>,Queue> episode_queue;
    std::set<std::tuple<int64_t,int64_t,std::string>> episode_downloads;
    std::map<int,Queue> season_queue;
    std::set<std::pair<int,std::string>> season_downloads;
    bool episode_queue_valid=true;
    std::set<std::pair<int64_t,std::string>> downloads;std::set<int64_t> rows;
    bool complete=false;
    std::optional<size_t> expected_total;
    for(size_t page=1;page<=kMaxQueuePages;++page){
        std::string path=api;path+="/queue?page=";path+=std::to_string(page);path+="&pageSize=";path+=std::to_string(kPageSize);
        auto j=request(http,c,path,bounded);if(!j||!j->is_object())return out;
        const auto& records=j->get("records");const auto& total=j->get("totalRecords");
        if(!records.is_array()||!total.is_integer()||total.as_int()<0||total.as_int()>int64_t(kMaxQueuePages*kPageSize)||records.size()>kPageSize)return out;
        const auto reported=static_cast<size_t>(total.as_int());
        if(expected_total&&*expected_total!=reported)return out;
        expected_total=reported;
        if(rows.size()>reported||records.size()!=std::min(kPageSize,reported-rows.size()))return out;
        for(const auto& record:records.items()){
            const auto& row=record.get("id");if(!row.is_integer()||!rows.insert(row.as_int()).second)return out;
            auto id=positive_id(record.get(sonarr?"seriesId":"movieId"));if(!id)continue;
            const auto& download=record.get("downloadId").as_string();const bool duplicate=!download.empty()&&!downloads.emplace(id,download).second;
            merge_queue(queue[id],record,duplicate);
            if(focused_id&&id==focused_id&&episode_queue_valid){
                const auto& ids=record.get("episodeIds");
                if(ids.is_array()&&ids.size()<=kMaxEntries){
                    std::set<int64_t> unique;
                    for(const auto& value:ids.items())if(auto ep=positive_id(value);ep&&unique.insert(ep).second){
                        const bool repeated=!download.empty()&&!episode_downloads.emplace(id,ep,download).second;
                        merge_queue(episode_queue[{id,ep}],record,repeated);
                        if(episode_queue.size()>kMaxEntries||episode_downloads.size()>2*kMaxEntries){episode_queue_valid=false;break;}
                    }
                }else if(!ids.is_null())episode_queue_valid=false;
                const auto& seasons=record.get("seasons");
                if(seasons.is_array()&&seasons.size()<=1000){std::set<int> unique;for(const auto& season:seasons.items())if(auto n=episode_number(season.get("seasonNumber"));n&&unique.insert(*n).second){
                    const bool repeated=!download.empty()&&!season_downloads.emplace(*n,download).second;
                    merge_queue(season_queue[*n],record,repeated);
                    if(season_queue.size()>1000||season_downloads.size()>2*kMaxEntries){episode_queue_valid=false;break;}
                }}
            }
        }
        if(rows.size()==reported){complete=true;break;}
        if(records.size()<kPageSize)return out;
    }
    if(!complete)return out;
    std::set<int64_t> internal;
    for(const auto& media:library->items()){
        Entry e;e.id=positive_id(media.get("id"));if(!e.id||!internal.insert(e.id).second)continue;
        add_id(e,"tmdb://",media.get("tmdbId"));if(sonarr)add_id(e,"tvdb://",media.get("tvdbId"));add_imdb(e,media.get("imdbId"));if(e.ids.empty())continue;
        if(sonarr){const auto& count=media.get("statistics").get("episodeCount");if(count.is_integer()&&count.as_int()>0&&count.as_int()<=100000)e.expected_episodes=int(count.as_int());e.next_airing=media.get("nextAiring").as_string();}
        else e.next_airing=media.get("digitalRelease").as_string();
        const auto found=queue.find(e.id);
        if(found!=queue.end()&&found->second.active){
            e.status=queue_status(found->second);
        }else if(sonarr){
            e.status=availability(media.get("statistics"),media.get("monitored").as_bool());
        }else if(media.get("hasFile").is_bool()){
            const bool imported=media.get("hasFile").as_bool();e.status.fraction=imported?1.:0.;e.status.label=imported?"Imported":media.get("monitored").as_bool()?"Waiting":"Unmonitored";
        }else e.status.label=media.get("monitored").as_bool()?"Monitored":"Unmonitored";
        if(e.id==focused_id){
            const auto& seasons=media.get("seasons");if(seasons.is_array()&&seasons.size()<=1000)for(const auto& season:seasons.items())if(auto n=episode_number(season.get("seasonNumber")))e.seasons.emplace(*n,availability(season.get("statistics"),season.get("monitored").as_bool()));
            if(episode_queue_valid)for(const auto& [n,q]:season_queue)e.seasons[n]=queue_status(q);
        }
        out.entries.push_back(std::move(e));
    }
    for(size_t i=0;i<out.entries.size();++i)for(const auto& id:out.entries[i].ids){auto [it,inserted]=out.index.emplace(id,i);if(!inserted&&it->second!=i)it->second=std::numeric_limits<size_t>::max();}
    if(bounded())return {};
    out.available=true;
    if(focused_id&&focus&&episode_queue_valid){
        if(const auto* matched=out.find(*focus);matched&&matched->id==focused_id){
            auto& entry=out.entries[size_t(matched-out.entries.data())];
            std::string path=api;path+="/episode?seriesId=";path+=std::to_string(entry.id);
            auto list=request(http,c,path,bounded);
            if(list&&list->is_array()&&list->size()<=kMaxEntries){
                std::set<int64_t> ids;std::set<std::pair<int,int>> numbers;
                bool valid=true;
                for(const auto& row:list->items()){
                    const auto id=positive_id(row.get("id"));const auto season=episode_number(row.get("seasonNumber")),number=episode_number(row.get("episodeNumber"));
                    if(!id||positive_id(row.get("seriesId"))!=entry.id||!season||!number||!row.get("hasFile").is_bool()||!ids.insert(id).second||!numbers.emplace(*season,*number).second){valid=false;break;}
                    const bool has_file=row.get("hasFile").as_bool();const auto q=episode_queue.find({entry.id,id});
                    if(!has_file&&q==episode_queue.end()&&!aired(row))continue;
                    Episode e;e.id=id;e.season=*season;e.number=*number;e.has_file=has_file;
                    const auto& title=row.get("title").as_string();const auto& summary=row.get("overview").as_string();
                    if(title.size()<=512)e.title=title;
                    if(summary.size()<=8192)e.summary=summary;
                    if(q!=episode_queue.end())e.status=queue_status(q->second);
                    else e.status={has_file?"Imported":row.get("monitored").is_bool()&&!row.get("monitored").as_bool()?"Missing · unmonitored":"Missing · not grabbed",has_file?1.:0.,false};
                    entry.episodes.push_back(std::move(e));
                }
                entry.episodes_available=valid;if(!valid)entry.episodes.clear();
                else{
                    // If Sonarr omits season statistics, use only the explicitly known aired/file/queued episodes.
                    std::map<int,std::pair<int,int>> counts;
                    for(const auto& ep:entry.episodes){++counts[ep.season].first;if(ep.has_file)++counts[ep.season].second;}
                    for(const auto& [n,count]:counts)if(!entry.seasons.contains(n)){
                        auto stats=util::Json::object();stats.set("episodeCount",util::Json::integer(count.first));stats.set("episodeFileCount",util::Json::integer(count.second));
                        entry.seasons.emplace(n,availability(stats,true));
                    }
                }
            }
        }
    }
    if(bounded())return {};
    return out;
}
std::vector<provider::MediaItem> merge_episodes(std::vector<provider::MediaItem> local,const provider::MediaItem& show,const provider::MediaItem& season,const Entry* entry){
    std::erase_if(local,[](const auto& e){return e.arr_placeholder;});
    if(!entry||!entry->episodes_available||!season.index_known||std::any_of(local.begin(),local.end(),[](const auto& e){return !e.index_known;}))return local;
    std::set<int> numbers;for(const auto& e:local)numbers.insert(e.index);
    for(const auto& e:entry->episodes){
        if(e.season!=season.index||!numbers.insert(e.number).second)continue;
        provider::MediaItem card;card.arr_placeholder=true;card.source=show.source;card.type="episode";
        card.rating_key="arr-episode-";card.rating_key+=std::to_string(e.id);card.title=e.title;card.summary=e.summary;
        card.index=e.number;card.parent_index=e.season;card.index_known=card.parent_index_known=card.episode_numbers_known=true;
        card.parent_rating_key=season.rating_key;card.grandparent_rating_key=show.rating_key;card.grandparent_title=show.title;card.grandparent_thumb=show.thumb;card.art=show.art;
        local.push_back(std::move(card));
    }
    std::stable_sort(local.begin(),local.end(),[](const auto& a,const auto& b){return a.index<b.index;});return local;
}
}
