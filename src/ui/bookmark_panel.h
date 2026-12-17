// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "app/bookmarks.h"
#include "ui/player_controls.h"

namespace ui {
// An in-player modal: no new screen, playback session, or background task.
class BookmarkPanel {
public:
    using Seek=std::function<void(int64_t)>;
    using Hit=std::function<void(Rect,int)>;
    static constexpr int base=12000;
    bool is_open()const{return open_;}
    bool editing()const{return open_&&mode_==Mode::Name;}
    void close(){open_=false;draft_.clear();}
    void open(app::Storage& s,std::string key,bool keyboard){if(key.empty())return;key_=std::move(key);rows_=app::Bookmarks::load(s,key_);open_=true;mode_=Mode::List;focus_=first_=0;message_.clear();keyboard_=keyboard;}
    void text(const std::string& s){if(!editing())return;for(unsigned char c:s){if(c=='\b'){while(!draft_.empty()){auto b=static_cast<unsigned char>(draft_.back());draft_.pop_back();if((b&0xc0)!=0x80)break;}}else if(c>=32&&c!=127&&draft_.size()<160)draft_+=char(c);}}
    Key enter_key()const{return keyboard_?Key::Ok:Key::Green;}
    bool hover(int id){if(!open_)return false;int n=id-base;if(mode_==Mode::List&&n>=0&&n<=int(rows_.size())){focus_=n;visible();return true;}if(mode_==Mode::Actions&&n>=100&&n<103){choice_=n-100;return true;}if(mode_==Mode::Confirm&&n>=110&&n<112){choice_=n-110;return true;}if(mode_==Mode::Name&&n>=200&&n<242&&(keyboard_||n>=240)){key_focus_=n-200;return true;}return false;}
    void key(Key k,app::Storage& s,const std::string& scope,std::optional<int64_t> at,int64_t dur,const Seek& seek){
        if(!open_)return;
        if(key_!=scope||scope.empty()){close();return;}
        // Back/Escape dismisses the entire modal, including unsaved edits and confirmations.
        if(k==Key::Back){close();return;}
        if(mode_==Mode::Name){
            if(k==Key::Green){rename(s);return;}
            if(k==Key::Ok){if(key_focus_<36)text(key_label(key_focus_));else if(key_focus_==36)text(" ");else if(key_focus_==37)text("\b");else if(key_focus_==38)shift_=!shift_;else if(key_focus_==39)draft_.clear();else if(key_focus_==40)mode_=Mode::List;else rename(s);return;}
            if(!keyboard_){if(k==Key::Left||k==Key::Right)key_focus_=81-key_focus_;return;}
            if(k==Key::Left)key_focus_=std::max(0,key_focus_-1);else if(k==Key::Right)key_focus_=std::min(41,key_focus_+1);else if(k==Key::Up)key_focus_=key_focus_>=40?(key_focus_==40?32:37):std::max(0,key_focus_-10);else if(k==Key::Down)key_focus_=key_focus_>=30?(key_focus_<35?40:41):key_focus_+10;else if(int digit=digit_value(k);digit>=0)text(std::to_string(digit));return;
        }
        if(mode_==Mode::Confirm){if(k==Key::Left||k==Key::Right)choice_=1-choice_;else if(k==Key::Ok){if(choice_==1){auto next=rows_;next.erase(next.begin()+focus_-1);commit(s,std::move(next),"Bookmark removed");}mode_=Mode::List;visible();}return;}
        if(mode_==Mode::Actions){if(k==Key::Up)choice_=std::max(0,choice_-1);else if(k==Key::Down)choice_=std::min(2,choice_+1);else if(k==Key::Ok){if(choice_==0){auto target=rows_[focus_-1].position;if(!at||target>=dur){message_="Bookmark cannot be played at this position";mode_=Mode::List;return;}close();seek(target);}else if(choice_==1){draft_=rows_[focus_-1].title;key_focus_=keyboard_?0:41;shift_=false;mode_=Mode::Name;}else{choice_=0;mode_=Mode::Confirm;}}return;}
        if(k==Key::Up){--focus_;visible();}else if(k==Key::Down){++focus_;visible();}else if(k==Key::Ok){if(focus_==0){if(!at||*at<0||*at>=dur){message_="Wait for playback to be ready";return;}if(rows_.size()>=app::Bookmarks::per_item){message_="Bookmark limit reached";return;}if(std::any_of(rows_.begin(),rows_.end(),[&](const auto& b){return b.position==*at;})){message_="Position already bookmarked";return;}auto next=rows_;std::string name{"Bookmark at "};name.append(util::format_clock(*at));next.push_back({*at,std::move(name)});std::sort(next.begin(),next.end(),[](const auto& a,const auto& b){return a.position<b.position;});if(commit(s,std::move(next),"Bookmark saved")){focus_=int(std::find_if(rows_.begin(),rows_.end(),[&](const auto& b){return b.position==*at;})-rows_.begin())+1;visible();}}else{choice_=0;mode_=Mode::Actions;message_.clear();}}
    }
    void draw(IRenderer& r,const Hit& hit,std::optional<int64_t> at,int64_t dur)const{
        r.fill_rect({0,0,kScreenW,kScreenH},{0,0,0,155});draw_panel(r,{480,100,960,880});
        r.draw_text("Bookmarks",530,140,44,theme::kText);r.draw_text("Saved on this device",1390,154,24,theme::kTextDim,Align::Right);
        if(mode_==Mode::List){for(int i=first_;i<=int(rows_.size())&&i<first_+7;++i){Rect rc{520,220+(i-first_)*90,880,78};draw_list_surface(r,rc,i==focus_);std::string label=i?rows_[i-1].title:"+ Save current position";auto stamp=i?util::format_clock(rows_[i-1].position):at?util::format_clock(*at):"Not ready";r.draw_text(label,rc.x+25,rc.y+22,30,i==focus_?theme::kAccentText:theme::kText,Align::Left,620);r.draw_text(stamp,rc.x+rc.w-20,rc.y+24,27,i==focus_?theme::kAccentText:i&&rows_[i-1].position>=dur?theme::kTextDim:theme::kAccent,Align::Right);hit(rc,base+i);}draw_scrollbar(r,{1408,220,5,7*90-12},int(rows_.size())+1,7,first_);if(rows_.empty())r.draw_text("Save a moment to return to it later.",960,340,26,theme::kTextDim,Align::Center);}
        else if(mode_==Mode::Actions){r.draw_text(rows_[focus_-1].title,530,215,34,theme::kText,Align::Left,850);r.draw_text(util::format_clock(rows_[focus_-1].position),530,268,28,theme::kTextDim);const char* labels[]={"Jump to bookmark","Rename bookmark","Remove bookmark"};for(int i=0;i<3;++i){Rect rc{530,340+i*95,860,78};draw_button(r,rc,labels[i],i==choice_);hit(rc,base+100+i);}}
        else if(mode_==Mode::Confirm){r.draw_text("Remove this bookmark?",960,330,38,theme::kText,Align::Center);r.draw_text("Your movie and playback history are unaffected.",960,410,26,theme::kTextDim,Align::Center);for(int i=0;i<2;++i){Rect rc{550+i*420,530,400,80};draw_button(r,rc,i?"Remove":"Cancel",i==choice_);hit(rc,base+110+i);}}
        else {r.draw_text("Rename bookmark",530,220,34,theme::kText);r.fill_round_rect({530,285,860,75},10,theme::kPanelLight);r.draw_text(draft_,550,305,32,theme::kText,Align::Left,820);if(keyboard_)for(int i=0;i<40;++i){Rect rc{530+(i%10)*86,400+(i/10)*75,80,65};draw_button(r,rc,key_label(i),i==key_focus_);hit(rc,base+200+i);}for(int i=0;i<2;++i){Rect rc{530+i*440,730,420,75};draw_button(r,rc,i?"Save":"Cancel",key_focus_==40+i);hit(rc,base+240+i);}}
        if(!message_.empty())r.draw_text(message_,960,865,26,theme::kAccent,Align::Center,860);
        r.draw_text("Back: close",530,925,24,theme::kTextDim);
    }
private:
    enum class Mode{List,Actions,Name,Confirm};Mode mode_=Mode::List;
    bool open_=false,keyboard_=true,shift_=false;int focus_=0,first_=0,choice_=0,key_focus_=0;
    std::string key_,draft_,message_;std::vector<app::Bookmark> rows_;
    void visible(){focus_=std::clamp(focus_,0,int(rows_.size()));if(focus_<first_)first_=focus_;if(focus_>=first_+7)first_=focus_-6;first_=std::min(first_,std::max(0,int(rows_.size())-6));}
    bool commit(app::Storage& s,std::vector<app::Bookmark> next,const char* message){if(!app::Bookmarks::save(s,key_,next)){message_="Could not save bookmarks";return false;}rows_=std::move(next);message_=message;return true;}
    void rename(app::Storage& s){if(!app::Bookmarks::valid_title(draft_)){message_="Enter a valid bookmark name";return;}auto next=rows_;next[focus_-1].title=draft_;if(commit(s,std::move(next),"Bookmark renamed"))mode_=Mode::List;}
    std::string key_label(int i)const{static constexpr std::string_view chars="abcdefghijklmnopqrstuvwxyz0123456789";if(i<36){char c=chars[size_t(i)];if(shift_&&c>='a'&&c<='z')c=char(c-'a'+'A');return std::string(1,c);}const char* labels[]={"Space","Del","Shift","Clear"};return labels[i-36];}
};
}
