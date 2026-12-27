// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "playback/playback_engine.h"
#include <memory>
namespace platform::webos {
// Native BUFFERSTREAM engine; firmware capability resolution at runtime.
// UI methods are main-thread only; a single worker serializes all player and demux calls.
class StarfishEngine final : public webzy::IPlaybackEngine {
public:
    const char* backend_name() const override { return "LG Starfish"; }
    StarfishEngine();
    ~StarfishEngine() override;
    bool available() const override;
    bool supports_hls() const override {return available();}
    bool supports_hls_seek() const override {return false;}
    bool supports_client_subtitles() const override { return false; }
    bool hardware_video_plane() const override;
    bool set_video_viewport(int,int,int,int) override;
    bool load(const webzy::PlaybackSource&) override;
    std::string error_message() const override;
    bool missing_audio() const override;
    bool transient_network_failure() const override;
    bool recovery_paused() const override;
    void play() override;
    void pause() override;
    void seek_ms(int64_t) override;
    void stop() override;
    webzy::PlaybackState state() const override;
    int64_t position_ms() const override;
    int64_t duration_ms() const override;
    bool buffering() const override;
    bool paused_for_sync() const override;
    bool first_frame_shown() const override;
    bool progress_valid() const override {return first_frame_shown();}
    bool seek_pending() const override;
    bool try_seek_ms(int64_t) override;
    bool try_play() override;
    void update(int) override;
    bool handles_transcoded_audio_gain() const override {return true;}
    void set_allow_audio_downmix(bool allow) override;
    void set_presentation_preferences(int subtitle_size,int audio_boost) override;
    void set_preferences(const std::string&,bool,const std::string&) override;
    void set_picture_mode(int mode) override;
    void set_subtitle_delay_ms(int ms) override;
    void set_subtitle_style(const webzy::SubtitleStyle&,int size) override;
    std::string subtitle_text() override;
    std::string subtitle_rendering_method() override;
    std::shared_ptr<const webzy::SubtitleBitmap> subtitle_bitmap() override;
    std::vector<webzy::Track> tracks() override;
    void select_track(const std::string&,int) override;
    std::vector<std::string> playback_details() override;
    webzy::PlaybackStatistics playback_statistics() const override;
private:
    struct Impl;
    std::unique_ptr<Impl> p_;
};
}
