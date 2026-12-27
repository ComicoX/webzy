// A connected Plex Media Server. All calls are synchronous: run them via util::Executor.
// Reference: Plezy lib/services/plex_client.dart (endpoint paths and parameters).
#pragma once
#include "provider/playlist_edit.h"
#include <string>
#include <vector>

#include <optional>
#include <mutex>
#include <chrono>
#include <map>

#include "net/http.h"
#include "plex/livetv.h"
#include "plex/models.h"
#include "provider/catalog.h"
#include "plex/preview_images.h"
#include "util/json.h"
#include "util/result.h"
#include "util/strutil.h"

namespace plex {

class PlexServer : public provider::Catalog {
public:
    PlexServer(net::IHttpClient& http, ClientIdentity id, std::string base_url, std::string token, std::string name = {}, provider::Scope scope = {})
        : http_(http), id_(std::move(id)), base_(std::move(base_url)), token_(std::move(token)), name_(std::move(name)), scope_(scope.kind==provider::Kind::Plex?std::move(scope):provider::Scope{}) {}

    net::ConnectionSpeed test_connection(net::Cancelled cancelled) override;
    const std::string& name() const override { return name_; }
    const std::string& base_url() const { return base_; }

    const provider::Scope& scope() const override { return scope_; }
    provider::Capabilities capabilities() const override { return provider::plex_capabilities; }
    // Legacy Plex-only paths (including room resolution) may use unscoped parsed
    // metadata. Scoped data must match exactly; never accept another provider.
    bool accepts(const provider::Scope& source) const {
        return source.legacy_plex() || (scope_.valid() && scope_.kind==provider::Kind::Plex && source==scope_);
    }
    util::Result<Page> library_page(const provider::Ref& ref,int start,int size,const util::Params& filters={},net::Cancelled cancel={}) override {
        if(!owns(ref,provider::Resource::Library))return util::Result<Page>::fail("Library belongs to another connection");
        return library_items(ref.id,start,size,filters,std::move(cancel));
    }
    std::optional<Page> cached_page(const provider::Ref& ref,int size,const util::Params& filters={}) const override {
        if(!owns(ref,provider::Resource::Library))return {};
        return cached_library_page(ref.id,size,filters);
    }
    util::Result<MediaItem> item(const provider::Ref& ref,net::Cancelled cancelled={}) override {
        if(!owns(ref,provider::Resource::Item))return util::Result<MediaItem>::fail("Item belongs to another connection");
        auto result=metadata(ref.id,std::move(cancelled),true);
        if(result && result->rating_key!=ref.id)return util::Result<MediaItem>::fail("Unexpected item identity");
        return result;
    }
    util::Result<std::vector<MediaItem>> child_items(const provider::Ref& ref,net::Cancelled cancelled={}) override {
        if(!owns(ref,provider::Resource::Item))return util::Result<std::vector<MediaItem>>::fail("Item belongs to another connection");
        return children(ref.id,std::move(cancelled));
    }
    std::string artwork_url(const provider::Ref& ref,const std::string& path,int width,int height) const override {
        return owns(ref,provider::Resource::Item)?image_url(path,width,height):std::string{};
    }

    util::Result<bool> identity(net::Cancelled cancelled = {});  // GET /identity, used to probe a connection
    util::Result<std::vector<Library>> libraries() override;
    util::Result<std::vector<Library>> browse_libraries();
    void seed_libraries(std::vector<Library> libraries);
    util::Result<std::vector<std::pair<std::string,std::string>>> library_genres(const std::string& section_id);
    util::Result<std::vector<std::pair<std::string,std::string>>> library_filter_choices(const std::string& section_id,const std::string& field,net::Cancelled cancelled={});
    std::optional<Page> cached_library_page(const std::string& section_id, int size, const util::Params& filters = {}) const;
    util::Result<Page> library_items(const std::string& section_id, int start, int size, const util::Params& filters = {}, net::Cancelled cancel = {});
    util::Result<bool> edit_playlist(const provider::playlist::Edit&,net::Cancelled cancelled={});
    enum class Group { Collections, CollectionItems, Playlists, PlaylistItems };
    util::Result<std::vector<MediaItem>> group_items(Group group,const std::string& id={},net::Cancelled cancelled={});
    util::Result<std::vector<Hub>> home_hubs(int count = 12) override;
    util::Result<std::vector<MediaItem>> continue_watching(int count = 20) override;
    util::Result<MediaItem> metadata(const std::string& rating_key, net::Cancelled cancelled = {}, bool include_extras=false);
    util::Result<std::vector<MediaItem>> cinema_prefix(const std::string& server_id,const std::string& movie_key,int trailers,bool prerolls,net::Cancelled cancelled={});
    util::Result<std::vector<MediaItem>> extras(const std::string& rating_key);
    util::Result<std::vector<MediaItem>> episodes(const std::string& rating_key,bool* complete=nullptr);
    util::Result<std::vector<MediaItem>> related(const std::string& rating_key);
    util::Result<std::vector<MediaItem>> person_items(const Person& person);
    util::Result<std::vector<MediaItem>> children(const std::string& rating_key, net::Cancelled cancelled = {});
    util::Result<std::vector<MediaItem>> lookup_guids(const std::string& guids, bool show, net::Cancelled cancelled = {});
    util::Result<std::vector<Hub>> search(const std::string& query, int limit = 20, net::Cancelled cancelled = {}) override;

    util::Result<bool> select_stream(int part_id, bool audio, int stream_id, const std::string& playback_session = {},bool all_parts=true);
    bool queue_stream_selection(int part_id,bool audio,int stream_id,const std::string& playback_session = {});
    void flush_stream_selections();
    // state: "playing" | "paused" | "stopped" | "buffering"
    struct TimelineReply { bool terminated = false; std::string reason; std::optional<CaptureBuffer> capture_buffer{}, playback_stream{}; };
    static TimelineReply parse_timeline_reply(const std::string& body);
    util::Result<TimelineReply> report_timeline(const std::string& rating_key, int64_t time_ms, const std::string& state,
                                       int64_t duration_ms, const std::string& session = {},
                                       int audio_stream_id = -1, int subtitle_stream_id = -1);
    util::Result<bool> rate_item(const std::string& key,int rating); // -1 clears a rating
    util::Result<bool> remove_continue_watching(const std::string& key, const std::string& series_key = {});
    // Owner-thread shelf reconciliation, scoped to this authenticated server instance.
    void reconcile_continue(std::vector<MediaItem>& items, bool authoritative);
    struct HistoryPage { std::vector<MediaItem> items; int next=0; bool more=false; };
    util::Result<HistoryPage> watch_history(int64_t account_id,int start,int size);
    util::Result<bool> set_resume(const std::string& rating_key,int64_t position);
    util::Result<bool> mark_watched(const std::string& rating_key);
    util::Result<bool> mark_unwatched(const std::string& rating_key);

    // ---- Live TV / DVR (the tuner is attached to the server; the server records and schedules)
    util::Result<std::vector<Dvr>> dvrs(bool fresh=true);                       // GET /livetv/dvrs
    util::Result<std::vector<EpgProvider>> epg_providers();      // GET /media/providers
    util::Result<std::vector<Channel>> channels(const std::vector<EpgProvider>& providers);
    util::Result<std::vector<Program>> guide(const std::vector<EpgProvider>& providers, int64_t from_epoch, int64_t to_epoch);
    util::Result<TuneResult> tune(const std::string& dvr_key, const std::string& channel_identifier);
    struct PlaybackDecision {
        std::string url, mode, video, audio, reason, output, transcode_session, container;
        int64_t hls_sequence=-1;
        std::optional<double> live_origin_epoch{};
        std::optional<CaptureBuffer> live_window{};
    };
    util::Result<PlaybackDecision> active_playback(const std::string& rating_key, const std::string& session, int part_id=0);
    static PlaybackDecision parse_playback_decision(const std::string& body, int part_id=0);
    util::Result<PlaybackDecision> live_stream_decision(const TuneResult& tune, std::optional<int> offset_seconds, bool allow_hevc = true,
                                              int max_kbps = 0, const std::string& resolution = {}, bool native_ts = false, int audio_boost = 100, const std::string& transcode_session = {});
    // HLS URL for a tuned session. offset_seconds time-shifts into the capture buffer.
    // max_kbps > 0 caps the video bitrate (the transcoder re-encodes if the broadcast is higher).
    util::Result<std::string> live_stream_url(const TuneResult& tune, std::optional<int> offset_seconds, bool allow_hevc = true,
                                              int max_kbps = 0, const std::string& resolution = {}, bool native_ts = false, int audio_boost = 100);
    // Keeps the tuner session alive (heartbeat) and releases it on state "stopped".
    util::Result<bool> stop_transcode(const std::string& session);
    util::Result<TimelineReply> live_timeline(const TuneResult& tune, const std::string& state, int64_t time_ms, int64_t playback_ms);
    util::Result<std::vector<RuleTemplate>> recording_templates(const std::string& program_guid);
    util::Result<bool> create_recording(const RuleTemplate& tpl);
    util::Result<bool> edit_recording(const std::string& key,const std::vector<std::pair<std::string,std::string>>& prefs);
    util::Result<bool> move_recording(const std::string& key,const std::string& after);
    util::Result<std::vector<RecordingRule>> recording_rules();
    util::Result<RecordingRule> recording_rule(const std::string& key);
    util::Result<std::vector<Grab>> scheduled_recordings();
    util::Result<std::vector<MediaItem>> completed_recordings(const std::vector<RecordingRule>& rules,const std::vector<Grab>& grabs);
    util::Result<bool> delete_recording_rule(const std::string& key);
    util::Result<bool> cancel_grab(const std::string& id);

    struct SubtitleResult { std::string key, codec, language, label, provider; bool forced=false, hearing_impaired=false; };
    util::Result<std::vector<SubtitleResult>> search_subtitles(const std::string& rating_key,const std::string& language);
    util::Result<std::string> subtitle_file(const std::string& path,size_t max_bytes=4*1024*1024);
    util::Result<bool> download_subtitle(const std::string& rating_key,const SubtitleResult& result);
    // ---- Transcoded playback (any quality below Original, or server-side audio/subtitle choice)
    struct TranscodeOptions {
        int max_kbps = 0;                 // 0 = no cap
        std::string resolution;           // e.g. "1280x720", empty = source
        int64_t start_ms = 0;
        int audio_stream_id = 0, subtitle_stream_id = 0;  // 0 = server default / off
        bool allow_hevc = true;
        bool allow_direct_stream = true;
        bool prefer_hevc_fmp4 = false;  // desktop hardware fallback; never for native TS input
        int subtitle_size=100, audio_boost=100;
        std::string session;              // X-Plex-Session-Identifier (same id as timeline reports)
        bool convert_audio=false; // retry a missing HLS audio stream without copying the original codec
    };
    // Asks the server's transcoder to prepare the stream (decision call), then returns the HLS URL.
    util::Result<bool> direct_play_decision(const MediaItem& item, const std::string& session, int audio, int subtitle, int64_t position, const std::string& decision_id={});
    util::Result<PlaybackDecision> transcode_decision(const MediaItem& item, const TranscodeOptions& opts);
    util::Result<std::string> transcode_url(const MediaItem& item, const TranscodeOptions& opts);

    // URLs handed to the image loader / player. They embed the token.
    std::string seek_thumbnail_url(const MediaItem& item,int64_t ms) const;
    std::string preview_index_url(const MediaItem& item) const;
    std::optional<BifIndex> fetch_preview_index(const MediaItem& item) const;
    std::string chapter_thumbnail_url(const std::string& path) const;
    std::string image_url(const std::string& path, int width, int height) const;
    std::string direct_play_url(const MediaItem& item, const std::string& session = {}) const;  // empty when the item has no part

private:
    util::Result<util::Json> get_json(const std::string& path, const util::Params& q = {}, net::Cancelled cancelled = {},size_t max_body_bytes=0);
    struct CachedPage { Page page; std::chrono::steady_clock::time_point fetched; };
    std::mutex stream_queue_mutex_, stream_send_mutex_;
    std::mutex library_list_mutex_, dvr_list_mutex_;
    std::optional<std::vector<Library>> library_list_;
    std::optional<std::vector<Dvr>> dvr_list_;
    std::chrono::steady_clock::time_point library_list_at_{},dvr_list_at_{};
    util::Result<std::vector<Library>> library_list(bool fresh);
    std::mutex continue_mutex_;
    struct ContinueRemoval { std::string series_key; std::chrono::steady_clock::time_point expires; };
    std::map<std::string,ContinueRemoval> continue_removals_;
    struct StreamSelection { int id; std::string playback_session; };
    std::map<std::pair<int,bool>,StreamSelection> pending_stream_selections_;
    mutable std::mutex library_cache_mutex_;
    std::map<std::string,CachedPage> library_cache_;
    net::IHttpClient& http_;
    ClientIdentity id_;
    std::string base_, token_, name_;
    const provider::Scope scope_;
    void tag(MediaItem& item) const {
        item.source=scope_;
        for(auto& person:item.people)person.source=scope_;
        for(auto& extra:item.extras)tag(extra);
    }
    void tag(std::vector<MediaItem>& items) const { for(auto& item:items)tag(item); }
    void tag(std::vector<Hub>& hubs) const { for(auto& hub:hubs){hub.source=scope_;tag(hub.items);} }

};

// Pick the first reachable connection: local direct, then remote direct, then relay.
// Each candidate is probed with GET /identity.
util::Result<std::string> pick_connection(net::IHttpClient& http, const ClientIdentity& id, const ServerInfo& server, net::Cancelled cancelled = {});

}  // namespace plex
