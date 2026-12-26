#include "app/app.h"
#ifdef WEBZY_TV_LAUNCHER
#include "app/launcher_bridge.h"
#include "app/launcher_management.h"
#endif

#include <typeinfo>
#include <algorithm>
#include <chrono>
#include <random>
#include <set>

#include "screens/screens.h"
#include "util/log.h"
#include "ui/theme.h"
#include "ui/widgets.h"
#include "ui/wall_clock.h"
#include "ui/saver_animation.h"

namespace app {

namespace {
constexpr ui::Rect exit_buttons[] = {{650,565,300,80}, {970,565,300,80}};
std::optional<bool> exit_choice_at(int x, int y) {
    for (int i = 0; i < 2; ++i) {
        const auto& button = exit_buttons[i];
        if (x >= button.x && x < button.x + button.w && y >= button.y && y < button.y + button.h)
            return i == 1;
    }
    return std::nullopt;
}

const char* screen_type_name(const ui::Screen* screen) {
    return screen ? typeid(*screen).name() : "(none)";
}
plex::ClientIdentity with_client_id(plex::ClientIdentity id, const AuthState& a) { id.client_id = a.client_id; return id; }
AuthState load_or_create_auth(Storage& st) {
    AuthState a = load_auth(st);
    if (a.client_id.empty()) save_auth(st, a);  // generates and persists the id
    return a;
}
}  // namespace

App::App(util::Executor& exec, net::IHttpClient& http, ui::IRenderer& renderer, Storage& storage,
         webzy::IPlaybackEngine& player, plex::ClientIdentity identity, size_t max_textures)
    : images_(exec, http, renderer, max_textures),
      ctx_(exec, http, renderer, storage, images_, player, with_client_id(identity, load_or_create_auth(storage)),
           load_or_create_auth(storage)) {
    ctx_.settings = load_settings(storage);
    ctx_.emby_profiles=emby::Profiles::load(storage,ctx_.auth);
    if(!ctx_.auth.token.empty()&&ctx_.auth.account_scope.empty())ctx_.save_auth();
    ctx_.activate_profile_settings();
}

App::~App(){
    reset_screensaver();
#ifdef WEBZY_TV_LAUNCHER
    if(ctx_.launcher_bridge)ctx_.storage.remove("glasshouse-status.json");
#endif
}

void App::start() {
#ifdef WEBZY_TV_LAUNCHER
    if(ctx_.launcher_bridge)ctx_.live_service_enabled=launcher_mode(ctx_.storage,ctx_.live_service_enabled);
    live_service_pending_=ctx_.launcher_bridge&&ctx_.live_service_enabled;
    // A cold full-app tile is an explicit opt-out from automatic television mode.
    if(live_service_pending_&&!launcher_pending_)if(auto raw=ctx_.storage.take("glasshouse-command.json",4096)){
        if(auto cmd=parse_launcher_command(*raw,ctx_.now_epoch());cmd&&cmd->request_id!=launcher_last_id_){
            if(cmd->action=="suspendLive"){
                launcher_last_id_=cmd->request_id;launcher_last_result_="notReady";
            }else if(cmd->action=="browse"&&(cmd->scope.empty()||cmd->scope==launcher_scope(ctx_.auth))){
                live_service_pending_=false;launcher_last_id_=cmd->request_id;launcher_last_result_="accepted";
            }else launcher_pending_=std::move(cmd);
        }
    }
#endif
    const int setup=ctx_.settings.profile_setup_mode;
    if((setup==1||setup==3)&&!ctx_.auth.token.empty()){ctx_.nav.reset(std::make_unique<screens::ProfileMatchScreen>(ctx_,true,setup==3));apply_nav();return;}
    if(setup==2&&ctx_.auth.token.empty()&&!ctx_.emby_profiles.entries.empty()){ctx_.refresh_emby_selection();ctx_.nav.reset(std::make_unique<screens::ProfileMatchScreen>(ctx_,true,true));apply_nav();return;}
#ifdef WEBZY_TV_LAUNCHER
    // A dedicated television cold launch reuses the already authorized Plex profile.
    // First-time setup, hidden profiles and missing credentials still require selection.
    const bool resume_live=live_service_pending_&&(launcher_live_configured(ctx_.storage,ctx_.auth)||!last_live_channel(ctx_.storage,ctx_.auth).empty())&&setup==0&&!ctx_.standalone_emby()&&!ctx_.auth.token.empty()&&!ctx_.plex_profile_hidden(ctx_.auth.profile_uuid);
#else
    constexpr bool resume_live=false;
#endif
    const bool choose=(setup==4||(ctx_.settings.ask_profile_at_launch&&!resume_live)||(!ctx_.standalone_emby()&&!ctx_.auth.token.empty()&&ctx_.plex_profile_hidden(ctx_.auth.profile_uuid)))&&(!ctx_.auth.token.empty()||!ctx_.emby_profiles.entries.empty());
    if(!choose)ctx_.refresh_emby_selection();
    if(ctx_.settings.auto_check_updates&&!ctx_.update_repository.empty()&&!ctx_.update_check_started){
        ctx_.update_check_started=true;auto* http=&ctx_.http;auto repo=ctx_.update_repository,version=ctx_.installed_version(),platform=ctx_.update_platform;
        ctx_.exec.async<util::Result<UpdateRelease>>([http,repo,version,platform]{return check_update(*http,repo,version,platform);},[this](auto r){if(r){ctx_.update_release=std::move(*r);ctx_.startup_update_prompt=!ctx_.update_prompt_handled&&ctx_.update_release->available&&bool(ctx_.install_update);}},life_);
    }
    if(choose)ctx_.nav.reset(std::make_unique<screens::ProfileScreen>(ctx_,true,true));
    else ctx_.nav.reset(std::make_unique<screens::BootScreen>(ctx_));
    apply_nav();
#ifdef WEBZY_TV_LAUNCHER
    publish_launcher_status();
#endif
}

void App::begin_reset(){
    ctx_.reset_app_requested=false;
    if(!ctx_.settings_admin()||ctx_.update_install_submitted)return;
    resetting_=true;reset_failed_=false;reset_screensaver();
    // Destroy the screens first, invalidating their lifetime tokens. Pending player
    // cleanup is allowed to finish, but no old account may reattach or navigate.
    stack_.clear();ctx_.nav.queue().clear();ctx_.live_reminders.clear();ctx_.live_reminder_notice_ms=0;
    ctx_.watch.reset();ctx_.sleep_timer.reset();
    ++ctx_.emby_generation;ctx_.emby_busy=false;
    ctx_.disconnect_plex();ctx_.providers.disconnect(provider::Kind::Emby);
    ctx_.player.stop();
#ifdef WEBZY_TV_LAUNCHER
    launcher_pending_.reset();launcher_last_id_.clear();launcher_last_result_.clear();launcher_status_.clear();
#endif
}
void App::finish_reset(){
    if(reset_failed_||!ctx_.exec.idle())return;
    // Workers may have been writing cache entries. Do not delete until they and
    // their owner-thread callbacks are finished. Suppress stale navigation.
    ctx_.nav.queue().clear();
    const bool data=ctx_.storage.reset_app_data();
    const bool cache=images_.clear();
    const bool logs=util::log_clear();
    ctx_.renderer.clear_cached_rendering();
    const auto client=ctx_.identity.client_id;
    ctx_.auth={};ctx_.auth.client_id=client;
    ctx_.emby_profiles={};ctx_.emby_auth={};ctx_.emby_error.clear();
    ctx_.settings=PlaybackSettings{};ctx_.settings_profile.clear();ctx_.home_shelves.clear();
    ctx_.plex_route.clear();ctx_.cloud_status=ui::AppContext::CloudStatus::Unknown;
    ctx_.party_relay=ctx_.default_party_relay;
    ctx_.update_release.reset();ctx_.startup_update_prompt=false;ctx_.update_check_started=false;ctx_.update_prompt_handled=false;
    ctx_.restart_after_update=false;ctx_.quit=false;
    if(!data||!cache||!logs){reset_failed_=true;return;}
    if(ctx_.set_desktop_hwdec)ctx_.set_desktop_hwdec(ctx_.settings.desktop_hwdec);
    if(ctx_.set_desktop_fullscreen&&ctx_.set_desktop_fullscreen(ctx_.settings.desktop_fullscreen))ctx_.desktop_fullscreen_active=ctx_.settings.desktop_fullscreen;
    ctx_.player.set_preferences(ctx_.settings.audio_lang,ctx_.settings.subtitles_on,ctx_.settings.subtitle_lang);
    ctx_.player.set_subtitle_style(ctx_.settings.subtitle_style,ctx_.settings.subtitle_size);
    ctx_.player.set_presentation_preferences(ctx_.settings.subtitle_size,ctx_.settings.audio_boost);
    ctx_.player.set_allow_audio_downmix(ctx_.settings.allow_audio_downmix);
    ctx_.player.set_subtitle_delay_ms(0);
    ctx_.save_auth(); // keep only the installation's device identifier
    resetting_=false;start();
}
void App::apply_nav() {
    if(ctx_.reset_app_requested){begin_reset();}
    if(resetting_){ctx_.nav.queue().clear();return;}
    // Screens may enqueue more requests from on_enter (e.g. Boot -> Login), so loop until empty.
    while (!ctx_.nav.queue().empty()) {
        reset_screensaver();
        auto req = std::move(ctx_.nav.queue().front());
        ctx_.nav.queue().erase(ctx_.nav.queue().begin());
        using Op = ui::Navigator::Op;
        // Replacement between VOD players is an episode/playlist/cinema continuation.
        // Every other navigation starts a different session or leaves playback.
        if(!(req.op==Op::Replace&&dynamic_cast<screens::PlayerScreen*>(top())&&dynamic_cast<screens::PlayerScreen*>(req.screen.get())))ctx_.sleep_timer.reset();
        switch (req.op) {
            case Op::Push: if(auto* s=top()) s->cancel_input(); stack_.push_back(std::move(req.screen)); WLOG_I("screen push: %s", screen_type_name(top())); stack_.back()->on_enter(); break;
            case Op::Pop:
                if (!stack_.empty()) stack_.pop_back();
                WLOG_I("screen pop -> %s", screen_type_name(top()));
                if (!stack_.empty()) stack_.back()->on_resume();
                break;
            case Op::Replace:
                if (!stack_.empty()) stack_.pop_back();
                stack_.push_back(std::move(req.screen));
                WLOG_I("screen replace: %s", screen_type_name(top()));
                stack_.back()->on_enter();
                break;
            case Op::Reset:
                stack_.clear();
                stack_.push_back(std::move(req.screen));
                WLOG_I("screen reset: %s", screen_type_name(top()));
                stack_.back()->on_enter();
                break;
        }
    }
}

void App::intercept_quit(){if(ctx_.quit&&!ctx_.restart_after_update){ctx_.quit=false;exit_confirm_=true;exit_yes_=false;}}
bool App::exit_key(ui::Key k){if(!exit_confirm_)return false;
    if(k==ui::Key::Back)exit_confirm_=false;
    else if(k==ui::Key::Left||k==ui::Key::Right)exit_yes_=k==ui::Key::Right;
    else if(k==ui::Key::Ok){exit_confirm_=false;ctx_.quit=exit_yes_;}
    return true;
}
void App::on_key(ui::Key k, bool repeat) {
    if(consume_screensaver_input(k,repeat)||k==ui::Key::None)return;
    if(resetting_){if(!repeat&&reset_failed_&&k==ui::Key::Ok)reset_failed_=false;return;}
    if(exit_confirm_){if(!repeat)exit_key(k);return;}
    if(emby_message_ms_<0){if(!repeat&&(k==ui::Key::Ok||k==ui::Key::Back))emby_message_ms_=0;return;}
    if (ui::Screen* s = top(); s && (!repeat || s->accepts_repeat(k))) s->on_key(k);
    apply_nav();intercept_quit();
}

void App::on_key_down(ui::Key k, bool repeat) { if(consume_screensaver_input(k,repeat)||k==ui::Key::None)return; if(resetting_||emby_message_ms_<0){on_key(k,repeat);return;}if(exit_confirm_){if(!repeat)exit_key(k);return;}if(auto* s=top()) s->on_key_down(k,repeat); apply_nav();intercept_quit(); }
void App::on_text(const std::string& text) {
    if(consume_screensaver_input() || resetting_ || exit_confirm_ || emby_message_ms_<0)return;
    if(auto* s=top();s&&s->wants_text_input())s->on_text(text);
}
void App::on_text_enter(bool repeat) {
    if (resetting_ || exit_confirm_ || emby_message_ms_ < 0) {
        on_key_down(ui::Key::Ok, repeat);
        return;
    }
    auto* s=top();
    on_key_down(s&&s->wants_text_input()?s->text_enter_key():ui::Key::Ok,repeat);
}
void App::on_key_up(ui::Key k) {
    if(screensaver_wake_key_&&*screensaver_wake_key_==k){screensaver_wake_key_.reset();return;}
    if(consume_screensaver_input()||k==ui::Key::None)return;
    if(exit_confirm_||emby_message_ms_<0)return;
    if(auto* s=top())s->on_key_up(k);
    apply_nav();
}
void App::cancel_input() { reset_screensaver();screensaver_wake_key_.reset();if(auto* s=top()) s->cancel_input(); }

void App::on_pointer_move(int x, int y) {
    if(consume_screensaver_input())return;
    if(emby_message_ms_<0)return;
    if (exit_confirm_) {
        if (auto choice = exit_choice_at(x, y)) exit_yes_ = *choice;
        return;
    }
    if (ui::Screen* s = top()) s->on_pointer_move(x, y);
}
void App::on_pointer_click(int x, int y) {
    if(consume_screensaver_input())return;
    if(resetting_){if(reset_failed_&&x>=720&&x<1200&&y>=635&&y<715)reset_failed_=false;return;}
    if (exit_confirm_) {
        if (auto choice = exit_choice_at(x, y)) {
            exit_yes_ = *choice;
            exit_key(ui::Key::Ok);
        }
        return;
    }
    if(emby_message_ms_<0){if(x>=810&&x<1110&&y>=745&&y<825)emby_message_ms_=0;return;}
    if (ui::Screen* s = top()) s->on_pointer_click(x, y);
    apply_nav();
}
void App::on_scroll(int dy) {
    if(consume_screensaver_input())return;
    if(exit_confirm_||emby_message_ms_<0)return;
    if (ui::Screen* s = top()) s->on_scroll(dy);
    apply_nav();
}

#ifdef WEBZY_TV_LAUNCHER
void App::poll_launcher(){
    if(!ctx_.launcher_bridge)return;
    const bool previously_enabled=ctx_.live_service_enabled;
    ctx_.live_service_enabled=launcher_mode(ctx_.storage,ctx_.live_service_enabled);
    if(previously_enabled&&!ctx_.live_service_enabled){
        live_service_pending_=false;
        auto* live=dynamic_cast<screens::LivePlayerScreen*>(top());auto* guide=dynamic_cast<screens::LiveTvScreen*>(top());
        if((live&&live->service_mode())||(guide&&guide->service_mode())){
            auto home=std::find_if(stack_.begin(),stack_.end(),[](const auto& screen){return dynamic_cast<screens::HomeScreen*>(screen.get())!=nullptr;});
            if(home!=stack_.end()){while(top()!=home->get())stack_.pop_back();top()->on_resume();}
        }
    }
    const auto now=ctx_.now_epoch();
    if(!launcher_pending_)if(auto raw=ctx_.storage.take("glasshouse-command.json",4096)){
        if(auto cmd=parse_launcher_command(*raw,now);cmd&&cmd->request_id!=launcher_last_id_&&(!launcher_pending_||cmd->request_id!=launcher_pending_->request_id))launcher_pending_=std::move(cmd);
    }
    if(!launcher_pending_)return;
    const auto& cmd=*launcher_pending_;
    reset_screensaver();
    auto complete=[&](const char* result){launcher_last_id_=cmd.request_id;launcher_last_result_=result;launcher_pending_.reset();};
    if(cmd.expires<now){complete("expired");return;}
    if(dynamic_cast<screens::BootScreen*>(top()))return;
    // Do not discard an account screen with a credential request in flight.
    if(ctx_.emby_busy&&dynamic_cast<screens::EmbyAccountScreen*>(top())){complete("busy");return;}
    auto emby=ctx_.catalog(provider::Kind::Emby);const auto emby_scope=emby?emby->scope():provider::Scope{};
    if((ctx_.auth.token.empty()||!ctx_.server)&&!emby){if(ctx_.emby_busy)return;complete("notReady");return;}
    if(!cmd.scope.empty()&&cmd.scope!=launcher_scope(ctx_.auth,emby_scope)){if(ctx_.emby_busy)return;complete("scopeMismatch");return;}
    auto* home=dynamic_cast<screens::HomeScreen*>(top());
    auto* tv=dynamic_cast<screens::LiveTvScreen*>(top());
    auto* live=dynamic_cast<screens::LivePlayerScreen*>(top());
    // Explicit tile selections may leave an existing Webzy screen.
    auto find_home=[&]()->screens::HomeScreen*{for(auto& s:stack_)if(auto* h=dynamic_cast<screens::HomeScreen*>(s.get()))return h;return nullptr;};
    auto return_home=[&](screens::HomeScreen* h){if(top()!=h){while(top()!=h)stack_.pop_back();h->on_resume();}};
    if(cmd.action=="browse"){
        if(home){live_service_pending_=false;complete("accepted");return;}
        if((live&&live->service_mode())||(tv&&tv->service_mode())){
            if(auto* h=find_home()){live_service_pending_=false;return_home(h);complete("accepted");return;}
        }
        // The full app tile may also simply reactivate an existing browsing screen.
        if(find_home()){live_service_pending_=false;complete("accepted");return;}
        complete("busy");return;
    }
    if(cmd.action=="liveService"){
        if(!ctx_.live_service_enabled){complete("disabled");return;}
        if(!ctx_.server){complete("unavailable");return;}
        if(ctx_.plex_profile_hidden(ctx_.auth.profile_uuid)){complete("notReady");return;}
        if(live&&live->service_mode()){complete(live->launcher_active()?"accepted":"busy");return;}
        if(tv&&tv->service_mode()){complete(tv->launcher_live()?"accepted":"notReady");return;}
        if(!home)home=find_home();
        if(!home){complete("busy");return;}
        if(!home->launcher_dvr_checked())return;
        if(!home->launcher_has_dvr()){complete("unavailable");return;}
        if(!ctx_.player.available()||!ctx_.player.supports_hls()||!ctx_.settings.allow_server_transcoding){complete("unavailable");return;}
        live_service_pending_=false;
        return_home(home);
        if(ctx_.watch)ctx_.watch->leave();
        ctx_.nav.push(std::make_unique<screens::LiveTvScreen>(ctx_,true,true,true));complete("accepted");return;
    }
    if(cmd.action=="open"){
        if(!home)home=find_home();
        if(!home){complete("notReady");return;}
        auto item=home->launcher_item(cmd.id);if(!item){if(!home->launcher_loaded())return;complete("notFound");return;}
        live_service_pending_=false;return_home(home);
        ctx_.nav.push(std::make_unique<screens::DetailScreen>(ctx_,std::move(*item)));complete("accepted");return;
    }
    if(cmd.action=="suspendLive"){
        // Only dedicated television may be retired by the foreground helper.
        if(!ctx_.live_service_enabled){complete("disabled");return;}
        if((live&&live->service_mode())||(tv&&tv->service_mode())){
            if(auto* h=find_home()){live_service_pending_=false;return_home(h);complete("accepted");return;}
        }
        complete("notReady");return;
    }
    complete("unsupported");
}
void App::publish_launcher_status(){
    if(!ctx_.launcher_bridge)return;
    auto root=util::Json::object();root.set("version",util::Json::integer(kLauncherVersion));root.set("pid",util::Json::integer(ctx_.launcher_pid));
    auto* live=dynamic_cast<screens::LivePlayerScreen*>(top());
    const auto emby=ctx_.catalog(provider::Kind::Emby);const auto emby_scope=emby?emby->scope():provider::Scope{};
    const bool ready=(ctx_.server&&!ctx_.auth.token.empty()&&!ctx_.auth.server_id.empty())||bool(emby);
    root.set("ready",util::Json::boolean(ready));root.set("scope",util::Json::string(ready?launcher_scope(ctx_.auth,emby_scope):std::string{}));
    root.set("liveAvailable",util::Json::boolean(ready&&launcher_live_configured(ctx_.storage,ctx_.auth)&&ctx_.player.available()&&ctx_.player.supports_hls()&&ctx_.settings.allow_server_transcoding));
    auto* tv=dynamic_cast<screens::LiveTvScreen*>(top());
    root.set("liveService",util::Json::boolean((live&&live->service_mode())||(tv&&tv->service_mode())));
    root.set("liveActive",util::Json::boolean(live&&live->launcher_active()));
    root.set("channel",util::Json::string(live?live->launcher_channel_id():std::string{}));
    const char* screen=live?"live":dynamic_cast<screens::HomeScreen*>(top())?"home":dynamic_cast<screens::LiveTvScreen*>(top())?"guide":dynamic_cast<screens::BootScreen*>(top())?"boot":"other";
    root.set("screen",util::Json::string(screen));root.set("lastCommandId",util::Json::string(launcher_last_id_));root.set("lastCommandResult",util::Json::string(launcher_last_result_));
    auto state=root.dump();if(state==launcher_status_)return;
    root.set("updated",util::Json::integer(ctx_.now_epoch()));
    if(ctx_.storage.write("glasshouse-status.json",root.dump()))launcher_status_=std::move(state);
}
#endif
void App::retire_emby_remote(){
    emby_inbox_.reset();emby_remote_catalog_.reset();emby_remote_registered_=emby_remote_registering_=false;emby_message_ms_=0;
    if(emby_socket_)ctx_.exec.submit([old=std::move(emby_socket_)]() mutable {old.reset();});
}
void App::handle_emby_remote(const util::Json& message){
    if(!emby_remote_registered_||!ctx_.providers.current(emby_remote_catalog_)||exit_confirm_||!top())return;
    if(dynamic_cast<screens::BootScreen*>(top())||dynamic_cast<screens::ProfileScreen*>(top())||dynamic_cast<screens::ProfileMatchScreen*>(top())||dynamic_cast<screens::LoginScreen*>(top())||dynamic_cast<screens::EmbyAccountScreen*>(top()))return;
    const auto& type=message.get("MessageType").as_string();const auto& data=message.get("Data");
    if(type=="DisplayMessage"||(type=="GeneralCommand"&&data.get("Name").as_string()=="DisplayMessage")){
        const auto& args=type=="DisplayMessage"?data:data.get("Arguments");
        auto clean=[&](std::string s,size_t limit){
            if(!ctx_.emby_auth.token.empty())for(size_t at=0;(at=s.find(ctx_.emby_auth.token,at))!=std::string::npos;at+=10)s.replace(at,ctx_.emby_auth.token.size(),"[redacted]");
            s=util::redact_secrets(std::move(s));for(auto& c:s)if(static_cast<unsigned char>(c)<32)c=' ';
            if(s.size()>limit){while(limit>0&&(static_cast<unsigned char>(s[limit])&0xc0)==0x80)--limit;s.resize(limit);s+="…";}return s;
        };
        auto text=clean(args.get("Text").as_string(),1600);if(text.empty())return;
        emby_message_header_=clean(args.get("Header").as_string(),160);if(emby_message_header_.empty())emby_message_header_="Message from your server";
        emby_message_=std::move(text);auto timeout=emby::command_integer(args.get("TimeoutMs"));emby_message_ms_=timeout&&*timeout>0?int(std::clamp<int64_t>(*timeout,2000,60000)):-1;
        reset_screensaver();
        if(emby_message_ms_<0)top()->cancel_input();
        return;
    }
    if(ctx_.watch&&ctx_.watch->active())return;
    if(top()->emby_remote(message))return;
    // Do not let a remote provider interrupt Plex, Live TV, profile setup or a room.
    if(type!="Play"||data.get("PlayCommand").as_string()!="PlayNow"||!dynamic_cast<screens::HomeScreen*>(top())||ctx_.player.state()!=webzy::PlaybackState::Idle||!ctx_.player.available())return;
    const auto& ids=data.get("ItemIds");if(!ids.is_array()||ids.size()!=1||!ids[0].is_string())return;
    auto valid_id=[](const std::string& id){return !id.empty()&&id.size()<=512&&id.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_")==std::string::npos;};
    auto id=ids[0].as_string();if(!valid_id(id))return;auto source=data.get("MediaSourceId").as_string();if(!source.empty()&&!valid_id(source))return;
    auto track=[&](const char* key,bool subtitle){auto n=emby::command_integer(data.get(key));if(!n||*n>=65536||*n<-1)return -1;return subtitle&&*n==-1?-2:int(*n);};
    auto ticks=emby::command_integer(data.get("StartPositionTicks")).value_or(0);if(ticks<0)return;
    ctx_.nav.push(screens::emby_player(ctx_,{emby_remote_catalog_->scope(),provider::Resource::Item,id},false,{},0,source,track("AudioStreamIndex",false),track("SubtitleStreamIndex",true),{},-1,{},ticks/10000));
}
void App::update_emby_remote(int dt_ms){
    if(emby_message_ms_>0)emby_message_ms_=std::max(0,emby_message_ms_-std::max(0,dt_ms));
    auto catalog=ctx_.providers.get(provider::Kind::Emby);
    if(emby_remote_catalog_&&emby_remote_catalog_!=catalog){retire_emby_remote();emby_remote_retry_=0;}
    if(!catalog||!ctx_.emby_remote_transport||!ctx_.emby_auth.valid()||catalog->scope()!=ctx_.emby_auth.scope()){if(emby_socket_)retire_emby_remote();return;}
    if(emby_inbox_&&emby_inbox_->closed.load()){retire_emby_remote();emby_remote_retry_=15000;}
    if(!emby_socket_){
        if(emby_remote_retry_>0){emby_remote_retry_=std::max(0,emby_remote_retry_-std::max(0,dt_ms));return;}
        if(!top()||dynamic_cast<screens::BootScreen*>(top())||dynamic_cast<screens::ProfileScreen*>(top())||dynamic_cast<screens::ProfileMatchScreen*>(top())||dynamic_cast<screens::EmbyAccountScreen*>(top()))return;
        auto url=emby::remote_socket_url(*catalog);if(url.empty())return;
        auto inbox=std::make_shared<RemoteInbox>();emby_inbox_=inbox;emby_remote_catalog_=catalog;
        net::WebSocketClient::Events ev;
        ev.on_open=[inbox]{inbox->opened.store(true);};
        ev.on_close=[inbox](int,const std::string&){inbox->closed.store(true);};
        ev.on_text=[inbox](const std::string& text){if(text.size()>32768)return;std::lock_guard lock(inbox->mutex);if(inbox->messages.size()<32)inbox->messages.push_back(text);};
        emby_socket_=std::make_shared<net::WebSocketClient>(ctx_.emby_remote_transport,std::move(ev));emby_socket_->connect(url);return;
    }
    if(emby_inbox_->opened.load()&&!emby_remote_registered_&&!emby_remote_registering_){
        emby_remote_registering_=true;auto inbox=emby_inbox_;
        ctx_.exec.async<bool>([catalog]{return emby::register_remote(*catalog);},[this,catalog,inbox](bool ok){
            if(emby_inbox_!=inbox||!ctx_.providers.current(catalog))return;
            emby_remote_registering_=false;emby_remote_registered_=ok;
            if(!ok){retire_emby_remote();emby_remote_retry_=30000;}
        },life_);
    }
    std::deque<std::string> messages;{std::lock_guard lock(emby_inbox_->mutex);messages.swap(emby_inbox_->messages);}
    if(!emby_remote_registered_)return;
    for(const auto& text:messages)if(auto j=util::parse_json(text);j&&j->is_object()){handle_emby_remote(*j);apply_nav();if(!ctx_.providers.current(catalog))break;}
}
// The saver is an owner-thread overlay, never a playback source or navigation entry.
bool App::screensaver_eligible() const {
    const auto minutes=ctx_.settings.screensaver_minutes;
    if(minutes!=1&&minutes!=3&&minutes!=5&&minutes!=10&&minutes!=15)return false;
    return !resetting_&&!exit_confirm_&&!ctx_.quit&&!ctx_.update_install_submitted&&
        !ctx_.startup_update_prompt&&emby_message_ms_==0&&ctx_.live_reminder_notice_ms<=0&&
        !stack_.empty()&&stack_.back()->allows_screensaver()&&
        ctx_.player.state()==webzy::PlaybackState::Idle&&(!ctx_.watch||!ctx_.watch->active())&&
        (ctx_.catalog()||ctx_.catalog(provider::Kind::Emby));
}
void App::reset_screensaver(){
    if(screensaver_cancel_)screensaver_cancel_->store(true);
    screensaver_active_=false;screensaver_idle_ms_=0;screensaver_slide_ms_=0;screensaver_wait_ms_=0;
    screensaver_caption_corner_=0;
    screensaver_artwork_.clear();screensaver_visible_.reset();screensaver_next_=0;
    screensaver_plex_.reset();screensaver_emby_.reset();screensaver_profile_.clear();
}
bool App::consume_screensaver_input(ui::Key key,bool repeat){
    if(screensaver_wake_key_&&key!=ui::Key::None){
        if(repeat&&key==*screensaver_wake_key_){screensaver_idle_ms_=0;return true;}
        if(!repeat)screensaver_wake_key_.reset();
    }
    if(!screensaver_active_){screensaver_idle_ms_=0;return false;}
    reset_screensaver();
    if(key!=ui::Key::None)screensaver_wake_key_=key;
    if(auto* s=top())s->cancel_input();
    return true;
}
void App::load_screensaver_artwork(){
    if(screensaver_loading_)return;
    screensaver_loading_=true;
    auto cancel=std::make_shared<std::atomic_bool>(false);screensaver_cancel_=cancel;
    auto plex=screensaver_plex_,emby=screensaver_emby_;
    ctx_.exec.async<std::vector<SaverArtwork>>([plex,emby,cancel]{
        std::vector<SaverArtwork> result;
        std::set<std::pair<std::string,std::string>> seen;
        const auto start=std::chrono::steady_clock::now();
        const auto deadline=start+std::chrono::seconds(15);
        std::mt19937 random(static_cast<unsigned>(start.time_since_epoch().count()));
        auto stopped=[&]{return cancel->load()||std::chrono::steady_clock::now()>=deadline;};
        // Sample both providers independently; cap the inventory and request count.
        for(const auto& catalog:{plex,emby}){
            if(!catalog||stopped())continue;
            auto libraries=catalog->libraries();if(!libraries)continue;
            auto& libs=*libraries;
            std::erase_if(libs,[&](const auto& lib){return (lib.type!="movie"&&lib.type!="show"&&lib.type!="mixed")||!catalog->owns(lib.ref(),provider::Resource::Library);});
            std::shuffle(libs.begin(),libs.end(),random);
            size_t count=0;
            const size_t limit=std::min<size_t>(256,result.size()+((plex&&emby)?128:256));
            auto append=[&](const provider::Page& page){
                size_t added=0;
                for(const auto& item:page.items){
                    if(added>=32||result.size()>=limit||stopped())break;
                    if((item.type!="movie"&&item.type!="show")||item.arr_placeholder||!catalog->owns(item.ref(),provider::Resource::Item))continue;
                    const bool portrait=item.art.empty();const auto& path=portrait?item.thumb:item.art;
                    if(path.empty()||path.size()>4096||!seen.emplace(item.source.key(),path).second)continue;
                    result.push_back({item.ref(),path,item.pretty_title(),portrait});++added;
                }
            };
            for(const auto& library:libs){
                if(count++>=8||result.size()>=limit||stopped())break;
                constexpr int page_size=32;
                auto first=catalog->library_page(library.ref(),0,page_size);
                if(!first)continue;
                append(*first);
                if(first->total>page_size&&result.size()<limit&&!stopped()){
                    const int last=std::max(1,(first->total-1)/page_size);
                    const int page=std::uniform_int_distribution<int>(1,last)(random);
                    auto sample=catalog->library_page(library.ref(),page*page_size,page_size);
                    if(sample)append(*sample);
                }
            }
        }
        std::shuffle(result.begin(),result.end(),random);return result;
    },[this,cancel,plex,emby](auto result){
        screensaver_loading_=false;
        if(cancel->load()||!screensaver_active_||!screensaver_eligible()||
            plex!=ctx_.catalog()||emby!=ctx_.catalog(provider::Kind::Emby)||
            screensaver_profile_!=ctx_.selected_settings_profile())return;
        screensaver_artwork_=std::move(result);screensaver_wait_ms_=0;screensaver_next_=0;
    },life_);
}
void App::update_screensaver(int dt_ms){
    const int elapsed=std::clamp(dt_ms,0,15*60*1000);
    if(!screensaver_eligible()){reset_screensaver();return;}
    const auto minutes=ctx_.settings.screensaver_minutes;
    if(screensaver_timeout_!=minutes){reset_screensaver();screensaver_timeout_=minutes;}
    if(screensaver_active_&&(screensaver_plex_!=ctx_.catalog()||screensaver_emby_!=ctx_.catalog(provider::Kind::Emby)||screensaver_profile_!=ctx_.selected_settings_profile())){
        reset_screensaver();return;
    }
    if(!screensaver_active_){
        screensaver_idle_ms_+=elapsed;
        if(screensaver_idle_ms_<minutes*60*1000)return;
        screensaver_active_=true;
        screensaver_profile_=ctx_.selected_settings_profile();screensaver_plex_=ctx_.catalog();screensaver_emby_=ctx_.catalog(provider::Kind::Emby);
        if(auto* s=top())s->cancel_input();
        load_screensaver_artwork();return;
    }
    // An empty pool falls back to black; retry occasionally, never per frame.
    if(screensaver_artwork_.empty()){
        if(!screensaver_loading_){screensaver_wait_ms_+=elapsed;if(screensaver_wait_ms_>=30000){screensaver_wait_ms_=0;load_screensaver_artwork();}}
        return;
    }
    if(screensaver_visible_){
        screensaver_slide_ms_+=elapsed;
        if(screensaver_slide_ms_>=ui::saver::slide_ms){
            // Fade all the way to black before switching the image and caption.
            screensaver_visible_.reset();screensaver_slide_ms_=0;
            screensaver_next_=(screensaver_next_+1)%screensaver_artwork_.size();
            screensaver_caption_corner_=(screensaver_caption_corner_+1)%4;
            screensaver_wait_ms_=-(screensaver_artwork_.size()==1?ui::saver::single_black_ms:ui::saver::black_ms);
        }
    }else{
        screensaver_wait_ms_+=elapsed;
        if(screensaver_wait_ms_>=5000){
            screensaver_next_=(screensaver_next_+1)%screensaver_artwork_.size();
            screensaver_wait_ms_=-ui::saver::black_ms;
        }
    }
}
void App::draw_screensaver(){
    auto& r=ctx_.renderer;
    r.set_clip(nullptr);r.clear({0,0,0,255});
    if(!screensaver_artwork_.empty()){
        const auto& a=screensaver_artwork_[screensaver_next_];
        const auto catalog=ctx_.providers.find(a.ref.scope);
        const int w=a.portrait?720:1920,h=1080;
        // Request the next texture during black, but start its animation only
        // after both the rest interval and the asynchronous load have finished.
        const int tex=catalog?images_.get_scoped(a.ref.scope,catalog->artwork_url(a.ref,a.path,w,h),a.portrait?1080:1920,catalog->artwork_headers()):0;
        if(!tex&&screensaver_visible_){
            // Retire this slide on the next tick rather than restarting its zoom
            // if a cache eviction interrupts it. Stay completely black meanwhile.
            screensaver_slide_ms_=ui::saver::slide_ms;
        }
        if(tex&&screensaver_wait_ms_>=0){
            if(!screensaver_visible_){
                screensaver_visible_=screensaver_next_;screensaver_slide_ms_=0;screensaver_wait_ms_=0;
            }
            const int elapsed=screensaver_slide_ms_;
            const double opacity=ui::saver::image_opacity(elapsed);
            if(opacity>0.0){
                r.draw_texture_cover_zoom(tex,ui::saver::artwork_viewport(a.portrait),ui::saver::artwork_zoom(elapsed));
                // A black overlay is equivalent to image alpha over the black
                // canvas; retain the established dimming at full visibility.
                const auto dim=static_cast<uint8_t>(255.0-190.0*opacity+0.5);
                r.fill_rect({0,0,ui::kScreenW,ui::kScreenH},{0,0,0,dim});
                if(dim<255)ui::draw_saver_caption(r,ui::wall_clock_text(ctx_.now_epoch(),ctx_.settings.clock_format),
                    a.title,screensaver_caption_corner_,ui::saver::caption_opacity(elapsed));
            }
        }
    }
    r.present();
}

void App::tick(int dt_ms) {
    ctx_.settings_error_ms = std::max(0, ctx_.settings_error_ms - std::max(0, dt_ms));
    ctx_.exec.drain_main();
    if(resetting_){retire_emby_remote();finish_reset();return;}
    if(ctx_.watch&&ctx_.watch->emby_catalog()&&!ctx_.providers.current(ctx_.watch->emby_catalog()))ctx_.watch.reset();
    if (ctx_.watch) ctx_.watch->tick(dt_ms);
    apply_nav();
    if(resetting_){finish_reset();return;}
    if(ctx_.startup_update_prompt && !exit_confirm_ && (dynamic_cast<screens::HomeScreen*>(top())||dynamic_cast<screens::LoginScreen*>(top()))){
        ctx_.startup_update_prompt=false;
        if(ctx_.settings_admin()&&ctx_.settings.auto_check_updates&&ctx_.update_release&&ctx_.update_release->available&&!ctx_.update_install_submitted){ctx_.nav.push(std::make_unique<screens::UpdateScreen>(ctx_,true));apply_nav();}
    }
    if (ui::Screen* s = top()) s->update(dt_ms);
    ctx_.update_live_reminders(dt_ms);
    apply_nav();
    update_emby_remote(dt_ms);apply_nav();
#ifdef WEBZY_TV_LAUNCHER
    // Only the normal authenticated Home route may start television mode.
    // Never skip mandatory profile setup, sign-in or startup update confirmation.
    // A trusted explicit launcher selection takes precedence over default cold tuning.
    if(live_service_pending_&&!exit_confirm_&&dynamic_cast<screens::HomeScreen*>(top())&&!ctx_.startup_update_prompt){
        poll_launcher();apply_nav();
    }
    if(auto* home=dynamic_cast<screens::HomeScreen*>(top());live_service_pending_&&!launcher_pending_&&!exit_confirm_&&home&&home->launcher_dvr_checked()&&!ctx_.startup_update_prompt){
        live_service_pending_=false;
        if(home->launcher_has_dvr()&&ctx_.server&&!ctx_.auth.token.empty()&&!ctx_.plex_profile_hidden(ctx_.auth.profile_uuid)&&ctx_.player.available()&&ctx_.player.supports_hls()&&ctx_.settings.allow_server_transcoding){
            ctx_.nav.push(std::make_unique<screens::LiveTvScreen>(ctx_,true,true,true));apply_nav();
        }
    }
    if(ctx_.launcher_bridge){launcher_poll_ms_+=std::clamp(dt_ms,0,250);if(launcher_poll_ms_>=250){launcher_poll_ms_=0;poll_launcher();apply_nav();publish_launcher_status();}images_.pump_disk_prefetch();}
#endif
    update_screensaver(dt_ms);
}

void App::draw() {
    if(resetting_){using namespace ui;auto& r=ctx_.renderer;
        r.clear(theme::kBg);
        r.draw_text(reset_failed_?"Could not reset Webzy":"Resetting Webzy…",960,405,48,theme::kText,Align::Center);
        r.draw_text(reset_failed_?"Some local data could not be removed. Check storage permissions and retry.":"Clearing local accounts, settings and cache.",960,495,30,theme::kTextDim,Align::Center);
        if(reset_failed_){r.fill_round_rect({720,635,480,80},14,theme::kAccent);r.draw_text("Retry",960,655,32,theme::kAccentText,Align::Center);}
        r.present();return;
    }
    if(screensaver_active_){
        if(screensaver_eligible()&&screensaver_plex_==ctx_.catalog()&&screensaver_emby_==ctx_.catalog(provider::Kind::Emby)&&screensaver_profile_==ctx_.selected_settings_profile()){draw_screensaver();return;}
        reset_screensaver();
    }
    if (ui::Screen* s = top()) { s->begin_frame(); s->draw(ctx_.renderer); }
    if(!exit_confirm_&&ctx_.live_reminder_notice_ms>0&&ctx_.server&&!ctx_.auth.token.empty()&&!ctx_.standalone_emby()){
        auto& r=ctx_.renderer;using namespace ui;
        r.fill_round_rect({kMargin,70,900,110},16,{13,15,19,238});
        r.draw_text("Program reminder",kMargin+24,84,24,theme::kAccent);
        r.draw_text(ctx_.live_reminder_notice,kMargin+24,120,32,theme::kText,Align::Left,852);
    }
    if(!exit_confirm_&&emby_message_ms_!=0){auto& r=ctx_.renderer;using namespace ui;
        if(emby_message_ms_<0){r.fill_rect({0,0,kScreenW,kScreenH},theme::kOverlay);r.fill_round_rect({410,245,1100,610},20,theme::kPanel);r.draw_text(emby_message_header_,960,285,38,theme::kText,Align::Center,1000);int y=360;for(const auto& line:wrap_text(r,emby_message_,30,1000,8)){r.draw_text(line,960,y,30,theme::kText,Align::Center);y+=43;}r.fill_round_rect({810,745,300,80},14,theme::kAccent);r.draw_text("OK",960,765,32,theme::kAccentText,Align::Center);}
        else{auto lines=wrap_text(r,emby_message_,26,810,5);r.fill_round_rect({kScreenW-kMargin-860,70,860,74+36*int(lines.size())},16,{13,15,19,238});r.draw_text(emby_message_header_,kScreenW-kMargin-835,84,25,theme::kAccent,Align::Left,810);int y=128;for(const auto& line:lines){r.draw_text(line,kScreenW-kMargin-835,y,26,theme::kText);y+=36;}}
    }
    if (ctx_.settings_error_ms > 0 && !exit_confirm_ && emby_message_ms_ >= 0) {
        auto& r = ctx_.renderer;
        r.fill_round_rect({320, 45, 1280, 76}, 14, ui::theme::kPanel);
        r.draw_text("Could not save settings. Check storage and try again.", 960, 64, 30,
                    ui::theme::kAccent, ui::Align::Center, 1220);
    }
    if(exit_confirm_){auto& r=ctx_.renderer;using namespace ui;
        r.fill_rect({0,0,kScreenW,kScreenH},theme::kOverlay);r.fill_round_rect({560,365,800,350},24,theme::kPanel);
        r.draw_text("Exit Webzy?",960,410,42,theme::kText,Align::Center);
        r.draw_text("Are you sure you want to exit?",960,478,30,theme::kTextDim,Align::Center);
        for(int i=0;i<2;++i){bool focused=exit_yes_==(i==1);const auto button=exit_buttons[i];r.fill_round_rect(button,14,focused?theme::kAccent:theme::kPanelLight);r.draw_text(i?"Exit":"Cancel",button.x+button.w/2,button.y+20,32,focused?theme::kAccentText:theme::kText,Align::Center);}
    }
    ctx_.renderer.present();
}

}  // namespace app
