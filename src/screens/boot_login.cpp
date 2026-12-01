#include <algorithm>

#include "screens/screens.h"
#include "ui/plex_link_qr.h"
#include "ui/widgets.h"
#include "util/log.h"

namespace screens {
using namespace ui;

// ---------------------------------------------------------------- Boot
void BootScreen::on_enter() {
    if (ctx_.auth.token.empty()) { ctx_.nav.replace(std::make_unique<LoginScreen>(ctx_)); return; }
    connect();
}

void BootScreen::connect() {
    busy_ = true;
    error_.clear();
    auto* http=&ctx_.http;auto id=ctx_.identity;auto auth=ctx_.auth;auto discover=ctx_.lan_discovery;bool local_only=ctx_.settings.plex_local_only;
    ctx_.disconnect_plex();ctx_.cloud_status=AppContext::CloudStatus::Unknown;
    struct Attempt {util::Result<plex::ConnectedPms> result;std::optional<plex::ServerInfo> learned;};
    ctx_.exec.async<Attempt>(
        [http,id,auth,discover,local_only]{Attempt a;a.result=plex::connect_pms(*http,id,auth.token,auth.server_id,auth.known_server,auth.manual_endpoint,local_only,discover,&a.learned);return a;},
        [this](Attempt attempt){auto& result=attempt.result;
            busy_=false;
            if(result){
                auto& s=result->server;auto& route=result->route;
                if(ctx_.auth.server_id!=s.client_identifier){ctx_.storage.remove("glasshouse-home.json");ctx_.auth.forget_server();}
                ctx_.auth.server_id=s.client_identifier;ctx_.auth.known_server=s;
                if(ctx_.auth.account_scope.empty())ctx_.auth.account_scope=app::random_client_id();
                if(!ctx_.bind_plex(std::make_shared<plex::PlexServer>(ctx_.http,ctx_.identity,route.uri,s.access_token,s.name,ctx_.auth.scope()))){
                    error_="Invalid Plex server or user identity";return;
                }
                ctx_.plex_route=route.relay?"Relay":route.local?"Local":"Remote direct";
                ctx_.save_auth();ctx_.nav.replace(std::make_unique<HomeScreen>(ctx_));
            }else if(result.unauthorized()){
                ctx_.sign_out_plex();ctx_.nav.replace(std::make_unique<LoginScreen>(ctx_));
            }else{
                if(attempt.learned){if(ctx_.auth.server_id!=attempt.learned->client_identifier)ctx_.auth.forget_server();ctx_.auth.server_id=attempt.learned->client_identifier;ctx_.auth.known_server=std::move(attempt.learned);ctx_.save_auth();}
                error_=result.error;
            }
        },life_);
}
void BootScreen::on_key(Key k){
    if(busy_)return;
    if(k==Key::Left||k==Key::Right)focus_=1-focus_;
    if(k==Key::Green||(k==Key::Ok&&focus_==1)){ctx_.nav.push(std::make_unique<SettingsScreen>(ctx_,true));return;}
    if(k==Key::Ok)connect();
    if(k==Key::Back)ctx_.quit=true;
}
void BootScreen::draw(IRenderer& r){
    draw_background(r);draw_header(r,"Webzy");
    if(!error_.empty()){
        r.draw_text("Could not connect",960,360,52,theme::kText,Align::Center);
        int y=445;for(auto& l:wrap_text(r,error_,32,1400,3)){r.draw_text(l,960,y,32,theme::kTextDim,Align::Center);y+=44;}
        Rect retry{480,640,460,80},settings{960,640,480,80};draw_button(r,retry,"Retry",focus_==0);draw_button(r,settings,"Connection settings",focus_==1);add_hit(retry,0);add_hit(settings,1);
    }else r.draw_text("Connecting to your Plex server...",960,480,44,theme::kText,Align::Center);
}

// ---------------------------------------------------------------- Login
void LoginScreen::on_enter() { create_pin(); }

void LoginScreen::create_pin() {
    creating_ = true;
    have_pin_ = false;
    net::IHttpClient* http = &ctx_.http;
    const plex::ClientIdentity id = ctx_.identity;
    ctx_.exec.async<util::Result<plex::Pin>>(
        [http, id] { return plex::PlexTv(*http, id).create_pin(); },
        [this](util::Result<plex::Pin> r) {
            creating_ = false;
            if (r) { pin_ = *r; have_pin_ = true; poll_ms_ = 0; error_.clear(); }
            else { error_ = r.error; retry_ms_ = 5000; }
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
                        ctx_.storage.remove("glasshouse-home.json");
                        ctx_.storage.remove("preferred-versions.json");
                        app::clear_legacy_default_library_preferences(ctx_.storage);
                        ctx_.auth.forget_server();ctx_.auth.server_id.clear();ctx_.auth.account_scope.clear();
                        ctx_.auth.token = r->token;
                        ctx_.auth.account_token = r->token;
                        ctx_.auth.profile_uuid.clear();
                        ctx_.auth.profile_name.clear();
                        ctx_.save_auth();
                        WLOG_I("PIN claimed; choosing profile");
                        ctx_.nav.replace(std::make_unique<ProfileScreen>(ctx_, true));
                    } else if (r->state == plex::PinState::Expired) {
                        create_pin();
                    }
                },
                life_);
        }
    }
    if (!have_pin_ && !creating_ && !error_.empty()) {
        retry_ms_ -= dt_ms;
        if (retry_ms_ <= 0) create_pin();
    }
}

void LoginScreen::on_key(Key k) { if (k == Key::Back) ctx_.quit = true; }

void LoginScreen::draw(IRenderer& r) {
    draw_background(r);
    draw_header(r, "Webzy");
    r.draw_text("Sign in to Plex", kScreenW / 2, 230, 60, theme::kText, Align::Center);
    r.draw_text("On your phone or computer, go to", kScreenW / 2, 340, 36, theme::kTextDim, Align::Center);
    r.draw_text("plex.tv/link", kScreenW / 2, 395, 56, theme::kAccent, Align::Center);
    r.draw_text("and enter this code:", kScreenW / 2, 480, 36, theme::kTextDim, Align::Center);
    if (have_pin_) {
        r.fill_round_rect({420,550,660,220},18,theme::kPanel);
        r.draw_text(pin_.code,750,580,160,theme::kText,Align::Center);
        const auto qr=ui::plex_link_qr(pin_.code); const int n=static_cast<int>(qr.size()),module=7;
        r.fill_rect({1190,520,n*module,n*module},{255,255,255,255});
        for(int y=0;y<n;++y)for(int x=0;x<n;++x)if(qr[y][x]=='1')r.fill_rect({1190+x*module,520+y*module,module,module},{0,0,0,255});
        r.draw_text("Scan with your phone",1190+n*module/2,520+n*module+12,24,theme::kTextDim,Align::Center);
        r.draw_text("Waiting for you to sign in...", kScreenW / 2, 830, 32, theme::kTextDim, Align::Center);
    } else if (!error_.empty()) {
        r.draw_text("Could not get a code: " + error_, kScreenW / 2, 600, 32, theme::kTextDim, Align::Center, 1500);
        r.draw_text("Retrying...", kScreenW / 2, 660, 32, theme::kAccent, Align::Center);
    } else {
        r.draw_text("Getting a code...", kScreenW / 2, 600, 36, theme::kTextDim, Align::Center);
    }
}

}  // namespace screens
