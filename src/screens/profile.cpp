#include <algorithm>

#include "screens/screens.h"
#include "ui/widgets.h"
#include "util/log.h"

namespace screens {
using namespace ui;

namespace {
constexpr int kTileW = 240, kTileH = 240, kGapX = 50, kRowH = 360, kTop = 280, kCols = 5;
constexpr int kKeyW = 120, kKeyGap = 14;
std::string pad_label(int i) {
    static const char* l[] = {"1", "2", "3", "4", "5", "6", "7", "8", "9", "Clear", "0", "Del"};
    return l[i];
}
}  // namespace

void ProfileScreen::on_enter() {
    net::IHttpClient* http = &ctx_.http;
    const plex::ClientIdentity id = ctx_.identity;
    const std::string tok = ctx_.auth.account_token;
    ctx_.exec.async<util::Result<std::vector<plex::HomeUser>>>(
        [http, id, tok] { return plex::PlexTv(*http, id).home_users(tok); },
        [this](util::Result<std::vector<plex::HomeUser>> r) {
            loaded_ = true;
            if (r) users_ = *r; else { WLOG_W("home users: %s", r.error.c_str()); error_ = r.error; }
            WLOG_I("home users: %d", static_cast<int>(users_.size()));
            const auto original_count=users_.size();
            std::erase_if(users_,[this](const auto& u){return std::find(ctx_.settings.hidden_profiles.begin(),ctx_.settings.hidden_profiles.end(),u.uuid)!=ctx_.settings.hidden_profiles.end();});
            if (automatic_ && original_count <= 1 && users_.size()==original_count) {
                if(users_.size()==1&&!users_.front().uuid.empty()){ctx_.auth.profile_uuid=users_.front().uuid;ctx_.auth.profile_name=users_.front().name;ctx_.save_auth();}
                proceed(); return;
            }  // nothing to choose
            grid_.set_count(static_cast<int>(users_.size()));
            for (size_t i = 0; i < users_.size(); ++i)  // start on the active profile
                if (!ctx_.auth.profile_uuid.empty() && users_[i].uuid == ctx_.auth.profile_uuid) grid_.set_index(static_cast<int>(i));
        },
        life_);
}

void ProfileScreen::proceed() { ctx_.nav.reset(std::make_unique<BootScreen>(ctx_)); }

void ProfileScreen::select(int i) {
    if (i < 0 || i >= static_cast<int>(users_.size()) || busy_) return;
    target_ = i;
    error_.clear();
    if (users_[i].protected_) { pin_mode_ = true; pin_.clear(); pad_.set_index(0); }
    else submit_switch({});
}

void ProfileScreen::submit_switch(const std::string& pin) {
    busy_ = true;
    net::IHttpClient* http = &ctx_.http;
    const plex::ClientIdentity id = ctx_.identity;
    const std::string account = ctx_.auth.account_token, uuid = users_[target_].uuid;
    ctx_.exec.async<util::Result<std::string>>(
        [http, id, account, uuid, pin] { return plex::PlexTv(*http, id).switch_user(account, uuid, pin); },
        [this, pin](util::Result<std::string> r) {
            busy_ = false;
            if (r) {
                ctx_.images.prefetch_disk({});
                ctx_.storage.remove("glasshouse-home.json");
                ctx_.auth.token = *r;
                ctx_.auth.profile_uuid = users_[target_].uuid;
                ctx_.auth.profile_name = users_[target_].name;
                ctx_.auth.server_id.clear();  // another profile may see different servers
                ctx_.auth.forget_server();
                ctx_.save_auth();
                WLOG_I("switched to profile '%s'", users_[target_].name.c_str());
                proceed();
            } else if (!pin.empty() && r.unauthorized()) {
                pin_.clear();
                error_ = "Incorrect PIN";
            } else {
                WLOG_W("profile switch failed: %s", r.error.c_str());
                pin_mode_ = false;
                error_ = r.error;
            }
        },
        life_);
}

void ProfileScreen::on_key(Key k) {
    if (busy_) return;
    if(loaded_&&users_.empty()&&!ctx_.settings.hidden_profiles.empty()&&k==Key::Ok){ctx_.settings.hidden_profiles.clear();ctx_.save_settings();loaded_=false;on_enter();return;}
    if (pin_mode_) {
        switch (k) {
            case Key::Left: pad_.move(Dir::Left); break;
            case Key::Right: pad_.move(Dir::Right); break;
            case Key::Up: pad_.move(Dir::Up); break;
            case Key::Down: pad_.move(Dir::Down); break;
            case Key::Back: pin_mode_ = false; pin_.clear(); error_.clear(); break;
            case Key::Ok: {
                const int i = pad_.index();
                if (i == 9) pin_.clear();
                else if (i == 11) { if (!pin_.empty()) pin_.pop_back(); }
                else if (pin_.size() < 4) pin_ += pad_label(i);
                error_.clear();
                if (pin_.size() == 4) submit_switch(pin_);
                break;
            }
            default: break;
        }
        return;
    }
    switch (k) {
        case Key::Left: grid_.move(Dir::Left); break;
        case Key::Right: grid_.move(Dir::Right); break;
        case Key::Up: grid_.move(Dir::Up); break;
        case Key::Down: grid_.move(Dir::Down); break;
        case Key::Ok: select(grid_.index()); break;
        case Key::Back: if (automatic_) ctx_.quit = true; else ctx_.nav.pop(); break;
        default: break;
    }
}

void ProfileScreen::focus_hit(int id) {
    if (busy_) return;
    if (pin_mode_) { if (id >= 1000) pad_.set_index(id - 1000); }
    else if (id < 1000) grid_.set_index(id);
}

void ProfileScreen::draw(IRenderer& r) {
    draw_background(r);
    draw_header(r, "Webzy");
    if (pin_mode_ && target_ >= 0) {
        r.draw_text("Enter PIN for " + users_[target_].name, kScreenW / 2, 150, 48, theme::kText, Align::Center, 1500);
        std::string dots;
        for (size_t i = 0; i < 4; ++i) dots += i < pin_.size() ? "*  " : "-  ";
        r.draw_text(dots, kScreenW / 2, 230, 64, theme::kAccent, Align::Center);
        if (!error_.empty()) r.draw_text(error_, kScreenW / 2, 320, 34, theme::kAccent, Align::Center);
        const int x0 = kScreenW / 2 - (3 * kKeyW + 2 * kKeyGap) / 2;
        for (int i = 0; i < 12; ++i) {
            const Rect rc{x0 + (i % 3) * (kKeyW + kKeyGap), 380 + (i / 3) * (kKeyW - 20 + kKeyGap), kKeyW, kKeyW - 20};
            draw_button(r, rc, pad_label(i), i == pad_.index());
            add_hit(rc, 1000 + i);
        }
        return;
    }
    r.draw_text("Who's watching?", kScreenW / 2, 150, 56, theme::kText, Align::Center);
    if (!loaded_) { r.draw_text("Loading...", kScreenW / 2, 480, 36, theme::kTextDim, Align::Center); return; }
    if (users_.empty()) {
        r.draw_text(error_.empty() ? (ctx_.settings.hidden_profiles.empty()?"No profiles found":"No visible profiles — OK to restore") : error_, kScreenW / 2, 480, 34, theme::kTextDim, Align::Center, 1500);
        return;
    }
    const int n = static_cast<int>(users_.size());
    for (int i = 0; i < n; ++i) {
        const int row = i / kCols, col = i % kCols;
        const int in_row = std::min(kCols, n - row * kCols);
        const int x0 = (kScreenW - (in_row * kTileW + (in_row - 1) * kGapX)) / 2;
        const Rect rc{x0 + col * (kTileW + kGapX), kTop + row * kRowH, kTileW, kTileH};
        const bool foc = i == grid_.index();
        const auto& u = users_[i];
        const int tex = u.thumb.empty() ? 0 : ctx_.images.get(u.thumb);
        draw_card(r, rc, tex, u.name, u.protected_ ? "PIN" : (u.admin ? "Admin" : (u.restricted ? "Kids" : "")), foc);
        add_hit({rc.x, rc.y, rc.w, rc.h + 70}, i);
    }
    if (!error_.empty()) r.draw_text(error_, kScreenW / 2, 960, 30, theme::kAccent, Align::Center, 1600);
}

}  // namespace screens
