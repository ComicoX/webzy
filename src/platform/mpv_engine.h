// Desktop playback on libmpv's software render API: mpv decodes (and plays audio itself),
// we pull RGBA frames and the SDL renderer draws them. Development aid and desktop playback;
// the TV uses the native Starfish engine instead. Main thread only.
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "playback/playback_engine.h"

typedef struct mpv_handle mpv_handle;
typedef struct mpv_render_context mpv_render_context;

namespace platform {

class MpvPlaybackEngine final : public webzy::IPlaybackEngine {
public:
    const char* backend_name() const override { return "Desktop libmpv"; }
    MpvPlaybackEngine();
    ~MpvPlaybackEngine() override;
    bool ok() const { return h_ != nullptr && rc_ != nullptr; }

    void set_hwdec(bool enabled);
    bool using_software_video_decode() const override;
    void set_allow_audio_downmix(bool allow) override;
    void set_presentation_preferences(int subtitle_size,int audio_boost) override;
    bool load(const webzy::PlaybackSource& src) override;
    std::string error_message() const override {return error_message_;}
    void play() override;
    void pause() override;
    void seek_ms(int64_t position_ms) override;
    void stop() override;
    webzy::PlaybackState state() const override;
    int64_t position_ms() const override { return pos_ms_; }
    int64_t duration_ms() const override { return dur_ms_; }
    std::optional<int64_t> subtitle_position_ms() const override {
        if(!first_frame_shown()||seeking_||ended_||errored_)return {};
        return subtitle_pos_ms_;
    }
    void update(int dt_ms) override;
    bool buffering() const override { return loading_ || cache_paused_ || seeking_; }
    bool first_frame_shown() const override { return loaded_ && have_frame_; }
    bool progress_valid() const override { return first_frame_shown(); }
    bool can_set_rate() const override { return ok(); }
    void set_rate(double rate) override;
    bool seek_pending() const override { return seeking_; }
    std::optional<std::pair<int64_t,int64_t>> cached_seek_window_ms() const override;
    bool try_seek_ms(int64_t ms) override;
    bool try_play() override;
    bool video_frame(webzy::VideoFrame& out) override;
    std::vector<std::string> playback_details() override;
    webzy::PlaybackStatistics playback_statistics() const override;
    std::string subtitle_rendering_method() override;
    std::vector<webzy::Track> tracks() override;
    void select_track(const std::string& type, int id) override;
    void set_picture_mode(int mode) override;
    void set_audio_processing(int delay_ms,bool night_mode) override;
    void set_subtitle_delay_ms(int ms) override;
    void set_subtitle_style(const webzy::SubtitleStyle&,int size) override;
    void set_preferences(const std::string& audio_lang, bool subtitles_on, const std::string& subtitle_lang) override;

private:
    static constexpr int kW = 1280, kH = 720;  // software render size; the UI scales it up
    void drain_events();
    void render_frame();
    mpv_handle* h_ = nullptr;
    mpv_render_context* rc_ = nullptr;
    std::vector<uint8_t> buf_;
    std::string error_message_;
    bool have_frame_ = false, loaded_ = false, loading_ = false, ended_ = false, errored_ = false, want_pause_ = true;
    bool cache_paused_=false, seeking_=false, presentation_started_=false;
    int preferred_audio_index_=-1, preferred_subtitle_index_=-1;
    int64_t pos_ms_ = 0, dur_ms_ = 0;
    std::optional<int64_t> subtitle_pos_ms_;
};

}  // namespace platform
