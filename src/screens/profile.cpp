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
            std::erase_if(users_,[this](const auto& u){return std::find(ctx_.settings.hidden_profiles.begin(),ctx_.settings.hidden_profiles.end(),u.uuid)!=ctx_.settings.hidden_profiles.end();});
            if (automatic_ && !force_choice_&&!ctx_.standalone_emby() && standalone_.empty() && original_count <= 1 && users_.size()==original_count) {
                if(users_.size()==1&&!users_.front().uuid.empty()){ctx_.auth.profile_uuid=users_.front().uuid;ctx_.auth.profile_name=users_.front().name;ctx_.save_auth();}
                proceed(); return;
            }
            // A successful empty Plex Home response represents the signing-in account.
            if(r&&original_count==0&&ctx_.auth.profile_uuid.empty())users_.push_back({"","Plex","",true});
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
void ProfileScreen::proceed() {
    if(!select_plex_mode())return;
    ctx_.refresh_emby_selection();ctx_.nav.reset(std::make_unique<BootScreen>(ctx_));
}

void ProfileScreen::select(int i) {
    if (i < 0 || i >= static_cast<int>(users_.size()+standalone_.size()) || busy_) return;
    if(i>=static_cast<int>(users_.size())){
        auto key=standalone_[i-users_.size()];auto e=ctx_.emby_profiles.find(key);if(!e||!e->standalone)return;
        auto next=ctx_.emby_profiles;next.standalone_selected=key;
        if(!next.save(ctx_.storage)){error_="Could not save the selected profile.";return;}
        ctx_.emby_profiles=std::move(next);
        ctx_.watch.reset();ctx_.images.prefetch_disk({});ctx_.storage.remove("glasshouse-home.json");ctx_.disconnect_plex();
        ctx_.refresh_emby_selection();
        ctx_.nav.reset(std::make_unique<BootScreen>(ctx_));return;
    }
    target_ = i;
    error_.clear();
    if(users_[i].uuid.empty()) {if(ctx_.auth.profile_uuid.empty())proceed();return;}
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
    if(loaded_&&users_.empty()&&standalone_.empty()&&!ctx_.settings.hidden_profiles.empty()&&k==Key::Ok){ctx_.settings.hidden_profiles.clear();ctx_.save_settings();loaded_=false;standalone_.clear();on_enter();return;}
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
        r.draw_text(error_.empty() ? (ctx_.settings.hidden_profiles.empty()?"No profiles found":"No visible profiles — OK to restore") : error_, kScreenW / 2, 480, 34, theme::kTextDim, Align::Center, 1500);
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
            std::string label=u.protected_?"PIN":(u.admin?"Admin":(u.restricted?"Kids":""));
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
void ProfileMatchScreen::sync_entries(){
    entries_.clear();
    for(const auto& e:ctx_.emby_profiles.entries){
        if(ctx_.auth.token.empty()&&!e.standalone)continue;
        entries_.push_back(e.key());if(!standalone_.contains(e.key()))standalone_[e.key()]=e.standalone;
    }
    std::erase_if(standalone_,[&](const auto& v){return !ctx_.emby_profiles.find(v.first);});
    for(auto& [profile,key]:links_)if(!ctx_.emby_profiles.find(key))key.clear();
    focus_=std::clamp(focus_,0,last_action());
    suggest_matches();reveal_focus();
}
void ProfileMatchScreen::on_enter(){
    links_=ctx_.emby_profiles.links;error_.clear();
    if(!initial_&&ctx_.standalone_emby()&&!ctx_.auth.token.empty()){loaded_=true;error_="Select a Plex administrator to manage matching.";return;}
    if(ctx_.auth.token.empty()){loaded_=allowed_=true;sync_entries();return;}
    auto* http=&ctx_.http;auto id=ctx_.identity;auto token=ctx_.auth.account_token;
    ctx_.exec.async<util::Result<std::vector<plex::HomeUser>>>([http,id,token]{return plex::PlexTv(*http,id).home_users(token);},[this](auto result){
        loaded_=true;
        if(!result){error_="Could not load Plex profiles.";focus_=0;return;}
        users_=std::move(*result);
        if(users_.empty()&&ctx_.auth.profile_uuid.empty()&&ctx_.auth.token==ctx_.auth.account_token)users_.push_back({"","Plex","",true});
        allowed_=initial_||std::any_of(users_.begin(),users_.end(),[&](const auto& u){return u.admin&&u.uuid==ctx_.auth.profile_uuid;});
        if(!allowed_){users_.clear();if(ctx_.emby_auth.valid()){ctx_.nav.replace(std::make_unique<EmbyAccountScreen>(ctx_));return;}error_="Only the Plex administrator can manage profile matching.";return;}
        std::erase_if(users_,[](const auto& u){return u.uuid.empty()&&!u.admin;});sync_entries();
    },life_);
}
void ProfileMatchScreen::on_resume(){if(allowed_)sync_entries();}
void ProfileMatchScreen::finish(){
    auto next=ctx_.emby_profiles;
    for(const auto& u:users_){
        auto key=emby::plex_profile_key(ctx_.auth,u.uuid);if(key.empty())continue;
        if(auto it=links_.find(key);it!=links_.end())next.links[key]=next.find(it->second)?it->second:std::string{};
        else if(auto it=suggestions_.find(key);it!=suggestions_.end()&&next.find(it->second))next.links[key]=it->second;
    }
    for(auto& e:next.entries)if(auto it=standalone_.find(e.key());it!=standalone_.end())e.standalone=it->second;
    if(auto selected=next.find(next.standalone_selected);!selected||!selected->standalone)next.standalone_selected.clear();
    if(!next.save(ctx_.storage)){error_="Could not save profile matching.";return;}
    ctx_.emby_profiles=std::move(next);if(!initial_)ctx_.refresh_emby_selection();
    if(initial_||ctx_.auth.token.empty())ctx_.nav.reset(std::make_unique<ProfileScreen>(ctx_,true,true));else ctx_.nav.pop();
}
void ProfileMatchScreen::change(int dir){
    if(!allowed_)return;
    const int p=static_cast<int>(users_.size()), e=static_cast<int>(entries_.size());
    if(dir>0&&focus_<p&&e>0)focus_=p+std::min(e-1,first_emby_+focus_-first_plex_);
    else if(dir<0&&focus_>=p&&focus_<p+e&&p>0)focus_=std::min(p-1,first_plex_+focus_-p-first_emby_);
}
void ProfileMatchScreen::on_key(Key k){
    if(ctx_.emby_busy)return;
    if(account_choices_.is_open()){
        int col=0,value=0;
        if(account_choices_.on_key(k,&col,&value)&&focus_>=0&&focus_<static_cast<int>(users_.size())&&value>=0&&value<static_cast<int>(choice_keys_.size())){
            auto key=emby::plex_profile_key(ctx_.auth,users_[focus_].uuid);
            const auto& choice=choice_keys_[value];if(!key.empty()&&(choice.empty()||ctx_.emby_profiles.find(choice))){links_[key]=choice;suggest_matches();}
        }
        return;
    }
    if(k==Key::Back){if(initial_)ctx_.quit=true;else ctx_.nav.pop();return;}
    if(!loaded_)return;
    if(!allowed_){
        if(error_=="Could not load Plex profiles."){
            if(initial_&&(k==Key::Left||k==Key::Right))focus_=k==Key::Right?1:0;
            if(k==Key::Ok){if(initial_&&focus_==1)ctx_.nav.reset(std::make_unique<BootScreen>(ctx_));else{loaded_=false;on_enter();}}
        }
        return;
    }
    int p=static_cast<int>(users_.size()),e=static_cast<int>(entries_.size()),last=last_action();
    if(k==Key::Up)focus_=std::max(0,focus_-1);
    else if(k==Key::Down)focus_=std::min(last,focus_+1);
    else if(k==Key::Left||k==Key::Right){if(focus_>=p+e)focus_=std::clamp(focus_+(k==Key::Right?1:-1),p+e,last);else change(k==Key::Left?-1:1);}
    // The account action is only available for the currently authorized session.
    if(!ctx_.emby_auth.valid()&&focus_==p+e+1){
        if(k==Key::Up||k==Key::Left)focus_=p+e;
        else if(k==Key::Down||k==Key::Right)focus_=p+e+2;
    }
    else if(k==Key::Green)finish();
    else if(k==Key::Ok){
        if(focus_<p){
            ui::OptionsMenu::Columns cols;auto key=emby::plex_profile_key(ctx_.auth,users_[focus_].uuid);std::string current;
            if(auto it=links_.find(key);it!=links_.end())current=it->second;
            else if(auto it=suggestions_.find(key);it!=suggestions_.end())current=it->second;
            choice_keys_={""};cols[0].push_back({"Plex only",0,current.empty()});
            for(const auto& key:entries_)if(auto entry=ctx_.emby_profiles.find(key)){
                cols[0].push_back({entry->session.user_name+" · "+entry->session.server_name,static_cast<int>(choice_keys_.size()),key==current});choice_keys_.push_back(key);
            }
            account_choices_.set_titles({"Emby user for "+users_[focus_].name,"",""});account_choices_.open(cols,0);
        }else if(focus_<p+e){auto key=entries_[focus_-p];standalone_[key]=!standalone_[key];}
        else if(focus_==p+e)ctx_.nav.push(std::make_unique<EmbyAccountScreen>(ctx_,false,false,true,initial_));
        else if(focus_==p+e+1){if(ctx_.emby_auth.valid())ctx_.nav.push(std::make_unique<EmbyAccountScreen>(ctx_));}
        else if(mixed()&&focus_==p+e+2)suggest_matches(true);
        else finish();
    }
    reveal_focus();
}
void ProfileMatchScreen::focus_hit(int id){
    if(account_choices_.is_open()){account_choices_.hover(id);return;}
    if(!allowed_&&loaded_&&error_=="Could not load Plex profiles."&&id>=0&&id<=(initial_?1:0)){focus_=id;return;}
    if(allowed_&&id>=0&&id<=last_action()&&
       (id!=static_cast<int>(users_.size()+entries_.size()+1)||ctx_.emby_auth.valid()))focus_=id;
}
void ProfileMatchScreen::draw(IRenderer& r){
    draw_background(r);draw_header(r,"Webzy");
    r.draw_text(ctx_.auth.token.empty()?"Emby profiles":"Match profiles",960,130,48,theme::kText,Align::Center);
    if(!loaded_){r.draw_text("Loading Plex profiles...",960,480,34,theme::kTextDim,Align::Center);return;}
    if(!allowed_){
        r.draw_text(error_,960,440,30,theme::kTextDim,Align::Center,1600);
        if(error_=="Could not load Plex profiles."){
            Rect retry{initial_?440:730,540,initial_?500:460,72};draw_button(r,retry,"Retry",focus_==0);add_hit(retry,0);
            if(initial_){Rect skip{980,540,500,72};draw_button(r,skip,"Continue with Plex only",focus_==1);add_hit(skip,1);}
        }
        return;
    }
    const bool mixed=this->mixed();
    r.draw_text(mixed?"Connect profiles or keep them separate.":"Choose the users shown in your profile picker.",960,196,29,theme::kTextDim,Align::Center,1650);
    const int p=static_cast<int>(users_.size()),e=static_cast<int>(entries_.size()),last=last_action();
    const Rect left{80,258,1090,630},right{mixed?1190:440,258,mixed?650:1040,630};
    auto surface=[&](Rect rc,int id){
        const bool f=focus_==id;
        r.fill_round_rect(rc,14,f?theme::kPanelLight:theme::kBgTop);
        if(f)r.fill_round_rect({rc.x+3,rc.y+14,5,rc.h-28},2,theme::kAccent);
        add_hit(rc,id);
    };
    if(mixed){
        r.fill_round_rect(left,20,theme::kPanel);
        r.draw_text("Plex profile",left.x+30,left.y+24,29,theme::kText);
        r.draw_text("Linked Emby user",left.x+585,left.y+24,29,theme::kText);
        for(int i=first_plex_;i<p&&i<first_plex_+kMatchVisible;++i){
            const auto& u=users_[i];const auto key=emby::plex_profile_key(ctx_.auth,u.uuid);
            std::string selected;bool automatic=false;
            if(auto it=links_.find(key);it!=links_.end())selected=it->second;
            else if(auto it=suggestions_.find(key);it!=suggestions_.end()){selected=it->second;automatic=true;}
            const auto* linked=ctx_.emby_profiles.find(selected);const Rect rc{left.x+20,left.y+74+(i-first_plex_)*108,left.w-40,98};
            surface(rc,i);
            profile_avatar(r,{rc.x+18,rc.y+17,64,64},u.thumb.empty()?0:ctx_.images.get(u.thumb),u.name);
            r.draw_text(u.name,rc.x+100,rc.y+23,31,theme::kText,Align::Left,385);
            const std::string role=u.protected_?"PIN protected":u.admin?"Admin":u.restricted?"Kids":"";
            if(!role.empty())r.draw_text(role,rc.x+100,rc.y+59,21,theme::kTextDim,Align::Left,385);
            // A short connector and an inset selector keep the pair visually distinct.
            r.fill_round_rect({rc.x+504,rc.y+47,30,4},2,linked?theme::kAccent:theme::kBar);
            Rect selector{rc.x+550,rc.y+12,rc.w-566,74};
            r.fill_round_rect(selector,12,theme::kPanel);
            r.draw_text(linked?linked->session.user_name:"Plex only",selector.x+20,selector.y+(linked?8:20),29,linked?theme::kText:theme::kTextDim,Align::Left,selector.w-70);
            if(linked)r.draw_text(automatic?"Suggested match":linked->session.server_name,selector.x+20,selector.y+43,21,automatic?theme::kAccent:theme::kTextDim,Align::Left,selector.w-70);
            // Vector down-chevron, independent of font glyph availability.
            const int cx=selector.x+selector.w-27,cy=selector.y+35;
            for(int j=0;j<8;++j){r.fill_rect({cx-8+j,cy+j,3,3},theme::kTextDim);r.fill_rect({cx+8-j,cy+j,3,3},theme::kTextDim);}
        }
        scroll_indicator(r,{left.x+left.w-8,left.y+74,4,530},first_plex_,p);
    }
    r.fill_round_rect(right,20,theme::kPanel);
    r.draw_text(mixed?"Emby-only profiles":"Emby users",right.x+28,right.y+24,29,theme::kText);
    for(int j=first_emby_;j<e&&j<first_emby_+kMatchVisible;++j){
        const auto* entry=ctx_.emby_profiles.find(entries_[j]);if(!entry)continue;
        const Rect rc{right.x+16,right.y+74+(j-first_emby_)*108,right.w-32,98};surface(rc,p+j);
        profile_avatar(r,{rc.x+14,rc.y+19,60,60},0,entry->session.user_name);
        const bool enabled=standalone_.contains(entry->key())&&standalone_.at(entry->key());
        r.draw_text(entry->session.user_name,rc.x+90,rc.y+18,29,theme::kText,Align::Left,rc.w-205);
        r.draw_text(entry->session.server_name,rc.x+90,rc.y+57,21,theme::kTextDim,Align::Left,rc.w-205);
        const Rect sw{rc.x+rc.w-82,rc.y+22,62,32};r.fill_round_rect(sw,16,enabled?theme::kAccent:theme::kBar);
        r.fill_round_rect({sw.x+(enabled?32:4),sw.y+4,24,24},12,enabled?theme::kAccentText:theme::kText);
        r.draw_text(enabled?"On":"Off",sw.x+sw.w/2,rc.y+60,20,theme::kTextDim,Align::Center);
    }
    if(e==0)r.draw_text("No Emby users yet",right.x+right.w/2,right.y+270,28,theme::kTextDim,Align::Center,right.w-48);
    scroll_indicator(r,{right.x+right.w-8,right.y+74,4,530},first_emby_,e);
    auto action=[&](Rect rc,int id,const std::string& text){draw_button(r,rc,text,focus_==id);add_hit(rc,id);};
    action({80,928,340,72},p+e,"Add Emby user");
    if(ctx_.emby_auth.valid())action({440,928,390,72},p+e+1,"Current Emby account");
    if(mixed)action({850,928,340,72},p+e+2,"Auto-match");
    const Rect primary{1440,928,400,72};
    if(focus_==last)action(primary,last,initial_?"Continue":"Save matching");
    else{r.fill_round_rect(primary,14,theme::kAccent);r.draw_text(initial_?"Continue":"Save matching",1640,947,32,theme::kAccentText,Align::Center);add_hit(primary,last);}
    if(!error_.empty())r.draw_text(error_,960,1010,24,theme::kAccent,Align::Center,1600);
    if(account_choices_.is_open()){hits_.clear();account_choices_.draw(r,[&](Rect rc,int id){add_hit(rc,id);});}
}

}  // namespace screens
