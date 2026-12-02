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
    int quality = 0;                 // index into quality_options(); 0 = original (Direct Play)
    std::string audio_lang;          // "" = automatic (the server's / file's default)
    bool subtitles_on = false;
    std::string subtitle_lang = "eng";
    bool relay_configured = false;
    std::string relay_url;
    bool desktop_hwdec = true;
    bool transcode_software = false;
    bool desktop_onscreen_keyboard=true;
    std::vector<std::string> hidden_home_hubs;
    int home_rows = 1;
    std::vector<std::string> hidden_profiles;
    bool show_home_server = false;
    bool show_collections = false;
    bool show_playlists = false;
    bool desktop_fullscreen = false; // desktop window preference
    bool allow_server_transcoding = true;
    bool allow_direct_play = true;
    bool allow_direct_stream = true;
    int subtitle_size = 100;
    webzy::SubtitleStyle subtitle_style;
    int audio_boost = 100;
    bool auto_check_updates = true;
    bool plex_local_only = false;
    bool emby_allow_insecure = false;
    int shared_content_preference = 0; // 0 Ask, 1 Plex, 2 Emby
    bool allow_audio_downmix = true;
    // 0 = Off, 1 = Manual, 2 = Automatic, 3= Automatic execpt first episode in season
    bool cinema_trailers = false;
    int cinema_trailer_count = 2;
    bool cinema_prerolls = false;
    bool post_play_recommendations = true;
    bool allow_sleep_timer = false;
    bool autoplay_next = true;
    int autoplay_countdown = 10;
    int skip_intro = 1;
    int skip_credits = 1;
    int skip_commercials = 1;
    bool allow_hevc = true;          // let the transcoder use HEVC when it re-encodes
};

PlaybackSettings load_settings(Storage& st);
void save_settings(Storage& st, const PlaybackSettings& s);

}  // namespace app
