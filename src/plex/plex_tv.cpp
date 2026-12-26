#include "plex/plex_tv.h"

#include "plex/parse.h"
#include <algorithm>
#include <charconv>
#include "util/strutil.h"

namespace plex {
namespace {
constexpr const char* kApi = "https://plex.tv/api/v2";
constexpr const char* kClientsApi = "https://clients.plex.tv/api/v2";  // Home endpoints (as Plezy)

template <class T>
util::Result<T> http_fail(const net::HttpResponse& r) {
    if (!r.error.empty()) return util::Result<T>::fail("network: " + r.error);
    return util::Result<T>::fail("HTTP " + std::to_string(r.status), r.status);
}
// Only retain browse parameters advertised by the fixed Discover provider. Paging
// and authentication are controlled by the client, not by an embedded hub key.
std::optional<std::string> decode_query_field(std::string_view value) {
    std::string out;
    auto hex=[](char c){if(c>='0'&&c<='9')return c-'0';if(c>='a'&&c<='f')return c-'a'+10;if(c>='A'&&c<='F')return c-'A'+10;return -1;};
    for(size_t n=0;n<value.size();++n){
        unsigned char c=value[n];
        if(c=='%'){
            if(n+2>=value.size())return std::nullopt;
            const int a=hex(value[n+1]),b=hex(value[n+2]);if(a<0||b<0)return std::nullopt;
            c=static_cast<unsigned char>(a*16+b);n+=2;
        }else if(c=='+')c=' ';
        if(c<32||c==127)return std::nullopt;
        out.push_back(char(c));
    }
    return out;
}
util::Params split_discover_key(std::string& path){
    util::Params out;
    const auto q=path.find('?');if(q==std::string::npos)return out;
    const auto query=path.substr(q+1);path.resize(q);
    if(query.size()>8192)return out;
    static constexpr std::string_view allowed[]={"type","genre","sort","year","decade","contentRating","studio","country","collection","filter","pivot","context","hubIdentifier","sectionId","source","provider","category","language","includeAdvanced","includeExternalMedia","includeRelated","includeMetadata","excludeElements","includeFields","excludeFields","unwatched","viewGroup"};
    size_t start=0;
    while(start<query.size()&&out.size()<32){
        auto end=query.find('&',start);if(end==std::string::npos)end=query.size();
        auto field=std::string_view(query).substr(start,end-start);auto eq=field.find('=');
        if(eq!=std::string_view::npos){
            auto k=decode_query_field(field.substr(0,eq)),v=decode_query_field(field.substr(eq+1));
            if(k&&v&&v->size()<=512&&std::find(std::begin(allowed),std::end(allowed),*k)!=std::end(allowed))out.emplace_back(std::move(*k),std::move(*v));
        }
        start=end+1;
    }
    return out;
}
}  // namespace

net::Headers common_headers(const ClientIdentity& id, const std::string& token) {
    net::Headers h = {{"Accept", "application/json"},
                      {"X-Plex-Product", id.product},
                      {"X-Plex-Version", id.version},
                      {"X-Plex-Client-Identifier", id.client_id},
                      {"X-Plex-Platform", id.platform},
                      {"X-Plex-Device-Name", id.device_name}};
    if (!token.empty()) h.emplace_back("X-Plex-Token", token);
    return h;
}

util::Result<Pin> PlexTv::create_pin() {
    net::HttpRequest rq;
    rq.method = "POST";
    rq.url = std::string(kApi) + "/pins";  // non-"strong": a short code for plex.tv/link
    rq.headers = common_headers(id_);
    auto r = http_.send(rq);
    if (!r.ok()) return http_fail<Pin>(r);
    auto j = util::parse_json(r.body);
    auto pin = j ? parse_pin(*j) : std::nullopt;
    if (!pin) return util::Result<Pin>::fail("unexpected PIN response");
    return util::Result<Pin>::ok(*pin);
}

util::Result<PinStatus> PlexTv::check_pin(int64_t pin_id) {
    net::HttpRequest rq;
    rq.url = std::string(kApi) + "/pins/" + std::to_string(pin_id);
    rq.headers = common_headers(id_);
    auto r = http_.send(rq);
    if (r.status == 404 || r.status == 410) return util::Result<PinStatus>::ok({PinState::Expired, {}});
    if (!r.ok()) return http_fail<PinStatus>(r);
    auto j = util::parse_json(r.body);
    if (!j) return util::Result<PinStatus>::fail("unexpected PIN response");
    const std::string& tok = j->get("authToken").as_string();
    if (tok.empty()) return util::Result<PinStatus>::ok({PinState::Pending, {}});
    return util::Result<PinStatus>::ok({PinState::Claimed, tok});
}

util::Result<std::vector<ServerInfo>> PlexTv::servers(const std::string& token, net::Cancelled cancelled) {
    net::HttpRequest rq;
    rq.url = std::string(kApi) + "/resources?includeHttps=1&includeRelay=1&includeIPv6=1";
    rq.timeout_ms=5000;rq.follow_redirects=false;rq.max_body_bytes=2*1024*1024;
    rq.cancelled=std::move(cancelled);
    rq.headers = common_headers(id_, token);
    auto r = http_.send(rq);
    if (!r.ok()) return http_fail<std::vector<ServerInfo>>(r);
    auto j = util::parse_json(r.body);
    if (!j || !j->is_array()) return util::Result<std::vector<ServerInfo>>::fail("unexpected resources response");
    return util::Result<std::vector<ServerInfo>>::ok(parse_resources(*j));
}

util::Result<int64_t> PlexTv::history_account(const std::string& token,const std::string& server_id,const std::string& profile_uuid){
    using R=util::Result<int64_t>;
    if(token.empty()||server_id.empty())return R::fail("No active account or server");
    auto list=servers(token);if(!list)return R::fail(list.error,list.http_status);
    auto server=std::find_if(list->begin(),list->end(),[&](const auto& s){return s.client_identifier==server_id;});
    if(server==list->end())return R::fail("Cannot verify history server");
    // The local owner ID is 1, but only after verifying ownership with the active token.
    if(server->owned&&profile_uuid.empty())return R::ok(1);
    net::HttpRequest rq;rq.url=std::string(kApi)+"/user";rq.headers=common_headers(id_,token);rq.follow_redirects=false;rq.max_body_bytes=512*1024;
    auto response=http_.send(rq);if(!response.ok())return http_fail<int64_t>(response);
    auto j=util::parse_json(response.body);if(!j)return R::fail("Cannot verify history account");
    if(!profile_uuid.empty()&&j->get("uuid").as_string()!=profile_uuid)return R::fail("Cannot verify active history profile");
    if(server->owned){
        if(j->get("restricted").as_bool())return R::fail("Cannot verify history owner");
        return R::ok(1);
    }
    const auto raw=flex_string(j->get("id"));int64_t account=0;
    auto [end,ec]=std::from_chars(raw.data(),raw.data()+raw.size(),account);
    if(ec!=std::errc{}||end!=raw.data()+raw.size()||account<=1)return R::fail("Cannot verify history account");
    return R::ok(account);
}

util::Result<std::vector<HomeUser>> PlexTv::home_users(const std::string& account_token) {
    net::HttpRequest rq;
    rq.url = std::string(kClientsApi) + "/home/users";
    rq.headers = common_headers(id_, account_token);
    auto r = http_.send(rq);
    if (!r.ok()) return http_fail<std::vector<HomeUser>>(r);
    auto j = util::parse_json(r.body);
    if (!j) return util::Result<std::vector<HomeUser>>::fail("unexpected home users response");
    return util::Result<std::vector<HomeUser>>::ok(parse_home_users(*j));
}

util::Result<std::string> PlexTv::switch_user(const std::string& account_token, const std::string& uuid, const std::string& pin) {
    net::HttpRequest rq;
    rq.method = "POST";
    rq.url = std::string(kClientsApi) + "/home/users/" + util::url_encode(uuid) + "/switch";
    if (!pin.empty()) rq.url = util::with_query(rq.url, {{"pin", pin}});
    rq.headers = common_headers(id_, account_token);
    rq.headers.emplace_back("Content-Length", "0");
    auto r = http_.send(rq);
    if (!r.ok()) return http_fail<std::string>(r);
    auto j = util::parse_json(r.body);
    auto tok = j ? parse_switch_token(*j) : std::nullopt;
    if (!tok) return util::Result<std::string>::fail("unexpected switch response");
    return util::Result<std::string>::ok(*tok);
}

util::Result<util::Json> PlexTv::cloud_request(const std::string& token,const std::string& path,const util::Params& params,const std::string& method,net::Cancelled cancelled){
    using R=util::Result<util::Json>;
    if(token.empty()||path.empty()||path.front()!='/'||path.starts_with("//")||path.find_first_of("\\?#\r\n")!=std::string::npos)return R::fail("Invalid Discover request");
    net::HttpRequest rq;rq.url=util::with_query("https://discover.provider.plex.tv"+path,params);rq.method=method;rq.headers=common_headers(id_,token);rq.follow_redirects=false;rq.timeout_ms=5000;rq.max_body_bytes=4*1024*1024;rq.cancelled=std::move(cancelled);
    auto resp=http_.send(rq);if(!resp.ok())return http_fail<util::Json>(resp);
    if(resp.body.empty()&&method=="PUT")return R::ok(util::Json::object());
    auto j=util::parse_json(resp.body);return j&&j->is_object()?R::ok(std::move(*j)):R::fail("Invalid Discover response");
}
util::Result<std::vector<MediaItem>> PlexTv::cloud_search(const std::string& token,const std::string& query,net::Cancelled cancelled){
    using R=util::Result<std::vector<MediaItem>>;
    auto j=cloud_request(token,"/library/search",{{"query",query},{"limit","30"},{"searchTypes","movies,tv"},{"searchProviders","discover"},{"includeGuids","1"},{"includeMetadata","1"},{"filterPeople","1"}},"GET",std::move(cancelled));
    if(!j)return R::fail(j.error,j.http_status);
    std::vector<MediaItem> out;
    auto append=[&](const util::Json& m){auto i=parse_item(m);if(!i.rating_key.empty()&&(i.type=="movie"||i.type=="show"))out.push_back(std::move(i));};
    const auto visit=[](const util::Json& value,const auto& fn){if(value.is_object())fn(value);else if(value.is_array())for(const auto& child:value.items())if(child.is_object())fn(child);};
    visit(j->get("MediaContainer").get("SearchResults"),[&](const auto& group){visit(group.get("SearchResult"),[&](const auto& result){visit(result.get("Metadata"),append);});});
    return R::ok(std::move(out));
}
util::Result<MediaItem> PlexTv::cloud_metadata(const std::string& token,const std::string& key){
    using R=util::Result<MediaItem>;
    if(key.empty()||key.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_")!=std::string::npos)return R::fail("Invalid cloud key");
    auto j=cloud_request(token,"/library/metadata/"+key,{{"includeGuids","1"},{"includeUserState","1"},{"includeMeta","1"}});
    if(!j)return R::fail(j.error,j.http_status);
    for(auto& item:parse_page(*j).items)if(item.rating_key==key)return R::ok(std::move(item));
    return R::fail("Missing cloud metadata");
}
util::Result<Page> PlexTv::cloud_children(const std::string& token,const std::string& key,int offset,net::Cancelled cancelled){
    using R=util::Result<Page>;
    if(token.empty()||key.size()!=24||key.find_first_not_of("0123456789abcdefABCDEF")!=key.npos||offset<0||offset>=5000)return R::fail("Invalid catalog identity");
    net::HttpRequest req;req.url="https://metadata.provider.plex.tv/library/metadata/"+key+"/children";
    req.headers=common_headers(id_,token);req.headers.emplace_back("X-Plex-Container-Start",std::to_string(offset));req.headers.emplace_back("X-Plex-Container-Size","100");
    req.follow_redirects=false;req.https_only=true;req.timeout_ms=5000;req.max_body_bytes=4*1024*1024;req.cancelled=std::move(cancelled);
    auto response=http_.send(req);if(!response.ok())return http_fail<Page>(response);
    auto j=util::parse_json(response.body);if(!j||!j->get("MediaContainer").is_object())return R::fail("Invalid catalog children");
    auto p=parse_page(*j);if(p.items.size()>100||p.total<0||offset+int(p.items.size())>p.total||(p.items.empty()&&offset<p.total))return R::fail("Incomplete catalog children");
    return R::ok(std::move(p));
}
util::Result<Page> PlexTv::watchlist(const std::string& token,int offset,const std::string& sort,net::Cancelled cancel){
    util::Params q{{"X-Plex-Container-Start",std::to_string(std::max(0,offset))},{"X-Plex-Container-Size","25"},{"includeGuids","1"},{"includeMeta","1"},{"includeUserState","1"}};
    if(!sort.empty())q.emplace_back("sort",sort);
    auto j=cloud_request(token,"/library/sections/watchlist/all",q,"GET",cancel);
    if(!j)return util::Result<Page>::fail(j.error,j.http_status);
    auto p=parse_page(*j);for(auto& i:p.items){i.watchlisted=true;i.watchlist_known=true;}return util::Result<Page>::ok(std::move(p));
}
util::Result<Page> PlexTv::membership_page(const std::string& token,int offset){
    auto& cache=*membership_cache_;
    std::lock_guard lock(cache.mutex);
    if(cache.token!=token){cache.pages.clear();cache.token=token;}
    auto found=cache.pages.find(offset);
    if(found!=cache.pages.end()&&std::chrono::steady_clock::now()-found->second.fetched<std::chrono::seconds(15))return util::Result<Page>::ok(found->second.page);
    auto result=watchlist(token,offset);
    if(!result){cache.pages.clear();return result;}
    if(result->items.size()<=25){
        if(cache.pages.size()>=8&&!cache.pages.contains(offset))cache.pages.erase(cache.pages.begin());
        cache.pages.insert_or_assign(offset,WatchlistCache::Entry{*result,std::chrono::steady_clock::now()});
    }
    return result;
}
util::Result<bool> PlexTv::watchlist_contains(const std::string& token,const std::string& key){
    using R=util::Result<bool>;
    // The provider does not consistently include membership on search/detail responses.
    // Read the actual list rather than guessing that an absent boolean means false.
    for(int offset=0,page=0;page<200;++page){
        auto result=membership_page(token,offset);if(!result)return R::fail(result.error,result.http_status);
        for(const auto& item:result->items)if(item.rating_key==key)return R::ok(true);
        if(result->items.empty()||offset+int(result->items.size())>=result->total)return R::ok(false);
        offset+=int(result->items.size());
    }
    return R::fail("Watchlist membership could not be verified within the page limit");
}
util::Result<Page> PlexTv::discover_page(const std::string& token,const std::string& path,int offset,const util::Params& filters,net::Cancelled cancel){
    util::Params params={{"X-Plex-Container-Start",std::to_string(offset)},{"X-Plex-Container-Size","25"},{"limit","25"},{"includeGuids","1"},{"includeMeta","1"},{"includeUserState","1"}};
    params.insert(params.end(),filters.begin(),filters.end());
    auto j=cloud_request(token,path,params,"GET",cancel);
    if(!j)return util::Result<Page>::fail(j.error,j.http_status);
    auto page=parse_page(*j);if(page.items.empty())for(const auto& h:parse_hubs(*j))page.items.insert(page.items.end(),h.items.begin(),h.items.end());
    // A provider may report only the current page size, not the total.
    if(j->get("MediaContainer").get("totalSize").is_null())page.total=offset+int(page.items.size())+(page.items.size()>=25?1:0);
    return util::Result<Page>::ok(std::move(page));
}
util::Result<std::vector<Hub>> PlexTv::discover_sources(const std::string& token,int type,const std::string& genre,int sort,net::Cancelled cancel){
    using R=util::Result<std::vector<Hub>>;
    auto j=cloud_request(token,"/library/sections",{},"GET",cancel);if(!j)return R::fail(j.error,j.http_status);
    std::vector<Hub> out;
    for(const auto& section:parse_libraries(*j)){
        if((section.type!="movie"&&section.type!="show")||(type==1&&section.type!="movie")||(type==2&&section.type!="show"))continue;
        // Only provider-advertised section identifiers, never arbitrary URLs or PMS IDs.
        auto section_id=section.id;
        constexpr std::string_view prefix="/library/sections/";
        if(section_id.starts_with(prefix)){section_id.erase(0,prefix.size());if(section_id.ends_with("/all"))section_id.resize(section_id.size()-4);}
        if(section_id.empty()||section_id=="watchlist"||section_id.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_")!=std::string::npos)continue;
        const auto base="/library/sections/"+section_id;
        Hub h;h.title=section.title;h.identifier="catalog:"+section_id;h.page_path=base+"/all";h.page_more=true;
        if(!genre.empty()){
            auto g=cloud_request(token,base+"/genre",{},"GET",cancel);
            if(g){
                const auto& dirs=g->get("MediaContainer").get("Directory");
                auto add=[&](const util::Json& d){
                    if(flex_string(d.get("title"))!=genre)return;
                    auto key=flex_string(d.get("key"));
                    // Directory keys can be IDs or advertised relative filter paths.
                    if(!key.empty()&&key.size()<=128&&key.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_")==std::string::npos){h.page_params.emplace_back("genre",key);return;}
                    if(key.empty()||key.find('?')==std::string::npos)key=flex_string(d.get("fastKey"));
                    auto params=split_discover_key(key);if(key!=h.page_path)return;
                    for(auto& param:params)if(param.first=="genre"&&!param.second.empty()){h.page_params.push_back(std::move(param));break;}
                };
                if(dirs.is_object())add(dirs);else for(const auto& d:dirs.items())add(d);
            }
            // If no usable genre key is advertised, page the section and filter metadata locally.
        }
        if(sort==1)h.page_params.emplace_back("sort","titleSort:asc");
        if(sort==2)h.page_params.emplace_back("sort","year:desc");
        if(std::none_of(out.begin(),out.end(),[&](const auto& old){return old.page_path==h.page_path;}))out.push_back(std::move(h));
    }
    return R::ok(std::move(out));
}
util::Result<std::vector<Hub>> PlexTv::discover(const std::string& token,bool eager,net::Cancelled cancel){
    using R=util::Result<std::vector<Hub>>;
    auto j=cloud_request(token,"/hubs/sections/home",{{"includeMeta","1"}},"GET",cancel);if(!j)return R::fail(j.error,j.http_status);
    std::vector<Hub> hubs;std::string error;int attempts=0;
    const auto& entries=j->get("MediaContainer").get("Hub");
    auto add=[&](const util::Json& h){
        auto type=h.get("type").as_string();if(type=="directory"||type=="clip")return;
        Hub hub;hub.title=h.get("title").as_string();hub.identifier=h.get("hubIdentifier").as_string();
        auto key=h.get("key").as_string();if(key.empty())key=h.get("hubKey").as_string();
        auto browse_params=split_discover_key(key);
        if(key.empty()||key.front()!='/'||key.starts_with("//")||key.find_first_of("\\?#\r\n")!=std::string::npos)key.clear();
        const auto& metadata=h.get("Metadata");
        if(metadata.is_object())hub.items.push_back(parse_item(metadata));else for(const auto& m:metadata.items())hub.items.push_back(parse_item(m));
        if(eager&&hub.items.empty()&&!key.empty()&&attempts++<12){
            auto page=discover_page(token,key,0,browse_params,cancel);
            if(!page){error=page.error;return;}hub.items=std::move(page->items);
        }
        hub.page_path=key;hub.page_params=std::move(browse_params);hub.page_offset=int(hub.items.size());hub.page_more=!key.empty()&&(!eager||!hub.items.empty());
        hub.items.erase(std::remove_if(hub.items.begin(),hub.items.end(),[](const auto& i){return i.rating_key.empty()||(i.type!="movie"&&i.type!="show");}),hub.items.end());
        if(!hub.items.empty()||(!eager&&hub.page_more))hubs.push_back(std::move(hub));
    };
    if(entries.is_object())add(entries);else for(const auto& h:entries.items())add(h);
    return hubs.empty()&&!error.empty()?R::fail(error):R::ok(std::move(hubs));
}
util::Result<bool> PlexTv::set_watchlist(const std::string& token,const std::string& cloud_key,bool add){
    if(cloud_key.empty())return util::Result<bool>::fail("Missing cloud rating key");
    auto& cache=*membership_cache_;std::lock_guard lock(cache.mutex);
    // Even an ambiguous failed mutation may have reached the server.
    if(cache.token==token)cache.pages.clear();
    auto r=cloud_request(token,add?"/actions/addToWatchlist":"/actions/removeFromWatchlist",{{"ratingKey",cloud_key}},"PUT");
    return r?util::Result<bool>::ok(true):util::Result<bool>::fail(r.error,r.http_status);
}
util::Result<MediaItem> PlexTv::discover_match(const std::string& token,const MediaItem& item){
    using R=util::Result<MediaItem>;
    if(item.type!="movie"&&item.type!="show")return R::fail("Watchlist supports movies and shows");
    for(const auto& prefix:{"imdb://","tmdb://","tvdb://"})for(const auto& guid:item.guids)if(guid.starts_with(prefix)){
        auto j=cloud_request(token,"/library/metadata/matches",{{"type",item.type=="movie"?"1":"2"},{"guid",guid},{"includeGuids","1"},{"includeUserState","1"}});
        if(!j){if(j.http_status==404)continue;return R::fail(j.error,j.http_status);}
        for(auto& candidate:parse_page(*j).items)if(candidate.type==item.type&&!candidate.rating_key.empty()&&std::find(candidate.guids.begin(),candidate.guids.end(),guid)!=candidate.guids.end())return R::ok(std::move(candidate));
    }
    return R::fail("No matching Discover title found");
}

}  // namespace plex
