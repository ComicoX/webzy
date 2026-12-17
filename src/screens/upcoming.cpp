// SPDX-License-Identifier: GPL-3.0-or-later
#include "screens/screens.h"
#include "provider/upcoming.h"
#include "plex/artwork.h"
#include "ui/widgets.h"

namespace screens {
using namespace ui;
namespace {
namespace uc=provider::upcoming;
class UpcomingScreen final:public Screen {
public:
    explicit UpcomingScreen(AppContext& ctx):Screen(ctx){}
    bool allows_screensaver() const override {return true;}
    ~UpcomingScreen() override{cancel_->store(true);}
    void on_enter() override{load();}
    void on_resume() override{if(!current()||from_!=uc::today())load();}
    void update(int) override{if(!current())load();}
    void on_key(Key k) override{
        if(k==Key::Back){ctx_.nav.pop();return;}
        if(k==Key::Green){load();return;}
        if(k==Key::Yellow){type_=(type_+1)%3;rebuild(false);return;}
        if(focus_<0){
            if(k==Key::Left)focus_=std::max(-3,focus_-1);
            else if(k==Key::Right)focus_=std::min(-1,focus_+1);
            else if(k==Key::Down&&!visible_.empty())focus_=selected_;
            else if(k==Key::Ok){if(focus_==-3){range_=(range_+1)%3;rebuild(false);}else if(focus_==-2){type_=(type_+1)%3;rebuild(false);}else load();}
            return;
        }
        if(k==Key::Up){if(selected_==0)focus_=-3;else select(selected_-1);}
        else if(k==Key::Down)select(selected_+1);
        else if(k==Key::Forward)select(selected_+7);
        else if(k==Key::Rewind)select(selected_-7);
        else if(k==Key::Ok&&!visible_.empty()&&current()){
            const auto& e=data_.events[visible_[selected_]];
            if(e.media.ref().valid()&&ctx_.providers.find(e.media.source))ctx_.nav.push(std::make_unique<DetailScreen>(ctx_,e.media));
            else if(e.cloud&&plex_&&e.media.source.legacy_plex()&&!e.media.rating_key.empty())ctx_.nav.push(std::make_unique<CatalogScreen>(ctx_,e.media));
        }
    }
    void focus_hit(int id) override{if(id<3)focus_=id-3;else if(id-3<int(visible_.size()))select(id-3);}
    void draw(IRenderer& r) override{
        draw_background(r);draw_header(r,"Upcoming",ctx_.auth.profile_name);
        const std::string ranges[]={"Next 7 days","Next 30 days","Next 90 days"};const std::string types[]={"All releases","Movies","TV shows / episodes"};
        const std::string labels[]={ranges[range_],types[type_],"Refresh"};
        for(int n=0;n<3;++n){Rect rc{80+n*350,130,330,64};draw_button(r,rc,labels[n],focus_==n-3);add_hit(rc,n);}
        r.draw_text("Release / air dates · not download dates",80,207,24,theme::kTextDim);
        if(!warning_.empty())r.draw_text(warning_,80,242,22,theme::kAccent,Align::Left,1760);
        if(visible_.empty())r.draw_text(pending_?"Loading upcoming releases…":"No known releases in this period",960,475,36,theme::kTextDim,Align::Center,1700);
        for(int row=first_;row<std::min(first_+7,int(visible_.size()));++row){
            const auto& e=data_.events[visible_[row]];const Rect rc{80,292+(row-first_)*94,1070,86};const bool focus=focus_==row;
            draw_list_surface(r,rc,focus);
            const auto color=focus?theme::kAccentText:theme::kText;const auto dim=focus?theme::kAccentText:theme::kTextDim;
            r.draw_text(e.day==from_?"Today":e.day,rc.x+18,rc.y+24,26,dim,Align::Left,165);
            r.draw_text(e.media.pretty_title(),rc.x+195,rc.y+10,29,color,Align::Left,840);
            auto line=uc::label(e);if(!e.episode_title.empty())line+=" · "+e.episode_title;
            r.draw_text(line,rc.x+195,rc.y+48,24,dim,Align::Left,840);add_hit(rc,row+3);
        }
        draw_scrollbar(r,{1161,292,5,7*94-8},int(visible_.size()),7,first_);
        if(!visible_.empty()){
            draw_panel(r,{1180,278,660,690});
            const auto& e=data_.events[visible_[selected_]];int x=1204,y=302;
            int tex=0;if(e.media.ref().valid())tex=ctx_.artwork(e.media,e.media.card_image(),160,240,240);else if(e.cloud)tex=ctx_.images.get(plex::cloud_artwork(e.media.card_image(),token_),240);
            if(tex){r.draw_texture_rounded(tex,{x,y,160,240},12);x+=184;}
            const int w=1816-x;
            for(const auto& line:wrap_text(r,e.media.pretty_title(),34,w,3)){r.draw_text(line,x,y,34,theme::kText,Align::Left,w);y+=40;}
            r.draw_text(e.day,x,y+12,26,theme::kTextDim,Align::Left,w);r.draw_text(uc::label(e),x,y+48,25,theme::kAccent,Align::Left,w);
            y=std::max(562,y+90);x=1204;
            if(!e.episode_title.empty()){for(const auto& line:wrap_text(r,e.episode_title,28,612,2)){r.draw_text(line,x,y,28,theme::kText,Align::Left,612);y+=35;}}
            std::string sources="Source: ";for(const auto& s:e.sources){if(sources!="Source: ")sources+=" / ";sources+=s;}
            r.draw_text(sources,x,y+10,23,theme::kTextDim,Align::Left,612);y+=48;
            for(const auto& line:wrap_text(r,e.summary,25,612,std::max(0,(928-y)/32))){r.draw_text(line,x,y,25,theme::kText,Align::Left,612);y+=32;}
            if(e.media.ref().valid()||e.cloud)r.draw_text("OK: Open title details",x,934,23,theme::kTextDim);
            r.draw_text(std::to_string(selected_+1)+" / "+std::to_string(visible_.size()),80,978,24,theme::kTextDim);
        }
        r.draw_text("Green: Refresh     Yellow: Change type     Back: Return",80,1031,23,theme::kTextDim);
    }
private:
    bool current()const{return plex_==ctx_.catalog()&&emby_==ctx_.catalog(provider::Kind::Emby)&&token_==ctx_.auth.token&&profile_==ctx_.selected_settings_profile()&&admin_==ctx_.settings_admin();}
    void select(int n){if(visible_.empty()){focus_=-3;return;}selected_=std::clamp(n,0,int(visible_.size())-1);focus_=selected_;first_=std::clamp(first_,std::max(0,selected_-6),selected_);}
    void rebuild(bool retain){
        std::optional<uc::Event> previous;if(retain&&selected_>=0&&selected_<int(visible_.size()))previous=data_.events[visible_[selected_]];
        uc::Result merged;for(auto& [name,result]:parts_){(void)name;for(const auto& event:result.events)uc::add(merged,event,from_,to_);merged.incomplete|=result.incomplete;}uc::sort(merged);data_=std::move(merged);
        visible_.clear();const int days[]={7,30,90};const auto end=uc::plus_days(from_,days[range_]-1);
        for(size_t i=0;i<data_.events.size();++i){const auto& e=data_.events[i];if(e.day>end||(type_==1&&!uc::movie(e))||(type_==2&&uc::movie(e)))continue;visible_.push_back(i);}
        const int old_focus=focus_;selected_=0;first_=0;
        if(previous){for(size_t n=0;n<visible_.size();++n)if(uc::same_event(*previous,data_.events[visible_[n]])){selected_=int(n);break;}}
        select(selected_);if(old_focus<0)focus_=old_focus;
        warning_.clear();for(const auto& [name,result]:parts_)if(result.incomplete){if(!warning_.empty())warning_+=" · ";warning_+=name+" partial/unavailable";}
        if(pending_){if(!warning_.empty())warning_+=" · ";warning_+="Loading more sources…";}
    }
    void load(){
        cancel_->store(true);cancel_=std::make_shared<std::atomic_bool>(false);auto cancel=cancel_;auto stop=[cancel]{return cancel->load();};
        plex_=ctx_.catalog();emby_=ctx_.catalog(provider::Kind::Emby);token_=ctx_.auth.token;profile_=ctx_.selected_settings_profile();admin_=ctx_.settings_admin();
        parts_.clear();data_={};visible_.clear();selected_=first_=0;focus_=-3;pending_=0;from_=uc::today();to_=uc::plus_days(from_,89);
        const auto from=from_,to=to_;auto* http=&ctx_.http;
        auto start=[&](std::string name,std::function<uc::Result()> work){++pending_;ctx_.exec.async<uc::Result>(std::move(work),[this,name=std::move(name),cancel](auto result){if(cancel!=cancel_||cancel->load()||!current())return;--pending_;parts_.insert_or_assign(name,std::move(result));rebuild(true);},life_);};
        if(plex_&&!token_.empty())start("Plex",[tv=ctx_.tv,token=token_,catalog=plex_,from,to,stop]()mutable{return uc::plex_dates(tv,token,catalog,from,to,stop);});
        if(emby_)start("Emby",[catalog=emby_,from,to,stop]{return uc::emby_dates(catalog,from,to,stop);});
        if(admin_&&!profile_.empty())for(auto service:{arr::Service::Sonarr,arr::Service::Radarr,arr::Service::Seerr}){
            const auto c=arr::load(ctx_.storage,profile_,service);if(!c.configured())continue;
            if(service==arr::Service::Seerr)start("Seerr",[http,c,from,to,stop]{return uc::seerr_dates(*http,c,from,to,stop);});
            else start(service==arr::Service::Sonarr?"Sonarr":"Radarr",[http,service,c,from,to,stop]{return uc::arr_dates(*http,service,c,from,to,stop);});
        }
        rebuild(false);
    }
    std::shared_ptr<provider::Catalog> plex_,emby_;
    std::string token_,profile_,from_,to_,warning_;
    bool admin_=false;
    std::shared_ptr<std::atomic_bool> cancel_=std::make_shared<std::atomic_bool>(false);
    std::map<std::string,uc::Result> parts_;uc::Result data_;std::vector<size_t> visible_;
    int range_=1,type_=0,focus_=-3,selected_=0,first_=0,pending_=0;
};
}
std::unique_ptr<ui::Screen> upcoming_screen(AppContext& ctx){return std::make_unique<UpcomingScreen>(ctx);}
}
