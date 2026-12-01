#pragma once
#include <cstdint>
#include <cstddef>
#include <string>
#include <vector>
#include "util/strutil.h"

namespace plex {

struct ClientIdentity {
    std::string client_id;  // persistent random id
    std::string product = "Webzy";
    std::string version = WEBZY_BUILD_VERSION;
    std::string platform = "Linux";
    std::string device_name = "Webzy";
};

struct Pin { int64_t id = 0; std::string code; };

// A Plex Home member ("profile"). `protected_` = needs a 4-digit PIN to switch to.
struct HomeUser {
    std::string uuid, name, thumb;
    bool admin = false, guest = false, restricted = false, protected_ = false;
};

struct Connection { std::string uri; bool local = false, relay = false; };
struct ServerInfo {
    std::string name, client_identifier, access_token;
    bool owned = false;
    std::vector<Connection> connections;
};

struct Library { std::string id, title, type; };

// One stream inside a media file: video (type 1), audio (2) or subtitle (3).
struct MediaStream {
    int id = 0, type = 0, index = -1, channels = 0;
    std::string codec, language, language_code, display_title, title, key;  // key: external subtitle file
    bool selected = false, is_default = false, forced = false;
    bool hearing_impaired = false, commentary = false;
    // Keep descriptive track titles alongside Plex's generic display labels.
    static void append_track_title(std::string& label, const std::string& title) {
        if(title.empty()||util::looks_like_media_filename(title))return;
        auto lower=[](std::string value){for(auto& c:value)c=static_cast<char>(std::tolower(static_cast<unsigned char>(c)));return value;};
        if(lower(label).find(lower(title))==std::string::npos)label+=" · "+title;
    }
    // "English (AC3 5.1)" style label for menus.
    std::string label() const {
        std::string s;
        if (!display_title.empty()&&!util::looks_like_media_filename(display_title)) {
            s=display_title;
            append_track_title(s,title);
        } else if (!title.empty()&&!util::looks_like_media_filename(title)) s=title;
        else {
            s = language.empty() ? "Unknown" : language;
            if (!codec.empty()) s += " (" + codec + (channels > 0 ? " " + std::to_string(channels) + "ch" : "") + ")";
        }
        if(forced&&type==3)append_track_title(s,"Forced");
        if(hearing_impaired&&type==3&&s.find("Hearing Impaired")==std::string::npos)append_track_title(s,"SDH");
        if(commentary&&type==2)append_track_title(s,"Commentary");
        return s;
    }
};

struct Chapter { int64_t start_ms=0; std::string title, thumb; };
struct MediaPart { std::string key, container; int64_t size = 0; std::vector<MediaStream> streams; std::string file; int64_t duration_ms = 0; bool size_known = false; int id = 0; std::string indexes; std::vector<Chapter> chapters; };
struct MediaVersion {
    std::string id;
    int64_t duration_ms = 0;
    std::vector<MediaPart> parts;
    std::string video_resolution, video_codec, audio_codec, container;
    int bitrate_kbps = 0, width = 0, height = 0;
    std::string hdr;
};

struct Person { std::string id, name, role, thumb, filter; };
struct PlaybackMarker {
    enum class Kind { Intro, Credits, Commercial };
    Kind kind;
    int64_t start_ms, end_ms;
    bool final=false;
};
// Client-only intent for the next playback, never parsed from server metadata.
// IDs belong to one exact media part; zero is meaningful only for subtitles.
struct PreplayTracks {
    int part_id=0, audio_id=0, subtitle_id=-1;
    bool active() const { return part_id>0&&(audio_id>0||subtitle_id>=0); }
};
struct MediaItem {
    std::string rating_key, type, title, summary, content_rating;
    std::string subtype;
    int extra_type=0;
    bool trailer() const { return type=="clip"&&(subtype=="trailer"||extra_type==1); }
    std::string thumb, art, playlist_type, playlist_item_id, edition_title;
    std::string parent_rating_key, parent_title, grandparent_rating_key, grandparent_title, grandparent_thumb;
    int year = 0, index = 0, parent_index = 0, leaf_count = 0, viewed_leaf_count = 0, view_count = 0;
    int64_t duration_ms = 0, view_offset_ms = 0;
    std::vector<MediaPart> parts;
    std::vector<PlaybackMarker> markers;
    std::vector<Chapter> chapters;
    bool watchlisted = false, watchlist_known = false;
    std::vector<std::string> genres;
    std::vector<Person> people;
    std::vector<MediaItem> extras;
    int64_t last_viewed_at=0, added_at=0;
    std::string guid;
    std::vector<std::string> guids;
    std::vector<MediaVersion> versions;
    bool episode_numbers_known = false;
    bool index_known = false, parent_index_known = false;
    bool explicit_version = false;
    size_t part_index = 0; // active file index within the selected Media entry
    size_t media_index = 0;  // selected Plex Media array index for transcoding
    std::string video_resolution, video_codec, audio_codec, container;  // from the first Media entry
    int bitrate_kbps = 0, width = 0, height = 0;

    std::string rating_image,audience_rating_image,hdr;
    double rating=-1,audience_rating=-1,user_rating=-1;
    std::string alternate_display_title; // only used for presentation; canonical title and identity retained
    PreplayTracks preplay_tracks;
    std::string pretty_title() const {
        if(!title.empty()&&!util::looks_like_media_filename(title))return title;
        if(!alternate_display_title.empty()&&!util::looks_like_media_filename(alternate_display_title))return alternate_display_title;
        if(type=="episode")return index_known?"Episode "+std::to_string(index):"Episode";
        if(type=="season")return index_known?"Season "+std::to_string(index):"Season";
        if(type=="show")return "Untitled series";
        if(type=="movie")return "Untitled movie";
        return "Untitled";
    }

    std::vector<const MediaStream*> streams_of(int type) const {
        std::vector<const MediaStream*> out;
        if (!parts.empty()) for (const auto& st : parts.front().streams) if (st.type == type) out.push_back(&st);
        return out;
    }
    std::vector<const MediaStream*> audio_streams() const { return streams_of(2); }
    std::vector<const MediaStream*> subtitle_streams() const { return streams_of(3); }
    bool playable() const { return type == "movie" || type == "episode" || type == "clip"; }
    bool playable_cinema_clip() const {
        if(type!="clip"||rating_key.empty()||rating_key.find_first_not_of("0123456789")!=std::string::npos||parts.size()!=1)return false;
        const auto& key=parts.front().key;
        if(key.empty()||key.size()>4096||key.find_first_of("\r\n#\\")!=std::string::npos||key.find("..")!=std::string::npos)return false;
        const auto query=key.find('?');const auto path=key.substr(0,query);
        if(path.find('%')!=std::string::npos||path.find("//")!=std::string::npos)return false;
        if(path.rfind("/library/parts/",0)==0)return query==std::string::npos;
        // PMS can proxy Internet Video Archive trailers at this same-origin endpoint.
        const std::string prefix="/services/iva/assets/";
        if(!trailer()||path.rfind(prefix,0)!=0)return false;
        const auto end=path.find('/',prefix.size());
        return end!=std::string::npos&&end>prefix.size()&&path.substr(prefix.size(),end-prefix.size()).find_first_not_of("0123456789")==std::string::npos&&path.substr(end)=="/video.mp4";
    }
    bool has_children() const { return type == "show" || type == "season" || type == "collection"; }
    // Fully watched: a played movie/episode, or a show/season whose episodes are all played.
    bool watched() const {
        if (has_children()) return leaf_count > 0 && viewed_leaf_count >= leaf_count;
        return view_count > 0 && view_offset_ms == 0;
    }
    int unwatched_count() const { return has_children() && leaf_count > viewed_leaf_count ? leaf_count - viewed_leaf_count : 0; }
    // 16:9 image for wide cards: an episode's still, a movie's backdrop.
    const std::string& landscape_image() const { return (type == "episode" || art.empty()) ? thumb : art; }
    // Poster to show for an episode is the show's; otherwise the item's own.
    const std::string& card_image() const { return (type == "episode" && !grandparent_thumb.empty()) ? grandparent_thumb : thumb; }
};

struct Hub { std::string title, identifier; std::vector<MediaItem> items; std::string page_path; int page_offset=0; bool page_more=false; std::vector<std::pair<std::string,std::string>> page_params; int empty_page_streak=0; };
struct Page { std::vector<MediaItem> items; int total = 0; };

}  // namespace plex
