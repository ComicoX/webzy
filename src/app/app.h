// The application: owns the screen stack and shared context. The platform layer feeds it
// keys and time, and asks it to draw. No SDL or network types appear here.
#pragma once
#include <memory>
#include <atomic>
#include <deque>
#include <mutex>
#include <vector>

#include "ui/screen.h"
#ifdef WEBZY_TV_LAUNCHER
#include "app/launcher_bridge.h"
#endif

namespace app {

class App {
public:
    App(util::Executor& exec, net::IHttpClient& http, ui::IRenderer& renderer, Storage& storage,
        webzy::IPlaybackEngine& player, plex::ClientIdentity identity, size_t max_textures = 160);

    ~App();
    void start();                 // shows the first screen (sign-in or reconnect)
    void on_key(ui::Key k, bool repeat = false);
    void on_key_down(ui::Key k, bool repeat);
    void on_text(const std::string& text);
    void on_text_enter(bool repeat); // desktop Enter while editing text
    void on_key_up(ui::Key k);
    void cancel_input();
    void on_pointer_move(int x, int y);   // logical 1920x1080 coordinates
    void on_pointer_click(int x, int y);  // left click
    void on_scroll(int dy);               // wheel: >0 up, <0 down
    void tick(int dt_ms);         // delivers finished background work, updates the top screen
    void draw();
    bool wants_quit() const { return ctx_.quit; }
    ui::Screen* top() { return stack_.empty() ? nullptr : stack_.back().get(); }
    ui::AppContext& context() { return ctx_; }

private:
    struct RemoteInbox {
        std::mutex mutex;
        std::deque<std::string> messages;
        std::atomic_bool opened{false},closed{false};
    };
    std::shared_ptr<RemoteInbox> emby_inbox_;
    std::shared_ptr<net::WebSocketClient> emby_socket_;
    std::shared_ptr<provider::Catalog> emby_remote_catalog_;
    int emby_remote_retry_=0;
    bool emby_remote_registered_=false,emby_remote_registering_=false;
    std::string emby_message_header_,emby_message_;
    int emby_message_ms_=0;
    void update_emby_remote(int dt_ms);
    void retire_emby_remote();
    void handle_emby_remote(const util::Json& message);
    struct SaverArtwork {
        provider::Ref ref;
        std::string path;
        std::string title;
        bool portrait=false;
    };
    bool screensaver_eligible() const;
    void reset_screensaver();
    bool consume_screensaver_input(ui::Key key=ui::Key::None,bool repeat=false);
    void update_screensaver(int dt_ms);
    void draw_screensaver();
    void load_screensaver_artwork();
    bool screensaver_active_=false, screensaver_loading_=false;
    int screensaver_idle_ms_=0, screensaver_slide_ms_=0, screensaver_wait_ms_=0;
    int screensaver_timeout_=0;
    int screensaver_caption_ms_=0;
    unsigned screensaver_caption_corner_=0;
    size_t screensaver_next_=0;
    std::optional<size_t> screensaver_visible_;
    std::optional<ui::Key> screensaver_wake_key_;
    std::shared_ptr<std::atomic_bool> screensaver_cancel_;
    std::shared_ptr<provider::Catalog> screensaver_plex_,screensaver_emby_;
    std::vector<SaverArtwork> screensaver_artwork_;
    std::string screensaver_profile_;
    void apply_nav();
    void begin_reset();
    void finish_reset();
    bool resetting_=false,reset_failed_=false;
    void intercept_quit();
    bool exit_key(ui::Key k);
    bool exit_confirm_=false,exit_yes_=false;
#ifdef WEBZY_TV_LAUNCHER
    void poll_launcher();
    void publish_launcher_status();
    std::optional<LauncherCommand> launcher_pending_;
    std::string launcher_last_id_,launcher_last_result_,launcher_status_;
    int launcher_poll_ms_=0;
    bool live_service_pending_=false;
#endif
    ui::ImageCache images_;
    ui::AppContext ctx_;
    std::vector<std::unique_ptr<ui::Screen>> stack_;
    util::Lifetime life_;
};

}  // namespace app
