#include <algorithm>

#include "screens/screens.h"
#include "ui/plex_link_qr.h"
#include "ui/widgets.h"
#include "ui/brand_icon.h"
#include "util/log.h"

namespace screens {
using namespace ui;

// ---------------------------------------------------------------- Boot
BootScreen::~BootScreen(){if(startup_logo_)ctx_.renderer.destroy_texture(startup_logo_);}

void BootScreen::on_enter() {
    ctx_.activate_profile_settings();
    ctx_.refresh_emby_selection();
    if(ctx_.standalone_emby()){ctx_.disconnect_plex();if(ctx_.emby_auth.valid())ctx_.nav.replace(std::make_unique<HomeScreen>(ctx_));else ctx_.nav.replace(std::make_unique<ProfileScreen>(ctx_,true,true));return;}
    if (ctx_.auth.token.empty()) { if(!ctx_.emby_profiles.entries.empty())ctx_.nav.replace(std::make_unique<ProfileScreen>(ctx_,true,true));else ctx_.nav.replace(std::make_unique<LoginScreen>(ctx_)); return; }
    connect();
}

void BootScreen::connect() {
    busy_ = true;
    error_.clear();
    auto* http=&ctx_.http;auto id=ctx_.identity;auto auth=ctx_.auth;auto discover=ctx_.lan_discovery;bool local_only=ctx_.settings.plex_local_only;
    ctx_.disconnect_plex();ctx_.cloud_status=AppContext::CloudStatus::Unknown;
    struct Attempt {util::Result<plex::ConnectedPms> result;std::optional<plex::ServerInfo> learned;};
    ctx_.exec.async<Attempt>(
        [http,id,auth,discover,local_only]{Attempt a;a.result=plex::connect_pms(*http,id,auth.token,auth.server_id,auth.known_server,auth.manual_endpoint,local_only,discover,&a.learned,auth.server_pinned);return a;},
        [this](Attempt attempt){auto& result=attempt.result;
            busy_=false;
            if(result){
                auto& s=result->server;auto& route=result->route;
                if(ctx_.auth.server_id!=s.client_identifier){ctx_.storage.remove("glasshouse-home.json");ctx_.auth.forget_server();}
                ctx_.auth.server_id=s.client_identifier;ctx_.auth.known_server=s;
                if(ctx_.auth.account_scope.empty())ctx_.auth.account_scope=app::random_client_id();
                auto server=std::make_shared<plex::PlexServer>(ctx_.http,ctx_.identity,route.uri,s.access_token,s.name,ctx_.auth.scope());
                server->seed_libraries(std::move(result->libraries));
                if(!ctx_.bind_plex(server)){
                    error_="Invalid Plex server or user identity";return;
                }
                ctx_.plex_route=route.relay?"Relay":route.local?"Local":"Remote direct";
                ctx_.save_auth();ctx_.nav.replace(std::make_unique<HomeScreen>(ctx_));
            }else if(result.unauthorized()){
                ctx_.sign_out_plex();ctx_.nav.replace(std::make_unique<BootScreen>(ctx_));
            }else{
                if(attempt.learned){if(ctx_.auth.server_id!=attempt.learned->client_identifier)ctx_.auth.forget_server();ctx_.auth.server_id=attempt.learned->client_identifier;ctx_.auth.known_server=std::move(attempt.learned);ctx_.save_auth();}
                error_=result.error;
            }
        },life_);
}
void BootScreen::on_key(Key k){
    if(busy_){if(k==Key::Back)ctx_.quit=true;return;}
    if(k==Key::Left||k==Key::Right){if(!ctx_.emby_auth.valid())focus_=1-std::min(focus_,1);else focus_=std::clamp(focus_+(k==Key::Right?1:-1),0,2);}
    if(k==Key::Down&&ctx_.emby_auth.valid())focus_=2;
    if(k==Key::Up&&focus_==2)focus_=1;
    if(k==Key::Ok&&focus_==2&&ctx_.emby_auth.valid()){ctx_.nav.replace(std::make_unique<HomeScreen>(ctx_));return;}
    if(k==Key::Green||(k==Key::Ok&&focus_==1)){
        if(ctx_.settings_admin())ctx_.nav.push(std::make_unique<SettingsScreen>(ctx_,true));
        else ctx_.nav.replace(std::make_unique<ProfileScreen>(ctx_,true,true));
        return;
    }
    if(k==Key::Ok)connect();
    if(k==Key::Back)ctx_.quit=true;
}
void BootScreen::draw(IRenderer& r){
    if(busy_){
        if(!startup_logo_)startup_logo_=r.create_texture(brand_icon,sizeof(brand_icon));
        draw_startup(r,startup_logo_,"Connecting to your Plex server...");
        return;
    }
    draw_background(r);draw_header(r,"Webzy");
    if(!error_.empty()){
        r.draw_text("Could not connect",960,360,52,theme::kText,Align::Center);
        int y=445;for(auto& l:wrap_text(r,error_,32,1400,3)){r.draw_text(l,960,y,32,theme::kTextDim,Align::Center);y+=44;}
        Rect retry{480,640,460,80},settings{960,640,480,80};draw_button(r,retry,"Retry",focus_==0);draw_button(r,settings,ctx_.settings_admin()?"Connection settings":"Switch profile",focus_==1);add_hit(retry,0);add_hit(settings,1);
        if(ctx_.emby_auth.valid()){Rect emby{720,750,480,80};draw_button(r,emby,"Continue with Emby",focus_==2);add_hit(emby,2);}
    }else r.draw_text("Connecting to your Plex server...",960,480,44,theme::kText,Align::Center);
}

// ---------------------------------------------------------------- Login
void LoginScreen::on_enter() { EmbyAccountScreen::on_enter(); create_pin(); }

void LoginScreen::create_pin() {
    creating_ = true;
    have_pin_ = false;
    net::IHttpClient* http = &ctx_.http;
    const plex::ClientIdentity id = ctx_.identity;
    ctx_.exec.async<util::Result<plex::Pin>>(
        [http, id] { return plex::PlexTv(*http, id).create_pin(); },
        [this](util::Result<plex::Pin> r) {
            creating_ = false;
            if (r) { pin_ = *r; have_pin_ = true; poll_ms_ = 0; plex_error_.clear(); }
            else { plex_error_ = r.error; retry_ms_ = 5000; }
        },
        life_);
}

void LoginScreen::update(int dt_ms) {
    if (have_pin_ && !polling_) {
        poll_ms_ += dt_ms;
        if (poll_ms_ >= 2000) {
            poll_ms_ = 0;
            polling_ = true;
            net::IHttpClient* http = &ctx_.http;
            const plex::ClientIdentity ident = ctx_.identity;
            const int64_t pin_id = pin_.id;
            ctx_.exec.async<util::Result<plex::PinStatus>>(
                [http, ident, pin_id] { return plex::PlexTv(*http, ident).check_pin(pin_id); },
                [this](util::Result<plex::PinStatus> r) {
                    polling_ = false;
                    if (!r) return;  // transient: the next poll tries again
                    if (r->state == plex::PinState::Claimed) {
                        plex_token_=r->token;have_pin_=false;plex_error_.clear();
                        if(!modal()&&!ctx_.emby_busy&&focus_==0&&fields_[1].empty()&&fields_[2].empty())focus_=90;
                        // Do not leave setup while the user is entering Emby credentials.
                    } else if (r->state == plex::PinState::Expired) {
                        create_pin();
                    }
                },
                life_);
        }
    }
    if (!have_pin_ && !creating_ && !plex_error_.empty()) {
        retry_ms_ -= dt_ms;
        if (retry_ms_ <= 0) create_pin();
    }
}

void LoginScreen::proceed(){
    if(ctx_.emby_busy||modal())return;
    if(!plex_token_.empty()){
        const bool both=ctx_.emby_auth.valid();
        auto profiles=ctx_.emby_profiles;
        if(added_during_setup_){if(auto entry=profiles.find(ctx_.emby_auth.scope().key()))entry->standalone=false;}
        profiles.standalone_selected.clear();
        if(!profiles.save(ctx_.storage)){error_="Could not save profile setup.";return;}
        if(!app::begin_profile_setup(ctx_.storage,both?3:1)){error_="Could not save profile setup.";return;}
        ctx_.settings.profile_setup_mode=both?3:1;
        ctx_.emby_profiles=std::move(profiles);
        ctx_.storage.remove("glasshouse-home.json");
        ctx_.storage.remove("preferred-versions.json");
        app::clear_legacy_default_library_preferences(ctx_.storage);
        ctx_.auth.forget_server();ctx_.auth.server_id.clear();ctx_.auth.account_scope.clear();
        ctx_.auth.token=std::move(plex_token_);ctx_.auth.account_token=ctx_.auth.token;
        ctx_.auth.profile_uuid.clear();ctx_.auth.profile_name.clear();ctx_.auth.profile_admin.reset();ctx_.save_auth();
        ctx_.refresh_emby_selection();
        ctx_.nav.replace(std::make_unique<ProfileMatchScreen>(ctx_,true,both));
    }else if(ctx_.emby_auth.valid()){
        if(!app::begin_profile_setup(ctx_.storage,2)){error_="Could not save profile setup.";return;}
        ctx_.settings.profile_setup_mode=2;ctx_.activate_profile_settings();ctx_.nav.replace(std::make_unique<ProfileMatchScreen>(ctx_,true,true));
    }
}
void LoginScreen::focus_hit(int id){
    if(modal()||ctx_.emby_busy){EmbyAccountScreen::focus_hit(id);return;}
    if(id==90||id==91){focus_=id;return;}
    EmbyAccountScreen::focus_hit(id);
}
void LoginScreen::on_key(Key k){
    if(modal()||ctx_.emby_busy){EmbyAccountScreen::on_key(k);return;}
    if(k==Key::Green){proceed();return;}
    if(k==Key::Back){ctx_.quit=true;return;}
    if(focus_==90){
        if(k==Key::Ok)proceed();
        else if(k==Key::Up||k==Key::Right)focus_=last_option();
        else if(k==Key::Left&&!plex_token_.empty())focus_=91;
        return;
    }
    if(focus_==91){
        if(k==Key::Ok){plex_token_.clear();create_pin();focus_=0;}
        else if(k==Key::Right)focus_=0;
        else if(k==Key::Down)focus_=90;
        return;
    }
    if(k==Key::Down&&focus_==last_option()){focus_=90;return;}
    if(k==Key::Left&&!plex_token_.empty()){focus_=91;return;}
    EmbyAccountScreen::on_key(k);
}
void LoginScreen::draw(IRenderer& r){
    draw_background(r);draw_header(r,"Webzy");
    r.draw_text("Connect your media servers",960,132,43,theme::kText,Align::Center);
    const Rect left{100,190,840,710},right{980,190,840,710};
    r.fill_round_rect(left,24,theme::kPanel);
    r.draw_text("Plex",left.x+38,left.y+26,42,theme::kAccent);
    r.draw_text(plex_token_.empty()?"Sign in to Plex":"Signed in",left.x+38,left.y+84,27,theme::kTextDim);
    const int cx=left.x+left.w/2;
    if(!plex_token_.empty()){
        r.draw_text("Plex account linked",cx,430,48,theme::kGreen,Align::Center);
        r.draw_text("Continue when you are ready",cx,500,30,theme::kTextDim,Align::Center);
        Rect skip{left.x+180,638,left.w-360,65};draw_button(r,skip,"Remove Plex login",focus_==91);add_hit(skip,91);
    }else if(have_pin_){
        r.draw_text("Scan the code or visit",cx,337,29,theme::kTextDim,Align::Center);
        r.draw_text("plex.tv/link",cx,378,42,theme::kText,Align::Center);
        const auto qr=ui::plex_link_qr(pin_.code);const int n=int(qr.size()),module=6;
        const int qx=cx-n*module/2,qy=453;
        r.fill_rect({qx,qy,n*module,n*module},{255,255,255,255});
        for(int y=0;y<n;++y)for(int x=0;x<n;++x)if(qr[y][x]=='1')r.fill_rect({qx+x*module,qy+y*module,module,module},{0,0,0,255});
        r.draw_text(pin_.code,cx,692,63,theme::kAccent,Align::Center);
        r.draw_text("Waiting for sign-in",cx,786,27,theme::kTextDim,Align::Center);
    }else{
        r.draw_text(plex_error_.empty()?"Getting a code...":"Plex is unavailable",cx,468,38,theme::kText,Align::Center);
        if(!plex_error_.empty())r.draw_text("Retrying automatically",cx,530,27,theme::kTextDim,Align::Center);
    }
    draw_account(r,right);
    const bool ready=(!plex_token_.empty()||ctx_.emby_auth.valid())&&!ctx_.emby_busy;
    const Rect go{700,931,520,72};
    if(ready){draw_button(r,go,"Continue",focus_==90);add_hit(go,90);}
    else{r.fill_round_rect(go,14,theme::kPanel);r.draw_text("Continue",960,949,32,theme::kTextDim,Align::Center);}
    r.draw_text("Connect either server, or both.",100,953,26,theme::kTextDim);
    draw_overlays(r);
}

} // namespace screens
