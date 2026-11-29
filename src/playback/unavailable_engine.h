#pragma once
#include "playback/playback_engine.h"

namespace webzy {
// Test double for an unavailable runtime backend; never reports false playback progress.
class UnavailablePlaybackEngine final : public IPlaybackEngine {
public:
    bool available() const override { return false; }
    bool load(const PlaybackSource&) override { state_=PlaybackState::Error; return false; }
    void play() override {}
    void pause() override {}
    void seek_ms(int64_t) override {}
    void stop() override { state_=PlaybackState::Idle; }
    PlaybackState state() const override { return state_; }
    int64_t position_ms() const override { return 0; }
    int64_t duration_ms() const override { return 0; }
    bool try_play() override { return false; }
    bool try_seek_ms(int64_t) override { return false; }
private:
    PlaybackState state_=PlaybackState::Idle;
};
}
