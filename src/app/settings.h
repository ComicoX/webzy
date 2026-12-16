// User playback settings (persisted as settings.json next to the auth state).
#pragma once
#include <string>
#include <vector>

#include "app/storage.h"
#include "playback/subtitle_style.h"

namespace app {

// Video quality choices, like the Plex apps. max_kbps == 0 means the original file (Direct Play).
struct QualityOption { const char* label; int max_kbps; const char* resolution; };
const std::vector<QualityOption>& quality_options();

struct LanguageOption { const char* code; const char* name; };  // ISO 639-2 codes, as Plex reports them
const std::vector<LanguageOption>& language_options();           // [0] = automatic

struct PlaybackSettings {
    int live_quality = -1;            // -1 = use video quality; otherwise quality_options index
    int quality = 0;                 // index into quality_options(); 0 = original (Direct Play)
    std::string audio_lang;          // "" = automatic (the server's / file's default)
    bool subtitles_on = false;
    std::string subtitle_lang = "eng";
    bool relay_configured = false;
    std::string relay_url;
    bool desktop_hwdec = true;
    bool transcode_software = false;
    bool desktop_onscreen_keyboard=true;
    std::vector<std::string> hidden_home_hubs,home_shelf_order;
    int home_rows = 1;
    int clock_format = 24; // 0 Off, 12 or 24; shared personal wall-clock preference
    int screensaver_minutes = 5; // 0 = Off; personal interface preference
    std::vector<std::string> hidden_profiles; // scoped Plex profile keys (legacy UUIDs migrate in management)
    int profile_setup_mode=0; // 1 Plex, 2 Emby, 3 both, 4 pending profile selection
    std::string admin_profile; // single device-local administrator; empty for legacy installations
    bool show_home_server = false;
    bool show_collections = false;
    bool show_playlists = false;
    bool hide_completed_arr = true; // device administrator preference
    bool desktop_fullscreen = false; // desktop window preference
    bool allow_server_transcoding = true;
    bool allow_direct_play = true;
    bool allow_direct_stream = true;
    int subtitle_size = 100;
    webzy::SubtitleStyle subtitle_style;
    int audio_boost = 100;
    int picture_mode=0; // Fit, Fill, Stretch
    int audio_delay_ms=0; // desktop only
    bool night_mode=false; // desktop PCM compressor
    bool forced_subtitles=false;
    bool emby_account_preferences=false;
    bool auto_check_updates = true;
    bool ask_profile_at_launch = false;
    bool plex_local_only = false;
    bool emby_allow_insecure = false;
    int shared_content_preference = 0; // 0 Ask, 1 Plex, 2 Emby, 3 Best available
    bool allow_audio_downmix = true;
    // 0 = Off, 1 = Manual, 2 = Automatic, 3= Automatic execpt first episode in season
    bool cinema_trailers = false;
    int cinema_trailer_count = 2;
    bool cinema_prerolls = false;
    bool post_play_recommendations = true;
    bool allow_sleep_timer = false;
    bool advanced_playback_statistics = false; // personal, opt-in Info panel
    bool playback_bookmarks = false; // personal, opt-in player action
    bool autoplay_next = true;
    int autoplay_countdown = 10;
    int skip_intro = 1;
    int skip_credits = 1;
    int skip_commercials = 1;
    bool allow_hevc = true;          // let the transcoder use HEVC when it re-encodes
};

PlaybackSettings load_settings(Storage& st);
void save_settings(Storage& st, const PlaybackSettings& s);
// Commit device profile policy without copying the current profile's personal settings.
bool begin_profile_setup(Storage& st, int mode);
bool save_profile_policy(Storage& st, const std::string& administrator, const std::vector<std::string>& hidden, bool choose_profile);
// Device settings remain in settings.json; personal overrides are keyed by authenticated profile.
PlaybackSettings load_profile_settings(Storage& st, const std::string& profile);
void save_profile_settings(Storage& st, const std::string& profile, const PlaybackSettings& s, bool administrator);
inline int live_quality_index(const PlaybackSettings& s) { return s.live_quality < 0 ? s.quality : s.live_quality; }


}  // namespace app
