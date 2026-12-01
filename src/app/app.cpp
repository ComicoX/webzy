#include "app/app.h"
#include "app/glasshouse.h"

#include <typeinfo>

#include "screens/screens.h"
#include "util/log.h"
#include "ui/theme.h"

namespace app {

namespace {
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
}

App::~App(){if(ctx_.glasshouse_bridge)ctx_.storage.remove("glasshouse-status.json");}

void App::start() {
    ctx_.refresh_emby_selection();
    if(ctx_.settings.auto_check_updates&&!ctx_.update_repository.empty()&&!ctx_.update_check_started){
        ctx_.update_check_started=true;auto* http=&ctx_.http;auto repo=ctx_.update_repository,version=ctx_.installed_version();
        ctx_.exec.async<util::Result<UpdateRelease>>([http,repo,version]{return check_update(*http,repo,version);},[this](auto r){if(r){ctx_.update_release=std::move(*r);ctx_.startup_update_prompt=!ctx_.update_prompt_handled&&ctx_.update_release->available&&bool(ctx_.install_update);}},life_);
    }
    ctx_.nav.reset(std::make_unique<screens::BootScreen>(ctx_));
    apply_nav();
    publish_glasshouse_status();
}

void App::apply_nav() {
    // Screens may enqueue more requests from on_enter (e.g. Boot -> Login), so loop until empty.
    while (!ctx_.nav.queue().empty()) {
        auto req = std::move(ctx_.nav.queue().front());
        ctx_.nav.queue().erase(ctx_.nav.queue().begin());
        using Op = ui::Navigator::Op;
        // Replacement between VOD players is an episode/playlist/cinema continuation.
        // Every other navigation starts a different session or leaves playback.
        if(!(req.op==Op::Replace&&dynamic_cast<screens::PlayerScreen*>(top())&&dynamic_cast<screens::PlayerScreen*>(req.screen.get())))ctx_.sleep_timer.reset();
        switch (req.op) {
            case Op::Push: if(auto* s=top()) s->cancel_input(); stack_.push_back(std::move(req.screen)); WLOG_I("screen push: %s", typeid(*stack_.back()).name()); stack_.back()->on_enter(); break;
            case Op::Pop:
                if (!stack_.empty()) stack_.pop_back();
                WLOG_I("screen pop -> %s", stack_.empty() ? "(none)" : typeid(*stack_.back()).name());
                if (!stack_.empty()) stack_.back()->on_resume();
                break;
            case Op::Replace:
                if (!stack_.empty()) stack_.pop_back();
                stack_.push_back(std::move(req.screen));
                WLOG_I("screen replace: %s", typeid(*stack_.back()).name());
                stack_.back()->on_enter();
                break;
            case Op::Reset:
                stack_.clear();
                stack_.push_back(std::move(req.screen));
                WLOG_I("screen reset: %s", typeid(*stack_.back()).name());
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
    if(exit_confirm_){if(!repeat)exit_key(k);return;}
    if (ui::Screen* s = top(); s && (!repeat || s->accepts_repeat(k))) s->on_key(k);
    apply_nav();intercept_quit();
}

void App::on_key_down(ui::Key k, bool repeat) { if(exit_confirm_){if(!repeat)exit_key(k);return;}if(auto* s=top()) s->on_key_down(k,repeat); apply_nav();intercept_quit(); }
void App::on_key_up(ui::Key k) { if(exit_confirm_)return;if(auto* s=top()) s->on_key_up(k); apply_nav(); }
void App::cancel_input() { if(auto* s=top()) s->cancel_input(); }

void App::on_pointer_move(int x, int y) {
    if(exit_confirm_){if(y>=565&&y<645&&x>=650&&x<1270)exit_yes_=x>=970;return;}
    if (ui::Screen* s = top()) s->on_pointer_move(x, y);
}
void App::on_pointer_click(int x, int y) {
    if(exit_confirm_){if(y>=565&&y<645&&x>=650&&x<1270){exit_yes_=x>=970;exit_key(ui::Key::Ok);}return;}
    if (ui::Screen* s = top()) s->on_pointer_click(x, y);
    apply_nav();
}
void App::on_scroll(int dy) {
    if(exit_confirm_)return;
    if (ui::Screen* s = top()) s->on_scroll(dy);
    apply_nav();
}

void App::poll_glasshouse(){
    if(!ctx_.glasshouse_bridge)return;
    const auto now=ctx_.now_epoch();
    if(auto raw=ctx_.storage.take("glasshouse-command.json",4096)){
        if(auto cmd=parse_glasshouse_command(*raw,now);cmd&&cmd->request_id!=glasshouse_last_id_&&(!glasshouse_pending_||cmd->request_id!=glasshouse_pending_->request_id))glasshouse_pending_=std::move(cmd);
    }
    if(!glasshouse_pending_)return;
    const auto& cmd=*glasshouse_pending_;
    auto complete=[&](const char* result){glasshouse_last_id_=cmd.request_id;glasshouse_last_result_=result;glasshouse_pending_.reset();};
    if(cmd.expires<now){complete("expired");return;}
    if(dynamic_cast<screens::BootScreen*>(top()))return;
    // Do not discard an account screen with a credential request in flight.
    if(ctx_.emby_busy&&dynamic_cast<screens::EmbyAccountScreen*>(top())&&cmd.action!="refresh"){complete("busy");return;}
    if(ctx_.auth.token.empty()||!ctx_.server){complete("notReady");return;}
    if(!cmd.scope.empty()&&cmd.scope!=glasshouse_scope(ctx_.auth)){complete("scopeMismatch");return;}
    auto* home=dynamic_cast<screens::HomeScreen*>(top());
    auto* tv=dynamic_cast<screens::LiveTvScreen*>(top());
    auto* live=dynamic_cast<screens::LivePlayerScreen*>(top());
    // Explicit tile selections may leave an existing Webzy screen. Refresh is read-only.
    auto find_home=[&]()->screens::HomeScreen*{for(auto& s:stack_)if(auto* h=dynamic_cast<screens::HomeScreen*>(s.get()))return h;return nullptr;};
    auto return_home=[&](screens::HomeScreen* h){if(top()!=h){while(top()!=h)stack_.pop_back();h->on_resume();}};
    if(cmd.action=="open"){
        if(!home)home=find_home();
        if(!home){complete("notReady");return;}
        auto item=home->glasshouse_item(cmd.id);if(!item){if(!home->glasshouse_loaded())return;complete("notFound");return;}
        return_home(home);
        ctx_.nav.push(std::make_unique<screens::DetailScreen>(ctx_,std::move(*item)));complete("accepted");return;
    }
    if(cmd.action=="refresh"){
        if(!home)home=find_home();
        if(home){home->glasshouse_refresh();complete("accepted");}else complete("busy");return;
    }
    if(cmd.action=="liveManual"){
        if(live){complete(live->glasshouse_active()?"accepted":"busy");return;}
        if(tv){complete(tv->glasshouse_live()?"accepted":"notReady");return;}
        if(!ctx_.player.available()||!ctx_.player.supports_hls()){complete("unavailable");return;}
        if(!home){home=find_home();if(!home){complete("busy");return;}return_home(home);}
        if(ctx_.watch)ctx_.watch->leave();
        ctx_.nav.push(std::make_unique<screens::LiveTvScreen>(ctx_,true));complete("accepted");return;
    }
    complete("unsupported");
}
void App::publish_glasshouse_status(){
    if(!ctx_.glasshouse_bridge)return;
    auto root=util::Json::object();root.set("version",util::Json::integer(kGlasshouseVersion));root.set("pid",util::Json::integer(ctx_.glasshouse_pid));
    auto* live=dynamic_cast<screens::LivePlayerScreen*>(top());
    const bool ready=ctx_.server&&!ctx_.auth.token.empty()&&!ctx_.auth.server_id.empty();
    root.set("ready",util::Json::boolean(ready));root.set("scope",util::Json::string(ready?glasshouse_scope(ctx_.auth):std::string{}));
    root.set("liveAvailable",util::Json::boolean(ctx_.player.available()&&ctx_.player.supports_hls()));
    root.set("liveActive",util::Json::boolean(live&&live->glasshouse_active()));
    root.set("channel",util::Json::string(live?live->glasshouse_channel_id():std::string{}));
    const char* screen=live?"live":dynamic_cast<screens::HomeScreen*>(top())?"home":dynamic_cast<screens::LiveTvScreen*>(top())?"guide":dynamic_cast<screens::BootScreen*>(top())?"boot":"other";
    root.set("screen",util::Json::string(screen));root.set("lastCommandId",util::Json::string(glasshouse_last_id_));root.set("lastCommandResult",util::Json::string(glasshouse_last_result_));
    auto state=root.dump();if(state==glasshouse_status_)return;
    root.set("updated",util::Json::integer(ctx_.now_epoch()));
    if(ctx_.storage.write("glasshouse-status.json",root.dump()))glasshouse_status_=std::move(state);
}
void App::tick(int dt_ms) {
    ctx_.exec.drain_main();
    if (ctx_.watch) ctx_.watch->tick(dt_ms);
    apply_nav();
    if(ctx_.startup_update_prompt && !exit_confirm_ && (dynamic_cast<screens::HomeScreen*>(top())||dynamic_cast<screens::LoginScreen*>(top()))){
        ctx_.startup_update_prompt=false;
        if(ctx_.settings.auto_check_updates&&ctx_.update_release&&ctx_.update_release->available&&!ctx_.update_install_submitted){ctx_.nav.push(std::make_unique<screens::UpdateScreen>(ctx_,true));apply_nav();}
    }
    if (ui::Screen* s = top()) s->update(dt_ms);
    apply_nav();
    if(ctx_.glasshouse_bridge){glasshouse_poll_ms_+=std::clamp(dt_ms,0,250);if(glasshouse_poll_ms_>=250){glasshouse_poll_ms_=0;poll_glasshouse();apply_nav();publish_glasshouse_status();}images_.pump_disk_prefetch();}
}

void App::draw() {
    if (ui::Screen* s = top()) { s->begin_frame(); s->draw(ctx_.renderer); }
    if(exit_confirm_){auto& r=ctx_.renderer;using namespace ui;
        r.fill_rect({0,0,kScreenW,kScreenH},theme::kOverlay);r.fill_round_rect({560,365,800,350},24,theme::kPanel);
        r.draw_text("Exit Webzy?",960,410,42,theme::kText,Align::Center);
        r.draw_text("Are you sure you want to exit?",960,478,30,theme::kTextDim,Align::Center);
        for(int i=0;i<2;++i){bool focused=exit_yes_==(i==1);int x=650+i*320;r.fill_round_rect({x,565,300,80},14,focused?theme::kAccent:theme::kPanelLight);r.draw_text(i?"Exit":"Cancel",x+150,585,32,focused?theme::kAccentText:theme::kText,Align::Center);}
    }
    ctx_.renderer.present();
}

}  // namespace app
