#include <algorithm>

#include "screens/screens.h"
#include "ui/plex_link_qr.h"
#include "ui/widgets.h"
#include "util/log.h"

namespace screens {
using namespace ui;

namespace {
struct BootResult {
    std::shared_ptr<plex::PlexServer> server;
    std::string server_id, error;
    bool unauthorized = false;
};
}  // namespace

// ---------------------------------------------------------------- Boot
void BootScreen::on_enter() {
    if (ctx_.auth.token.empty()) { ctx_.nav.replace(std::make_unique<LoginScreen>(ctx_)); return; }
    connect();
}

void BootScreen::connect() {
    busy_ = true;
    error_.clear();
    net::IHttpClient* http = &ctx_.http;
    const plex::ClientIdentity id = ctx_.identity;
    const std::string token = ctx_.auth.token, preferred = ctx_.auth.server_id;
    ctx_.exec.async<BootResult>(
        [http, id, token, preferred] {
            BootResult r;
            plex::PlexTv tv(*http, id);
            auto servers = tv.servers(token);
            if (!servers) { r.error = servers.error; r.unauthorized = servers.unauthorized(); return r; }
            if (servers->empty()) { r.error = "No Plex servers found on this account"; return r; }
            std::vector<plex::ServerInfo> list = *servers;
            std::stable_partition(list.begin(), list.end(), [&](const plex::ServerInfo& s) { return s.client_identifier == preferred; });
            std::string last = "no server reachable";
            for (const auto& si : list) {
                auto uri = plex::pick_connection(*http, id, si);
                if (uri) {
                    r.server = std::make_shared<plex::PlexServer>(*http, id, *uri, si.access_token.empty() ? token : si.access_token, si.name);
                    r.server_id = si.client_identifier;
                    return r;
                }
                last = si.name + ": " + uri.error;
            }
            r.error = last;
            return r;
        },
        [this](BootResult r) {
            busy_ = false;
            if (r.server) {
                ctx_.server = r.server;
                if(ctx_.auth.server_id!=r.server_id)ctx_.storage.remove("glasshouse-home.json");
                ctx_.auth.server_id = r.server_id;
                ctx_.save_auth();
                ctx_.nav.replace(std::make_unique<HomeScreen>(ctx_));
            } else if (r.unauthorized) {
                WLOG_W("saved token rejected; signing out");
                ctx_.sign_out();
                ctx_.nav.replace(std::make_unique<LoginScreen>(ctx_));
            } else {
                WLOG_W("connect failed: %s", r.error.c_str());
                error_ = r.error;
            }
        },
        life_);
}

void BootScreen::on_key(Key k) {
    if (busy_) return;
    if (k == Key::Ok) connect();
    if (k == Key::Back) {  // sign out
        ctx_.sign_out();
        ctx_.nav.replace(std::make_unique<LoginScreen>(ctx_));
    }
}

void BootScreen::draw(IRenderer& r) {
    draw_background(r);
    add_hit({0, 0, kScreenW, kScreenH}, 0);  // a click retries when an error is shown
    draw_header(r, "Webzy");
    if (!error_.empty()) {
        r.draw_text("Could not connect", kScreenW / 2, 400, 52, theme::kText, Align::Center);
        int y = 480;
        for (const auto& l : wrap_text(r, error_, 32, 1400, 3)) { r.draw_text(l, kScreenW / 2, y, 32, theme::kTextDim, Align::Center); y += 44; }
        r.draw_text("OK: retry     Back: sign out", kScreenW / 2, 700, 32, theme::kAccent, Align::Center);
    } else {
        r.draw_text("Connecting to your Plex server...", kScreenW / 2, 480, 44, theme::kText, Align::Center);
    }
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
