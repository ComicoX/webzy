// SPDX-License-Identifier: GPL-3.0-or-later
// Optional Linux integration test. tools/test-desktop-playback.sh supplies the media.
#include "platform/mpv_engine.h"
#include "platform/sdl_renderer.h"
#include <SDL.h>
#include <chrono>
#include <iostream>
#include <stdexcept>

namespace {
void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

void exercise(SDL_Renderer* renderer, const char* path, const char* hls) {
    using namespace std::chrono;
    using State = webzy::PlaybackState;
    platform::SdlRenderer draw(renderer, platform::SdlRenderer::find_font());
    platform::MpvPlaybackEngine player;
    require(player.ok(), "libmpv initialization failed");
    player.set_hwdec(false);
    bool drawn = false;
    auto wait = [&](auto ready, const char* message) {
        const auto deadline = steady_clock::now() + seconds(10);
        do {
            player.update(10);
            require(player.state() != State::Error, "libmpv playback failed");
            webzy::VideoFrame frame;
            if (player.video_frame(frame)) {
                draw.draw_video(frame.rgba, frame.w, frame.h, frame.stride, {0, 0, 640, 360});
                if (!drawn) {
                    std::vector<uint8_t> pixels(640 * 360 * 4);
                    require(SDL_RenderReadPixels(renderer, nullptr, SDL_PIXELFORMAT_RGBA32,
                                                 pixels.data(), 640 * 4) == 0, "SDL readback failed");
                    for (size_t i = 0; i < pixels.size(); i += 4) {
                        if (pixels[i] > 100 && pixels[i+1] < 80) { drawn = true; break; }
                    }
                }
                draw.present();
            }
            if (ready()) return;
            SDL_Delay(10);
        } while (steady_clock::now() < deadline);
        throw std::runtime_error(message);
    };

    webzy::PlaybackSource source;
    source.url = path;
    require(player.load(source), "Direct load failed");
    player.play();
    wait([&]{ return drawn && player.progress_valid() && player.position_ms() > 200 && player.subtitle_position_ms().has_value(); }, "No direct video");
    player.pause();
    player.select_track("audio", 2);
    player.select_track("sub", 1);
    wait([&]{
        bool audio = false, subtitle = false;
        for (const auto& track : player.tracks()) {
            if (!track.selected) continue;
            audio |= track.type == "audio" && track.id == 2;
            subtitle |= track.type == "sub" && track.id == 1;
        }
        return audio && subtitle;
    }, "Track selection failed");
    require(player.try_seek_ms(2100), "Seek rejected");
    require(!player.subtitle_position_ms(), "Seek retained the old subtitle clock");
    player.play();
    wait([&]{ return !player.seek_pending() && player.subtitle_position_ms().value_or(0) >= 2000 && player.position_ms() >= 2000; }, "Seek did not land");
    source.start_ms = player.position_ms();
    player.stop();
    require(player.load(source), "Resume load failed");
    player.play();
    wait([&]{ return player.first_frame_shown() && player.position_ms() >= source.start_ms + 50
                  && player.position_ms() < source.start_ms + 800; }, "Resume position incorrect");
    wait([&]{ return player.state() == State::Ended; }, "Natural end missing");
    player.stop();
    require(player.state() == State::Idle && !player.progress_valid(), "Stop retained playback progress");

    drawn = false;
    source = {};
    source.url = hls;
    source.hls = true;
    require(player.load(source), "HLS load failed");
    player.play();
    wait([&]{ return drawn && player.progress_valid() && player.position_ms() > 100; }, "No HLS video");
    player.stop();
}
}

int main(int argc, char** argv) {
    if (argc != 3 || SDL_Init(SDL_INIT_VIDEO) != 0 || TTF_Init() != 0) return 1;
    auto* window = SDL_CreateWindow("Webzy playback check", 0, 0, 640, 360, SDL_WINDOW_HIDDEN);
    auto* renderer = window ? SDL_CreateRenderer(window, -1, SDL_RENDERER_SOFTWARE) : nullptr;
    int status = 0;
    try {
        require(renderer != nullptr, "SDL renderer unavailable");
        exercise(renderer, argv[1], argv[2]);
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        status = 1;
    }
    if (renderer) SDL_DestroyRenderer(renderer);
    if (window) SDL_DestroyWindow(window);
    TTF_Quit();
    SDL_Quit();
    return status;
}
