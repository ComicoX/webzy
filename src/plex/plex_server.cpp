#include "plex/plex_server.h"

#include <algorithm>
#include <charconv>
#include <set>

#include "plex/parse.h"
#include "plex/cinema_clip.h"
#include "plex/plex_tv.h"
#include "plex/artwork.h"
#include "util/strutil.h"
#include "util/log.h"

namespace plex {
using util::Json;
using util::Result;

namespace {
template <class T>
Result<T> http_fail(const net::HttpResponse& r) {
    if (!r.error.empty()) return Result<T>::fail("network: " + r.error);
    return Result<T>::fail("HTTP " + std::to_string(r.status), r.status);
}
}  // namespace

Result<Json> PlexServer::get_json(const std::string& path, const util::Params& q, net::Cancelled cancelled,size_t max_body_bytes) {
    if (cancelled && cancelled()) return Result<Json>::fail("cancelled");
    net::HttpRequest rq;
    rq.url = util::with_query(base_ + path, q);
    rq.headers = common_headers(id_, token_);
    rq.follow_redirects=false;
    rq.cancelled = std::move(cancelled);
    rq.max_body_bytes=max_body_bytes;
    auto r = http_.send(rq);
    if (rq.cancelled && rq.cancelled()) return Result<Json>::fail("cancelled");
    if (!r.ok()) return http_fail<Json>(r);
    auto j = util::parse_json(r.body);
    if (!j) return Result<Json>::fail("invalid JSON from server");
    return Result<Json>::ok(std::move(*j));
}

Result<std::vector<PlexServer::SubtitleResult>> PlexServer::search_subtitles(const std::string& key,const std::string& language) {
    auto j=get_json("/library/metadata/"+util::url_encode(key)+"/subtitles",{{"language",language},{"hearingImpaired","0"},{"forced","0"}});
    if(!j)return Result<std::vector<SubtitleResult>>::fail(j.error,j.http_status);
    std::vector<SubtitleResult> out;
    const auto& streams=j->get("MediaContainer").get("Stream");
    if(streams.is_array())for(const auto& s:streams.items()) {
        SubtitleResult x; x.key=flex_string(s.get("key")); x.codec=flex_string(s.get("codec")); x.language=flex_string(s.get("languageCode"));
        if(x.language.empty())x.language=language;
        x.provider=flex_string(s.get("providerTitle")); x.label=flex_string(s.get("displayTitle"));
        if(x.label.empty()||util::looks_like_media_filename(x.label))x.label=flex_string(s.get("title"));
        if(x.label.empty()||util::looks_like_media_filename(x.label))x.label=x.language+" subtitle";
        auto flag=[&](const char* k){const auto& v=s.get(k);return v.as_bool()||flex_int(v)==1||v.as_string()=="true";};
        x.forced=flag("forced");x.hearing_impaired=flag("hearingImpaired");
        if(!x.key.empty()&&!x.codec.empty()&&out.size()<90)out.push_back(std::move(x));
    }
    return Result<std::vector<SubtitleResult>>::ok(std::move(out));
}
Result<std::string> PlexServer::subtitle_file(const std::string& path,size_t max_bytes) {
    if(path.rfind("/library/streams/",0)!=0 || path.find("..")!=std::string::npos || path.find_first_of("\r\n#\\")!=std::string::npos) return Result<std::string>::fail("Invalid subtitle path");
    net::HttpRequest rq;rq.url=base_+path;rq.headers=common_headers(id_,token_);rq.follow_redirects=false;rq.max_body_bytes=std::clamp<size_t>(max_bytes,1,32*1024*1024);
    auto r=http_.send(rq);if(!r.ok())return http_fail<std::string>(r);if(r.body.size()>rq.max_body_bytes)return Result<std::string>::fail("Subtitle too large");return Result<std::string>::ok(std::move(r.body));
}
Result<bool> PlexServer::select_stream(int part_id,bool audio,int stream_id,const std::string& playback_session,bool all_parts) {
    if(part_id<=0||stream_id<0||(audio&&stream_id==0))return Result<bool>::fail("Invalid stream selection");
    net::HttpRequest rq;rq.method="PUT";rq.headers=common_headers(id_,token_);rq.follow_redirects=false;
    rq.url=util::with_query(base_+"/library/parts/"+std::to_string(part_id),{{audio?"audioStreamID":"subtitleStreamID",std::to_string(stream_id)},{"allParts",all_parts?"1":"0"}});
    if(!playback_session.empty()){
        rq.headers.emplace_back("X-Plex-Session-Identifier",playback_session);
        rq.timeout_ms=2000;
    }
    auto r=http_.send(rq);return r.ok()?Result<bool>::ok(true):http_fail<bool>(r);
}
bool PlexServer::queue_stream_selection(int part_id,bool audio,int stream_id,const std::string& playback_session){
    if(part_id<=0||stream_id<0||(audio&&stream_id==0))return false;
    std::lock_guard lock(stream_queue_mutex_);
    pending_stream_selections_[{part_id,audio}]={stream_id,playback_session};
    return true;
}
void PlexServer::flush_stream_selections(){
    std::lock_guard sender(stream_send_mutex_);
    for(;;){
        std::map<std::pair<int,bool>,StreamSelection> batch;
        {std::lock_guard lock(stream_queue_mutex_);batch.swap(pending_stream_selections_);}
        if(batch.empty())return;
        for(const auto& [key,selection]:batch){auto r=select_stream(key.first,key.second,selection.id,selection.playback_session);if(!r)WLOG_W("Plex stream preference failed: %s",r.error.c_str());}
    }
}
Result<bool> PlexServer::download_subtitle(const std::string& key,const SubtitleResult& s) {
    net::HttpRequest rq;rq.method="PUT";rq.headers=common_headers(id_,token_);rq.follow_redirects=false;
    rq.url=util::with_query(base_+"/library/metadata/"+util::url_encode(key)+"/subtitles",{{"key",s.key},{"codec",s.codec},{"language",s.language},{"providerTitle",s.provider},{"forced",s.forced?"1":"0"},{"hearingImpaired",s.hearing_impaired?"1":"0"}});
    auto r=http_.send(rq);return r.ok()?Result<bool>::ok(true):http_fail<bool>(r);
}

Result<std::vector<MediaItem>> PlexServer::completed_recordings(const std::vector<RecordingRule>& rules,const std::vector<Grab>& grabs){
    std::vector<MediaItem> out;std::vector<std::string> seen;
    auto schedule=organize_recordings(rules,grabs);
    // Only actual local media identities are playable. Provider GUIDs and title
    // matches are insufficient. Keep the network work bounded, latest first.
    for(const auto& g:schedule.history){
        if(!g.completed()||g.rating_key.empty()||!std::all_of(g.rating_key.begin(),g.rating_key.end(),[](char c){return c>='0'&&c<='9';}))continue;
        if(std::find(seen.begin(),seen.end(),g.rating_key)!=seen.end())continue;
        if(seen.size()>=100)break;
        seen.push_back(g.rating_key);auto m=metadata(g.rating_key);
        if(m&&m->rating_key==g.rating_key&&m->playable()&&!m->parts.empty()&&!m->parts.front().key.empty())out.push_back(std::move(*m));
    }
    tag(out);return Result<std::vector<MediaItem>>::ok(std::move(out));
}
Result<bool> PlexServer::identity(net::Cancelled cancelled) {
    net::HttpRequest rq;
    rq.url = base_ + "/identity";
    rq.cancelled=std::move(cancelled);
    rq.headers = common_headers(id_, token_);
    rq.timeout_ms = 4000;
    auto r = http_.send(rq);
    if (!r.ok()) return http_fail<bool>(r);
    return Result<bool>::ok(true);
}

net::ConnectionSpeed PlexServer::test_connection(net::Cancelled cancelled){
    auto sections=get_json("/library/sections",{},cancelled,2*1024*1024);
    if(!sections)return {0,"Cannot load Plex libraries"};
    int inspected=0;
    for(const auto& lib:parse_libraries(*sections)){
        if(cancelled&&cancelled())return {0,"Cancelled"};
        if(lib.type!="movie"&&lib.type!="show")continue;
        if(inspected++>=4)break;
        auto page=get_json("/library/sections/"+util::url_encode(lib.id)+"/all",{{"type",lib.type=="show"?"4":"1"},{"X-Plex-Container-Start","0"},{"X-Plex-Container-Size","8"}},cancelled,4*1024*1024);
        if(!page)continue;
        auto items=parse_page(*page).items;
        for(size_t i=0;i<items.size()&&i<8;++i){
            const auto& item=items[i];if(item.type!="movie"&&item.type!="episode")continue;
            for(const auto& part:item.parts){
                const auto& key=part.key;
                if(!key.starts_with("/library/parts/")||key.size()>4096||key.find_first_of("\r\n?#\\%")!=key.npos||key.find("..")!=key.npos||key.find("//")!=key.npos)continue;
                if(std::any_of(key.begin(),key.end(),[](unsigned char c){return c<32||c==127;}))continue;
                if(part.size_known&&part.size<static_cast<int64_t>(net::speed_min_file_bytes))continue;
                return net::measure_connection(http_,base_+key,common_headers(id_,token_),cancelled);
            }
        }
    }
    return {0,"No suitable movie or episode found on Plex"};
}

Result<std::vector<Library>> PlexServer::libraries() {return library_list(true);}
Result<std::vector<Library>> PlexServer::browse_libraries() {return library_list(false);}
void PlexServer::seed_libraries(std::vector<Library> libraries){
    std::lock_guard lock(library_list_mutex_);
    for(auto& lib:libraries)lib.source=scope_;
    library_list_=std::move(libraries);library_list_at_=std::chrono::steady_clock::now();
}
Result<std::vector<Library>> PlexServer::library_list(bool fresh) {
    std::lock_guard lock(library_list_mutex_);
    if(!fresh&&library_list_&&std::chrono::steady_clock::now()-library_list_at_<std::chrono::seconds(2))return Result<std::vector<Library>>::ok(*library_list_);
    library_list_.reset();
    auto j = get_json("/library/sections");
    if (!j) return Result<std::vector<Library>>::fail(j.error, j.http_status);
    auto libraries=parse_libraries(*j);for(auto& lib:libraries)lib.source=scope_;
    library_list_=libraries;library_list_at_=std::chrono::steady_clock::now();
    return Result<std::vector<Library>>::ok(std::move(libraries));
}

Result<std::vector<std::pair<std::string,std::string>>> PlexServer::library_genres(const std::string& id) {
    return library_filter_choices(id,"genre");
}

Result<std::vector<std::pair<std::string,std::string>>> PlexServer::library_filter_choices(
        const std::string& id,const std::string& field,net::Cancelled cancelled) {
    using Choices=std::vector<std::pair<std::string,std::string>>;
    // Only known section-scoped endpoints; never follow a Directory key as a URL.
    static const std::vector<std::string> allowed={"genre","year","decade","contentRating","studio",
        "resolution","editionTitle","audioLanguage","subtitleLanguage"};
    if(std::find(allowed.begin(),allowed.end(),field)==allowed.end())return Result<Choices>::fail("Unsupported library filter");
    auto j=get_json("/library/sections/"+util::url_encode(id)+"/"+field,{},std::move(cancelled),2*1024*1024);
    if(!j)return Result<Choices>::fail(j.error,j.http_status);
    Choices out;std::set<std::string> seen;
    auto valid=[](const std::string& value,size_t max){
        return !value.empty()&&value.size()<=max&&std::none_of(value.begin(),value.end(),[](unsigned char c){return c<32||c==127;});
    };
    auto add=[&](const util::Json& d){
        auto key=flex_string(d.get("key")),title=flex_string(d.get("title"));
        if(!valid(key,256)||!valid(title,512)||out.size()>=2000)return;
        if(field=="genre"&&(key.size()>64||key.find_first_not_of("0123456789")!=std::string::npos))return;
        if(seen.insert(key).second)out.emplace_back(std::move(key),std::move(title));
    };
    const auto& dirs=j->get("MediaContainer").get("Directory");
    if(dirs.is_object())add(dirs);else for(const auto& d:dirs.items())add(d);
    return Result<Choices>::ok(std::move(out));
}

std::optional<Page> PlexServer::cached_library_page(const std::string& section_id,int size,const util::Params& filters) const {
    const auto key=util::with_query(section_id+":"+std::to_string(size),filters);
    std::lock_guard lock(library_cache_mutex_);auto it=library_cache_.find(key);
    if(it==library_cache_.end()||std::chrono::steady_clock::now()-it->second.fetched>std::chrono::minutes(2))return {};
    return it->second.page;
}

Result<Page> PlexServer::library_items(const std::string& section_id, int start, int size, const util::Params& filters, net::Cancelled cancel) {
    auto q=filters;q.emplace_back("X-Plex-Container-Start",std::to_string(start));q.emplace_back("X-Plex-Container-Size",std::to_string(size));q.emplace_back("includeGuids","1");
    auto j = get_json("/library/sections/" + util::url_encode(section_id) + "/all",q,std::move(cancel));
    if (!j) return Result<Page>::fail(j.error, j.http_status);
    auto page=parse_page(*j);tag(page.items);
    if(start==0&&size>0&&size<=120){
        const auto key=util::with_query(section_id+":"+std::to_string(size),filters);
        std::lock_guard lock(library_cache_mutex_);
        library_cache_.insert_or_assign(key,CachedPage{page,std::chrono::steady_clock::now()});
        if(library_cache_.size()>16){auto oldest=std::min_element(library_cache_.begin(),library_cache_.end(),[](const auto& a,const auto& b){return a.second.fetched<b.second.fetched;});library_cache_.erase(oldest);}
    }
    return Result<Page>::ok(std::move(page));
}

Result<std::vector<MediaItem>> PlexServer::group_items(Group group,const std::string& id,net::Cancelled cancelled){
    using R=Result<std::vector<MediaItem>>;
    if(group!=Group::Playlists&&id.empty())return R::fail("Missing Plex group identity");
    std::string path;util::Params q;
    switch(group){
        case Group::Collections:path="/library/sections/"+util::url_encode(id)+"/collections";break;
        case Group::CollectionItems:path="/library/collections/"+util::url_encode(id)+"/items";break;
        case Group::Playlists:path="/playlists";q.emplace_back("playlistType","video");break;
        case Group::PlaylistItems:path="/playlists/"+util::url_encode(id)+"/items";break;
    }
    constexpr int page_size=100, max_items=10000;
    constexpr size_t max_body=8*1024*1024;
    std::vector<MediaItem> out;
    std::set<std::string> seen_entries;
    std::set<std::pair<std::string,std::string>> seen_playlist_entries;
    std::set<std::vector<std::pair<std::string,std::string>>> seen_pages;
    std::optional<int64_t> expected_total;
    int start=0;
    for(int page_no=0;page_no<=100;++page_no){
        if(cancelled&&cancelled())return R::fail("cancelled");
        auto params=q;params.emplace_back("X-Plex-Container-Start",std::to_string(start));params.emplace_back("X-Plex-Container-Size",std::to_string(page_size));
        auto j=get_json(path,params,cancelled,max_body);
        if(start==0&&group==Group::Collections){
            // PMS documents /collections; the typed library query also supports collections
            // (type 18), and works on servers that do not return collection metadata here.
            bool wrong_type=false;
            if(j){const auto probe=parse_page(*j);wrong_type=!probe.items.empty()&&std::none_of(probe.items.begin(),probe.items.end(),[](const auto& it){return it.type=="collection";});}
            if((!j&&(j.http_status==400||j.http_status==404))||wrong_type){
                path="/library/sections/"+util::url_encode(id)+"/all";
                q.emplace_back("type","18");params.emplace_back("type","18");
                j=get_json(path,params,cancelled,max_body);
            }
        }
        if(!j&&j.http_status==404&&start==0&&group==Group::CollectionItems){
            // Some older PMS versions expose collection contents via metadata children.
            path="/library/metadata/"+util::url_encode(id)+"/children";
            j=get_json(path,params,cancelled,max_body);
        }
        if(!j)return R::fail(j.error,j.http_status);
        const auto& mc=j->get("MediaContainer");
        if(!mc.is_object())return R::fail("Invalid Plex group response");
        auto page=parse_page(*j);tag(page.items);int n=int(page.items.size());
        if(!mc.get("totalSize").is_null()){
            auto total=flex_int(mc.get("totalSize"),-1);
            if(total<0)return R::fail("Invalid Plex list size");
            if(total>max_items)return R::fail("Plex list exceeds 10000 entries");
            if(expected_total&&*expected_total!=total)return R::fail("Plex list changed while loading; reopen it");
            expected_total=total;
        }
        const bool has_offset=!mc.get("offset").is_null();
        if(has_offset&&flex_int(mc.get("offset"),-1)!=start)return R::fail("Plex returned an unexpected page");
        if(n==0){if(expected_total&&start<*expected_total)return R::fail("Incomplete Plex list");return R::ok(std::move(out));}
        if(n>max_items-start)return R::fail("Plex list exceeds 10000 entries");
        if(expected_total&&start+n>*expected_total)return R::fail("Inconsistent Plex list size");
        // Do not collapse repeated video entries by media identity. If the server ignores
        // pagination and gives neither an offset nor distinct entry IDs, reject ambiguity.
        if(!has_offset){
            std::vector<std::pair<std::string,std::string>> page_ids;
            for(const auto& it:page.items)page_ids.emplace_back(it.rating_key,it.playlist_item_id);
            if(!seen_pages.insert(std::move(page_ids)).second)return R::fail("Plex repeated a page");
        }
        for(auto& it:page.items){
            if(it.rating_key.empty())continue;
            if(group==Group::Collections&&it.type!="collection")continue;
            if(group==Group::Playlists&&(it.type!="playlist"||(!it.playlist_type.empty()&&it.playlist_type!="video")))continue;
            if(group==Group::PlaylistItems&&!it.playable())continue;
            if(group==Group::CollectionItems&&!(it.playable()||it.type=="show"||it.type=="season"))continue;
            if(group==Group::PlaylistItems){
                if(!it.playlist_item_id.empty()&&!seen_playlist_entries.emplace(it.playlist_item_id,it.rating_key).second)return R::fail("Plex repeated a playlist entry");
                // The queue is a presentation/identity snapshot. Playback always hydrates the
                // selected rating key; retaining every stream/extra in a long list is wasteful.
                it.parts={};it.versions={};it.extras={};it.people={};it.markers={};
            }else if(!seen_entries.insert(it.rating_key).second)continue;
            out.push_back(std::move(it));
        }
        start+=n;
        if(expected_total?start>=*expected_total:n<page_size)return R::ok(std::move(out));
    }
    return R::fail("Plex list exceeds the supported page limit");
}

Result<std::vector<Hub>> PlexServer::home_hubs(int count) {
    auto j=get_json("/hubs/promoted", {{"count",std::to_string(count)},{"includeGuids","1"}});
    if(!j||parse_hubs(*j).empty())j=get_json("/hubs", {{"count",std::to_string(count)}});
    if(!j) return Result<std::vector<Hub>>::fail(j.error,j.http_status);
    auto hubs=parse_hubs(*j);tag(hubs);
    hubs.erase(std::remove_if(hubs.begin(),hubs.end(),[](const Hub& h){return h.identifier=="home.continue"||h.identifier=="home.ondeck";}),hubs.end());
    return Result<std::vector<Hub>>::ok(std::move(hubs));
}

Result<std::vector<MediaItem>> PlexServer::continue_watching(int count) {
    auto j = get_json("/hubs", {{"count", std::to_string(count)}, {"identifier", "home.continue,home.ondeck"},{"includeGuids","1"}});
    if (!j) return Result<std::vector<MediaItem>>::fail(j.error, j.http_status);
    // Like plex-web (and Plezy): one entry per show, preferring the in-progress episode.
    std::vector<MediaItem> out;
    for (const Hub& hub : parse_hubs(*j))
        for (const MediaItem& it : hub.items) {
            if (it.type == "episode" && !it.grandparent_rating_key.empty()) {
                auto dup = std::find_if(out.begin(), out.end(), [&](const MediaItem& o) {
                    return o.type == "episode" && o.grandparent_rating_key == it.grandparent_rating_key; });
                if (dup != out.end()) {
                    if (dup->view_offset_ms == 0 && it.view_offset_ms != 0) *dup = it;
                    continue;
                }
            }
            out.push_back(it);
        }
    tag(out);return Result<std::vector<MediaItem>>::ok(std::move(out));
}

Result<MediaItem> PlexServer::metadata(const std::string& rating_key, net::Cancelled cancelled, bool include_extras) {
    if(cancelled&&cancelled())return Result<MediaItem>::fail("cancelled");
    flush_stream_selections();
    util::Params q={{"includeGuids","1"},{"includeMarkers","1"},{"includeChapters","1"},{"includeIndexes","1"}};if(include_extras)q.emplace_back("includeExtras","1");
    auto j = get_json("/library/metadata/" + util::url_encode(rating_key), q, std::move(cancelled));
    if (!j) return Result<MediaItem>::fail(j.error, j.http_status);
    const Json& list = j->get("MediaContainer").get("Metadata");
    if (list.size() == 0) return Result<MediaItem>::fail("item not found", 404);
    auto item=parse_item(list.is_object()?list:list[0]);tag(item);return Result<MediaItem>::ok(std::move(item));
}

Result<std::vector<MediaItem>> PlexServer::episodes(const std::string& key,bool* complete){
    if(complete)*complete=false;
    auto j=get_json("/library/metadata/"+util::url_encode(key)+"/allLeaves");
    if(!j)return Result<std::vector<MediaItem>>::fail(j.error,j.http_status);
    auto page=parse_page(*j);tag(page.items);
    if(complete)*complete=page.total>=0&&size_t(page.total)<=page.items.size()&&flex_int(j->get("MediaContainer").get("offset"))==0;
    return Result<std::vector<MediaItem>>::ok(std::move(page.items));
}

Result<std::vector<MediaItem>> PlexServer::cinema_prefix(const std::string& server_id,const std::string& key,int trailers,bool prerolls,net::Cancelled cancelled){
    using R=Result<std::vector<MediaItem>>;
    if(server_id.empty()||server_id.size()>128||server_id.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_")!=std::string::npos||key.empty()||key.find_first_not_of("0123456789")!=std::string::npos)return R::fail("Invalid cinema movie identity");
    trailers=std::clamp(trailers,0,5);
    if(!trailers&&!prerolls)return R::ok({});
    net::HttpRequest rq;rq.method="POST";rq.follow_redirects=false;rq.timeout_ms=6000;rq.max_body_bytes=4*1024*1024;rq.headers=common_headers(id_,token_);rq.cancelled=std::move(cancelled);
    rq.headers.emplace_back("X-Plex-Features","external-media");
    rq.url=util::with_query(base_+"/playQueues",{{"includeExternalMedia","1"},{"own","1"},{"uri","server://"+server_id+"/com.plexapp.plugins.library/library/metadata/"+key},{"type","video"},{"extrasPrefixCount",std::to_string(trailers)},{"repeat","0"},{"shuffle","0"},{"continuous","0"}});
    if(rq.cancelled&&rq.cancelled())return R::fail("cancelled");
    auto response=http_.send(rq);if(!response.ok()){WLOG_W("cinema queue: HTTP %d",response.status);return http_fail<std::vector<MediaItem>>(response);}
    auto j=util::parse_json(response.body);if(!j){WLOG_W("cinema queue: invalid JSON");return R::fail("Invalid cinema queue");}
    auto items=parse_page(*j).items;tag(items);std::vector<MediaItem> out;int used=0,rejected=0;
    WLOG_I("cinema queue: %zu items received; requested %d trailers, pre-rolls %s",items.size(),trailers,prerolls?"On":"Off");
    for(auto& i:items){
        if(i.rating_key==key&&i.type=="movie"){WLOG_I("cinema queue: %zu playable prefix clips, %d rejected",out.size(),rejected);return R::ok(std::move(out));}
        if(i.type!="clip")break; // only the server's prefix for the exact requested movie
        auto selected=select_cinema_clip(i);if(!selected){++rejected;continue;}
        if(i.trailer()){if(used>=trailers)continue;++used;}
        else if(!prerolls||(!(i.subtype=="preroll"||i.subtype=="preRoll")&&(!i.subtype.empty()||i.extra_type!=0)))continue;
        if(out.size()<12)out.push_back(std::move(*selected));
    }
    WLOG_W("cinema queue: requested movie not found after prefix");
    return R::fail("Cinema queue did not include requested movie");
}

Result<std::vector<MediaItem>> PlexServer::extras(const std::string& key){
    auto j=get_json("/library/metadata/"+util::url_encode(key)+"/extras");
    if(!j)return Result<std::vector<MediaItem>>::fail(j.error,j.http_status);
    auto items=parse_page(*j).items;tag(items);
    std::erase_if(items,[&](const auto& i){return !i.playable()||i.rating_key.empty()||i.rating_key==key||i.rating_key.find_first_not_of("0123456789")!=std::string::npos;});
    return Result<std::vector<MediaItem>>::ok(std::move(items));
}

Result<std::vector<MediaItem>> PlexServer::related(const std::string& key){
    const auto encoded=util::url_encode(key);
    auto j=get_json("/library/metadata/"+encoded+"/related");
    if(!j||parse_hubs(*j).empty())j=get_json("/hubs/metadata/"+encoded+"/related",{{"count","20"}});
    if(!j)return Result<std::vector<MediaItem>>::fail(j.error,j.http_status);
    std::vector<MediaItem> out;
    for(auto& h:parse_hubs(*j))for(auto& i:h.items){
        if((i.type!="movie"&&i.type!="show")||i.rating_key.empty()||i.rating_key==key)continue;
        // Cloud / external hub IDs must never be sent as local rating keys.
        if(i.rating_key.find_first_not_of("0123456789")!=std::string::npos)continue;
        if(out.size()<100&&std::none_of(out.begin(),out.end(),[&](const auto& x){return x.rating_key==i.rating_key;}))out.push_back(std::move(i));
    }
    tag(out);return Result<std::vector<MediaItem>>::ok(std::move(out));
}

Result<std::vector<MediaItem>> PlexServer::person_items(const Person& p){
    std::vector<MediaItem> out;
    if(!accepts(p.source)||p.id.empty()||p.id.find_first_not_of("0123456789")!=std::string::npos)return Result<std::vector<MediaItem>>::fail("Plex did not provide a local person identifier");
    auto libs=libraries();if(!libs)return Result<std::vector<MediaItem>>::fail(libs.error,libs.http_status);
    const std::string field=p.filter=="Role"?"actor":p.filter=="Director"?"director":p.filter=="Writer"?"writer":"producer";
    bool any=false;std::string error;
    for(const auto& l:*libs){
        if(l.type!="movie"&&l.type!="show")continue;
        for(int start=0;start<1200&&out.size()<900;){
            auto page=library_items(l.id,start,100,{{field,p.id},{"type",l.type=="show"?"2":"1"}});
            if(!page){error=page.error;break;}
            any=true;if(page->items.empty())break;
            start+=int(page->items.size());const size_t before=out.size();
            for(auto& i:page->items){
                if(out.size()>=900)break;
                if(i.type!=l.type||i.rating_key.empty())continue;
                if(std::none_of(out.begin(),out.end(),[&](const auto& x){return x.rating_key==i.rating_key;}))out.push_back(std::move(i));
            }
            if(start>=page->total||out.size()==before)break; // also stops servers ignoring pagination
        }
    }
    if(!any&&!error.empty())return Result<std::vector<MediaItem>>::fail(error);
    tag(out);return Result<std::vector<MediaItem>>::ok(std::move(out));
}
Result<std::vector<MediaItem>> PlexServer::children(const std::string& rating_key, net::Cancelled cancelled) {
    auto j = get_json("/library/metadata/" + util::url_encode(rating_key) + "/children", {}, std::move(cancelled));
    if (!j) return Result<std::vector<MediaItem>>::fail(j.error, j.http_status);
    auto items=parse_page(*j).items;tag(items);return Result<std::vector<MediaItem>>::ok(std::move(items));
}

Result<std::vector<MediaItem>> PlexServer::lookup_guids(const std::string& guids, bool show, net::Cancelled cancelled) {
    auto j = get_json("/library/all", {{"guid", guids}, {"type", show ? "2" : "1"}, {"includeGuids", "1"}}, std::move(cancelled));
    if (!j) return Result<std::vector<MediaItem>>::fail(j.error, j.http_status);
    auto items=parse_page(*j).items;tag(items);return Result<std::vector<MediaItem>>::ok(std::move(items));
}

Result<std::vector<Hub>> PlexServer::search(const std::string& query, int limit, net::Cancelled cancelled) {
    auto j = get_json("/hubs/search", {{"query", query}, {"limit", std::to_string(limit)}, {"includeGuids", "1"}}, std::move(cancelled));
    if (!j) return Result<std::vector<Hub>>::fail(j.error, j.http_status);
    auto hubs=parse_hubs(*j);tag(hubs);return Result<std::vector<Hub>>::ok(std::move(hubs));
}

namespace {
// PMS normally returns JSON, but some versions/proxies return XML. Read only
// attributes of the root MediaContainer; no DTD, external entities or nested commands.
std::string xml_reason(std::string_view value) {
    std::string out;
    for(size_t i=0;i<value.size();++i){
        if(value[i]!='&'){out+=value[i];continue;}
        auto end=value.find(';',i+1);
        if(end==value.npos||end-i>12){out+='&';continue;}
        auto e=value.substr(i+1,end-i-1);
        if(e=="amp")out+='&';else if(e=="lt")out+='<';else if(e=="gt")out+='>';
        else if(e=="quot")out+='"';else if(e=="apos")out+='\'';
        else if(e.starts_with("#")){
            unsigned cp=0;size_t k=1;unsigned base=10;
            if(k<e.size()&&(e[k]=='x'||e[k]=='X')){base=16;++k;}
            bool valid=k<e.size();
            for(;k<e.size()&&valid;++k){char c=e[k];unsigned n=c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:c>='A'&&c<='F'?c-'A'+10:99;if(n>=base||cp>0x10ffff/base){valid=false;break;}cp=cp*base+n;}
            if(!valid||cp>0x10ffff||(cp>=0xd800&&cp<=0xdfff)||(cp<32&&cp!=9&&cp!=10&&cp!=13)){out.append(value.substr(i,end-i+1));}
            else if(cp<0x80)out+=char(cp);
            else if(cp<0x800){out+=char(0xc0|(cp>>6));out+=char(0x80|(cp&63));}
            else if(cp<0x10000){out+=char(0xe0|(cp>>12));out+=char(0x80|((cp>>6)&63));out+=char(0x80|(cp&63));}
            else{out+=char(0xf0|(cp>>18));out+=char(0x80|((cp>>12)&63));out+=char(0x80|((cp>>6)&63));out+=char(0x80|(cp&63));}
        }else out.append(value.substr(i,end-i+1));
        i=end;
    }
    return out;
}
bool positive_code(std::string_view code){return !code.empty()&&std::all_of(code.begin(),code.end(),[](char c){return c>='0'&&c<='9';})&&code.find_first_not_of('0')!=code.npos;}
// Preserve valid UTF-8 verbatim; malformed bytes and embedded NUL must never
// reach the C-string based font renderer. Keep line breaks as layout controls.
std::string clean_stop_reason(std::string_view text){
    std::string out;
    out.reserve(text.size());
    for(size_t i=0;i<text.size();){
        const auto first=static_cast<unsigned char>(text[i]);
        if(first<0x80){
            ++i;
            if(first=='\r'){if(i<text.size()&&text[i]=='\n')++i;out+='\n';}
            else if(first=='\n')out+='\n';
            else if(first=='\t')out+=' ';
            else if(first>=0x20&&first!=0x7f)out+=static_cast<char>(first);
            else out+="\xef\xbf\xbd";
            continue;
        }
        const size_t n=first>=0xc2&&first<=0xdf?2:first>=0xe0&&first<=0xef?3:first>=0xf0&&first<=0xf4?4:0;
        uint32_t cp=n?first&((1u<<(7-n))-1):0;
        size_t used=1;
        while(n&&used<n&&i+used<text.size()){
            auto b=static_cast<unsigned char>(text[i+used]);
            if((b&0xc0)!=0x80)break;
            cp=(cp<<6)|(b&63);++used;
        }
        if(!n||used!=n||(n==3&&cp<0x800)||(n==4&&cp<0x10000)||cp>0x10ffff||(cp>=0xd800&&cp<=0xdfff)){
            out+="\xef\xbf\xbd";i+=used;continue;
        }
        if(cp==0x85||cp==0x2028||cp==0x2029)out+='\n';
        else if(cp>=0x80&&cp<=0x9f)out+="\xef\xbf\xbd";
        else if(cp!=0xfeff||i!=0)out.append(text.substr(i,n));
        i+=n;
    }
    return out;
}
PlexServer::TimelineReply stop_reply(std::string reason){
    reason=clean_stop_reason(util::redact_secrets(std::move(reason)));
    if(reason.find_first_not_of(" \t\r\n")==std::string::npos)reason="The Plex server ended this playback session.";
    return {true,std::move(reason)};
}
}
PlexServer::TimelineReply PlexServer::parse_timeline_reply(const std::string& body) {
    if(body.size()>64*1024)return {};
    std::string_view payload(body);if(payload.starts_with("\xef\xbb\xbf"))payload.remove_prefix(3);
    // A malformed Unicode escape in the reason must not discard an otherwise valid stop command.
    if(auto j=util::parse_json(payload,{.allow_lone_surrogates=true})){
        const auto& c=j->get("MediaContainer");const auto& code=c.get("terminationCode");
        if((code.is_integer()&&code.as_int()>0)||(code.is_string()&&positive_code(code.as_string())))return stop_reply(c.get("terminationText").as_string());
        return {};
    }
    std::string_view xml(payload);
    auto space=[&]{while(!xml.empty()&&std::isspace(static_cast<unsigned char>(xml.front())))xml.remove_prefix(1);};space();
    if(xml.starts_with("<?xml")){auto end=xml.find("?>");if(end==xml.npos)return {};xml.remove_prefix(end+2);space();}
    constexpr std::string_view root="<MediaContainer";
    if(!xml.starts_with(root))return {};
    xml.remove_prefix(root.size());
    if(xml.empty()||(!std::isspace(static_cast<unsigned char>(xml.front()))&&xml.front()!='/'&&xml.front()!='>'))return {};
    std::string code,reason;bool seen_code=false,seen_reason=false;
    for(;;){
        space();if(xml.starts_with("/>")||xml.starts_with(">"))break;
        auto n=xml.find_first_of("= \t\r\n");if(n==xml.npos||n==0)return {};auto name=xml.substr(0,n);xml.remove_prefix(n);space();
        if(xml.empty()||xml.front()!='=')return {};
        xml.remove_prefix(1);space();
        if(xml.empty()||(xml.front()!='"'&&xml.front()!='\''))return {};
        auto quote=xml.front();xml.remove_prefix(1);
        auto end=xml.find(quote);if(end==xml.npos)return {};auto value=xml.substr(0,end);xml.remove_prefix(end+1);
        if(name=="terminationCode"){if(seen_code)return {};seen_code=true;code=xml_reason(value);}
        if(name=="terminationText"){if(seen_reason)return {};seen_reason=true;reason=xml_reason(value);}
    }
    return positive_code(code)?stop_reply(std::move(reason)):TimelineReply{};
}

Result<PlexServer::TimelineReply> PlexServer::report_timeline(const std::string& rating_key, int64_t time_ms, const std::string& state,
                                         int64_t duration_ms, const std::string& session, int audio_stream_id, int subtitle_stream_id) {
    net::HttpRequest rq;
    rq.method = "POST";
    rq.url = util::with_query(base_ + "/:/timeline",
                              {{"ratingKey", rating_key}, {"key", "/library/metadata/" + rating_key},
                               {"time", std::to_string(time_ms)}, {"state", state}, {"duration", std::to_string(duration_ms)},
                               {"identifier", "com.plexapp.plugins.library"}});
    if(!session.empty())rq.url=util::with_query(rq.url,{{"X-Plex-Session-Identifier",session}});
    if(audio_stream_id>0)rq.url=util::with_query(rq.url,{{"audioStreamID",std::to_string(audio_stream_id)}});
    if(subtitle_stream_id>=0)rq.url=util::with_query(rq.url,{{"subtitleStreamID",std::to_string(subtitle_stream_id)}});
    rq.headers = common_headers(id_, token_);
    if (!session.empty()) rq.headers.emplace_back("X-Plex-Session-Identifier", session);
    rq.max_body_bytes = 64 * 1024;
    rq.timeout_ms=5000;rq.follow_redirects=false;
    auto r = http_.send(rq);
    if(r.error.empty()){auto reply=parse_timeline_reply(r.body);if(reply.terminated)return Result<TimelineReply>::ok(std::move(reply));}
    if (!r.ok()) return http_fail<TimelineReply>(r);
    if(state=="playing"&&time_ms>0){std::lock_guard lock(continue_mutex_);continue_removals_.erase(rating_key);}
    return Result<TimelineReply>::ok({});
}

Result<bool> PlexServer::edit_playlist(const provider::playlist::Edit& e,net::Cancelled cancel){
    using namespace provider::playlist;
    using A=Action;
    auto valid_ref=[this](const provider::Ref& ref){return owns(ref,provider::Resource::Item)&&safe_id(ref.id);};
    if((e.action==A::Create||e.action==A::Rename)&&!valid_name(e.name))return Result<bool>::fail("Invalid playlist name");
    std::string uri;
    if(e.action==A::Create||e.action==A::Add){
        if(!valid_ref(e.media)||!safe_id(scope_.server))return Result<bool>::fail("Invalid playlist media identity");
        auto m=item(e.media,cancel);if(!m||!eligible(*m))return Result<bool>::fail("Movie or episode is unavailable");
        uri="server://";uri+=scope_.server;uri+="/com.plexapp.plugins.library/library/metadata/";uri+=e.media.id;
    }
    std::string path="/playlists",method="PUT";util::Params q;
    if(e.action==A::Create){method="POST";q={{"type","video"},{"smart","0"},{"title",e.name},{"uri",uri}};}
    else{
        if(!valid_ref(e.playlist))return Result<bool>::fail("Invalid playlist identity");
        auto lists=group_items(Group::Playlists,{},cancel);if(!lists)return Result<bool>::fail("Could not verify playlist",lists.http_status);
        auto it=std::find_if(lists->begin(),lists->end(),[&](const auto& m){return m.ref()==e.playlist&&m.type=="playlist";});
        if(it==lists->end()||it->playlist_smart)return Result<bool>::fail("Playlist is unavailable, smart or not confirmed editable");
        path+="/";path+=e.playlist.id;
        if(e.action==A::Add){path+="/items";q={{"uri",uri}};}
        else if(e.action==A::Rename)q={{"title.value",e.name},{"title.locked","1"}};
        else if(e.action==A::Delete)method="DELETE";
        else if(entry_action(e.action)){
            auto entries=group_items(Group::PlaylistItems,e.playlist.id,cancel);
            if(!entries||!valid_index(e)||!matches(*entries,e.expected))return Result<bool>::fail("Playlist changed. Refresh and try again.");
            path+="/items/";path+=(*entries)[e.index].playlist_item_id;
            if(e.action==A::Remove)method="DELETE";
            else {path+="/move";if(e.action==A::MoveDown)q={{"after",(*entries)[e.index+1].playlist_item_id}};else if(e.index>1)q={{"after",(*entries)[e.index-2].playlist_item_id}};}
        }else return Result<bool>::fail("Unsupported playlist action");
    }
    if(cancel&&cancel())return Result<bool>::fail("Cancelled");
    net::HttpRequest rq;rq.method=method;rq.url=util::with_query(base_+path,q);rq.headers=common_headers(id_,token_);rq.follow_redirects=false;rq.timeout_ms=10000;rq.max_body_bytes=1024*1024;rq.cancelled=cancel;
    auto res=http_.send(rq);return res.ok()?Result<bool>::ok(true):Result<bool>::fail("Playlist update not confirmed. Refresh before retrying.",res.status);
}

Result<bool> PlexServer::rate_item(const std::string& key,int rating){
    if(key.empty()||rating< -1||rating>10)return Result<bool>::fail("Invalid rating");
    net::HttpRequest rq;rq.method="PUT";rq.follow_redirects=false;rq.headers=common_headers(id_,token_);
    rq.url=util::with_query(base_+"/:/rate",{{"identifier","com.plexapp.plugins.library"},{"key",key},{"rating",std::to_string(rating)}});
    auto r=http_.send(rq);if(!r.ok())return http_fail<bool>(r);
    {std::lock_guard lock(library_cache_mutex_);library_cache_.clear();}
    return Result<bool>::ok(true);
}
Result<bool> PlexServer::remove_continue_watching(const std::string& key,const std::string& series_key){
    if(key.empty())return Result<bool>::fail("Missing item identity");
    net::HttpRequest rq;rq.method="PUT";rq.follow_redirects=false;rq.headers=common_headers(id_,token_);
    rq.url=util::with_query(base_+"/actions/removeFromContinueWatching",{{"ratingKey",key}});
    auto r=http_.send(rq);if(!r.ok())return http_fail<bool>(r);
    {std::lock_guard lock(continue_mutex_);
        const auto now=std::chrono::steady_clock::now();
        std::erase_if(continue_removals_,[&](const auto& entry){return entry.second.expires<=now;});
        if(continue_removals_.size()>=128)continue_removals_.erase(std::min_element(continue_removals_.begin(),continue_removals_.end(),[](const auto& a,const auto& b){return a.second.expires<b.second.expires;}));
        continue_removals_[key]={series_key,now+std::chrono::seconds(60)};
    }
    return Result<bool>::ok(true);
}
void PlexServer::reconcile_continue(std::vector<MediaItem>& items,bool authoritative){
    std::lock_guard lock(continue_mutex_);
    const auto now=std::chrono::steady_clock::now();
    auto matches=[](const MediaItem& item,const auto& entry){return item.rating_key==entry.first||(!entry.second.series_key.empty()&&item.type=="episode"&&item.grandparent_rating_key==entry.second.series_key);};
    // Once a fresh server response confirms absence, allow future legitimate reappearance.
    std::erase_if(continue_removals_,[&](const auto& entry){return entry.second.expires<=now||(authoritative&&std::none_of(items.begin(),items.end(),[&](const auto& item){return matches(item,entry);}));});
    std::erase_if(items,[&](const auto& item){return std::any_of(continue_removals_.begin(),continue_removals_.end(),[&](const auto& entry){return matches(item,entry);});});
}
Result<PlexServer::HistoryPage> PlexServer::watch_history(int64_t account_id,int start,int size){
    using R=Result<HistoryPage>;
    if(account_id<=0||start<0||start>1000000||size<1||size>100)return R::fail("Invalid history scope or page");
    net::HttpRequest rq;rq.follow_redirects=false;rq.max_body_bytes=4*1024*1024;rq.headers=common_headers(id_,token_);
    rq.headers.emplace_back("X-Plex-Container-Start",std::to_string(start));rq.headers.emplace_back("X-Plex-Container-Size",std::to_string(size));
    rq.url=util::with_query(base_+"/status/sessions/history/all",{{"accountID",std::to_string(account_id)},{"sort","viewedAt:desc"}});
    auto response=http_.send(rq);if(!response.ok())return http_fail<HistoryPage>(response);
    auto j=util::parse_json(response.body);if(!j)return R::fail("Unexpected history response");
    const auto& mc=j->get("MediaContainer");if(!mc.is_object())return R::fail("Unexpected history response");
    auto integer=[](const Json& value,int64_t fallback){
        auto raw=flex_string(value);int64_t n=0;auto [end,ec]=std::from_chars(raw.data(),raw.data()+raw.size(),n);
        return ec==std::errc{}&&end==raw.data()+raw.size()?n:fallback;
    };
    if(!mc.get("offset").is_null()&&integer(mc.get("offset"),-1)!=start)return R::fail("Server did not return the requested history page");
    HistoryPage page;int received=0;const auto& rows=mc.get("Metadata");
    if(rows.is_array()&&rows.size()>size_t(size))return R::fail("Server did not paginate watch history");
    const auto account=std::to_string(account_id);
    auto append=[&](const Json& row){
        ++received;if(flex_string(row.get("accountID"))!=account)return;
        auto item=parse_item(row);tag(item);item.last_viewed_at=integer(row.get("viewedAt"),0);
        if(item.last_viewed_at>0&&item.last_viewed_at<=253402300799LL&&!item.rating_key.empty()&&(item.type=="movie"||item.type=="episode"))page.items.push_back(std::move(item));
    };
    if(rows.is_object())append(rows);else if(rows.is_array())for(const auto& row:rows.items())append(row);
    else if(!rows.is_null()||integer(mc.get("size"),0)>0)return R::fail("Unexpected history entries");
    std::stable_sort(page.items.begin(),page.items.end(),[](const auto& a,const auto& b){return a.last_viewed_at>b.last_viewed_at;});
    page.next=start+received;const auto total=integer(mc.get("totalSize"),-1);
    page.more=received>0&&page.next<=1000000&&(total>=0?page.next<total:received==size);
    return R::ok(std::move(page));
}

Result<bool> PlexServer::set_resume(const std::string& rating_key,int64_t position){
    if(!numeric_path_component(rating_key)||position<=0)return Result<bool>::fail("Invalid resume position.");
    auto j=get_json("/:/progress",{{"key",rating_key},{"identifier","com.plexapp.plugins.library"},{"time",std::to_string(position)},{"state","stopped"}});
    if(!j&&!(j.http_status==0&&j.error=="invalid JSON from server"))return Result<bool>::fail(j.error,j.http_status);
    return Result<bool>::ok(true);
}
Result<bool> PlexServer::mark_watched(const std::string& rating_key) {
    auto j = get_json("/:/scrobble", {{"key", rating_key}, {"identifier", "com.plexapp.plugins.library"}});
    if (!j) {
        // /:/scrobble answers with an empty body: an empty-but-successful reply is not a failure.
        if (j.http_status == 0 && j.error == "invalid JSON from server") return Result<bool>::ok(true);
        return Result<bool>::fail(j.error, j.http_status);
    }
    return Result<bool>::ok(true);
}

Result<bool> PlexServer::mark_unwatched(const std::string& rating_key) {
    auto j = get_json("/:/unscrobble", {{"key", rating_key}, {"identifier", "com.plexapp.plugins.library"}});
    if (!j) {
        if (j.http_status == 0 && j.error == "invalid JSON from server") return Result<bool>::ok(true);  // empty 200 body
        return Result<bool>::fail(j.error, j.http_status);
    }
    return Result<bool>::ok(true);
}

namespace {
int preview_part_id(const MediaItem& item){
    if(item.parts.empty())return 0;
    const auto& part=item.parts.front();if(part.id>0)return part.id;
    // A sparse response can omit id while still carrying the canonical file key.
    std::string_view path=part.key;constexpr std::string_view prefix="/library/parts/";
    if(!path.starts_with(prefix))return 0;
    path.remove_prefix(prefix.size());
    const auto slash=path.find('/');if(slash==std::string_view::npos)return 0;
    const auto digits=path.substr(0,slash);int id=0;auto result=std::from_chars(digits.data(),digits.data()+digits.size(),id);
    return result.ec==std::errc{}&&result.ptr==digits.data()+digits.size()&&id>0?id:0;
}
// Do not guess an index when PMS does not advertise one. Restrict the
// path component to supported names; metadata must never supply a URL.
std::string preview_index_type(const MediaItem& item){
    if(item.parts.empty())return {};
    const auto& type=item.parts.front().indexes;
    return type=="sd"||type=="hd"?type:std::string{};
}
}
std::string PlexServer::seek_thumbnail_url(const MediaItem& item,int64_t ms) const {
    if(!accepts(item.source))return {};
    const int part=preview_part_id(item);const auto type=preview_index_type(item);
    if(part<=0||ms<0||type.empty())return {};
    if(item.duration_ms>0)ms=std::min(ms,item.duration_ms-1);
    // Quantize requests to reduce churn while holding a seek key.
    return util::with_query(base_+"/library/parts/"+std::to_string(part)+"/indexes/"+type+"/"+std::to_string(ms/2000*2000),{{"X-Plex-Token",token_}});
}
std::string PlexServer::preview_index_url(const MediaItem& item) const {
    if(!accepts(item.source))return {};
    const int part=preview_part_id(item);const auto type=preview_index_type(item);
    if(part<=0||type.empty())return {};
    return util::with_query(base_+"/library/parts/"+std::to_string(part)+"/indexes/"+type,{{"X-Plex-Token",token_}});
}
std::optional<BifIndex> PlexServer::fetch_preview_index(const MediaItem& item) const {
    net::HttpRequest rq;const auto url=preview_index_url(item);if(url.empty())return {};
    rq.follow_redirects=false;rq.timeout_ms=10000;rq.max_body_bytes=BifIndex::max_bytes;
    rq.headers=common_headers(id_,token_);
    for(auto& [key,value]:rq.headers)if(key=="Accept")value="application/octet-stream,*/*";
    // PMS supports a downsampled index. This fits long movies into the same
    // bounded memory budget and avoids a large transfer on the TV.
    rq.url=util::with_query(url,{{"interval","10000"}});
    auto response=http_.send(rq);
    if(response.ok()){
        if(auto parsed=BifIndex::parse(std::move(response.body))){WLOG_I("seek preview index: ready (10s interval request)");return parsed;}
        WLOG_W("seek preview index: invalid or unsupported sampled BIF");
    }else WLOG_I("seek preview index: sampled request HTTP %d",response.status);
    // Older servers may not implement the interval option. Do not retry an
    // authorization failure or redirect; preserve the bounded raw fallback.
    if(response.status==401||response.status==403||(response.status>=300&&response.status<400))return {};
    rq.url=url;response=http_.send(rq);
    if(!response.ok()){WLOG_I("seek preview index: raw request HTTP %d",response.status);return {};}
    auto parsed=BifIndex::parse(std::move(response.body));
    if(parsed)WLOG_I("seek preview index: ready (raw BIF)");else WLOG_W("seek preview index: invalid or unsupported raw BIF");
    return parsed;
}
std::string PlexServer::chapter_thumbnail_url(const std::string& path) const {
    if(!safe_chapter_image_path(path))return {};
    return util::with_query(base_+path,{{"X-Plex-Token",token_}});
}

std::string PlexServer::image_url(const std::string& path, int width, int height) const {
    if (path.empty()) return {};
    if(path.starts_with("https://")&&!cloud_artwork(path,{}).empty())return path;
    return util::with_query(base_ + "/photo/:/transcode",
                            {{"width", std::to_string(width)}, {"height", std::to_string(height)}, {"minSize", "1"},
                             {"upscale", "1"}, {"url", path}, {"X-Plex-Token", token_}});
}

std::string PlexServer::direct_play_url(const MediaItem& item, const std::string& session) const {
    if (!accepts(item.source) || item.parts.empty()) return {};
    auto url=util::with_query(base_ + item.parts.front().key, {{"X-Plex-Token", token_}});
    if(!session.empty())url=util::with_query(std::move(url),{{"X-Plex-Client-Identifier",id_.client_id},{"X-Plex-Session-Identifier",session}});
    return url;
}

Result<std::string> pick_connection(net::IHttpClient& http, const ClientIdentity& id, const ServerInfo& server, net::Cancelled cancelled) {
    std::vector<const Connection*> order;
    for (const auto& c : server.connections) order.push_back(&c);
    auto rank = [](const Connection* c) { return c->relay ? 2 : (c->local ? 0 : 1); };
    std::stable_sort(order.begin(), order.end(), [&](const Connection* a, const Connection* b) { return rank(a) < rank(b); });
    std::string last_err = "no connections";
    for (const Connection* c : order) {
        if(cancelled&&cancelled())return Result<std::string>::fail("cancelled");
        PlexServer probe(http, id, c->uri, server.access_token, server.name);
        auto r = probe.identity(cancelled);
        if (r) return Result<std::string>::ok(c->uri);
        last_err = r.error;
    }
    return Result<std::string>::fail("could not reach server (" + last_err + ")");
}

}  // namespace plex
