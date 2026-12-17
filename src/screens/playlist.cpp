#include "screens/screens.h"
#include "provider/playlist_edit.h"
#include "ui/widgets.h"
#include <chrono>

namespace screens {
namespace {
using namespace ui;
namespace pl=provider::playlist;
using A=pl::Action;
using Items=std::vector<provider::MediaItem>;
using Result=util::Result<Items>;
Result lists(const std::shared_ptr<provider::Catalog>& cat,const std::string& id,net::Cancelled stop){
    if(auto p=std::dynamic_pointer_cast<plex::PlexServer>(cat))return p->group_items(id.empty()?plex::PlexServer::Group::Playlists:plex::PlexServer::Group::PlaylistItems,id,stop);
    if(cat&&cat->scope().kind==provider::Kind::Emby)return emby::browse(*cat,id.empty()?emby::Browse::Playlists:emby::Browse::PlaylistItems,id,stop);
    return Result::fail("Playlist connection unavailable");
}
class PlaylistEditor final:public Screen {
    enum class Mode { List, Actions, Name, Confirm };
    provider::MediaItem target_;
    bool adding_,from_contents_;
    std::shared_ptr<provider::Catalog> catalog_;
    std::shared_ptr<std::atomic_bool> stop_=std::make_shared<std::atomic_bool>(false);
    Items rows_;
    Mode mode_=Mode::List;
    int focus_=0,first_=0,modal_=0,key_=0;
    bool busy_=false,saving_=false,ready_=false,shift_=false,smart_=false;
    std::string message_,draft_,title_;
    pl::Edit edit_;
    std::vector<std::pair<std::string,A>> actions_;
    static constexpr int page=8,cols=10;
    static constexpr std::string_view chars="abcdefghijklmnopqrstuvwxyz0123456789";
    bool current()const{return catalog_&&ctx_.providers.current(catalog_)&&catalog_->owns(target_.ref(),provider::Resource::Item);}
    bool keyboard()const{return !ctx_.set_desktop_fullscreen||ctx_.settings.desktop_onscreen_keyboard;}
    int count()const{return int(rows_.size())+(adding_?1:2);}
    void visible(){focus_=std::clamp(focus_,0,std::max(0,count()-1));first_=std::clamp(first_,0,std::max(0,count()-page));if(focus_<first_)first_=focus_;if(focus_>=first_+page)first_=focus_-page+1;}
    void load(){
        if(!current()||busy_)return;
        busy_=true;ready_=false;auto cat=catalog_;auto target=target_;auto stop=stop_;auto adding=adding_;
        struct Loaded{Result rows;std::string title;bool smart=false;};
        ctx_.exec.async<Loaded>([cat,target,stop,adding]{
            auto end=std::chrono::steady_clock::now()+std::chrono::seconds(30);
            auto cancelled=[stop,end]{return stop->load()||std::chrono::steady_clock::now()>=end;};
            auto all=lists(cat,{},cancelled);if(!all)return Loaded{std::move(all),{},false};
            if(adding){std::erase_if(*all,[](const auto& m){return m.playlist_smart;});return Loaded{std::move(all),{},false};}
            auto found=std::find_if(all->begin(),all->end(),[&](const auto& m){return m.ref()==target.ref()&&m.type=="playlist";});
            if(found==all->end())return Loaded{Result::fail("Playlist is no longer available"),{},false};
            if(found->playlist_smart)return Loaded{Result::ok({}),found->pretty_title(),true};
            return Loaded{lists(cat,target.rating_key,cancelled),found->pretty_title(),false};
        },[this](Loaded result){busy_=false;if(!current())return;if(!result.rows){message_=result.rows.error;rows_.clear();visible();return;}rows_=std::move(*result.rows);if(!result.title.empty())title_=std::move(result.title);smart_=result.smart;ready_=true;visible();},life_);
    }
    void submit(){
        if(!current()||busy_||!ready_)return;
        busy_=true;saving_=true;ready_=false;mode_=Mode::List;message_="Saving playlist…";
        auto cat=catalog_;auto edit=edit_;auto stop=stop_;
        ctx_.exec.async<util::Result<bool>>([cat,edit,stop]{auto end=std::chrono::steady_clock::now()+std::chrono::seconds(30);auto cancelled=[stop,end]{return stop->load()||std::chrono::steady_clock::now()>=end;};if(auto p=std::dynamic_pointer_cast<plex::PlexServer>(cat))return p->edit_playlist(edit,cancelled);return emby::edit_playlist(*cat,edit,cancelled);},[this,edit](auto result){
            busy_=false;saving_=false;if(!current())return;
            if(!result){message_=result.error;load();return;}
            if(edit.action==A::Delete||edit.action==A::Rename){ctx_.nav.pop();if(from_contents_)ctx_.nav.pop();return;}
            if(adding_){message_=edit.action==A::Create?"Playlist created":"Added to playlist";rows_.clear();focus_=first_=0;load();return;}
            message_="Playlist saved";
            if(edit.action==A::MoveUp)--focus_;else if(edit.action==A::MoveDown)++focus_;
            load();
        },life_);
    }
    void prepare(A a){
        edit_={};edit_.action=a;edit_.playlist=adding_?provider::Ref{}:target_.ref();
        if(adding_){edit_.media=target_.ref();if(a==A::Add)edit_.playlist=rows_[focus_-1].ref();}
        if(pl::entry_action(a)){edit_.expected=rows_;edit_.index=size_t(focus_-2);}
        if(a==A::Create||a==A::Rename){draft_=a==A::Rename?title_:std::string{};mode_=Mode::Name;key_=keyboard()?0:41;shift_=false;return;}
        if(a==A::MoveUp||a==A::MoveDown){submit();return;}
        modal_=0;mode_=Mode::Confirm;
    }
    void activate(){
        if(!ready_||smart_||busy_)return;
        if(adding_){prepare(focus_==0?A::Create:A::Add);return;}
        if(focus_<2){prepare(focus_==0?A::Rename:A::Delete);return;}
        auto index=size_t(focus_-2);if(index>=rows_.size()||!pl::safe_id(rows_[index].playlist_item_id)){message_="This entry has no editable playlist ID";return;}
        actions_.clear();if(index>0)actions_.emplace_back("Move up",A::MoveUp);if(index+1<rows_.size())actions_.emplace_back("Move down",A::MoveDown);actions_.emplace_back("Remove from playlist",A::Remove);modal_=0;mode_=Mode::Actions;
    }
    std::string key_label(int k)const{if(k<36){char c=chars[size_t(k)];if(shift_&&c>='a'&&c<='z')c=char(c-'a'+'A');return std::string(1,c);}if(k==36)return "Space";if(k==37)return "Delete";if(k==38)return "Shift";if(k==39)return "Clear";return k==40?"Cancel":"Save";}
    void save_name(){if(!pl::valid_name(draft_)){message_="Enter a playlist name";return;}edit_.name=draft_;submit();}
    void keyboard_activate(){if(key_<36)on_text(key_label(key_));else if(key_==36)on_text(" ");else if(key_==37)on_text("\b");else if(key_==38)shift_=!shift_;else if(key_==39)draft_.clear();else if(key_==40)mode_=Mode::List;else save_name();}
    std::string confirmation()const{
        if(edit_.action==A::Delete)return "Delete this playlist?";
        if(edit_.action==A::Remove)return "Remove this entry from the playlist?";
        return "Add to " + rows_[focus_-1].pretty_title() + "?";
    }
public:
    PlaylistEditor(AppContext& c,provider::MediaItem target,bool adding,bool from_contents):Screen(c),target_(std::move(target)),adding_(adding),from_contents_(from_contents),catalog_(c.providers.find(target_.source)),title_(target_.pretty_title()){}
    ~PlaylistEditor()override{stop_->store(true);}
    void on_enter()override{load();}
    bool wants_text_input()const override{return mode_==Mode::Name&&!busy_;}
    Key text_enter_key()const override{return keyboard()?Key::Ok:Key::Green;}
    void on_text(const std::string& s)override{if(!wants_text_input())return;for(unsigned char c:s){if(c=='\b'){if(!draft_.empty()){do{auto b=static_cast<unsigned char>(draft_.back());draft_.pop_back();if((b&0xc0)!=0x80)break;}while(!draft_.empty());}}else if(c>=32&&c!=127&&draft_.size()<160)draft_+=char(c);}}
    void on_key(Key k)override{
        if(!current()){if(k==Key::Back&&!busy_)ctx_.nav.pop();return;}
        if(busy_){if(k==Key::Back&&!saving_)ctx_.nav.pop();return;}
        if(mode_==Mode::Name){
            if(k==Key::Back){mode_=Mode::List;return;}if(k==Key::Green){save_name();return;}
            if(!keyboard()){if(k==Key::Left||k==Key::Right)key_=81-key_;else if(k==Key::Ok)keyboard_activate();return;}
            if(k==Key::Left)key_=std::max(0,key_-1);else if(k==Key::Right)key_=std::min(41,key_+1);else if(k==Key::Up)key_=key_>=40?(key_==40?32:37):std::max(0,key_-cols);else if(k==Key::Down)key_=key_>=30?(key_<35?40:41):key_+cols;else if(k==Key::Ok)keyboard_activate();else if(int n=digit_value(k);n>=0)on_text(std::to_string(n));return;
        }
        if(mode_==Mode::Confirm){if(k==Key::Back){mode_=Mode::List;return;}if(k==Key::Left||k==Key::Right)modal_=1-modal_;else if(k==Key::Ok){if(modal_==1)submit();else mode_=Mode::List;}return;}
        if(mode_==Mode::Actions){if(k==Key::Back){mode_=Mode::List;return;}if(k==Key::Up)modal_=std::max(0,modal_-1);else if(k==Key::Down)modal_=std::min(int(actions_.size())-1,modal_+1);else if(k==Key::Ok)prepare(actions_[modal_].second);return;}
        if(k==Key::Back)ctx_.nav.pop();else if(k==Key::Green)load();else if(k==Key::Up){--focus_;visible();}else if(k==Key::Down){++focus_;visible();}else if(k==Key::Ok){if(ready_)activate();else load();}
    }
    void focus_hit(int id)override{if(busy_)return;if(mode_==Mode::Name&&id>=10000&&id<10042)key_=id-10000;else if(mode_==Mode::Confirm&&id>=11000&&id<11002)modal_=id-11000;else if(mode_==Mode::Actions&&id>=11000&&id<11000+int(actions_.size()))modal_=id-11000;else if(mode_==Mode::List&&ready_&&!smart_&&id>=0&&id<count()){focus_=id;visible();}}
    bool on_pointer_click(int x,int y)override{if(busy_)return true;int id=hit_at(x,y);if(id<0)return false;
        if((mode_==Mode::Name&&(id<10000||id>=10042))||(mode_==Mode::Confirm&&(id<11000||id>=11002))||(mode_==Mode::Actions&&(id<11000||id>=11000+int(actions_.size())))||(mode_==Mode::List&&(id>=count()||!ready_||smart_)))return true;
        focus_hit(id);on_key(Key::Ok);return true;}
    void draw(IRenderer& r)override{
        draw_background(r);draw_header(r,adding_?"Add to playlist":"Edit playlist",catalog_&&catalog_->scope().kind==provider::Kind::Emby?"Emby":"Plex");
        r.draw_text(title_,100,112,38,theme::kText,Align::Left,1700);
        if(!current()){r.draw_text("Playlist connection unavailable",100,220,32,theme::kTextDim);return;}
        if(!message_.empty())r.draw_text(message_,100,166,25,theme::kTextDim,Align::Left,busy_?1420:1700);
        if(busy_)r.draw_text("Working…",1760,166,25,theme::kTextDim,Align::Right);
        if(!ready_||smart_){r.draw_text(smart_?"Smart or unverified playlists are read-only":busy_?"Loading playlist…":"Press OK to refresh",960,470,34,theme::kTextDim,Align::Center);return;}
        for(int i=first_;i<std::min(count(),first_+page);++i){
            Rect rc{100,220+(i-first_)*90,1720,80};bool f=mode_==Mode::List&&i==focus_;
            draw_list_surface(r,rc,f);auto ink=f?theme::kAccentText:theme::kText;auto dim=f?theme::kAccentText:theme::kTextDim;
            const int start=adding_?1:2;
            if(i<start){r.draw_text(adding_?"+  Create new playlist":i==0?"Rename playlist":"Delete playlist",rc.x+28,rc.y+22,30,ink);}
            else{const auto& item=rows_[i-start];auto art=ctx_.artwork(item,item.card_image(),72,108,108);if(art)r.draw_texture_rounded(art,{rc.x+10,rc.y+5,46,70},5);if(!adding_)r.draw_text(std::to_string(i-start+1),rc.x+76,rc.y+23,26,dim);r.draw_text(item_title(item),rc.x+(adding_?78:146),rc.y+9,29,ink,Align::Left,1450);r.draw_text(adding_?"Add to playlist":item_subtitle(item),rc.x+(adding_?78:146),rc.y+43,22,dim,Align::Left,1450);}
            if(mode_==Mode::List)add_hit(rc,i);
        }
        draw_scrollbar(r,{1832,220,5,page*90-10},count(),page,first_);
        r.draw_text("OK: Select   ·   Green: Refresh   ·   Back: Return",100,1008,25,theme::kTextDim);
        r.draw_text(std::to_string(focus_+1)+" / "+std::to_string(count()),1820,1008,24,theme::kTextDim,Align::Right);
        if(mode_==Mode::List)return;
        hits_.clear();r.fill_rect({0,0,kScreenW,kScreenH},theme::kOverlay);
        if(mode_==Mode::Name){
            draw_panel(r,{310,170,1300,740});r.draw_text(edit_.action==A::Create?"Create playlist":"Rename playlist",360,210,39,theme::kText);
            r.fill_round_rect({360,285,1200,76},12,theme::kPanelLight);r.draw_text(draft_.empty()?"Playlist name":draft_,385,302,35,draft_.empty()?theme::kTextDim:theme::kText,Align::Left,1140);
            if(!message_.empty())r.draw_text(message_,360,372,24,theme::kTextDim,Align::Left,1200);
            for(int i=keyboard()?0:40;i<42;++i){Rect rc=i<40?Rect{360+(i%10)*120,420+(i/10)*90,110,76}:Rect{360+(i-40)*610,795,590,70};draw_button(r,rc,key_label(i),key_==i);add_hit(rc,10000+i);}
        }else if(mode_==Mode::Confirm){
            draw_panel(r,{420,350,1080,360});r.draw_text(confirmation(),960,400,34,theme::kText,Align::Center,980);
            r.draw_text(edit_.action==A::Delete||edit_.action==A::Remove?"Media files will not be removed from your library.":"This will update the server playlist.",960,485,26,theme::kTextDim,Align::Center,980);
            for(int i=0;i<2;++i){Rect rc{470+i*500,590,480,72};draw_button(r,rc,i==0?"Cancel":"Yes",modal_==i);add_hit(rc,11000+i);}
        }else{
            draw_panel(r,{530,300,860,140+int(actions_.size())*90});r.draw_text("Playlist entry",570,332,36,theme::kText);
            for(int i=0;i<int(actions_.size());++i){Rect rc{570,410+i*90,780,76};draw_button(r,rc,actions_[i].first,modal_==i);add_hit(rc,11000+i);}
        }
    }
};
}
std::unique_ptr<ui::Screen> playlist_editor(AppContext& c,provider::MediaItem target,bool adding,bool from_contents){return std::make_unique<PlaylistEditor>(c,std::move(target),adding,from_contents);}
}
