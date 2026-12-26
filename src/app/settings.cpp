#include "app/settings.h"

#include <algorithm>

#include "util/json.h"

namespace app {

const std::vector<QualityOption>& quality_options() {
    static const std::vector<QualityOption> q = {
        {"Original (Direct Play)", 0, ""},
        {"20 Mbps (1080p)", 20000, "1920x1080"},
        {"12 Mbps (1080p)", 12000, "1920x1080"},
        {"8 Mbps (1080p)", 8000, "1920x1080"},
        {"4 Mbps (720p)", 4000, "1280x720"},
        {"3 Mbps (720p)", 3000, "1280x720"},
        {"2 Mbps (480p)", 2000, "854x480"},
        {"1.5 Mbps (480p)", 1500, "854x480"},
        // Append to preserve existing persisted quality indices.
        {"40 Mbps (4K)", 40000, "3840x2160"},
        {"80 Mbps (4K)", 80000, "3840x2160"},
        {"30 Mbps (4K)", 30000, "3840x2160"},
        {"50 Mbps (4K)", 50000, "3840x2160"},
        {"60 Mbps (4K)", 60000, "3840x2160"},
        {"70 Mbps (4K)", 70000, "3840x2160"},
    };
    return q;
}

const std::vector<LanguageOption>& language_options() {
    static const std::vector<LanguageOption> l = {
        {"", "Automatic"}, {"eng", "English"}, {"rum", "Romanian"}, {"spa", "Spanish"}, {"fre", "French"}, {"ger", "German"},
        {"ita", "Italian"}, {"por", "Portuguese"}, {"hun", "Hungarian"}, {"pol", "Polish"}, {"rus", "Russian"},
        {"jpn", "Japanese"}, {"kor", "Korean"}, {"chi", "Chinese"}, {"ara", "Arabic"}, {"tur", "Turkish"},
    };
    return l;
}

static PlaybackSettings decode_settings(const util::Json* j) {
    PlaybackSettings s;
    if (j) {
            const int q = static_cast<int>(j->get("quality").as_int(0));
            s.quality = (q >= 0 && q < static_cast<int>(quality_options().size())) ? q : 0;
            const auto live = j->get("liveQuality").as_int(-1);
            s.live_quality = live >= 0 && live < int(quality_options().size()) ? int(live) : -1;
            s.ask_profile_at_launch = j->get("askProfileAtLaunch").as_bool(false);
            s.audio_lang = j->get("audioLang").as_string();
            s.subtitles_on = j->get("subtitlesOn").as_bool(false);
            s.picture_mode=int(std::clamp<int64_t>(j->get("pictureMode").as_int(),0,2));
            s.audio_delay_ms=int(std::clamp<int64_t>(j->get("audioDelayMs").as_int(),-2000,2000));
            s.night_mode=j->get("nightMode").as_bool(false);
            s.forced_subtitles=j->get("forcedSubtitles").as_bool(false);
            s.emby_account_preferences=j->get("embyAccountPreferences").as_bool(false);
            if (!j->get("subtitleLang").as_string().empty()) s.subtitle_lang = j->get("subtitleLang").as_string();
            s.relay_configured = j->get("relayConfigured").as_bool(false);
            s.relay_url = j->get("relayUrl").as_string();
            s.desktop_onscreen_keyboard=j->get("desktopOnscreenKeyboard").as_bool(true);
            s.transcode_software=j->get("transcodeSoftware").as_bool(false);
            s.desktop_hwdec = j->get("desktopHwdec").as_bool(true);
            for (const auto& v : j->get("hiddenHomeHubs").items()) if(v.is_string()&&!v.as_string().empty()&&v.as_string().size()<=10000&&s.hidden_home_hubs.size()<512)s.hidden_home_hubs.push_back(v.as_string());
            for(const auto& v:j->get("homeShelfOrder").items())if(v.is_string()&&!v.as_string().empty()&&v.as_string().size()<=10000&&s.home_shelf_order.size()<512&&std::find(s.home_shelf_order.begin(),s.home_shelf_order.end(),v.as_string())==s.home_shelf_order.end())s.home_shelf_order.push_back(v.as_string());
            s.home_rows = int(std::clamp<int64_t>(j->get("homeRows").as_int(1),1,3));
            for(const auto& v:j->get("hiddenProfiles").items()) s.hidden_profiles.push_back(v.as_string());
            s.admin_profile=j->get("adminProfile").as_string();
            s.profile_setup_mode=int(std::clamp<int64_t>(j->get("profileSetupMode").as_int(),0,4));
            s.show_home_server = j->get("showHomeServer").as_bool(false);
            s.show_collections = j->get("showCollections").as_bool(s.show_collections);
            s.show_playlists = j->get("showPlaylists").as_bool(s.show_playlists);
            s.hide_completed_arr = j->get("hideCompletedArr").as_bool(s.hide_completed_arr);
            s.desktop_fullscreen = j->get("desktopFullscreen").as_bool(false);
            s.allow_direct_play = j->get("allowDirectPlay").as_bool(true);
            s.allow_direct_stream = j->get("allowDirectStream").as_bool(true);
            s.subtitle_size = static_cast<int>(std::clamp<int64_t>(j->get("subtitleSize").as_int(100),50,200));
            s.subtitle_style.font=int(std::clamp<int64_t>(j->get("subtitleStyleFont").as_int(0),0,2));
            s.subtitle_style.color=int(std::clamp<int64_t>(j->get("subtitleStyleColor").as_int(0),0,4));
            s.subtitle_style.background=int(std::clamp<int64_t>(j->get("subtitleStyleBackground").as_int(0),0,2));
            s.subtitle_style.opacity=int(std::clamp<int64_t>(j->get("subtitleStyleOpacity").as_int(40),0,100));
            s.subtitle_style.outline=int(std::clamp<int64_t>(j->get("subtitleStyleOutline").as_int(2),0,4));
            s.subtitle_style.shadow=int(std::clamp<int64_t>(j->get("subtitleStyleShadow").as_int(1),0,4));
            s.subtitle_style.position=int(std::clamp<int64_t>(j->get("subtitleStylePosition").as_int(0),0,2));
            s.subtitle_style.offset=int(std::clamp<int64_t>(j->get("subtitleStyleOffset").as_int(0),0,20));
            s.subtitle_style.bold=j->get("subtitleStyleBold").as_bool(false);
            s.subtitle_style.respect_ass=j->get("subtitleStyleRespectAss").as_bool(true);
            s.allow_server_transcoding = j->get("allowServerTranscoding").as_bool(true);
            s.plex_local_only=j->get("plexLocalOnly").as_bool(false);
            s.emby_allow_insecure=j->get("embyAllowInsecure").as_bool(false);
            const auto prefer=j->get("sharedContentPreference").as_int();s.shared_content_preference=prefer>=0&&prefer<=3?int(prefer):0;
            s.auto_check_updates = j->get("autoCheckUpdates").as_bool(true);
            s.allow_audio_downmix = j->get("allowAudioDownmix").as_bool(true);
            s.audio_boost = static_cast<int>(std::clamp<int64_t>(j->get("audioBoost").as_int(100),100,400));
            s.cinema_trailers=j->get("cinemaTrailers").as_bool(false);
            s.cinema_trailer_count=int(std::clamp<int64_t>(j->get("cinemaTrailerCount").as_int(2),0,5));
            s.cinema_prerolls=j->get("cinemaPrerolls").as_bool(false);
            // Migrate the old independent pre-roll-only configuration once.
            if(j->get("cinemaMode").is_bool())s.cinema_trailers=j->get("cinemaMode").as_bool();
            else if(!s.cinema_trailers&&s.cinema_prerolls){s.cinema_trailers=true;s.cinema_trailer_count=0;}
            s.post_play_recommendations=j->get("postPlayRecommendations").as_bool(true);
            const auto& clock_value=j->get("clockFormat");
            const auto clock=clock_value.is_integer()?clock_value.as_int(24):24;
            if(clock==0||clock==12||clock==24)s.clock_format=int(clock);
            const auto& saver_value=j->get("screensaverMinutes");
            const auto saver=saver_value.is_integer()?saver_value.as_int(5):5;
            if(saver==0||saver==1||saver==3||saver==5||saver==10||saver==15)s.screensaver_minutes=int(saver);
            s.allow_sleep_timer=j->get("allowSleepTimer").as_bool(false);
            s.playback_bookmarks=j->get("playbackBookmarks").as_bool(false);
            s.advanced_playback_statistics=j->get("advancedPlaybackStatistics").as_bool(false);
            s.autoplay_next = j->get("autoplayNext").as_bool(true);
            const auto countdown = j->get("autoplayCountdown").as_int(10);
            if(countdown==0||countdown==5||countdown==10||countdown==15||countdown==30)s.autoplay_countdown=int(countdown);
            s.skip_intro = (j->get("skipIntro").is_bool() ? int(j->get("skipIntro").as_bool()) : int(std::clamp<int64_t>(j->get("skipIntro").as_int(1),0,3)));
            s.skip_commercials=int(std::clamp<int64_t>(j->get("skipCommercials").as_int(1),0,2));
            s.skip_credits = (j->get("skipCredits").is_bool() ? int(j->get("skipCredits").as_bool()) : int(std::clamp<int64_t>(j->get("skipCredits").as_int(1),0,2)));
            s.allow_hevc = j->get("allowHevc").is_null() ? true : j->get("allowHevc").as_bool(true);
        }
    return s;
}

static util::Json encode_settings(const PlaybackSettings& s) {
    util::Json j = util::Json::object();
    j.set("quality", util::Json::integer(s.quality));
    j.set("liveQuality", util::Json::integer(s.live_quality));
    j.set("askProfileAtLaunch", util::Json::boolean(s.ask_profile_at_launch));
    j.set("audioLang", util::Json::string(s.audio_lang));
    j.set("subtitlesOn", util::Json::boolean(s.subtitles_on));
    j.set("pictureMode",util::Json::integer(s.picture_mode));
    j.set("audioDelayMs",util::Json::integer(s.audio_delay_ms));
    j.set("nightMode",util::Json::boolean(s.night_mode));
    j.set("forcedSubtitles",util::Json::boolean(s.forced_subtitles));
    j.set("embyAccountPreferences",util::Json::boolean(s.emby_account_preferences));
    j.set("subtitleLang", util::Json::string(s.subtitle_lang));
    j.set("relayConfigured", util::Json::boolean(s.relay_configured));
    j.set("relayUrl", util::Json::string(s.relay_url));
    j.set("desktopOnscreenKeyboard",util::Json::boolean(s.desktop_onscreen_keyboard));
    j.set("transcodeSoftware",util::Json::boolean(s.transcode_software));
    j.set("desktopHwdec", util::Json::boolean(s.desktop_hwdec));
    auto hidden=util::Json::array();
    for(const auto& v:s.hidden_home_hubs) hidden.push(util::Json::string(v));
    j.set("hiddenHomeHubs", std::move(hidden));
    auto order=util::Json::array();for(const auto& v:s.home_shelf_order)order.push(util::Json::string(v));j.set("homeShelfOrder",std::move(order));
    j.set("homeRows",util::Json::integer(s.home_rows));
    j.set("clockFormat",util::Json::integer(s.clock_format));
    j.set("screensaverMinutes",util::Json::integer(s.screensaver_minutes));
    auto profiles=util::Json::array();for(const auto& v:s.hidden_profiles)profiles.push(util::Json::string(v));
    j.set("hiddenProfiles",std::move(profiles));
    j.set("adminProfile",util::Json::string(s.admin_profile));
    j.set("profileSetupMode",util::Json::integer(s.profile_setup_mode));
    j.set("showHomeServer", util::Json::boolean(s.show_home_server));
    j.set("showCollections", util::Json::boolean(s.show_collections));
    j.set("showPlaylists", util::Json::boolean(s.show_playlists));
    j.set("hideCompletedArr", util::Json::boolean(s.hide_completed_arr));
    j.set("desktopFullscreen", util::Json::boolean(s.desktop_fullscreen));
    j.set("allowDirectPlay", util::Json::boolean(s.allow_direct_play));
    j.set("allowDirectStream", util::Json::boolean(s.allow_direct_stream));
    j.set("subtitleSize", util::Json::integer(s.subtitle_size));
    j.set("subtitleStyleFont",util::Json::integer(s.subtitle_style.font));
    j.set("subtitleStyleColor",util::Json::integer(s.subtitle_style.color));
    j.set("subtitleStyleBackground",util::Json::integer(s.subtitle_style.background));
    j.set("subtitleStyleOpacity",util::Json::integer(s.subtitle_style.opacity));
    j.set("subtitleStyleOutline",util::Json::integer(s.subtitle_style.outline));
    j.set("subtitleStyleShadow",util::Json::integer(s.subtitle_style.shadow));
    j.set("subtitleStylePosition",util::Json::integer(s.subtitle_style.position));
    j.set("subtitleStyleOffset",util::Json::integer(s.subtitle_style.offset));
    j.set("subtitleStyleBold",util::Json::boolean(s.subtitle_style.bold));
    j.set("subtitleStyleRespectAss",util::Json::boolean(s.subtitle_style.respect_ass));
    j.set("allowServerTranscoding", util::Json::boolean(s.allow_server_transcoding));
    j.set("plexLocalOnly",util::Json::boolean(s.plex_local_only));
    j.set("embyAllowInsecure",util::Json::boolean(s.emby_allow_insecure));
    j.set("sharedContentPreference",util::Json::integer(s.shared_content_preference));
    j.set("autoCheckUpdates", util::Json::boolean(s.auto_check_updates));
    j.set("allowAudioDownmix", util::Json::boolean(s.allow_audio_downmix));
    j.set("audioBoost", util::Json::integer(s.audio_boost));
    j.set("cinemaMode",util::Json::boolean(s.cinema_trailers));
    j.set("cinemaTrailers",util::Json::boolean(s.cinema_trailers&&s.cinema_trailer_count>0));
    j.set("cinemaTrailerCount",util::Json::integer(s.cinema_trailer_count));
    j.set("cinemaPrerolls",util::Json::boolean(s.cinema_prerolls));
    j.set("postPlayRecommendations",util::Json::boolean(s.post_play_recommendations));
    j.set("allowSleepTimer",util::Json::boolean(s.allow_sleep_timer));
    j.set("playbackBookmarks",util::Json::boolean(s.playback_bookmarks));
    j.set("advancedPlaybackStatistics",util::Json::boolean(s.advanced_playback_statistics));
    j.set("autoplayNext",util::Json::boolean(s.autoplay_next));
    j.set("autoplayCountdown",util::Json::integer(s.autoplay_countdown));
    j.set("skipIntro", util::Json::integer(s.skip_intro));
    j.set("skipCommercials",util::Json::integer(s.skip_commercials));
    j.set("skipCredits", util::Json::integer(s.skip_credits));
    j.set("allowHevc", util::Json::boolean(s.allow_hevc));
    return j;
}

namespace {
// This allowlist is also the boundary for profile overrides: technical and account
// settings in a profile file cannot override device policy.
constexpr const char* personal_keys[] = {
    "audioLang", "subtitlesOn", "subtitleLang", "desktopOnscreenKeyboard", "pictureMode", "audioDelayMs", "nightMode", "forcedSubtitles", "embyAccountPreferences",
    "hiddenHomeHubs", "homeShelfOrder", "homeRows", "screensaverMinutes", "clockFormat", "showHomeServer", "showCollections", "showPlaylists",
    "subtitleSize", "subtitleStyleFont", "subtitleStyleColor", "subtitleStyleBackground",
    "subtitleStyleOpacity", "subtitleStyleOutline", "subtitleStyleShadow", "subtitleStylePosition",
    "subtitleStyleOffset", "subtitleStyleBold", "subtitleStyleRespectAss", "sharedContentPreference",
    "cinemaMode", "cinemaTrailers", "cinemaTrailerCount", "cinemaPrerolls", "postPlayRecommendations",
    "allowSleepTimer", "playbackBookmarks", "advancedPlaybackStatistics", "autoplayNext", "autoplayCountdown", "skipIntro", "skipCredits", "skipCommercials"
};
util::Json read_object(Storage& st, const char* name) {
    auto raw=st.read(name);
    if(raw && raw->size()<=2*1024*1024) if(auto j=util::parse_json(*raw);j&&j->is_object()) return *j;
    return util::Json::object();
}
void copy_personal(util::Json& dst,const util::Json& src) {
    for(auto key:personal_keys) if(auto value=src.find(key)) dst.set(key,*value);
}
}
PlaybackSettings load_settings(Storage& st) {
    auto j=read_object(st,"settings.json");return decode_settings(&j);
}
bool save_settings(Storage& st,const PlaybackSettings& s) {
    return st.write("settings.json",encode_settings(s).dump());
}
bool begin_profile_setup(Storage& st,int mode) {
    auto s=load_settings(st);s.profile_setup_mode=mode;
    return st.write("settings.json",encode_settings(s).dump());
}
bool save_profile_policy(Storage& st,const std::string& administrator,const std::vector<std::string>& hidden,bool choose_profile) {
    if(administrator.empty())return false;
    auto s=load_settings(st);s.admin_profile=administrator;s.hidden_profiles=hidden;s.profile_setup_mode=choose_profile?4:0;
    return st.write("settings.json",encode_settings(s).dump());
}
PlaybackSettings load_profile_settings(Storage& st,const std::string& profile) {
    auto j=encode_settings(load_settings(st));
    if(!profile.empty()){
        auto profiles=read_object(st,"profile-settings.json");
        const auto& personal=profiles.get(profile);
        if(personal.is_object())copy_personal(j,personal);
    }
    return decode_settings(&j);
}
bool save_profile_settings(Storage& st,const std::string& profile,const PlaybackSettings& s,bool administrator) {
    if (profile.empty()) return administrator && save_settings(st, s);
    if (profile.size() > 2048) return false;

    constexpr size_t limit = 2 * 1024 * 1024;
    const auto previous = st.read("profile-settings.json");
    if (previous && previous->size() > limit) return false;
    auto profiles = previous ? util::parse_json(*previous) : std::optional{util::Json::object()};
    if (!profiles || !profiles->is_object()) return false;
    if (!profiles->find(profile) && profiles->size() >= 256) return false;

    auto encoded = encode_settings(s);
    auto personal = util::Json::object();
    copy_personal(personal, encoded);
    profiles->set(profile, std::move(personal));
    const auto next = profiles->dump();
    if (next.size() > limit) return false;

    // Avoid rewriting device policy for a personal change. Preserve migration
    // defaults for profiles that have not yet saved their own preferences.
    std::string device;
    if (administrator) {
        const auto defaults = encode_settings(load_settings(st));
        copy_personal(encoded, defaults);
        device = encoded.dump();
        if (device == defaults.dump()) device.clear();
    }
    const bool changed = previous != next;
    if (changed && !st.write("profile-settings.json", next)) return false;
    if (device.empty() || st.write("settings.json", device)) return true;

    // A single action can change both scopes. Restore the first file on a
    // device write failure. The UI reloads actual storage even if rollback fails.
    if (changed) {
        if (previous) st.write("profile-settings.json", *previous);
        else st.remove("profile-settings.json");
    }
    return false;
}

}  // namespace app
