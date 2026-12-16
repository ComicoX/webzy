#include "util/media_info.h"
#include "plex/parse.h"
#include "plex/preview_images.h"

#include <cstdlib>
#include <cerrno>
#include <cmath>
#include <algorithm>
#include <charconv>

namespace plex {
using util::Json;

std::string flex_string(const Json& j) {
    if (j.is_string()) return j.as_string();
    if (j.is_integer()) return std::to_string(j.as_int());
    return {};
}
int64_t flex_int(const Json& j, int64_t def) {
    if (j.is_number()) return j.as_int(def);
    if (j.is_string() && !j.as_string().empty()) {
        const auto& text=j.as_string();
        char* end = nullptr;
        errno=0;
        const long long v = std::strtoll(text.c_str(), &end, 10);
        if (errno==0&&end==text.c_str()+text.size()&&end!=text.c_str()) return v;
    }
    return def;
}

static MediaItem parse_item_impl(const Json& m,bool include_extras) {
    MediaItem it;
    it.rating_key = flex_string(m.get("ratingKey"));
    it.type = m.get("type").as_string();
    it.subtype=m.get("subtype").as_string();it.extra_type=int(flex_int(m.get("extraType")));
    it.playlist_type=m.get("playlistType").as_string();
    // A missing/malformed flag is not proof of a manually editable playlist.
    const auto& smart=m.get("smart");
    it.playlist_smart=it.type=="playlist"&&(it.playlist_type!="video"||(smart.is_bool()?smart.as_bool():flex_int(smart,-1)!=0));
    it.playlist_item_id=flex_string(m.get("playlistItemID"));
    it.title = m.get("title").as_string();
    it.edition_title = m.get("editionTitle").as_string();
    it.alternate_display_title=m.get("displayTitle").as_string();
    if(it.alternate_display_title.empty()||util::looks_like_media_filename(it.alternate_display_title))it.alternate_display_title=m.get("originalTitle").as_string();
    it.summary = m.get("summary").as_string();
    const auto merge_summary=[&](const Json& x){auto s=x.get("tag").as_string();if(s.empty())s=x.get("summary").as_string();if(s.size()>it.summary.size())it.summary=std::move(s);};
    const auto& summaries=m.get("Summary");if(summaries.is_object())merge_summary(summaries);else for(const auto& x:summaries.items())merge_summary(x);
    it.last_viewed_at=flex_int(m.get("lastViewedAt"));
    it.added_at=flex_int(m.get("addedAt"));
    it.release_date=m.get("originallyAvailableAt").as_string();
    it.watchlisted_at=std::max<int64_t>(0,flex_int(m.get("watchlistedAt")));
    for(const auto& kind:{"Role","Director","Writer","Producer"}){
        auto add=[&](const Json& p){Person person{flex_string(p.get("id")),p.get("tag").as_string(),p.get("role").as_string(),p.get("thumb").as_string(),kind};if(person.role.empty())person.role=person.filter=="Role"?"Actor":kind;if(!person.name.empty())it.people.push_back(std::move(person));};
        const auto& people=m.get(kind);if(people.is_object())add(people);else for(const auto& p:people.items())add(p);
    }
    if(include_extras){const auto& extras=m.get("Extras").get("Metadata");if(extras.is_object())it.extras.push_back(parse_item_impl(extras,false));else for(const auto& e:extras.items())if(it.extras.size()<100)it.extras.push_back(parse_item_impl(e,false));}
    it.content_rating = m.get("contentRating").as_string();
    auto score=[](const Json& j){
        double v=-1;
        if(j.is_number())v=j.as_double();
        else if(j.is_string()){
            const auto& text=j.as_string();char* end=nullptr;v=std::strtod(text.c_str(),&end);
            if(end==text.c_str()||end!=text.c_str()+text.size())return -1.0;
        }
        return std::isfinite(v)&&v>=0&&v<=10?v:-1.0;
    };
    it.rating=score(m.get("rating"));it.audience_rating=score(m.get("audienceRating"));it.user_rating=score(m.get("userRating"));it.rating_image=m.get("ratingImage").as_string();it.audience_rating_image=m.get("audienceRatingImage").as_string();
    auto genre=[&](const Json& g){if(!g.get("tag").as_string().empty())it.genres.push_back(g.get("tag").as_string());};
    const auto& genres=m.get("Genre");if(genres.is_object())genre(genres);else for(const auto& g:genres.items())genre(g);
    it.thumb = m.get("thumb").as_string();
    if(it.thumb.empty())it.thumb=m.get("composite").as_string();
    it.art = m.get("art").as_string();
    auto image=[&](const Json& x){auto type=x.get("type").as_string(),url=x.get("url").as_string();if(url.empty())url=x.get("key").as_string();if(it.thumb.empty()&&(type=="coverPoster"||type=="coverArt"||type=="poster"))it.thumb=url;if(it.art.empty()&&(type=="background"||type=="art"||type=="backdrop"))it.art=url;};
    const auto& images=m.get("Image");if(images.is_object())image(images);else for(const auto& x:images.items())image(x);
    it.parent_rating_key = flex_string(m.get("parentRatingKey"));
    it.parent_title = m.get("parentTitle").as_string();
    it.grandparent_rating_key = flex_string(m.get("grandparentRatingKey"));
    it.grandparent_title = m.get("grandparentTitle").as_string();
    it.grandparent_thumb = m.get("grandparentThumb").as_string();
    if(it.thumb.empty())it.thumb=m.get("parentThumb").as_string();
    if(it.art.empty())it.art=m.get("grandparentArt").as_string();
    if(it.art.empty())it.art=m.get("parentArt").as_string();
    it.year = static_cast<int>(flex_int(m.get("year")));
    it.index = static_cast<int>(flex_int(m.get("index")));
    it.parent_index = static_cast<int>(flex_int(m.get("parentIndex")));
    it.leaf_count = static_cast<int>(flex_int(m.get("leafCount")));
    it.viewed_leaf_count = static_cast<int>(flex_int(m.get("viewedLeafCount")));
    it.view_count = static_cast<int>(flex_int(m.get("viewCount")));
    it.duration_ms = flex_int(m.get("duration"));
    it.view_offset_ms = flex_int(m.get("viewOffset"));
    const auto marker_offset=[](const Json& value)->int64_t{
        if(value.is_integer())return value.as_int();
        if(!value.is_string())return -1;
        const auto& text=value.as_string();int64_t offset=-1;
        const auto result=std::from_chars(text.data(),text.data()+text.size(),offset);
        return result.ec==std::errc{}&&result.ptr==text.data()+text.size()?offset:-1;
    };
    const auto parse_chapters=[&](const Json& source,int64_t duration){
        std::vector<Chapter> chapters;
        auto add=[&](const Json& c){
            auto start=marker_offset(c.get("startTimeOffset"));
            if(start<0||(duration>0&&start>=duration)||chapters.size()>=512)return;
            auto title=c.get("tag").as_string();if(title.empty())title=c.get("title").as_string();
            auto thumb=c.get("thumb").as_string();
            if(!safe_chapter_image_path(thumb))thumb.clear();
            chapters.push_back({start,std::move(title),std::move(thumb)});
        };
        const auto& direct=source.get("Chapter");
        const auto& c=direct.is_null()?source.get("Chapters").get("Chapter"):direct;
        if(c.is_object())add(c);else for(const auto& entry:c.items())add(entry);
        std::stable_sort(chapters.begin(),chapters.end(),[](const auto& a,const auto& b){return a.start_ms<b.start_ms;});
        chapters.erase(std::unique(chapters.begin(),chapters.end(),[](const auto& a,const auto& b){return a.start_ms==b.start_ms;}),chapters.end());
        for(size_t i=0;i<chapters.size();++i)if(chapters[i].title.empty()||util::looks_like_media_filename(chapters[i].title))chapters[i].title="Chapter "+std::to_string(i+1);
        return chapters;
    };
    it.chapters=parse_chapters(m,it.duration_ms);
    const auto add_marker=[&](const Json& marker){
        const auto type=marker.get("type").as_string();
        const auto start=marker_offset(marker.get("startTimeOffset")), end=marker_offset(marker.get("endTimeOffset"));
        if(it.markers.size()>=128 || (type!="intro"&&type!="credits"&&type!="commercial") || start<0 || end<=start || (it.duration_ms>0&&end>it.duration_ms))return;
        it.markers.push_back({type=="intro"?PlaybackMarker::Kind::Intro:type=="commercial"?PlaybackMarker::Kind::Commercial:PlaybackMarker::Kind::Credits,start,end,type=="credits"&&(marker.get("final").as_bool()||flex_string(marker.get("final"))=="1"||marker.get("final").as_string()=="true")});
    };
    const auto& markers=m.get("Marker");if(markers.is_object())add_marker(markers);else for(const auto& marker:markers.items())add_marker(marker);
    for(const Json* state:{&m.get("watchlisted"),&m.get("UserState").get("watchlisted"),&m.get("userState").get("watchlisted")}){
        if(state->is_bool()||state->is_number()||state->is_string()){
            it.watchlist_known=true;
            it.watchlisted=state->as_bool()||state->as_int()==1||state->as_string()=="true"||state->as_string()=="1";break;
        }
    }
    it.guid = m.get("guid").as_string();
    auto guid=[&](const Json& g){if(!g.get("id").as_string().empty())it.guids.push_back(g.get("id").as_string());};
    const auto& guids=m.get("Guid");if(guids.is_object())guid(guids);else for(const auto& g:guids.items())guid(g);
    it.index_known = flex_int(m.get("index"), -1) >= 0;
    it.parent_index_known = flex_int(m.get("parentIndex"), -1) >= 0;
    it.episode_numbers_known = it.index_known && it.parent_index_known;
    const auto entries=[](const Json& j){std::vector<const Json*> out;if(j.is_object())out.push_back(&j);else if(j.is_array())for(const auto& v:j.items())if(v.is_object())out.push_back(&v);return out;};
    bool first_media = true;
    for (const auto* media_entry : entries(m.get("Media"))) {
        const auto& media=*media_entry;
        MediaVersion version;
        version.id = flex_string(media.get("id"));
        version.duration_ms = flex_int(media.get("duration"));
        version.video_resolution = flex_string(media.get("videoResolution"));
        version.video_codec = media.get("videoCodec").as_string();
        version.audio_codec = media.get("audioCodec").as_string();
        version.container = media.get("container").as_string();
        version.bitrate_kbps = static_cast<int>(flex_int(media.get("bitrate")));
        version.width = static_cast<int>(flex_int(media.get("width")));
        version.height = static_cast<int>(flex_int(media.get("height")));
        if (first_media) {
            first_media = false;
            it.video_resolution = flex_string(media.get("videoResolution"));
            it.video_codec = media.get("videoCodec").as_string();
            it.audio_codec = media.get("audioCodec").as_string();
            it.container = media.get("container").as_string();
            it.bitrate_kbps = static_cast<int>(flex_int(media.get("bitrate")));
            it.width = static_cast<int>(flex_int(media.get("width")));
            it.height = static_cast<int>(flex_int(media.get("height")));
        }
        if (it.duration_ms == 0) it.duration_ms = flex_int(media.get("duration"));  // some items only carry it here
        for (const auto* part_entry : entries(media.get("Part"))) {
            const auto& part=*part_entry;
            MediaPart p;
            p.id = static_cast<int>(flex_int(part.get("id")));
            p.key = part.get("key").as_string();
            p.container = part.get("container").as_string();
            p.size = flex_int(part.get("size"));
            p.size_known = flex_int(part.get("size"), -1) >= 0;
            p.file = part.get("file").as_string();
            p.duration_ms = flex_int(part.get("duration"));
            p.indexes=part.get("indexes").as_string();
            p.chapters=parse_chapters(part,p.duration_ms>0?p.duration_ms:version.duration_ms);
            for (const Json& st : part.get("Stream").items()) {
                if(version.hdr.empty()&&flex_int(st.get("streamType"))==1){
                    auto range=util::lowercase_trimmed(st.get("videoDynamicRange").as_string());if(range.empty())range=util::lowercase_trimmed(st.get("displayTitle").as_string());
                    const auto transfer=util::lowercase_trimmed(st.get("colorTrc").as_string());
                    if(range.find("dolby vision")!=std::string::npos||range=="dovi"||flex_int(st.get("DOVIPresent"))==1||st.get("DOVIPresent").as_bool())version.hdr="Dolby Vision";
                    else if(range.find("hdr10+")!=std::string::npos)version.hdr="HDR10+";
                    else if(range.find("hdr10")!=std::string::npos)version.hdr="HDR10";
                    else if(range.find("hlg")!=std::string::npos||transfer=="arib-std-b67")version.hdr="HLG";
                    else if(range.find("hdr")!=std::string::npos||transfer=="smpte2084")version.hdr="HDR";
                    else if(range=="sdr")version.hdr="SDR";
                }
                if(flex_int(st.get("streamType"))==1&&version.frame_rate<=0){
                    const auto& rate=st.get("frameRate");const double fps=rate.is_number()?rate.as_double():util::media_number(rate.as_string());
                    if(fps>0&&fps<=1000)version.frame_rate=fps;
                }
                MediaStream ms;
                ms.id = static_cast<int>(flex_int(st.get("id")));
                ms.type = static_cast<int>(flex_int(st.get("streamType")));
                ms.index = static_cast<int>(flex_int(st.get("index"), -1));
                ms.channels = static_cast<int>(flex_int(st.get("channels")));
                ms.codec = st.get("codec").as_string();
                ms.language = st.get("language").as_string();
                ms.language_code = st.get("languageCode").as_string();
                ms.display_title = st.get("displayTitle").as_string();
                ms.title = st.get("title").as_string();
                ms.key = st.get("key").as_string();
                ms.selected = st.get("selected").as_bool() || flex_int(st.get("selected")) == 1 || st.get("selected").as_string()=="true";
                ms.is_default = st.get("default").as_bool();
                auto flag=[&](const char* key){const auto& v=st.get(key);return v.as_bool()||flex_int(v)==1||v.as_string()=="true";};
                ms.forced = flag("forced");
                ms.hearing_impaired = flag("hearingImpaired");
                ms.commentary = flag("commentary");
                if (ms.id != 0 && ms.type != 0) p.streams.push_back(std::move(ms));
            }
            if (!p.key.empty()) version.parts.push_back(std::move(p));
        }
        if(version.parts.size()==1&&version.parts.front().chapters.empty())
            version.parts.front().chapters=parse_chapters(media,version.duration_ms>0?version.duration_ms:version.parts.front().duration_ms);
        if(it.versions.empty()){it.hdr=version.hdr;it.frame_rate=version.frame_rate;}
        it.versions.push_back(std::move(version));
    }
    const auto root_chapters=std::move(it.chapters);
    for(auto& version:it.versions){
        if(version.parts.size()==1&&version.parts.front().chapters.empty()){
            auto& chapters=version.parts.front().chapters;
            for(const auto& ch:root_chapters){
                const auto media_id=chapter_image_media_id(ch.thumb);
                const bool single=it.versions.size()==1;
                if((single&&(media_id.empty()||version.id.empty()||media_id==version.id))||(!single&&!version.id.empty()&&media_id==version.id))chapters.push_back(ch);
            }
        }
        // Reject chapter artwork explicitly referring to a different media version.
        for(auto& part:version.parts){
            for(auto& ch:part.chapters){auto media_id=chapter_image_media_id(ch.thumb);if(!media_id.empty()&&!version.id.empty()&&media_id!=version.id)ch.thumb.clear();}
            it.parts.push_back(part);
        }
    }
    it.chapters.clear();
    if(!it.parts.empty())it.chapters=it.parts.front().chapters;
    return it;
}

MediaItem parse_item(const Json& m){return parse_item_impl(m,true);}

std::vector<Library> parse_libraries(const Json& root) {
    std::vector<Library> out;
    const auto& dirs=root.get("MediaContainer").get("Directory");
    auto add=[&](const Json& d){
        Library l;
        l.id = flex_string(d.get("key"));
        l.title = d.get("title").as_string();
        l.type = d.get("type").as_string();
        if (!l.id.empty()) out.push_back(std::move(l));
    };
    if(dirs.is_object())add(dirs);else for(const auto& d:dirs.items())add(d);
    return out;
}

Page parse_page(const Json& root) {
    Page p;
    const Json& mc = root.get("MediaContainer");
    const auto& metadata=mc.get("Metadata");
    if(metadata.is_object())p.items.push_back(parse_item(metadata));else for(const auto& m:metadata.items())p.items.push_back(parse_item(m));
    p.total = static_cast<int>(flex_int(mc.get("totalSize"), flex_int(mc.get("size"), static_cast<int64_t>(p.items.size()))));
    return p;
}

std::vector<Hub> parse_hubs(const Json& root) {
    std::vector<Hub> out;
    const auto& entries=root.get("MediaContainer").get("Hub");
    auto add=[&](const Json& h){
        Hub hub;
        hub.title = h.get("title").as_string();
        hub.identifier = h.get("hubIdentifier").as_string();
        const auto& entries=h.get("Metadata");if(entries.is_object())hub.items.push_back(parse_item(entries));else for (const Json& m : entries.items()) hub.items.push_back(parse_item(m));
        if (!hub.items.empty()) out.push_back(std::move(hub));
    };
    if(entries.is_object())add(entries);else for(const auto& h:entries.items())add(h);
    return out;
}

static bool provides_server(const std::string& provides) {
    size_t i = 0;
    while (i <= provides.size()) {
        size_t j = provides.find(',', i);
        if (j == std::string::npos) j = provides.size();
        if (provides.compare(i, j - i, "server") == 0 && j - i == 6) return true;
        i = j + 1;
    }
    return false;
}

std::vector<ServerInfo> parse_resources(const Json& root) {
    std::vector<ServerInfo> out;
    for (const Json& r : root.items()) {
        if (!provides_server(r.get("provides").as_string())) continue;
        ServerInfo s;
        s.name = r.get("name").as_string();
        s.client_identifier = r.get("clientIdentifier").as_string();
        s.access_token = r.get("accessToken").as_string();
        s.owned = r.get("owned").as_bool();
        for (const Json& c : r.get("connections").items()) {
            Connection conn;
            conn.uri = c.get("uri").as_string();
            conn.local = c.get("local").as_bool();
            conn.relay = c.get("relay").as_bool();
            if (!conn.uri.empty()) s.connections.push_back(std::move(conn));
        }
        if (!s.client_identifier.empty()) out.push_back(std::move(s));
    }
    return out;
}

std::optional<Pin> parse_pin(const Json& root) {
    Pin p;
    p.id = flex_int(root.get("id"));
    p.code = root.get("code").as_string();
    if (p.id == 0 || p.code.empty()) return std::nullopt;
    return p;
}

std::vector<HomeUser> parse_home_users(const Json& root) {
    std::vector<HomeUser> out;
    for (const Json& u : root.get("users").items()) {
        HomeUser h;
        h.uuid = u.get("uuid").as_string();
        h.name = u.get("friendlyName").as_string();
        if (h.name.empty()) h.name = u.get("title").as_string();
        if (h.name.empty()) h.name = u.get("username").as_string();
        h.thumb = u.get("thumb").as_string();
        h.admin = u.get("admin").as_bool();
        h.guest = u.get("guest").as_bool();
        h.restricted = u.get("restricted").as_bool();
        h.protected_ = u.get("protected").as_bool();
        if (!h.uuid.empty()) out.push_back(std::move(h));
    }
    return out;
}

std::optional<std::string> parse_switch_token(const Json& root) {
    const std::string& t = root.get("authToken").as_string();
    if (t.empty()) return std::nullopt;
    return t;
}

}  // namespace plex
