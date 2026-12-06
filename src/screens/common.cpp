#include "screens/screens.h"
#include "ui/widgets.h"
#include <algorithm>
#include <cmath>

namespace screens {
void draw_network_advice(ui::IRenderer& r,const app::NetworkAdvisor& advisor){
    if(!advisor.visible())return;
    const ui::Rect rc{460,105,1000,112};
    r.fill_round_rect(rc,18,{34,40,48,225});
    r.draw_text(advisor.headline(),rc.x+24,rc.y+16,31,ui::theme::kAccent,ui::Align::Left,rc.w-48);
    r.draw_text(advisor.detail(),rc.x+24,rc.y+61,25,ui::theme::kText,ui::Align::Left,rc.w-48);
}


std::string item_title(const plex::MediaItem& it) {
    return (it.type == "episode" && !it.grandparent_title.empty()&&!util::looks_like_media_filename(it.grandparent_title)) ? it.grandparent_title : it.pretty_title();
}

std::string item_subtitle(const plex::MediaItem& it) {
    if (it.type == "episode") {
        std::string subtitle = "S";
        subtitle += std::to_string(it.parent_index);
        subtitle += "E";
        subtitle += std::to_string(it.index);
        subtitle += "  ";
        subtitle += it.pretty_title();
        return subtitle;
    }
    if (it.type == "playlist" || it.type == "collection") return it.leaf_count>0?std::to_string(it.leaf_count)+" items":std::string();
    if (it.type == "movie") {auto year=it.year>0?std::to_string(it.year):std::string{};return it.edition_title.empty()?year:it.edition_title+(year.empty()?"":" · "+year);}
    if (it.type == "season" && it.leaf_count > 0) return std::to_string(it.leaf_count) + " episodes";
    if (it.type == "show" && it.leaf_count > 0) return std::to_string(it.leaf_count) + " episodes";
    return {};
}

std::string item_ratings(const plex::MediaItem& it,bool include_personal) {
    std::string ratings;
    auto score=[&](double v,const std::string& source,std::string label){
        if(!std::isfinite(v)||v<0||v>10)return;
        const bool rt=source.find("rottentomatoes")!=std::string::npos;
        if(rt)label="Rotten Tomatoes "+label;
        else if(source.find("imdb")!=std::string::npos)label="IMDb";
        else if(source.find("themoviedb")!=std::string::npos||source.find("tmdb")!=std::string::npos)label="TMDb";
        else if(source.find("thetvdb")!=std::string::npos||source.find("tvdb")!=std::string::npos)label="TVDB";
        if(!ratings.empty())ratings+="   |   ";
        int n=int(std::lround(v*10));
        ratings+=label+" "+(rt?std::to_string(n)+"%":std::to_string(n/10)+"."+std::to_string(n%10)+"/10");
    };
    score(it.rating,it.rating_image,"Critic");score(it.audience_rating,it.audience_rating_image,"Audience");if(include_personal)score(it.user_rating,"","Your rating");
    return ratings;
}

double item_progress(const plex::MediaItem& it) {
    if (it.duration_ms > 0 && it.view_offset_ms > 0) return static_cast<double>(it.view_offset_ms) / static_cast<double>(it.duration_ms);
    return -1.0;
}

// The room controls look and behave the same for both playback providers.
std::vector<RoomAction> room_actions(AppContext& ctx,std::function<void()> close,std::function<void()> leave){
    std::vector<RoomAction> a{{"Close panel",std::move(close)}};
    if(!ctx.watch)return a;
    auto* w=ctx.watch.get();auto* p=&w->party();
    a.push_back({"Leave room",[w,leave=std::move(leave)]{w->leave();leave();}});
    if(!p->room()||!p->is_host()||p->connection()!=owp::ConnState::Connected)return a;
    auto cmd=[w](std::string e){w->error=std::move(e);};
    a.push_back({p->room()->locked?"Unlock room":"Lock room",[p,cmd]{cmd(p->lock(!p->room()->locked));}});
    a.push_back({p->room()->everyone_controls?"Host controls":"Shared controls",[p,cmd]{cmd(p->set_control(!p->room()->everyone_controls));}});
    for(const auto& peer:p->room()->participants)if(peer.peer_id!=p->peer_id()){
        a.push_back({"Transfer host: "+peer.name,[p,cmd,id=peer.peer_id]{cmd(p->transfer_host(id));}});
        a.push_back({"Remove: "+peer.name,[p,cmd,id=peer.peer_id]{cmd(p->kick(id));}});
    }
    a.push_back({"End room",[p,cmd]{cmd(p->end());}});return a;
}
void draw_room_panel(AppContext& ctx,ui::IRenderer& r,int& focus,const std::vector<RoomAction>& a,const std::function<void(ui::Rect,int)>& hit){
    using namespace ui;
    if(!ctx.watch||a.empty())return;
    r.fill_rect({0,0,kScreenW,kScreenH},{0,0,0,165});r.fill_round_rect({160,100,1600,880},24,theme::kPanel);
    auto& p=ctx.watch->party();r.draw_text("Watch Together - "+p.code(),200,145,42,theme::kAccent);
    if(p.room()){int y=240;for(auto& peer:p.room()->participants){
        if(y>870)break;
        std::string state=peer.player==owp::PlayerState::Ready?"Ready":peer.player==owp::PlayerState::Loading?"Loading":peer.player==owp::PlayerState::Buffering?"Buffering":"Idle";
        r.draw_text(peer.name+(peer.host?" [Host]":"")+" - "+(peer.connected?state:"Disconnected"),200,y,30,theme::kText,Align::Left,710);y+=55;
    }}
    focus=std::clamp(focus,0,static_cast<int>(a.size())-1);int first=std::max(0,focus-7);
    for(int i=first;i<static_cast<int>(a.size())&&i<first+8;++i){Rect rc{945,220+(i-first)*84,760,74};draw_button(r,rc,a[i].label,focus==i);hit(rc,room_action_hit+i);}
    r.draw_text("Blue / Back: close panel",200,920,26,theme::kTextDim);
}

}  // namespace screens
