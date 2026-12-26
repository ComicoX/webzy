// Screen stack and the shared services every screen needs.
#pragma once
#include <ctime>
#include <functional>
#include <memory>
#include <vector>

#include "app/auth_state.h"
#include "emby/profiles.h"
#include "app/library_preferences.h"
#include "app/settings.h"
#include "app/network_quality.h"
#include "app/sleep_timer.h"
#include "app/update.h"
#include "app/storage.h"
#include "net/http.h"
#include "playback/playback_engine.h"
#include "plex/plex_server.h"
#include "plex/plex_tv.h"
#include "ui/image_cache.h"
#include "ui/input.h"
#include "ui/renderer.h"
#include "util/executor.h"
#include "watch_together/controller.h"

namespace ui {

class Screen;

// Navigation requests are queued and applied between frames, so a screen can ask to be
// replaced from inside its own callback without being destroyed under itself.
class Navigator {
public:
    enum class Op { Push, Pop, Replace, Reset };
    struct Request { Op op; std::unique_ptr<Screen> screen; };
    void push(std::unique_ptr<Screen> s) { q_.push_back({Op::Push, std::move(s)}); }
    void pop() { q_.push_back({Op::Pop, nullptr}); }
    void replace(std::unique_ptr<Screen> s) { q_.push_back({Op::Replace, std::move(s)}); }
    void reset(std::unique_ptr<Screen> s) { q_.push_back({Op::Reset, std::move(s)}); }
    std::vector<Request>& queue() { return q_; }
private:
    std::vector<Request> q_;
};

// Everything screens share. Screens hold a reference; App owns the instance.
struct AppContext {
    AppContext(util::Executor& e, net::IHttpClient& h, IRenderer& r, app::Storage& st, ImageCache& im,
               webzy::IPlaybackEngine& pl, plex::ClientIdentity id, app::AuthState a)
        : exec(e), http(h), renderer(r), storage(st), images(im), player(pl),
          identity(std::move(id)), tv(h, identity), auth(std::move(a)) {}

    util::Executor& exec;
    net::IHttpClient& http;
    IRenderer& renderer;
    app::Storage& storage;
    ImageCache& images;
    webzy::IPlaybackEngine& player;
    plex::ClientIdentity identity;
    std::string build_id; // local Git identifier; Plex identity retains numeric version
    std::string installed_version() const { return build_id.empty() ? identity.version : build_id; }
    plex::PlexTv tv;
    app::AuthState auth;
    app::PlaybackSettings settings;
    app::ConnectionMeasurements connection_measurements;
    struct LiveReminder {std::string account,server,profile,dvr,channel,title;int64_t begins=0,ends=0;provider::Kind kind=provider::Kind::Plex;};
    std::vector<LiveReminder> live_reminders;
    std::string live_reminder_notice;
    int live_reminder_notice_ms=0;
    bool active_reminder_scope(const LiveReminder& r) const {
        if(r.kind==provider::Kind::Emby){auto c=catalog(provider::Kind::Emby);return c&&r.account==c->scope().key()&&r.server==c->scope().server&&r.profile==c->scope().user;}
        return server&&!auth.token.empty()&&!standalone_emby()&&r.account==auth.account_scope&&r.server==auth.server_id&&r.profile==auth.profile_uuid;
    }
    bool same_live_reminder(const LiveReminder& r,const std::string& dvr,const std::string& channel,int64_t begins,provider::Kind kind=provider::Kind::Plex) const {
        return r.kind==kind&&active_reminder_scope(r)&&r.dvr==dvr&&r.channel==channel&&r.begins==begins;
    }
    void update_live_reminders(int dt_ms){
        live_reminder_notice_ms=std::max(0,live_reminder_notice_ms-dt_ms);
        const auto now=now_epoch();
        for(auto it=live_reminders.begin();it!=live_reminders.end();){
            if(it->ends<=now||(!active_reminder_scope(*it)&&it->begins<=now)){it=live_reminders.erase(it);continue;}
            if(live_reminder_notice_ms==0&&active_reminder_scope(*it)&&it->begins<=now){live_reminder_notice=it->title+" is starting";live_reminder_notice_ms=12000;it=live_reminders.erase(it);continue;}
            ++it;
        }
    }
    std::string settings_profile;
    std::string plex_settings_profile(const std::string& uuid) const {
        if(auth.token.empty()||auth.account_scope.empty())return {};
        auto key=util::Json::array();key.push(util::Json::string("plex"));key.push(util::Json::string(auth.account_scope));key.push(util::Json::string(uuid));return key.dump();
    }
    std::string selected_settings_profile() const {
        return standalone_emby()?emby_profiles.standalone_selected:plex_settings_profile(auth.profile_uuid);
    }
    bool plex_profile_hidden(const std::string& uuid) const {
        auto key=plex_settings_profile(uuid);
        if(!key.empty()&&key==settings.admin_profile)return false;
        const auto& hidden=settings.hidden_profiles;
        return std::find(hidden.begin(),hidden.end(),key)!=hidden.end()||(!uuid.empty()&&std::find(hidden.begin(),hidden.end(),uuid)!=hidden.end());
    }
    bool settings_admin() const {
        if(settings.profile_setup_mode>=1&&settings.profile_setup_mode<=3)return true; // setup is not a playable profile
        if(!settings.admin_profile.empty())return selected_settings_profile()==settings.admin_profile;
        // Existing installations keep their previous permissions until management is saved.
        if(standalone_emby())return emby_auth.valid() && emby_auth.scope().key()==emby_profiles.standalone_selected && emby_auth.admin;
        return auth.token.empty() || auth.administrator();
    }
    void activate_profile_settings() {
        auto key=selected_settings_profile();if(key==settings_profile)return;
        settings_error_ms=0;settings_profile=std::move(key);settings=app::load_profile_settings(storage,settings_profile);
        home_shelves.clear();sleep_timer.reset();connection_measurements.clear();live_reminders.clear();live_reminder_notice_ms=0;
    }
    app::PlaybackSettings stored_settings() const {return app::load_profile_settings(storage,settings_profile);}

    app::SleepTimer sleep_timer;
    std::function<app::SleepTimer::TimePoint()> sleep_now=[] {return app::SleepTimer::Clock::now();};
    // Installed only by the TV entry point; invoked off the UI thread after playback cleanup.
    std::function<util::Result<bool>()> request_tv_power_off;
    std::vector<std::pair<std::string,std::string>> home_shelves;
    std::function<bool(bool)> set_desktop_fullscreen; // empty on TV; returns whether window change succeeded
    std::function<void(bool)> set_desktop_hwdec;
    bool desktop_fullscreen_active = false;
    // Platform entry point configures repository; installer optional for managed builds.
    std::string update_repository;
    std::string update_platform="webos";
    bool has_updater() const { return !update_repository.empty() || bool(install_update); }
    std::function<util::Result<bool>(const app::UpdatePackage&)> install_update;
    std::optional<app::UpdateRelease> update_release;
#ifdef WEBZY_TV_LAUNCHER
    int launcher_pid=0;
    bool live_service_enabled=false; // opt-in installation marker, TV only
    bool launcher_bridge=false; // webOS only; private local file protocol
#else
    static constexpr bool launcher_bridge=false;
#endif
    bool update_check_started=false,update_install_submitted=false;
    bool startup_update_prompt=false, update_prompt_handled=false, restart_after_update=false;
    // Plex-specific operations retain their typed handle. Common catalog callers
    // use the independent provider registry, never the last connected server.
    std::shared_ptr<plex::PlexServer> server;
    provider::Registry providers;
    emby::Profiles emby_profiles;
    emby::Session emby_auth; // only the currently authorized user's session
    bool emby_busy=false;
    unsigned emby_generation=0;
    util::Lifetime emby_life;
    emby::LanDiscovery emby_discovery;
    std::string emby_error;
    bool standalone_emby() const {
        return !emby_profiles.standalone_selected.empty();
    }
    void toggle_emby_insecure() {
        if(emby_busy)return;
        settings.emby_allow_insecure=!settings.emby_allow_insecure;
        if (!save_settings()) return;
        if(emby_auth.valid()&&!emby::address_allowed(emby_auth.endpoint,settings.emby_allow_insecure)){
            providers.disconnect(provider::Kind::Emby);emby_error="HTTP connection disabled. Enable insecure connections to reconnect.";
        }else emby_error.clear();
    }
    bool bind_emby(const emby::Session& session) {
        auto selected=emby_profiles.selected(auth);
        if(!selected||selected->session.scope()!=session.scope()||selected->session.endpoint!=session.endpoint||selected->session.token!=session.token||!session.valid()||!emby::address_allowed(session.endpoint,settings.emby_allow_insecure)||!providers.connect(emby::connection(http,identity,session)))return false;
        emby_auth=session;return true;
    }
    // A verified Connect exchange may change the endpoint and local token.
    // Accept it only for the exact saved selection that initiated the request.
    bool bind_restored_emby(const emby::Session& expected,const emby::Session& restored) {
        const auto* selected=emby_profiles.selected(auth);
        if(!selected||selected->session!=expected||emby_auth!=expected||restored.scope()!=expected.scope()||!restored.valid()||!emby::address_allowed(restored.endpoint,settings.emby_allow_insecure))return false;
        auto updated=emby_profiles;
        if(!updated.put(restored)||!updated.save(storage))return false;
        emby_profiles=std::move(updated);return bind_emby(restored);
    }
    void forget_emby() {
        ++emby_generation;emby_busy=false;providers.disconnect(provider::Kind::Emby);
        emby_profiles.remove(emby_auth.scope().key());emby_auth={};
        if(auth.token.empty()&&emby_profiles.entries.empty())emby_profiles.standalone_selected.clear();
        emby_profiles.save(storage);
    }
    // Switch provider identity before any new screen can access the registry. A late
    // verification response cannot reattach a previously selected user's catalog.
    void refresh_emby_selection() {
        auto selected=(!standalone_emby()&&plex_profile_hidden(auth.profile_uuid))?nullptr:emby_profiles.selected(auth);auto next=selected?selected->session:emby::Session{};
        if(next.valid()&&next==emby_auth&&(emby_busy||providers.get(provider::Kind::Emby)))return;
        auto generation=++emby_generation;emby_busy=false;providers.disconnect(provider::Kind::Emby);emby_auth=next;emby_error.clear();
        if(!next.valid())return;
        auto* transport=&http;auto id=identity;bool allow=settings.emby_allow_insecure;emby_busy=true;
        exec.async<util::Result<emby::Session>>([transport,id,next,allow]{return emby::restore(*transport,id,next,allow);},[this,generation,next](auto result){
            if(generation!=emby_generation||emby_auth!=next)return;
            emby_busy=false;
            if(result){if(!bind_restored_emby(next,*result))emby_error="Could not save the verified Emby session.";}
            else if(!result){emby_error=result.error;if(result.http_status==401)forget_emby();}
        },emby_life);
    }
    std::string emby_status() const { return emby_busy?"Connecting":providers.get(provider::Kind::Emby)?"Connected":emby_auth.valid()?"Disconnected":"Not signed in"; }
    std::shared_ptr<provider::Catalog> catalog(provider::Kind kind=provider::Kind::Plex) const { return providers.get(kind); }
    bool supports(provider::Capability feature,provider::Kind kind=provider::Kind::Plex) const {
        auto c=catalog(kind);return c&&c->supports(feature);
    }
    bool bind_plex(std::shared_ptr<plex::PlexServer> next) {
        if(!next||next->scope()!=auth.scope()||!providers.connect(next))return false;
        server=std::move(next);return true;
    }
    void disconnect_plex() { providers.disconnect(provider::Kind::Plex);server.reset(); }
    bool accepts_plex(const provider::Scope& source) const { return server&&server->accepts(source); }
    int artwork(const provider::MediaItem& item,const std::string& path,int width,int height,int max_side=1600) {
        auto c=providers.find(item.source);
        if(!c)return item.source.legacy_plex()?plex_artwork(path,width,height,max_side):0;
        return images.get_scoped(c->scope(),c->artwork_url(item.ref(),path,width,height),max_side,c->artwork_headers());
    }
    int plex_artwork(const std::string& path,int width,int height,int max_side=1600,std::shared_ptr<plex::PlexServer> selected={}) {
        auto srv=selected?std::move(selected):server;
        if(!srv)return 0;
        auto url=srv->image_url(path,width,height);
        return srv->scope().valid()?images.get_scoped(srv->scope(),url,max_side):images.get(url,max_side);
    }

    plex::LanDiscovery lan_discovery;
    std::string plex_route;
    enum class CloudStatus { Unknown, Available, Unavailable };
    CloudStatus cloud_status=CloudStatus::Unknown;
    std::string connection_label() const { return server?plex_route:"Disconnected"; }
    net::WebSocketClient::TransportFactory party_transport;
    net::WebSocketClient::TransportFactory emby_remote_transport;
    std::string party_relay;
    std::unique_ptr<watch_together::Controller> watch;
    Navigator nav;
    bool quit = false;
    bool reset_app_requested = false;
    std::string default_party_relay; // packaged or environment default, not a saved user setting
    std::function<std::chrono::steady_clock::time_point()> steady_now = std::chrono::steady_clock::now;
    std::function<int64_t()> now_epoch = [] { return static_cast<int64_t>(std::time(nullptr)); };  // tests replace it

    bool save_auth() {
        const bool saved = app::save_auth(storage, auth);
        if(auto raw=storage.read("launcher-live-setup.json")){
            auto j=util::parse_json(*raw);auto scope=util::Json::array();scope.push(util::Json::string(auth.server_id));scope.push(util::Json::string(auth.profile_uuid));
            if(auth.token.empty()||!j||j->get("scope").as_string()!=scope.dump()||j->get("account").as_string()!=auth.account_scope)storage.remove("launcher-live-setup.json");
        }
        return saved;
    }
    int settings_error_ms = 0;
    bool save_settings() {
        const bool saved = app::save_profile_settings(storage, settings_profile, settings,
                                                     settings_profile.empty() || settings_admin());
        settings_error_ms = saved ? 0 : 6000;
        if (!saved) settings = stored_settings();
        return saved;
    }
    // Forget the account entirely (keeps only the client id) and persist.
    void sign_out_plex() {
        watch.reset();
        images.prefetch_disk({});
        storage.remove("glasshouse-home.json");
        storage.remove("last-live-channel.json");
        storage.remove("preferred-versions.json");
        storage.remove("preferred-providers.json");
        app::clear_legacy_default_library_preferences(storage);
        auth.token.clear(); auth.account_token.clear(); auth.server_id.clear();
        auth.profile_uuid.clear(); auth.profile_name.clear(); auth.profile_admin.reset(); auth.account_scope.clear(); auth.forget_server();
        plex_route.clear();cloud_status=CloudStatus::Unknown;
        disconnect_plex();
        save_auth();
        if(!emby_profiles.entries.empty())refresh_emby_selection();
    }
};

class Screen {
public:
    explicit Screen(AppContext& ctx) : ctx_(ctx) {}
    virtual ~Screen() = default;
    virtual void on_enter() {}
    virtual void on_resume() {}  // became the top screen again after a pop
    virtual void on_key(Key k) = 0;
    virtual bool wants_text_input() const { return false; }
    virtual bool allows_screensaver() const { return false; }
    // Physical Enter normally submits text; virtual keyboard editors can activate focus instead.
    virtual Key text_enter_key() const { return Key::Green; }
    virtual void on_text(const std::string&) {}
    virtual void on_key_down(Key k, bool repeat) { if(!repeat || accepts_repeat(k)) on_key(k); }
    virtual void on_key_up(Key) {}
    virtual void cancel_input() {}
    virtual bool accepts_repeat(Key k) const { return k == Key::Left || k == Key::Right || k == Key::Up || k == Key::Down || k == Key::Forward || k == Key::Rewind; }
    virtual void update(int /*dt_ms*/) {}
    virtual bool emby_remote(const util::Json&) {return false;}
    virtual void draw(IRenderer& r) = 0;

    // Pointer (TV Magic Remote / mouse). Screens record clickable regions while drawing
    // (add_hit) and map a hit id to focus in focus_hit(); a click is "focus it, then OK".
    void begin_frame() { hits_.clear(); }
    virtual void focus_hit(int /*id*/) {}
    virtual void on_pointer_move(int x, int y) { const int id = hit_at(x, y); if (id >= 0) focus_hit(id); }
    virtual bool on_pointer_click(int x, int y) {
        const int id = hit_at(x, y);
        if (id < 0) return false;
        focus_hit(id);
        on_key(Key::Ok);
        return true;
    }
    virtual void on_scroll(int dy) { on_key(dy > 0 ? Key::Up : Key::Down); }  // wheel up = move up
protected:
    void add_hit(Rect r, int id) { hits_.push_back({r, id}); }
    int hit_at(int x, int y) const {  // topmost (last drawn) region under the pointer, or -1
        for (size_t i = hits_.size(); i-- > 0;) {
            const Rect& r = hits_[i].r;
            if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h) return hits_[i].id;
        }
        return -1;
    }
    struct Hit { Rect r; int id; };
    std::vector<Hit> hits_;
    AppContext& ctx_;
    util::Lifetime life_;  // async callbacks are dropped when the screen is destroyed
};

}  // namespace ui
