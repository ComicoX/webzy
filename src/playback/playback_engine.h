// Platform playback abstraction. Business logic (Plex/Jellyfin/Emby, Watch Party) only ever
// sees this interface. Implementations: MockPlaybackEngine (desktop/tests) and, later,
// the LG Starfish adapter (see docs/00-audit.md section 4).
#pragma once
#include <cstdint>
#include "playback/subtitle_style.h"
#include <memory>
#include <optional>
#include <utility>
#include <string>
#include <vector>

namespace webzy {

enum class PlaybackState { Idle, Loading, Playing, Paused, Ended, Error };

inline bool valid_stream_index(int i) { return i>=0 && i<65536; }

struct PlaybackSource {
    std::string url;
    int64_t start_ms = 0;
    int64_t duration_hint_ms = 0;  // from server metadata; engines that know better may ignore it
    bool hls = false; // Plex HLS; seek by requesting a fresh server offset
    int preferred_audio_index=-1, preferred_subtitle_index=-1; // -1 auto, -2 subtitles off
    bool low_latency=false; // live streams and synchronized rooms: smaller read-ahead
    bool live_offset=false; // server-positioned live HLS starts at the first available segment
    int64_t hls_sequence=-1; // exact retained media sequence for native Emby Live TV
    bool expect_audio=false; // Plex VOD confirms this part has audio
};

// A decoded frame from a software engine (desktop). TV engines render to a hardware video
// plane behind the UI and never provide one.
struct VideoFrame { const uint8_t* rgba = nullptr; int w = 0, h = 0, stride = 0; };

// An audio or subtitle track inside the file being played (Direct Play).
struct Track {
    int id = 0;
    std::string type;  // "audio" | "sub"
    std::string title, lang, codec;
    int channels = 0;
    bool selected = false, forced = false, is_default = false;
    std::string subtitle_header{}; // Matroska ASS/SSA codec private data (bounded)
    int stream_index=-1;
};

struct SubtitleFont { std::string name; std::vector<uint8_t> bytes; };
struct SubtitleBitmapRect { int x=0,y=0,w=0,h=0; std::vector<uint8_t> rgba; };
struct SubtitleBitmap { int canvas_w=0,canvas_h=0; std::vector<SubtitleBitmapRect> rects; };
struct SubtitleBitmapCue { int64_t start=0,end=0; std::shared_ptr<const SubtitleBitmap> image; };
inline bool pgs_codec(const std::string& codec) { return codec=="hdmv_pgs_subtitle"||codec=="pgs"||codec=="pgssub"||codec=="hdmv_pgs"||codec=="sup"; }
inline bool native_bitmap_codec(const std::string& codec) { return codec=="hdmv_pgs_subtitle"||codec=="dvd_subtitle"||codec=="pgs"||codec=="pgssub"||codec=="hdmv_pgs"||codec=="vobsub"||codec=="dvb_subtitle"||codec=="dvbsub"||codec=="xsub"||codec=="sup"; }
inline bool native_text_codec(const std::string& codec) { return codec=="subrip"||codec=="srt"||codec=="text"||codec=="webvtt"||codec=="mov_text"||codec=="tx3g"||codec=="ass"||codec=="ssa"; }
inline bool native_ass_codec(const std::string& codec) { return codec=="ass"||codec=="ssa"; }
// Diagnostic snapshots are independent of playback control. A missing measurement is
// not zero; byte counts are unread/forward cache data, not decoder occupancy.
struct PlaybackStatistics {
    std::optional<int64_t> buffered_bytes, buffer_capacity_bytes, input_bytes_per_second;
    std::optional<double> buffered_seconds, av_sync_seconds;
    std::optional<int64_t> output_dropped_frames, decoder_dropped_frames;
};
class IPlaybackEngine {
public:
    virtual ~IPlaybackEngine() = default;
    // An unavailable runtime backend must reject playback before issuing server requests.
    virtual bool available() const { return true; }
    virtual bool using_software_video_decode() const {return false;}
    virtual bool supports_hls() const { return true; }
    virtual bool supports_hls_seek() const { return true; }
    virtual std::optional<std::pair<int64_t,int64_t>> cached_seek_window_ms() const { return {}; }
    virtual bool hardware_video_plane() const { return false; }
    // Set the logical video viewport; hardware backend fits aspect ratio inside it.
    virtual bool set_video_viewport(int,int,int,int) { return false; }
    virtual const char* backend_name() const { return "Unknown playback backend"; }
    virtual bool load(const PlaybackSource& src) = 0;
    virtual std::string error_message() const { return {}; }
    // Only explicit transport failures qualify for a fresh standalone VOD session.
    virtual bool missing_audio() const { return false; }
    virtual bool transient_network_failure() const { return false; }
    virtual bool recovery_paused() const { return false; }
    virtual void play() = 0;
    virtual void pause() = 0;
    virtual void seek_ms(int64_t position_ms) = 0;
    virtual void stop() = 0;
    virtual PlaybackState state() const = 0;
    virtual int64_t position_ms() const = 0;
    virtual int64_t duration_ms() const = 0;
    // Local overlays sample the presented video clock, not a queued seek or
    // playback report. Backends may supply a frame-specific clock.
    virtual std::optional<int64_t> subtitle_position_ms() const {
        if(!progress_valid()||seek_pending())return {};
        return position_ms();
    }
    // Buffering is independent of play/pause intent on an asynchronous engine.
    virtual bool paused_for_sync() const { return state() != PlaybackState::Playing; }
    virtual bool buffering() const { return state() == PlaybackState::Loading; }
    // Native engines must not report progress before a frame has actually been presented.
    virtual bool progress_valid() const { return true; }
    virtual bool first_frame_shown() const { return state() == PlaybackState::Playing || state() == PlaybackState::Paused; }
    virtual bool can_set_rate() const { return false; }
    virtual void set_rate(double) {}
    virtual bool seek_pending() const { return false; }
    virtual bool try_seek_ms(int64_t ms) { seek_ms(ms); return true; }
    virtual bool try_play() { play(); return true; }
    // Called every frame from the main loop; engines that need a pump (mock clock) override it.
    virtual void update(int /*dt_ms*/) {}
    // Latest frame for the UI to draw, or false when the engine draws elsewhere / has none yet.
    virtual bool video_frame(VideoFrame& /*out*/) { return false; }
    // Track selection inside the playing file. Engines that cannot do this return no tracks, and the
    // app falls back to asking the server for a different stream.
    virtual std::vector<std::string> playback_details() { return {}; }
    virtual PlaybackStatistics playback_statistics() const { return {}; }
    // Fit=0, Fill=1 (center crop), Stretch=2. Applies to the next load.
    virtual void set_picture_mode(int) {}
    virtual void set_audio_processing(int /*delay_ms*/,bool /*night_mode*/) {}
    virtual void set_subtitle_delay_ms(int) {}
    virtual void set_subtitle_style(const SubtitleStyle&, int /*size*/) {}
    virtual std::string subtitle_text() { return {}; }
    virtual std::string subtitle_rendering_method() { return {}; }
    // Stateless, worker-thread safe external subtitle decoding. Returns a reason on failure.
    virtual std::shared_ptr<const SubtitleBitmap> subtitle_bitmap() { return {}; }
    virtual std::vector<Track> tracks() { return {}; }
    virtual void select_track(const std::string& /*type*/, int /*id; 0 = off for subtitles*/) {}
    // Applied to the next load(): preferred audio language (ISO 639-2, "" = default) and subtitles.
    virtual bool handles_transcoded_audio_gain() const {return false;}
    virtual void set_allow_audio_downmix(bool) {}
    virtual void set_presentation_preferences(int /*subtitle_size*/, int /*audio_boost*/) {}
    virtual bool supports_client_subtitles() const { return true; }
    virtual void set_preferences(const std::string& /*audio_lang*/, bool /*subtitles_on*/, const std::string& /*subtitle_lang*/) {}
};

}  // namespace webzy
