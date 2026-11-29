#include "plex/plex_server.h"

#include <algorithm>

#include "plex/parse.h"
#include "plex/plex_tv.h"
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

Result<Json> PlexServer::get_json(const std::string& path, const util::Params& q, net::Cancelled cancelled) {
    if (cancelled && cancelled()) return Result<Json>::fail("cancelled");
    net::HttpRequest rq;
    rq.url = util::with_query(base_ + path, q);
    rq.headers = common_headers(id_, token_);
    rq.cancelled = std::move(cancelled);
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
        x.provider=flex_string(s.get("providerTitle")); x.label=flex_string(s.get("fileName"));
        if(x.label.empty())x.label=flex_string(s.get("filename"));
        if(x.label.empty())x.label=flex_string(s.get("title"));
        if(x.label.empty())x.label=flex_string(s.get("displayTitle"));
        if(x.label.empty())x.label=x.language+" "+x.codec;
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
Result<bool> PlexServer::select_stream(int part_id,bool audio,int stream_id) {
    if(part_id<=0||stream_id<0||(audio&&stream_id==0))return Result<bool>::fail("Invalid stream selection");
    net::HttpRequest rq;rq.method="PUT";rq.headers=common_headers(id_,token_);rq.follow_redirects=false;
    rq.url=util::with_query(base_+"/library/parts/"+std::to_string(part_id),{{audio?"audioStreamID":"subtitleStreamID",std::to_string(stream_id)},{"allParts","1"}});
    auto r=http_.send(rq);return r.ok()?Result<bool>::ok(true):http_fail<bool>(r);
}
bool PlexServer::queue_stream_selection(int part_id,bool audio,int stream_id){
    if(part_id<=0||stream_id<0||(audio&&stream_id==0))return false;
    std::lock_guard lock(stream_queue_mutex_);
    pending_stream_selections_[{part_id,audio}]=stream_id;
    return true;
}
void PlexServer::flush_stream_selections(){
    std::lock_guard sender(stream_send_mutex_);
    for(;;){
        std::map<std::pair<int,bool>,int> batch;
        {std::lock_guard lock(stream_queue_mutex_);batch.swap(pending_stream_selections_);}
        if(batch.empty())return;
        for(const auto& [key,id]:batch){auto r=select_stream(key.first,key.second,id);if(!r)WLOG_W("Plex stream preference failed: %s",r.error.c_str());}
    }
}
Result<bool> PlexServer::download_subtitle(const std::string& key,const SubtitleResult& s) {
    net::HttpRequest rq;rq.method="PUT";rq.headers=common_headers(id_,token_);rq.follow_redirects=false;
    rq.url=util::with_query(base_+"/library/metadata/"+util::url_encode(key)+"/subtitles",{{"key",s.key},{"codec",s.codec},{"language",s.language},{"providerTitle",s.provider},{"forced",s.forced?"1":"0"},{"hearingImpaired",s.hearing_impaired?"1":"0"}});
    auto r=http_.send(rq);return r.ok()?Result<bool>::ok(true):http_fail<bool>(r);
}

Result<std::vector<MediaItem>> PlexServer::completed_recordings(const std::vector<RecordingRule>& rules,const std::vector<Grab>& grabs){
    std::vector<MediaItem> out;std::vector<std::string> seen;
    auto add=[&](const Grab& g){
        if(g.status!="completed"&&g.status!="complete"&&g.status!="finished")return;
        if(g.rating_key.empty()||std::find(seen.begin(),seen.end(),g.rating_key)!=seen.end()||seen.size()>=100)return;
        seen.push_back(g.rating_key);auto m=metadata(g.rating_key);
        if(m&&m->playable()&&!m->parts.empty()&&!m->parts.front().key.empty())out.push_back(std::move(*m));
    };
    for(auto& g:grabs)add(g);for(auto& r:rules)for(auto& g:r.upcoming)add(g);
    return Result<std::vector<MediaItem>>::ok(std::move(out));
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

Result<std::vector<Library>> PlexServer::libraries() {
    auto j = get_json("/library/sections");
    if (!j) return Result<std::vector<Library>>::fail(j.error, j.http_status);
    return Result<std::vector<Library>>::ok(parse_libraries(*j));
}

Result<std::vector<std::pair<std::string,std::string>>> PlexServer::library_genres(const std::string& id){
    using Genres=std::vector<std::pair<std::string,std::string>>;
    auto j=get_json("/library/sections/"+util::url_encode(id)+"/genre");if(!j)return Result<Genres>::fail(j.error,j.http_status);Genres g;
    auto add=[&](const util::Json& d){auto key=flex_string(d.get("key"));auto title=flex_string(d.get("title"));
        if(!key.empty()&&!title.empty()&&key.find_first_not_of("0123456789")==std::string::npos)g.emplace_back(key,title);};
    const auto& directories=j->get("MediaContainer").get("Directory");
    if(directories.is_object())add(directories);else for(const auto& d:directories.items())add(d);
    return Result<Genres>::ok(std::move(g));
}

std::optional<Page> PlexServer::cached_library_page(const std::string& section_id,int size,const util::Params& filters) const {
    const auto key=util::with_query(section_id+":"+std::to_string(size),filters);
    std::lock_guard lock(library_cache_mutex_);auto it=library_cache_.find(key);
    if(it==library_cache_.end()||std::chrono::steady_clock::now()-it->second.fetched>std::chrono::minutes(2))return {};
    return it->second.page;
}

Result<Page> PlexServer::library_items(const std::string& section_id, int start, int size, const util::Params& filters) {
    auto q=filters;q.emplace_back("X-Plex-Container-Start",std::to_string(start));q.emplace_back("X-Plex-Container-Size",std::to_string(size));
    auto j = get_json("/library/sections/" + util::url_encode(section_id) + "/all",q);
    if (!j) return Result<Page>::fail(j.error, j.http_status);
    auto page=parse_page(*j);
    if(start==0&&size>0&&size<=120){
        const auto key=util::with_query(section_id+":"+std::to_string(size),filters);
        std::lock_guard lock(library_cache_mutex_);
        library_cache_.insert_or_assign(key,CachedPage{page,std::chrono::steady_clock::now()});
        if(library_cache_.size()>16){auto oldest=std::min_element(library_cache_.begin(),library_cache_.end(),[](const auto& a,const auto& b){return a.second.fetched<b.second.fetched;});library_cache_.erase(oldest);}
    }
    return Result<Page>::ok(std::move(page));
}

Result<std::vector<Hub>> PlexServer::home_hubs(int count) {
    auto j=get_json("/hubs/promoted", {{"count",std::to_string(count)},{"includeGuids","1"}});
    if(!j||parse_hubs(*j).empty())j=get_json("/hubs", {{"count",std::to_string(count)}});
    if(!j) return Result<std::vector<Hub>>::fail(j.error,j.http_status);
    auto hubs=parse_hubs(*j);
    hubs.erase(std::remove_if(hubs.begin(),hubs.end(),[](const Hub& h){return h.identifier=="home.continue"||h.identifier=="home.ondeck";}),hubs.end());
    return Result<std::vector<Hub>>::ok(std::move(hubs));
}

Result<std::vector<MediaItem>> PlexServer::continue_watching(int count) {
    auto j = get_json("/hubs", {{"count", std::to_string(count)}, {"identifier", "home.continue,home.ondeck"}});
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
    return Result<std::vector<MediaItem>>::ok(std::move(out));
}

Result<MediaItem> PlexServer::metadata(const std::string& rating_key, net::Cancelled cancelled, bool include_extras) {
    if(cancelled&&cancelled())return Result<MediaItem>::fail("cancelled");
    flush_stream_selections();
    util::Params q={{"includeGuids","1"}};if(include_extras)q.emplace_back("includeExtras","1");
    auto j = get_json("/library/metadata/" + util::url_encode(rating_key), q, std::move(cancelled));
    if (!j) return Result<MediaItem>::fail(j.error, j.http_status);
    const Json& list = j->get("MediaContainer").get("Metadata");
    if (list.size() == 0) return Result<MediaItem>::fail("item not found", 404);
    return Result<MediaItem>::ok(parse_item(list.is_object()?list:list[0]));
}

Result<std::vector<MediaItem>> PlexServer::episodes(const std::string& key){
    auto j=get_json("/library/metadata/"+util::url_encode(key)+"/allLeaves");
    if(!j)return Result<std::vector<MediaItem>>::fail(j.error,j.http_status);
    return Result<std::vector<MediaItem>>::ok(parse_page(*j).items);
}

Result<std::vector<MediaItem>> PlexServer::extras(const std::string& key){
    auto j=get_json("/library/metadata/"+util::url_encode(key)+"/extras");
    if(!j)return Result<std::vector<MediaItem>>::fail(j.error,j.http_status);
    auto items=parse_page(*j).items;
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
    return Result<std::vector<MediaItem>>::ok(std::move(out));
}

Result<std::vector<MediaItem>> PlexServer::person_items(const Person& p){
    std::vector<MediaItem> out;
    if(p.id.empty()||p.id.find_first_not_of("0123456789")!=std::string::npos)return Result<std::vector<MediaItem>>::fail("Plex did not provide a local person identifier");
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
    return Result<std::vector<MediaItem>>::ok(std::move(out));
}
Result<std::vector<MediaItem>> PlexServer::children(const std::string& rating_key, net::Cancelled cancelled) {
    auto j = get_json("/library/metadata/" + util::url_encode(rating_key) + "/children", {}, std::move(cancelled));
    if (!j) return Result<std::vector<MediaItem>>::fail(j.error, j.http_status);
    return Result<std::vector<MediaItem>>::ok(parse_page(*j).items);
}

Result<std::vector<MediaItem>> PlexServer::lookup_guids(const std::string& guids, bool show, net::Cancelled cancelled) {
    auto j = get_json("/library/all", {{"guid", guids}, {"type", show ? "2" : "1"}, {"includeGuids", "1"}}, std::move(cancelled));
    if (!j) return Result<std::vector<MediaItem>>::fail(j.error, j.http_status);
    return Result<std::vector<MediaItem>>::ok(parse_page(*j).items);
}

Result<std::vector<Hub>> PlexServer::search(const std::string& query, int limit, net::Cancelled cancelled) {
    auto j = get_json("/hubs/search", {{"query", query}, {"limit", std::to_string(limit)}, {"includeGuids", "1"}}, std::move(cancelled));
    if (!j) return Result<std::vector<Hub>>::fail(j.error, j.http_status);
    return Result<std::vector<Hub>>::ok(parse_hubs(*j));
}

Result<bool> PlexServer::report_timeline(const std::string& rating_key, int64_t time_ms, const std::string& state,
                                         int64_t duration_ms, const std::string& session) {
    net::HttpRequest rq;
    rq.method = "POST";
    rq.url = util::with_query(base_ + "/:/timeline",
                              {{"ratingKey", rating_key}, {"key", "/library/metadata/" + rating_key},
                               {"time", std::to_string(time_ms)}, {"state", state}, {"duration", std::to_string(duration_ms)}});
    rq.headers = common_headers(id_, token_);
    if (!session.empty()) rq.headers.emplace_back("X-Plex-Session-Identifier", session);
    auto r = http_.send(rq);
    if (!r.ok()) return http_fail<bool>(r);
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

std::string PlexServer::image_url(const std::string& path, int width, int height) const {
    if (path.empty()) return {};
    return util::with_query(base_ + "/photo/:/transcode",
                            {{"width", std::to_string(width)}, {"height", std::to_string(height)}, {"minSize", "1"},
                             {"upscale", "1"}, {"url", path}, {"X-Plex-Token", token_}});
}

std::string PlexServer::direct_play_url(const MediaItem& item) const {
    if (item.parts.empty()) return {};
    return util::with_query(base_ + item.parts.front().key, {{"X-Plex-Token", token_}});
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
