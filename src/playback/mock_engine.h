#pragma once
#include "playback/playback_engine.h"

namespace webzy {

// Deterministic clock-driven engine for desktop development and unit tests.
class MockPlaybackEngine : public IPlaybackEngine {
public:
    explicit MockPlaybackEngine(int64_t duration_ms = 0) : default_duration_(duration_ms), duration_(duration_ms) {}  // 0 = unknown, never ends
    bool load(const PlaybackSource& src) override {
        if (src.url.empty()) { state_ = PlaybackState::Error; return false; }
        duration_ = src.duration_hint_ms > 0 ? src.duration_hint_ms : default_duration_;  // per item, never stale
        if(!src.hls)for(auto& t:track_list){
            if(t.type=="audio"&&valid_stream_index(src.preferred_audio_index))t.selected=t.stream_index==src.preferred_audio_index;
            if(t.type=="sub"&&src.preferred_subtitle_index!=-1)t.selected=valid_stream_index(src.preferred_subtitle_index)&&t.stream_index==src.preferred_subtitle_index;
        }
        pos_ = src.start_ms; state_ = PlaybackState::Paused; return true;
    }
    void play() override { if (state_ == PlaybackState::Paused) state_ = PlaybackState::Playing; }
    void pause() override { if (state_ == PlaybackState::Playing) state_ = PlaybackState::Paused; }
    void seek_ms(int64_t p) override { pos_ = p < 0 ? 0 : ((duration_ > 0 && p > duration_) ? duration_ : p); }
    void stop() override { state_ = PlaybackState::Idle; pos_ = 0; }
    PlaybackState state() const override { return state_; }
    int64_t position_ms() const override { return pos_; }
    int64_t duration_ms() const override { return duration_; }
    void update(int dt_ms) override { tick(dt_ms); }
    // Tests / simulated engines can expose tracks; selections are recorded.
    std::vector<Track> track_list;
    std::string last_audio_lang;
    bool last_subs_on = false;
    int last_subtitle_delay=0;
    void set_subtitle_delay_ms(int ms) override {last_subtitle_delay=ms;}
    std::vector<Track> tracks() override { return track_list; }
    void select_track(const std::string& type, int id) override {
        for (auto& t : track_list) if (t.type == type) t.selected = (t.id == id);
    }
    void set_preferences(const std::string& a, bool on, const std::string&) override { last_audio_lang = a; last_subs_on = on; }
    // Advance the fake clock.
    void tick(int64_t dt_ms) {
        if (state_ != PlaybackState::Playing) return;
        pos_ += dt_ms;
        if (duration_ > 0 && pos_ >= duration_) { pos_ = duration_; state_ = PlaybackState::Ended; }
    }
private:
    PlaybackState state_ = PlaybackState::Idle;
    int64_t pos_ = 0, default_duration_, duration_;
};

}  // namespace webzy
