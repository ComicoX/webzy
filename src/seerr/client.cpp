#include "seerr/client.h"
#include "plex/catalog_identity.h"
#include "util/json.h"
#include <algorithm>
#include <charconv>
#include <chrono>
#include <map>

namespace seerr {
namespace {
constexpr size_t kBodyLimit=4*1024*1024;
int positive(const util::Json& j){return j.is_integer()&&j.as_int()>0&&j.as_int()<=2147483647?int(j.as_int()):0;}
int number(const std::string& value){int n=0;const auto [end,ec]=std::from_chars(value.data(),value.data()+value.size(),n);return ec==std::errc{}&&end==value.data()+value.size()&&n>0?n:0;}
int state(const util::Json& value){return value.is_integer()&&value.as_int()>=1&&value.as_int()<=7?int(value.as_int()):0;}
bool allowed(int status){return status==1||status==7;}
bool connection_valid(const arr::Connection& c){return c.configured()&&arr::normalize_url(c.url)==std::optional<std::string>(c.url)&&arr::valid_key(c.key);}
net::Cancelled bounded(net::Cancelled cancel){const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(20);return [cancel=std::move(cancel),deadline]{return (cancel&&cancel())||std::chrono::steady_clock::now()>=deadline;};}
net::HttpResponse send(net::IHttpClient& http,const arr::Connection& c,const std::string& path,const net::Cancelled& cancel,const std::string& body={}){
    if(!connection_valid(c)||(cancel&&cancel()))return {};
    net::HttpRequest req;req.url=c.url+"/api/v1"+path;req.headers={{"Accept","application/json"},{"X-Api-Key",c.key}};
    req.follow_redirects=false;req.https_only=c.url.starts_with("https://");req.timeout_ms=5000;req.max_body_bytes=kBodyLimit;req.cancelled=cancel;
    if(!body.empty()){req.method="POST";req.headers.emplace_back("Content-Type","application/json");req.body=body;}
    auto response=http.send(req);if((cancel&&cancel())||response.body.size()>kBodyLimit)return {};return response;
}
std::optional<util::Json> json(const net::HttpResponse& r){return r.ok()?util::parse_json(r.body):std::nullopt;}
std::string failure(const net::HttpResponse& r){if(r.status==401||r.status==403)return "Seerr denied access. Check the API key and permissions.";if(r.status==404)return "Title not found in Seerr.";return "Seerr unavailable or returned an invalid response.";}
struct Identity {int tmdb=0,tvdb=0;std::string imdb;bool conflict=false;};
Identity identity(const provider::MediaItem& item){
    Identity out;
    for(const auto& id:plex::catalog_ids(item,false)){
        if(id.starts_with("tmdb://")||id.starts_with("tvdb://")){
            auto n=number(id.substr(7));if(!n)continue;int& target=id.starts_with("tmdb://")?out.tmdb:out.tvdb;
            if(target&&target!=n)out.conflict=true;
            target=n;
        }else if(id.starts_with("imdb://tt")&&id.size()>9&&id.size()<=39&&id.find_first_not_of("0123456789",9)==id.npos){
            auto value=id.substr(7);if(!out.imdb.empty()&&out.imdb!=value)out.conflict=true;out.imdb=std::move(value);
        }
    }
    return out;
}
Details fetch_impl(net::IHttpClient& http,const arr::Connection& c,const provider::MediaItem& item,const net::Cancelled& cancel){
    Details out;out.tv=item.type=="show";auto fail=[&](std::string message){out.error=std::move(message);return out;};
    if(item.type!="movie"&&!out.tv)return fail("Only movies and series can be requested.");
    const auto ids=identity(item);if(ids.conflict)return fail("Conflicting catalog identifiers; request disabled.");
    int tmdb=ids.tmdb;
    if(!tmdb){
        std::string query;
        if(out.tv&&ids.tvdb){query="tvdb%3A";query+=std::to_string(ids.tvdb);}
        else if(!ids.imdb.empty()){query="imdb%3A";query+=ids.imdb;}
        if(query.empty())return fail("No verified TMDB, TVDB or IMDb identifier for this title.");
        const auto response=send(http,c,"/search?query="+query,cancel);const auto data=json(response);
        if(!data||!data->get("results").is_array()||data->get("results").size()>100||data->get("totalPages").as_int(1)>1)return fail(failure(response));
        std::set<int> candidates;
        for(const auto& row:data->get("results").items())if(row.get("mediaType").as_string()==(out.tv?"tv":"movie"))if(auto n=positive(row.get("id")))candidates.insert(n);
        if(candidates.size()!=1)return fail("Seerr could not resolve a unique catalog match.");
        tmdb=*candidates.begin();
    }
    std::string path=out.tv?"/tv/":"/movie/";path+=std::to_string(tmdb);
    const auto response=send(http,c,path,cancel);const auto data=json(response);
    if(!data||!data->is_object()||positive(data->get("id"))!=tmdb)return fail(failure(response));
    const auto& external=data->get("externalIds");const auto tvdb=positive(external.get("tvdbId"));
    auto imdb=external.get("imdbId").as_string();if(imdb.empty())imdb=data->get("imdbId").as_string();
    if((out.tv&&ids.tvdb&&tvdb&&ids.tvdb!=tvdb)||(!ids.imdb.empty()&&!imdb.empty()&&ids.imdb!=imdb))return fail("Seerr catalog identifiers do not match this title.");
    if(!ids.tmdb&&!(out.tv&&ids.tvdb&&ids.tvdb==tvdb)&&!( !ids.imdb.empty()&&ids.imdb==imdb))return fail("Seerr could not verify the external catalog identifier.");
    const auto& media=data->get("mediaInfo");
    if(!media.is_null()&&(!media.is_object()||positive(media.get("tmdbId"))!=tmdb))return fail("Seerr returned inconsistent media information.");
    out.id=tmdb;out.status=media.is_null()?1:state(media.get("status"));
    if(!out.status)return fail("Unknown Seerr availability status; request disabled.");
    out.requestable=!out.tv&&allowed(out.status)&&!item.source.valid();
    if(!out.tv){
        const auto& requests=media.get("requests");
        if(!requests.is_null()&&(!requests.is_array()||requests.size()>1000))return fail("Seerr request status is unavailable.");
        for(const auto& req:requests.items())if(!req.get("is4k").as_bool()){
            const auto rs=req.get("status").as_int();
            if(rs!=3&&rs!=5)out.requestable=false;
            if(rs==4&&allowed(out.status))out.status=8;
        }
        return out;
    }
    const auto& seasons=data->get("seasons");if(!seasons.is_array()||seasons.size()>500)return fail("Seerr season list is unavailable.");
    std::map<int,int> statuses;
    const auto& records=media.get("seasons");
    if(!records.is_null()&&(!records.is_array()||records.size()>500))return fail("Seerr season status is unavailable.");
    for(const auto& row:records.items()){
        const auto& n=row.get("seasonNumber");const int s=state(row.get("status"));
        if(!n.is_integer()||n.as_int()<0||n.as_int()>10000||!s||!statuses.emplace(int(n.as_int()),s).second)return fail("Seerr returned inconsistent season status.");
    }
    // Pending/approved standard requests also reserve the season even before media status updates.
    const auto& requests=media.get("requests");
    if(!requests.is_null()&&(!requests.is_array()||requests.size()>1000))return fail("Seerr request status is unavailable.");
    bool unknown_active=false;
    for(const auto& request:requests.items()){
        if(request.get("is4k").as_bool())continue;
        const auto s=request.get("status").as_int();if(s==3||s==5)continue;
        const auto& requested=request.get("seasons");
        if(!requested.is_array()||requested.size()==0||requested.size()>500){unknown_active=true;continue;}
        for(const auto& season:requested.items()){
            const auto& n=season.get("seasonNumber");if(!n.is_integer()||n.as_int()<0||n.as_int()>10000){unknown_active=true;continue;}
            auto& current=statuses[int(n.as_int())];if(current<2||current==7)current=s==1?2:s==2?3:s==4?8:0;
        }
    }
    std::set<int> seen;
    for(const auto& row:seasons.items()){
        const auto& n=row.get("seasonNumber");if(!n.is_integer()||n.as_int()<0||n.as_int()>10000)return fail("Seerr returned invalid season numbering.");
        const int season=int(n.as_int());if(!seen.insert(season).second)return fail("Seerr returned duplicate seasons.");
        if(season==0)continue; // specials require a separate server policy; do not request implicitly
        auto it=statuses.find(season);int s=it==statuses.end()?1:it->second;
        if(out.status==6)s=6;
        else if(it==statuses.end()&&out.status==5)s=5;
        else if(it==statuses.end()&&!allowed(out.status)&&!records.is_array()&&statuses.empty())s=0;
        out.seasons.push_back({season,s,!unknown_active&&out.status!=6&&allowed(s)});
    }
    std::sort(out.seasons.begin(),out.seasons.end(),[](const auto& a,const auto& b){return a.number<b.number;});
    return out;
}
}
std::string status_label(int status){switch(status){case 1:return "Not requested";case 2:return "Pending approval";case 3:return "Requested / processing";case 4:return "Partially available";case 5:return "Available in Seerr";case 6:return "Blocked";case 7:return "Removed";case 8:return "Request failed";default:return "Status unknown";}}
MediaStatus MediaSnapshot::match(const provider::MediaItem& item) const {
    if(!available)return {};
    const auto ids=identity(item);if(ids.conflict)return {};
    const auto prefix=item.type=="show"?"tv:":item.type=="movie"?"movie:":"";
    if(!*prefix)return {};
    size_t found=records.size();
    for(const auto& id:plex::catalog_ids(item,false))if(auto it=index.find(std::string(prefix)+id);it!=index.end()){
        if(it->second>=records.size()||(found!=records.size()&&found!=it->second))return {};
        found=it->second;
    }
    if(found==records.size())return {};
    const auto& record=records[found];
    if((ids.tmdb&&ids.tmdb!=record.tmdb)||(ids.tvdb&&record.tvdb&&ids.tvdb!=record.tvdb)||(!ids.imdb.empty()&&!record.imdb.empty()&&ids.imdb!=record.imdb))return {};
    return record.state;
}
MediaSnapshot fetch_media(net::IHttpClient& http,const arr::Connection& c,net::Cancelled cancel){
    const auto stop=bounded(std::move(cancel));MediaSnapshot out;
    constexpr int page_size=100,max_rows=10000;
    int total=-1;std::set<std::string> seen;
    for(int offset=0;offset<max_rows;offset+=page_size){
        const auto data=json(send(http,c,"/media?filter=all&sort=added&take=100&skip="+std::to_string(offset),stop));
        if(!data)return {};
        const auto& count=data->get("pageInfo").get("results");const auto& rows=data->get("results");
        if(!count.is_integer()||count.as_int()<0||count.as_int()>max_rows||!rows.is_array())return {};
        if(total<0)total=int(count.as_int());
        if(total!=count.as_int()||offset>total||rows.size()!=size_t(std::min(page_size,total-offset)))return {};
        for(const auto& row:rows.items()){
            auto type=row.get("mediaType").as_string();const int tmdb=positive(row.get("tmdbId")),s=state(row.get("status"));
            if((type!="tv"&&type!="movie")||!tmdb||!s)return {};
            const auto key=type+":tmdb://"+std::to_string(tmdb);if(!seen.insert(key).second)return {};
            MediaRecord record;record.tmdb=tmdb;record.tvdb=type=="tv"?positive(row.get("tvdbId")):0;
            auto imdb=row.get("imdbId").as_string();if(imdb.starts_with("tt")&&imdb.size()>2&&imdb.size()<=32&&imdb.find_first_not_of("0123456789",2)==imdb.npos)record.imdb=std::move(imdb);
            record.state={s,s==2||s==3};
            const auto& requests=row.get("requests");
            if(requests.is_array()&&requests.size()<=1000&&s!=5&&s!=6)for(const auto& r:requests.items())if(!r.get("is4k").as_bool()){
                const auto rs=r.get("status").as_int();if(rs==1||rs==2)record.state.requested=true;
            }
            const auto index=out.records.size();
            auto add=[&](const std::string& k){auto [it,ok]=out.index.emplace(k,index);if(!ok)it->second=size_t(-1);};
            add(key);if(record.tvdb)add(type+":tvdb://"+std::to_string(record.tvdb));
            if(!record.imdb.empty())add(type+":imdb://"+record.imdb);
            out.records.push_back(std::move(record));
        }
        if(offset+int(rows.size())==total){if(stop())return {};out.available=true;return out;}
    }
    return {};
}
Details fetch(net::IHttpClient& http,const arr::Connection& c,const provider::MediaItem& item,net::Cancelled cancel){return fetch_impl(http,c,item,bounded(std::move(cancel)));}
RequestResult submit(net::IHttpClient& http,const arr::Connection& c,const provider::MediaItem& item,int expected_id,const std::set<int>& seasons,net::Cancelled cancel){
    const auto stop=bounded(std::move(cancel));const auto fresh=fetch_impl(http,c,item,stop);
    if(!fresh.valid())return {false,fresh.error};
    if(fresh.id!=expected_id)return {false,"Catalog match changed. Reopen the title."};
    if(fresh.tv){if(seasons.empty()||seasons.size()>500)return {false,"Choose at least one season."};for(int n:seasons)if(std::none_of(fresh.seasons.begin(),fresh.seasons.end(),[&](const auto& s){return s.number==n&&s.requestable;}))return {false,"Season status changed. Refresh before requesting."};}
    else if(!fresh.requestable||!seasons.empty())return {false,"This movie is already requested or unavailable for requests."};
    auto body=util::Json::object();body.set("mediaType",util::Json::string(fresh.tv?"tv":"movie"));body.set("mediaId",util::Json::integer(fresh.id));body.set("is4k",util::Json::boolean(false));
    if(fresh.tv){auto selected=util::Json::array();for(int n:seasons)selected.push(util::Json::integer(n));body.set("seasons",std::move(selected));}
    const auto response=send(http,c,"/request",stop,body.dump());const auto data=json(response);
    if(data&&positive(data->get("id"))){const auto status=data->get("status").as_int();return {true,status==1?"Request submitted · pending approval":status==2?"Request approved by Seerr":status==3?"Request declined by Seerr":status==4?"Request recorded, but acquisition failed in Seerr":status==5?"Request completed in Seerr":"Request recorded in Seerr"};}
    if(response.status==401||response.status==403)return {false,"Seerr denied the request. Check permissions or quota."};
    if(response.status==400||response.status==409||response.status==422)return {false,"Seerr rejected the request. Refresh to check current status."};
    return {false,"Request result uncertain. Refresh status before trying again."};
}
}
