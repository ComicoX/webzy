#pragma once
#include "app/app.h"
#include "fake_http.h"
#include "fixtures.h"
#include "null_renderer.h"
#include "playback/mock_engine.h"
#include "screens/screens.h"

namespace app_test {
using ui::Key;

// Mock engine that can also hand out a (blank) video frame, like the desktop mpv engine.
struct FrameEngine : webzy::MockPlaybackEngine {
    using MockPlaybackEngine::MockPlaybackEngine;
    bool frames = false;
    bool pending_seek = false;
    bool use_presentation_clock=false;
    std::optional<int64_t> presentation_clock;
    std::optional<int64_t> subtitle_position_ms() const override {
        if(use_presentation_clock)return progress_valid()&&!seek_pending()?presentation_clock:std::nullopt;
        return MockPlaybackEngine::subtitle_position_ms();
    }
    bool valid_progress = true, buffering_now = false;
    bool progress_valid() const override { return valid_progress&&!interrupted; }
    bool buffering() const override { return buffering_now || MockPlaybackEngine::buffering(); }
    bool software_decode = false;
    bool local_gain=false;int boost=100;
    bool client_subtitles=true;
    bool supports_client_subtitles() const override {return client_subtitles;}
    std::vector<std::string> details;
    std::vector<std::string> playback_details() override {return details;}
    webzy::PlaybackStatistics statistics;
    mutable int statistics_queries=0;
    webzy::PlaybackStatistics playback_statistics() const override {++statistics_queries;return statistics;}
    std::string subtitle_rendering_method() override {return "Local test renderer";}
    bool handles_transcoded_audio_gain() const override {return local_gain;}
    void set_presentation_preferences(int,int value) override {boost=value;}
    webzy::SubtitleStyle appearance;int appearance_size=100,appearance_calls=0,loads=0;
    void set_subtitle_style(const webzy::SubtitleStyle& s,int size) override {appearance=s;appearance_size=size;++appearance_calls;}
    bool using_software_video_decode() const override {return software_decode;}
    int seek_calls=0;
    void seek_ms(int64_t p) override { ++seek_calls; MockPlaybackEngine::seek_ms(p); }
    bool seek_pending() const override { return pending_seek; }
    std::string last_url;
    bool reject_next_original=false;
    bool interrupted=false,interrupted_paused=false,transport_failure=false;
    webzy::PlaybackState state() const override {return interrupted?webzy::PlaybackState::Error:MockPlaybackEngine::state();}
    bool audio_absent=false,expect_audio=false;
    bool missing_audio() const override {return interrupted&&audio_absent;}
    bool transient_network_failure() const override {return interrupted&&transport_failure;}
    bool recovery_paused() const override {return interrupted_paused;}
    void stop() override {interrupted=false;MockPlaybackEngine::stop();}
    bool load(const webzy::PlaybackSource& src) override { last_url = src.url; expect_audio=src.expect_audio; interrupted=false; ++loads; if(reject_next_original&&!src.hls){reject_next_original=false;return false;} return webzy::MockPlaybackEngine::load(src); }
    std::vector<uint8_t> px = std::vector<uint8_t>(16 * 9 * 4, 0);
    bool video_frame(webzy::VideoFrame& f) override {
        if (!frames) return false;
        f = {px.data(), 16, 9, 16 * 4};
        return true;
    }
};

struct Rig {
    FakeHttp http;
    NullRenderer r;
    app::MemoryStorage storage;
    FrameEngine player{0};
    util::Executor exec{0};  // inline work, results delivered on tick()
    std::unique_ptr<app::App> app;

    explicit Rig(app::Storage* override_storage = nullptr) {
        http.on("POST", "/api/v2/pins", 201, R"({"id":777,"code":"AB12"})");
        http.on("GET", "/pins/777", 200, R"({"id":777,"authToken":null})");
        http.on("GET", "/resources", 200, kResources);
        http.on("GET", "/home/users", 200, R"({"users":[]})");
        http.on("GET", "/identity", 200, R"({"MediaContainer":{"machineIdentifier":"srv-1"}})");
        http.on("GET", "/library/sections", 200, kSections);
        http.on("GET", "discover.provider.plex.tv/library/sections", 404, "not found");
        http.on("GET", "/library/sections/1/all", 200, kMovies);
        http.on("GET", "/hubs?", 200, kHubs);
        http.on("GET", "/hubs/search", 200, kSearch);
        http.on("GET", "/library/metadata/101", 200, kMetadata);
        http.on("POST", "/:/timeline", 200, "");
        http.on("GET", "/:/scrobble", 200, "");
        http.on("GET", "/photo/:/transcode", 200, "IMG");
        plex::ClientIdentity id;
        app = std::make_unique<app::App>(exec, http, r, override_storage ? *override_storage : storage, player, id);
    }
    void tick(int ms = 0) { app->tick(ms); }
    void key(Key k) { app->on_key(k); tick(0); }
    void frame() { app->draw(); }
    bool shows(const std::string& s) { frame(); return r.has(s); }
    bool shows_part(const std::string& s) { frame(); return r.has_part(s); }
    void sign_in() {
        app->start(); tick();
        http.on("GET", "/pins/777", 200, R"({"id":777,"authToken":"tok-xyz"})");
        tick(2000); tick(); key(Key::Green); tick(); tick();
        if(dynamic_cast<screens::ProfileMatchScreen*>(app->top()))key(Key::Green);
        for(int i=0;i<6;++i)tick();
    }
};

}  // namespace app_test
