#pragma once
#include "provider/playlist_edit.h"
#include "provider/catalog.h"
#include "plex/models.h"
#include "playback/playback_engine.h"
#include "plex/preview_images.h"
#include "util/executor.h"
#include "media/srt.h"
namespace emby {
struct Session {
    std::string endpoint, server_id, server_name, user_id, user_name, token;
    bool admin=false;
    // Connect credentials are server-specific, not the cloud account token.
    std::string connect_user={},connect_key={},local_endpoint={},remote_endpoint={};
    provider::Scope scope() const { return {provider::Kind::Emby,server_id,user_id}; }
    bool valid() const;
    bool operator==(const Session&) const = default;
};
// Canonical HTTP(S) API base, including /emby. No credentials, query or fragment.
std::optional<std::string> normalize_address(std::string address);
// LAN discovery replies are untrusted hints; no credentials are sent by discovery.
struct LanServer { std::string address, id, name; };
std::optional<LanServer> parse_lan_reply(const std::string& reply,const std::string& sender);
std::vector<LanServer> discover_lan();
using LanDiscovery=std::function<std::vector<LanServer>()>;
bool address_allowed(const std::string& canonical,bool allow_insecure);
struct ConnectServer {
    std::string id,name,local_endpoint,remote_endpoint,connect_user,access_key;
};
// Cloud credentials are used only on the fixed HTTPS Connect origin.
util::Result<std::vector<ConnectServer>> connect_servers(net::IHttpClient&,const plex::ClientIdentity&,const std::string& username,const std::string& password);
util::Result<Session> connect_server(net::IHttpClient&,const plex::ClientIdentity&,const ConnectServer&,bool allow_insecure=false,const std::string& expected_user={});
util::Result<Session> authenticate(net::IHttpClient&,const plex::ClientIdentity&,const std::string& address,const std::string& username,const std::string& password,bool allow_insecure=false,const std::string& expected_server={});
util::Result<Session> restore(net::IHttpClient&,const plex::ClientIdentity&,Session session,bool allow_insecure=false);
util::Result<bool> logout(net::IHttpClient&,const plex::ClientIdentity&,const Session&,bool allow_insecure=false);
// Scoped file playback. Never open server filesystem paths or arbitrary media URLs.
struct PlaybackOptions {
    bool direct_play=true, direct_stream=true, transcode=true, hls=true, native=false, downmix=true;
    bool force_hls=false, force_encode=false, subtitles_on=false;
    bool room=false; // original-file-only; never request a transcoder in a room
    int quality_kbps=0, max_width=0, max_height=0;
    int audio_index=-1, subtitle_index=-1; // -1 automatic, -2 subtitles off
    int64_t position_ms=-1; // -1 uses saved position or zero
    std::string audio_lang, subtitle_lang, media_source_id, previous_session;
    bool forced_subtitles=false;
    bool account_preferences=false;
};
struct PlaybackTrack {
    int index=-1;
    std::string type, label, codec, language;
    bool external=false, forced=false, local_text=false;
};
struct RemoteSubtitle { std::string id,label; };
util::Result<std::vector<RemoteSubtitle>> search_subtitles(provider::Catalog&,const provider::Ref&,const std::string& source,const std::string& language,net::Cancelled={});
util::Result<int> download_subtitle(provider::Catalog&,const provider::Ref&,const std::string& source,const std::string& id,net::Cancelled={});
struct DirectPlayback {
    provider::MediaItem item;
    webzy::PlaybackSource source;
    std::string media_source_id, play_session_id;
    std::vector<PlaybackTrack> tracks;
    int audio_index=-1, subtitle_index=-2;
    int64_t offset_ms=0, duration_ms=0;
    bool remux_requested=false;
    bool preview_allowed=false;
    std::vector<media::SrtCue> external_cues;
    std::optional<int64_t> size_bytes;
    std::optional<bool> account_autoplay;
    std::vector<provider::Ref> additional_parts;
};
// Exact, authenticated original-file candidates; no playback URL or token.
struct RoomFile { std::string source_id; int64_t duration_ms=0; std::optional<int64_t> size_bytes; };
struct RoomFiles { provider::MediaItem item; std::vector<RoomFile> files; };
util::Result<RoomFiles> room_files(provider::Catalog&,const provider::Ref&,net::Cancelled cancelled={});
util::Result<DirectPlayback> prepare_direct(provider::Catalog&,const provider::Ref&,bool resume,net::Cancelled cancelled={});
util::Result<DirectPlayback> prepare_playback(provider::Catalog&,const provider::Ref&,bool resume,const PlaybackOptions&,net::Cancelled cancelled={});
void stop_encoding(provider::Catalog&,const std::string& play_session_id);
enum class CheckIn { Started, Progress, Stopped };
struct PlaybackReport {
    provider::Ref item;
    std::string media_source_id, play_session_id;
    int audio_index=-1, subtitle_index=-2;
    std::optional<int64_t> position_ms;
    bool paused=false, hls=false, remux_requested=false, failed=false;
    std::string event="TimeUpdate";
    int subtitle_delay_ms=0;
};
util::Result<bool> report_playback(provider::Catalog&,CheckIn,const PlaybackReport&);
// Queue check-ins and encoding retirement in order for this authenticated connection.
void queue_checkin(std::shared_ptr<provider::Catalog>,util::Executor&,CheckIn,PlaybackReport,bool retire_encoding=false,std::function<void()> done={},std::function<void(bool)> after_report={});
std::optional<plex::BifIndex> preview_index(provider::Catalog&,const provider::Ref&,const std::string& media_source,net::Cancelled={});
util::Result<bool> edit_playlist(provider::Catalog&,const provider::playlist::Edit&,net::Cancelled={});
enum class Browse { Favorites, Collections, CollectionItems, Playlists, PlaylistItems, RecentlyWatched, Person };
util::Result<std::vector<provider::MediaItem>> browse(provider::Catalog&,Browse,const std::string& id={},net::Cancelled={});
util::Result<std::vector<provider::MediaItem>> upcoming(provider::Catalog&,net::Cancelled={});
std::string remote_socket_url(provider::Catalog&);
bool register_remote(provider::Catalog&);
std::optional<int64_t> command_integer(const util::Json&);
std::vector<provider::Ref> cinema_prefix(provider::Catalog&,const provider::Ref&,bool resume,int trailers,bool prerolls,net::Cancelled={});
util::Result<std::vector<provider::MediaItem>> similar(provider::Catalog&,const provider::Ref&);
util::Result<std::vector<std::pair<std::string,std::string>>> filter_choices(provider::Catalog&,const provider::Ref&,const std::string&);
util::Result<bool> favorite(provider::Catalog&,const provider::Ref&,bool);
util::Result<bool> hide_resume(provider::Catalog&,const provider::Ref&);
util::Result<bool> rate(provider::Catalog&,const provider::Ref&,int);
util::Result<bool> set_resume(provider::Catalog&,const provider::MediaItem&,int64_t);
util::Result<bool> set_watched(provider::Catalog&,const provider::Ref&,bool);
util::Result<std::vector<provider::MediaItem>> episode_queue(provider::Catalog&,const provider::Ref& series,net::Cancelled cancelled={});
// Catalog bound to the verified session and application-owned transport.
std::shared_ptr<provider::Catalog> connection(net::IHttpClient&, const plex::ClientIdentity&, const Session&);
}
