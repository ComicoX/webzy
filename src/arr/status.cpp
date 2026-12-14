#include "arr/status.h"
#include "plex/catalog_identity.h"
#include "plex/connectivity.h"
#include "util/json.h"
#include <algorithm>
#include <cmath>
#include <chrono>
#include <limits>
#include <set>

namespace arr {
namespace {
constexpr size_t kMaxEntries=10000,kMaxQueuePages=20,kPageSize=100;
constexpr auto kFile="arr-integrations.json";
const char* name(Service s){return s==Service::Sonarr?"sonarr":"radarr";}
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
}
std::optional<std::string> normalize_url(std::string url){
    if(url.empty()||url.size()>512||std::any_of(url.begin(),url.end(),[](unsigned char c){return c<=32||c>=127;})||url.find_first_of("@?#\\%")!=url.npos)return {};
    if(!url.starts_with("https://")&&!url.starts_with("http://"))return {};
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
const Status* Snapshot::match(const provider::MediaItem& item) const {
    if(!available)return nullptr;
    size_t found=entries.size();
    for(const auto& id:plex::catalog_ids(item,false)){
        auto it=index.find(id);if(it==index.end())continue;
        if(it->second>=entries.size()||(found!=entries.size()&&found!=it->second))return nullptr;
        found=it->second;
    }
    return found<entries.size()?&entries[found].status:nullptr;
}
Snapshot fetch(net::IHttpClient& http,Service service,const Connection& c,net::Cancelled cancel){
    Snapshot out;if(!c.configured()||normalize_url(c.url)!=std::optional<std::string>(c.url)||!valid_key(c.key))return out;
    // Bound a complete polling operation, not just each individual request.
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(20);
    net::Cancelled bounded=[cancel,deadline]{return (cancel&&cancel())||std::chrono::steady_clock::now()>=deadline;};
    const bool sonarr=service==Service::Sonarr;const std::string api=sonarr?"/api/v5":"/api/v3";
    auto library=request(http,c,api+(sonarr?"/series":"/movie"),bounded);
    if(!library||!library->is_array()||library->size()>kMaxEntries)return out;
    std::map<int64_t,Queue> queue;std::set<std::pair<int64_t,std::string>> downloads;std::set<int64_t> rows;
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
            auto& q=queue[id];q.active=true;
            const auto& status=record.get("status").as_string();const auto& tracked=record.get("trackedDownloadState").as_string();const auto& health=record.get("trackedDownloadStatus").as_string();
            q.warning=q.warning||status=="failed"||status=="warning"||health=="error"||health=="warning"||tracked=="importBlocked";
            q.importing=q.importing||status=="completed"||tracked=="importPending"||tracked=="importing";
            q.paused=q.paused||status=="paused";q.transferring=q.transferring||status=="downloading";
            // Repeated season-pack records can carry different import states.
            // Merge all statuses, but count their bytes only once.
            if(duplicate)continue;
            const auto& size=record.get("size");const auto& left=record.get("sizeLeft");
            const double n=size.as_double(),l=left.as_double();
            if(size.is_number()&&left.is_number()&&std::isfinite(n)&&std::isfinite(l)&&n>0&&n<=1e16&&l>=0&&l<=n){q.size+=n;q.left+=l;}else q.complete_sizes=false;
        }
        if(rows.size()==reported){complete=true;break;}
        if(records.size()<kPageSize)return out;
    }
    if(!complete)return out;
    std::set<int64_t> internal;
    for(const auto& media:library->items()){
        Entry e;e.id=positive_id(media.get("id"));if(!e.id||!internal.insert(e.id).second)continue;
        add_id(e,"tmdb://",media.get("tmdbId"));if(sonarr)add_id(e,"tvdb://",media.get("tvdbId"));add_imdb(e,media.get("imdbId"));if(e.ids.empty())continue;
        const auto found=queue.find(e.id);
        if(found!=queue.end()&&found->second.active){
            const auto& q=found->second;e.status.downloading=true;
            if(q.complete_sizes&&q.size>0)e.status.fraction=std::clamp(1.0-q.left/q.size,0.,1.);
            e.status.label=q.warning?"Download issue":q.importing?"Importing":q.paused?"Paused":q.transferring?"Downloading":"Queued";
            if(!q.warning&&!q.importing&&!q.paused&&q.transferring&&e.status.fraction){e.status.label.push_back(' ');e.status.label+=std::to_string(std::lround(*e.status.fraction*100));e.status.label.push_back('%');}
        }else if(sonarr){
            const auto& stats=media.get("statistics");const auto& count=stats.get("episodeCount");const auto& files=stats.get("episodeFileCount");
            if(count.is_integer()&&files.is_integer()&&count.as_int()>0&&files.as_int()>=0&&files.as_int()<=count.as_int()){
                e.status.fraction=double(files.as_int())/double(count.as_int());e.status.label=std::to_string(files.as_int())+"/"+std::to_string(count.as_int())+" episodes";
            }else e.status.label=media.get("monitored").as_bool()?"Monitored":"Unmonitored";
        }else if(media.get("hasFile").is_bool()){
            const bool imported=media.get("hasFile").as_bool();e.status.fraction=imported?1.:0.;e.status.label=imported?"Imported":media.get("monitored").as_bool()?"Waiting":"Unmonitored";
        }else e.status.label=media.get("monitored").as_bool()?"Monitored":"Unmonitored";
        out.entries.push_back(std::move(e));
    }
    for(size_t i=0;i<out.entries.size();++i)for(const auto& id:out.entries[i].ids){auto [it,inserted]=out.index.emplace(id,i);if(!inserted&&it->second!=i)it->second=std::numeric_limits<size_t>::max();}
    if(bounded())return {};
    out.available=true;return out;
}
}
