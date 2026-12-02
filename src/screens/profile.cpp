#include <algorithm>
#include <set>

#include "screens/screens.h"
#include "ui/widgets.h"
#include "util/log.h"
#include "util/strutil.h"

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
    loaded_=false;users_.clear();standalone_.clear();error_.clear();
    for(const auto& e:ctx_.emby_profiles.entries)if(e.standalone)standalone_.push_back(e.key());
    if(ctx_.auth.token.empty()){
        loaded_=true;grid_.set_count(static_cast<int>(standalone_.size()));
        if(standalone_.empty()){ctx_.nav.reset(std::make_unique<LoginScreen>(ctx_));return;}
        for(size_t i=0;i<standalone_.size();++i)if(standalone_[i]==ctx_.emby_profiles.standalone_selected)grid_.set_index(static_cast<int>(i));
        reveal_focus();return;
    }
    net::IHttpClient* http = &ctx_.http;
    const plex::ClientIdentity id = ctx_.identity;
    const std::string tok = ctx_.auth.account_token;
    ctx_.exec.async<util::Result<std::vector<plex::HomeUser>>>(
        [http, id, tok] { return plex::PlexTv(*http, id).home_users(tok); },
        [this](util::Result<std::vector<plex::HomeUser>> r) {
            loaded_ = true;
            if (r) users_ = *r; else { WLOG_W("home users: %s", r.error.c_str()); error_ = r.error; }
            const auto original_count=users_.size();
            std::erase_if(users_,[this](const auto& u){return (!ctx_.settings.admin_profile.empty()||!u.admin)&&ctx_.plex_profile_hidden(u.uuid);});
            if (r && automatic_ && !force_choice_&&!ctx_.standalone_emby() && standalone_.empty() && original_count <= 1 && users_.size()==original_count && (users_.empty()?!ctx_.plex_profile_hidden(""):!users_.front().protected_)) {
                if(users_.size()==1&&!users_.front().uuid.empty()){ctx_.auth.profile_uuid=users_.front().uuid;ctx_.auth.profile_name=users_.front().name;ctx_.auth.profile_admin=users_.front().admin;ctx_.save_auth();}
                proceed(); return;
            }
            // A successful empty Plex Home response represents the signing-in account.
            if(r&&original_count==0&&ctx_.auth.profile_uuid.empty()&&!ctx_.plex_profile_hidden(""))users_.push_back({"","Plex","",true});
            grid_.set_count(static_cast<int>(users_.size()+standalone_.size()));
            for (size_t i = 0; i < users_.size(); ++i)
                if (users_[i].uuid == ctx_.auth.profile_uuid) grid_.set_index(static_cast<int>(i));
            for(size_t i=0;i<standalone_.size();++i)if(standalone_[i]==ctx_.emby_profiles.standalone_selected)grid_.set_index(static_cast<int>(users_.size()+i));
            reveal_focus();
        },
        life_);
}

bool ProfileScreen::select_plex_mode() {
    if(!ctx_.standalone_emby())return true;
    auto next=ctx_.emby_profiles;next.standalone_selected.clear();
    if(!next.save(ctx_.storage)){error_="Could not save the selected profile.";return false;}
    ctx_.emby_profiles=std::move(next);return true;
}
bool ProfileScreen::finish_choice(){
    if(ctx_.settings.profile_setup_mode==4){
        if(!app::begin_profile_setup(ctx_.storage,0)){error_="Could not save the selected profile.";return false;}
        ctx_.settings.profile_setup_mode=0;
    }
    return true;
}
void ProfileScreen::proceed() {
    if(!select_plex_mode()||!finish_choice())return;
    ctx_.activate_profile_settings();ctx_.refresh_emby_selection();ctx_.nav.reset(std::make_unique<BootScreen>(ctx_));
}

void ProfileScreen::select(int i) {
    if (i < 0 || i >= static_cast<int>(users_.size()+standalone_.size()) || busy_) return;
    if(i>=static_cast<int>(users_.size())){
        auto key=standalone_[i-users_.size()];auto e=ctx_.emby_profiles.find(key);if(!e||!e->standalone)return;
        auto next=ctx_.emby_profiles;next.standalone_selected=key;
        if(!next.save(ctx_.storage)){error_="Could not save the selected profile.";return;}
        ctx_.emby_profiles=std::move(next);
        ctx_.watch.reset();ctx_.images.prefetch_disk({});ctx_.storage.remove("glasshouse-home.json");ctx_.disconnect_plex();
        if(!finish_choice())return;
        ctx_.activate_profile_settings();ctx_.refresh_emby_selection();
        ctx_.nav.reset(std::make_unique<BootScreen>(ctx_));return;
    }
    target_ = i;
    error_.clear();
    if(users_[i].uuid.empty()) {if(ctx_.auth.profile_uuid.empty()){ctx_.auth.profile_admin=users_[i].admin;ctx_.save_auth();proceed();}return;}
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
                if(!select_plex_mode()){pin_mode_=false;return;}
                ctx_.images.prefetch_disk({});
                ctx_.storage.remove("glasshouse-home.json");
                ctx_.auth.token = *r;
                ctx_.auth.profile_uuid = users_[target_].uuid;
                ctx_.auth.profile_name = users_[target_].name;
                ctx_.auth.profile_admin = users_[target_].admin;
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
    if(loaded_&&users_.empty()&&standalone_.empty()&&k==Key::Ok){
        on_enter();return;
    }
    if(loaded_&&!error_.empty()&&!pin_mode_&&k==Key::Green){on_enter();return;}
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
        case Key::Left: grid_.move(Dir::Left); reveal_focus();break;
        case Key::Right: grid_.move(Dir::Right); reveal_focus();break;
        case Key::Up: grid_.move(Dir::Up); reveal_focus();break;
        case Key::Down: grid_.move(Dir::Down); reveal_focus();break;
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
    if (users_.empty()&&standalone_.empty()) {
        r.draw_text(error_.empty() ? (ctx_.settings.hidden_profiles.empty()?"No profiles found":"No visible profiles") : error_, kScreenW / 2, 480, 34, theme::kTextDim, Align::Center, 1500);
        Rect retry{720,560,480,80};draw_button(r,retry,"Retry",true);add_hit(retry,0);
        return;
    }
    const int n = static_cast<int>(users_.size()+standalone_.size());
    const int first_row=std::clamp(first_row_,0,std::max(0,(n-1)/kCols-1));
    for (int i = first_row*kCols; i < n && i<(first_row+2)*kCols; ++i) {
        const int row = i / kCols, col = i % kCols;
        const int in_row = std::min(kCols, n - row * kCols);
        const int x0 = (kScreenW - (in_row * kTileW + (in_row - 1) * kGapX)) / 2;
        const Rect rc{x0 + col * (kTileW + kGapX), kTop + (row-first_row) * kRowH, kTileW, kTileH};
        const bool foc = i == grid_.index();
        if(i<static_cast<int>(users_.size())){
            const auto& u = users_[i];
            const int tex = u.thumb.empty() ? 0 : ctx_.images.get(u.thumb);
            const bool admin=ctx_.settings.admin_profile.empty()?u.admin:ctx_.plex_settings_profile(u.uuid)==ctx_.settings.admin_profile;
            std::string label=u.protected_?"PIN":(admin?"Admin":(u.restricted?"Kids":""));
            draw_card(r, rc, tex, u.name, label, foc);
        }else if(auto e=ctx_.emby_profiles.find(standalone_[i-users_.size()])){
            draw_card(r,rc,0,e->session.user_name,"",foc);
        }
        add_hit({rc.x, rc.y, rc.w, rc.h + 70}, i);
    }
    if (!error_.empty()) r.draw_text(error_, kScreenW / 2, 960, 30, theme::kAccent, Align::Center, 1600);
}

// ---------------------------------------------------------------- Profile matching
namespace {
constexpr int kMatchVisible=5;
void profile_avatar(IRenderer& r,Rect rc,int texture,const std::string& name){
    r.fill_round_rect(rc,rc.w/2,theme::kPanelLight);
    if(texture){r.draw_texture_rounded(texture,rc,rc.w/2);return;}
    size_t n=1;
    if(!name.empty())while(n<name.size()&&(static_cast<unsigned char>(name[n])&0xc0)==0x80)++n;
    r.draw_text(name.empty()?"?":name.substr(0,n),rc.x+rc.w/2,rc.y+(rc.h-34)/2,34,theme::kText,Align::Center);
}
void scroll_indicator(IRenderer& r,Rect track,int first,int total){
    if(total<=kMatchVisible)return;
    r.fill_round_rect(track,3,theme::kPanelLight);
    const int h=std::max(28,track.h*kMatchVisible/total);
    r.fill_round_rect({track.x,track.y+(track.h-h)*first/(total-kMatchVisible),track.w,h},3,theme::kTextDim);
}
}
void ProfileMatchScreen::suggest_matches(bool reconsider_unlinked){
    // Suggestions are drafts only. Never overwrite an existing nonempty link.
    // Only links belonging to the current Plex profiles can reserve an Emby user.
    suggestions_.clear();
    if(!mixed())return;
    std::map<std::string,int> plex_names,emby_names;
    std::set<std::string> assigned;
    for(const auto& u:users_){
        if(!u.uuid.empty())++plex_names[util::lowercase_trimmed(u.name)];
        auto key=emby::plex_profile_key(ctx_.auth,u.uuid);
        if(auto it=links_.find(key);it!=links_.end()&&!it->second.empty())assigned.insert(it->second);
    }
    for(const auto& key:entries_)if(auto e=ctx_.emby_profiles.find(key))++emby_names[util::lowercase_trimmed(e->session.user_name)];
    for(const auto& u:users_){
        auto key=emby::plex_profile_key(ctx_.auth,u.uuid);
        auto name=util::lowercase_trimmed(u.name);
        auto existing=links_.find(key);
        if(u.uuid.empty()||key.empty()||name.empty()||plex_names[name]!=1||emby_names[name]!=1)continue;
        if(existing!=links_.end()&&(!reconsider_unlinked||!existing->second.empty()))continue;
        for(const auto& candidate:entries_)if(auto e=ctx_.emby_profiles.find(candidate);e&&util::lowercase_trimmed(e->session.user_name)==name){
            if(!assigned.contains(candidate)){
                suggestions_[key]=candidate;
                if(existing!=links_.end())links_.erase(existing);
            }
            break;
        }
    }
}
void ProfileMatchScreen::reveal_focus(){
    const int p=static_cast<int>(users_.size()),e=static_cast<int>(entries_.size());
    if(focus_<p)first_plex_=std::clamp(first_plex_,std::max(0,focus_-kMatchVisible+1),focus_);
    else if(focus_<p+e){const int i=focus_-p;first_emby_=std::clamp(first_emby_,std::max(0,i-kMatchVisible+1),i);}
    first_plex_=std::clamp(first_plex_,0,std::max(0,p-kMatchVisible));
    first_emby_=std::clamp(first_emby_,0,std::max(0,e-kMatchVisible));
}
std::string ProfileMatchScreen::row_profile(int row) const {
    if(row<0)return {};
    if(row<int(users_.size()))return ctx_.plex_settings_profile(users_[row].uuid);
    row-=int(users_.size());return row<int(entries_.size())?entries_[row]:std::string{};
}
int ProfileMatchScreen::linked_plex_row(const std::string& emby_key) const {
    if(!mixed()||emby_key.empty())return -1;
    for(int i=0;i<int(users_.size());++i){
        auto key=emby::plex_profile_key(ctx_.auth,users_[i].uuid);
        if(key.empty())continue;
        if(auto it=links_.find(key);it!=links_.end()){
            if(it->second==emby_key)return i;
        }else if(auto it=suggestions_.find(key);it!=suggestions_.end()&&it->second==emby_key)return i;
    }
    return -1;
}
int ProfileMatchScreen::max_column() const {
    if(focus_<int(users_.size()))return mixed()?2:1;
    if(focus_<int(users_.size()+entries_.size()))return linked_plex_row(row_profile(focus_))>=0?0:1;
    return 0;
}
void ProfileMatchScreen::ensure_admin(){
    const int n=int(users_.size()+entries_.size());
    bool found=false;for(int i=0;i<n;++i)if(row_profile(i)==administrator_&&!administrator_.empty())found=true;
    if(!found)administrator_=n?row_profile(0):std::string{};
    // Linking the standalone administrator transfers the role to its Plex profile.
    if(int linked=linked_plex_row(administrator_);linked>=0)administrator_=row_profile(linked);
    if(hidden_.contains(administrator_))hidden_[administrator_]=false;
    if(standalone_.contains(administrator_))standalone_[administrator_]=true;
}
void ProfileMatchScreen::toggle_visibility(){
    const auto key=row_profile(focus_);if(key.empty())return;
    if(linked_plex_row(key)>=0)return;
    if(key==administrator_){error_="Choose another administrator before hiding this profile.";return;}
    if(focus_<int(users_.size()))hidden_[key]=!hidden_[key];
    else standalone_[key]=!standalone_[key];
    error_.clear();
}
void ProfileMatchScreen::choose_admin(){
    auto key=row_profile(focus_);if(key.empty()||linked_plex_row(key)>=0)return;
    administrator_=std::move(key);ensure_admin();error_.clear();
}
void ProfileMatchScreen::sync_entries(){
    entries_.clear();
    if(show_emby_)for(const auto& e:ctx_.emby_profiles.entries){
        entries_.push_back(e.key());if(!standalone_.contains(e.key()))standalone_[e.key()]=e.standalone;
    }
    std::erase_if(standalone_,[&](const auto& v){return !ctx_.emby_profiles.find(v.first);});
    for(auto& [profile,key]:links_)if(!ctx_.emby_profiles.find(key))key.clear();
    // Existing legacy visibility is a draft, migrated to scoped identities on Save.
    for(const auto& u:users_){auto key=ctx_.plex_settings_profile(u.uuid);if(!hidden_.contains(key))hidden_[key]=ctx_.plex_profile_hidden(u.uuid);}
    ensure_admin();focus_=std::clamp(focus_,0,last_action());column_=std::min(column_,max_column());
    suggest_matches();ensure_admin();column_=std::min(column_,max_column());reveal_focus();
}
void ProfileMatchScreen::on_enter(){
    links_=ctx_.emby_profiles.links;error_.clear();administrator_=ctx_.settings.admin_profile;
    if(!initial_&&!ctx_.settings_admin()){loaded_=true;error_="Only an administrator can manage profiles.";return;}
    if(ctx_.auth.token.empty()){loaded_=allowed_=true;sync_entries();return;}
    auto* http=&ctx_.http;auto id=ctx_.identity;auto token=ctx_.auth.account_token;
    ctx_.exec.async<util::Result<std::vector<plex::HomeUser>>>([http,id,token]{return plex::PlexTv(*http,id).home_users(token);},[this](auto result){
        loaded_=true;
        if(!result){error_="Could not load Plex profiles.";focus_=0;return;}
        users_=std::move(*result);
        if(users_.empty()&&ctx_.auth.profile_uuid.empty()&&ctx_.auth.token==ctx_.auth.account_token)users_.push_back({"","Plex","",true});
        allowed_=initial_||ctx_.settings_admin();
        if(!allowed_){users_.clear();error_="Only an administrator can manage profiles.";return;}
        std::erase_if(users_,[](const auto& u){return u.uuid.empty()&&!u.admin;});sync_entries();
    },life_);
}
void ProfileMatchScreen::on_resume(){if(allowed_)sync_entries();}
void ProfileMatchScreen::finish(){
    if(!allowed_||(!initial_&&!ctx_.settings_admin()))return;
    sync_entries();if(administrator_.empty()){error_="Add a profile before continuing.";return;}
    auto next=ctx_.emby_profiles;
    auto hidden=ctx_.settings.hidden_profiles;
    for(const auto& u:users_){
        auto profile=ctx_.plex_settings_profile(u.uuid);
        std::erase(hidden,profile);if(!u.uuid.empty())std::erase(hidden,u.uuid);
        if(hidden_[profile]&&profile!=administrator_)hidden.push_back(profile);
        if(!mixed())continue;
        auto key=emby::plex_profile_key(ctx_.auth,u.uuid);if(key.empty())continue;
        if(auto it=links_.find(key);it!=links_.end())next.links[key]=next.find(it->second)?it->second:std::string{};
        else if(auto it=suggestions_.find(key);it!=suggestions_.end()&&next.find(it->second))next.links[key]=it->second;
    }
    if(show_emby_)for(auto& e:next.entries)if(auto it=standalone_.find(e.key());it!=standalone_.end())e.standalone=it->second&&linked_plex_row(e.key())<0;
    // Retain standalone selection until the picker commits the new user; do not
    // accidentally expose the previous Plex identity when hiding an active user.
    const bool active_hidden=ctx_.standalone_emby() ? (!next.find(next.standalone_selected)||!next.find(next.standalone_selected)->standalone) :
        hidden_.contains(ctx_.selected_settings_profile())&&hidden_.at(ctx_.selected_settings_profile());
    if(show_emby_&&!next.save(ctx_.storage)){error_="Could not save profiles.";return;}
    const bool choose=initial_||active_hidden||ctx_.auth.token.empty();
    if(!app::save_profile_policy(ctx_.storage,administrator_,hidden,choose)){
        if(show_emby_)ctx_.emby_profiles.save(ctx_.storage);
        error_="Could not save profile settings.";return;
    }
    ctx_.emby_profiles=std::move(next);ctx_.settings.admin_profile=administrator_;ctx_.settings.hidden_profiles=std::move(hidden);ctx_.settings.profile_setup_mode=choose?4:0;
    if(choose){
        if(active_hidden){ctx_.disconnect_plex();ctx_.refresh_emby_selection();}
        ctx_.nav.reset(std::make_unique<ProfileScreen>(ctx_,true,mixed()||ctx_.auth.token.empty()));
    }else{ctx_.refresh_emby_selection();ctx_.nav.pop();}
}
void ProfileMatchScreen::change(int dir){
    const int p=int(users_.size()),e=int(entries_.size());
    if(focus_>=p+e)return;
    if(dir>0&&column_<max_column()){++column_;return;}
    if(dir<0&&column_>0){--column_;return;}
    if(dir>0&&focus_<p&&e>0){focus_=p+std::clamp(first_emby_+focus_-first_plex_,0,e-1);column_=0;}
    else if(dir<0&&focus_>=p&&p>0){focus_=std::clamp(first_plex_+focus_-p-first_emby_,0,p-1);column_=max_column();}
}
void ProfileMatchScreen::on_key(Key k){
    if(ctx_.emby_busy)return;
    if(account_choices_.is_open()){
        int col=0,value=0;
        if(account_choices_.on_key(k,&col,&value)&&focus_>=0&&focus_<int(users_.size())&&value>=0&&value<int(choice_keys_.size())){
            auto key=emby::plex_profile_key(ctx_.auth,users_[focus_].uuid);
            const auto& choice=choice_keys_[value];if(!key.empty()&&(choice.empty()||ctx_.emby_profiles.find(choice))){links_[key]=choice;suggest_matches();ensure_admin();}
        }
        return;
    }
    if(k==Key::Back){if(initial_)ctx_.quit=true;else ctx_.nav.pop();return;}
    if(!loaded_)return;
    if(!allowed_){if(k==Key::Ok&&error_=="Could not load Plex profiles."){loaded_=false;on_enter();}return;}
    int p=int(users_.size()),e=int(entries_.size()),n=p+e,last=last_action();
    const int unavailable=n+1;
    if(k==Key::Up||k==Key::Down){
        int dir=k==Key::Up?-1:1;focus_=std::clamp(focus_+dir,0,last);
        if(show_emby_&&!ctx_.emby_auth.valid()&&focus_==unavailable)focus_=std::clamp(focus_+dir,0,last);
        column_=std::min(column_,max_column());
    }else if(k==Key::Left||k==Key::Right){
        int dir=k==Key::Left?-1:1;
        if(focus_>=n){focus_=std::clamp(focus_+dir,n,last);if(show_emby_&&!ctx_.emby_auth.valid()&&focus_==unavailable)focus_=std::clamp(focus_+dir,n,last);}
        else change(dir);
    }else if(k==Key::Green)finish();
    else if(k==Key::Ok){
        if(focus_<p&&mixed()&&column_==0){
            ui::OptionsMenu::Columns cols;auto key=emby::plex_profile_key(ctx_.auth,users_[focus_].uuid);std::string current;
            if(auto it=links_.find(key);it!=links_.end())current=it->second;
            else if(auto it=suggestions_.find(key);it!=suggestions_.end())current=it->second;
            choice_keys_={""};cols[0].push_back({"Plex only",0,current.empty()});
            for(const auto& key:entries_)if(auto entry=ctx_.emby_profiles.find(key)){
                cols[0].push_back({entry->session.user_name+" · "+entry->session.server_name,int(choice_keys_.size()),key==current});choice_keys_.push_back(key);
            }
            account_choices_.set_titles({"Emby user for "+users_[focus_].name,"",""});account_choices_.open(cols,0);
        }else if(focus_<n){if(column_==max_column())choose_admin();else toggle_visibility();}
        else if(focus_==last)finish();
        else if(show_emby_&&focus_==n)ctx_.nav.push(std::make_unique<EmbyAccountScreen>(ctx_,false,false,true,initial_));
        else if(show_emby_&&focus_==n+1&&ctx_.emby_auth.valid())ctx_.nav.push(std::make_unique<EmbyAccountScreen>(ctx_));
        else if(mixed()&&focus_==n+2){suggest_matches(true);ensure_admin();}
    }
    reveal_focus();
}
void ProfileMatchScreen::focus_hit(int id){
    if(account_choices_.is_open()){account_choices_.hover(id);return;}
    if(!allowed_&&loaded_&&error_=="Could not load Plex profiles."&&id==0){focus_=0;return;}
    if(!allowed_)return;
    const int n=int(users_.size()+entries_.size());
    if(id>=10000){const int row=(id-10000)/3,col=(id-10000)%3;if(row>=0&&row<n){focus_=row;column_=std::min(col,max_column());}return;}
    if(id>=0&&id<=last_action()&&(!show_emby_||id!=n+1||ctx_.emby_auth.valid())){focus_=id;column_=0;}
}
void ProfileMatchScreen::draw(IRenderer& r){
    draw_background(r);draw_header(r,"Webzy");
    r.draw_text("Profile management",960,130,48,theme::kText,Align::Center);
    if(!loaded_){r.draw_text("Loading Plex profiles...",960,480,34,theme::kTextDim,Align::Center);return;}
    if(!allowed_){
        r.draw_text(error_,960,440,30,theme::kTextDim,Align::Center,1600);
        if(error_=="Could not load Plex profiles."){Rect retry{730,540,460,72};draw_button(r,retry,"Retry",true);add_hit(retry,0);}return;
    }
    const bool dual=mixed();
    r.draw_text(dual?"Link accounts, choose visible profiles and set an administrator.":"Choose visible profiles and the administrator for this device.",960,196,29,theme::kTextDim,Align::Center,1650);
    const int p=int(users_.size()),e=int(entries_.size()),last=last_action();
    const Rect left{dual?80:350,258,dual?1090:1220,630},right{dual?1190:350,258,dual?650:1220,630};
    constexpr Color muted{106,112,122,255};
    auto surface=[&](Rect rc){r.fill_round_rect(rc,14,theme::kBgTop);};
    auto control=[&](Rect rc,int row,int col,bool checked,bool enabled=true){
        const bool f=enabled&&focus_==row&&column_==col;
        // Focus is a bright outline around just one cell; a tick is state, not focus.
        r.fill_round_rect(rc,10,f?theme::kAccent:theme::kPanel);
        if(f)r.fill_round_rect({rc.x+4,rc.y+4,rc.w-8,rc.h-8},7,theme::kPanelLight);
        Rect cb{rc.x+(rc.w-34)/2,rc.y+(rc.h-34)/2,34,34};
        r.fill_round_rect(cb,6,!enabled?theme::kPanelLight:checked?theme::kTextDim:theme::kBar);
        if(checked&&enabled){for(int j=0;j<7;++j)r.fill_rect({cb.x+8+j,cb.y+16+j,4,4},theme::kAccentText);for(int j=0;j<12;++j)r.fill_rect({cb.x+14+j,cb.y+22-j,4,4},theme::kAccentText);}
        if(enabled)add_hit(rc,10000+row*3+col);
        else r.draw_text("—",rc.x+rc.w/2,rc.y+20,26,muted,Align::Center);
    };
    if(!ctx_.auth.token.empty()){
        r.fill_round_rect(left,20,theme::kPanel);
        r.draw_text("Plex profiles",left.x+30,left.y+24,29,theme::kText);
        if(dual)r.draw_text("Linked Emby user",left.x+400,left.y+24,25,theme::kTextDim);
        r.draw_text("Visible",left.x+left.w-210,left.y+26,25,theme::kTextDim,Align::Center);
        r.draw_text("Admin",left.x+left.w-92,left.y+26,25,theme::kTextDim,Align::Center);
        for(int i=first_plex_;i<p&&i<first_plex_+kMatchVisible;++i){
            const auto& u=users_[i];const auto key=ctx_.plex_settings_profile(u.uuid);
            const Rect rc{left.x+20,left.y+74+(i-first_plex_)*108,left.w-40,98};surface(rc);
            profile_avatar(r,{rc.x+18,rc.y+17,64,64},u.thumb.empty()?0:ctx_.images.get(u.thumb),u.name);
            r.draw_text(u.name,rc.x+100,rc.y+(u.protected_?18:32),31,theme::kText,Align::Left,dual?260:rc.w-360);
            if(u.protected_)r.draw_text("PIN protected",rc.x+100,rc.y+58,21,theme::kTextDim,Align::Left,260);
            add_hit({rc.x,rc.y,dual?360:rc.w-250,rc.h},10000+i*3);
            if(dual){
                auto link=emby::plex_profile_key(ctx_.auth,u.uuid);std::string selected;bool automatic=false;
                if(auto it=links_.find(link);it!=links_.end())selected=it->second;
                else if(auto it=suggestions_.find(link);it!=suggestions_.end()){selected=it->second;automatic=true;}
                const auto* linked=ctx_.emby_profiles.find(selected);Rect sel{rc.x+375,rc.y+12,rc.w-375-246,74};
                const bool f=focus_==i&&column_==0;
                r.fill_round_rect(sel,12,f?theme::kAccent:theme::kPanel);
                if(f)r.fill_round_rect({sel.x+4,sel.y+4,sel.w-8,sel.h-8},8,theme::kPanelLight);
                r.draw_text(linked?linked->session.user_name:"Plex only",sel.x+17,sel.y+(linked?8:20),28,theme::kText,Align::Left,sel.w-52);
                if(linked)r.draw_text(automatic?"Suggested match":linked->session.server_name,sel.x+17,sel.y+43,21,automatic?theme::kAccent:theme::kTextDim,Align::Left,sel.w-45);
                const int cx=sel.x+sel.w-25,cy=sel.y+34;for(int j=0;j<8;++j){r.fill_rect({cx-8+j,cy+j,3,3},theme::kTextDim);r.fill_rect({cx+8-j,cy+j,3,3},theme::kTextDim);}
                add_hit(sel,10000+i*3);
            }
            control({rc.x+rc.w-240,rc.y+12,100,74},i,dual?1:0,!hidden_.at(key));
            control({rc.x+rc.w-122,rc.y+12,100,74},i,dual?2:1,administrator_==key);
        }
        scroll_indicator(r,{left.x+left.w-8,left.y+74,4,530},first_plex_,p);
    }
    if(show_emby_){
        r.fill_round_rect(right,20,theme::kPanel);
        r.draw_text(dual?"Emby-only profiles":"Emby profiles",right.x+28,right.y+24,29,theme::kText);
        r.draw_text(dual?"Standalone":"Visible",right.x+right.w-206,right.y+26,23,theme::kTextDim,Align::Center);
        r.draw_text("Admin",right.x+right.w-88,right.y+26,25,theme::kTextDim,Align::Center);
        for(int j=first_emby_;j<e&&j<first_emby_+kMatchVisible;++j){
            const auto* entry=ctx_.emby_profiles.find(entries_[j]);if(!entry)continue;
            const Rect rc{right.x+16,right.y+74+(j-first_emby_)*108,right.w-32,98};surface(rc);
            const int linked=linked_plex_row(entry->key());const bool enabled=linked<0;
            if(enabled)profile_avatar(r,{rc.x+14,rc.y+19,60,60},0,entry->session.user_name);
            else {r.fill_round_rect({rc.x+14,rc.y+19,60,60},30,theme::kPanel);r.draw_text("—",rc.x+44,rc.y+30,30,muted,Align::Center);}
            r.draw_text(entry->session.user_name,rc.x+90,rc.y+18,29,enabled?theme::kText:muted,Align::Left,rc.w-350);
            r.draw_text(enabled?entry->session.server_name:"Linked to "+users_[linked].name,rc.x+90,rc.y+57,21,enabled?theme::kTextDim:muted,Align::Left,rc.w-350);
            if(enabled)add_hit({rc.x,rc.y,rc.w-250,rc.h},10000+(p+j)*3);
            else if(focus_==p+j)r.stroke_rect({rc.x+6,rc.y+6,rc.w-12,rc.h-12},muted,2);
            control({rc.x+rc.w-240,rc.y+12,100,74},p+j,0,standalone_.at(entry->key()),enabled);
            control({rc.x+rc.w-122,rc.y+12,100,74},p+j,1,administrator_==entry->key(),enabled);
        }
        if(e==0)r.draw_text("No Emby users yet",right.x+right.w/2,right.y+270,28,theme::kTextDim,Align::Center,right.w-48);
        scroll_indicator(r,{right.x+right.w-8,right.y+74,4,530},first_emby_,e);
    }
    auto action=[&](Rect rc,int id,const std::string& text){draw_button(r,rc,text,focus_==id);add_hit(rc,id);};
    if(show_emby_){
        action({80,928,340,72},p+e,"Add Emby user");
        if(ctx_.emby_auth.valid())action({440,928,390,72},p+e+1,"Current Emby account");
        if(dual)action({850,928,340,72},p+e+2,"Auto-match");
    }
    const Rect primary{1440,928,400,72};
    if(focus_==last)action(primary,last,initial_?"Continue":"Save");
    else{r.fill_round_rect(primary,14,theme::kAccent);r.draw_text(initial_?"Continue":"Save",1640,947,32,theme::kAccentText,Align::Center);add_hit(primary,last);}
    if(!error_.empty())r.draw_text(error_,960,1010,24,theme::kAccent,Align::Center,1600);
    if(account_choices_.is_open()){hits_.clear();account_choices_.draw(r,[&](Rect rc,int id){add_hit(rc,id);});}
}

} // namespace screens
