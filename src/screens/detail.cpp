#include <algorithm>

#include "screens/screens.h"
#include "plex/resume_selection.h"
#include "ui/widgets.h"
#include "util/log.h"
#include "util/strutil.h"

namespace screens {
using namespace ui;

namespace {
constexpr int kPosterW = 360, kPosterH = 540, kPosterY = 170;
constexpr int kKidW = 160, kKidH = 208, kKidGap = 28, kKidsY = 760;
void check_icon(IRenderer& r,int cx,int cy,Color ink){
    for(int j=0;j<12;++j)r.fill_round_rect({cx-20+j,cy+j-3,6,6},2,ink);
    for(int j=0;j<24;++j)r.fill_round_rect({cx-9+j,cy+8-j,6,6},2,ink);
}
}  // namespace

std::vector<DetailScreen::Button> DetailScreen::buttons() const {
    std::vector<Button> b;
    if (!item_.playable()) {
        if (loaded_) b.push_back({item_.watched() ? "Mark as unwatched" : "Mark as watched", 0, true});
        if(loaded_&&item_.type=="show"&&(!item_.guids.empty()||!item_.guid.empty()||!cloud_key_.empty()))b.push_back({!watchlist_known_?"Watchlist …":watchlisted_?"Remove from Watchlist":"Add to Watchlist",0,false,true});
        return b;
    }
    const bool resumable = item_.view_offset_ms > 0 && (item_.duration_ms == 0 || item_.view_offset_ms < item_.duration_ms * 95 / 100);
    if (resumable) {
        b.push_back({"Resume from " + util::format_clock(item_.view_offset_ms), item_.view_offset_ms, false});
        b.push_back({"Start over", 0, false});
    } else {
        b.push_back({"Play", 0, false});
    }
    b.push_back({item_.watched() ? "Mark unwatched" : "Mark watched", 0, true});
    if(loaded_&&item_.type=="movie"&&(!item_.guids.empty()||!item_.guid.empty()||!cloud_key_.empty()))b.push_back({!watchlist_known_?"Watchlist …":watchlisted_?"Remove from Watchlist":"Add to Watchlist",0,false,true});
    return b;
}

std::vector<int> DetailScreen::shelves() const {std::vector<int> s;if(!children_.empty())s.push_back(0);if(!item_.people.empty())s.push_back(1);if(!item_.extras.empty())s.push_back(2);if(!related_.empty())s.push_back(3);return s;}
int DetailScreen::shelf_count() const {return int(shelf_==0?children_.size():shelf_==1?item_.people.size():shelf_==2?item_.extras.size():related_.size());}
void DetailScreen::select_shelf(int s){shelf_indices_[shelf_]=kids_.index();shelf_=s;kids_.set_count(shelf_count());kids_.set_index(shelf_indices_[shelf_]);in_children_=true;}
void DetailScreen::open_selected(){int i=kids_.index();if(i<0||i>=shelf_count())return;if(shelf_==1)ctx_.nav.push(std::make_unique<DetailScreen>(ctx_,item_.people[i]));else ctx_.nav.push(std::make_unique<DetailScreen>(ctx_,(shelf_==0?children_:shelf_==2?item_.extras:related_)[i],std::nullopt,shelf_==0?preferred_episode_:std::string{}));}
void DetailScreen::load() {
    if(person_){if(loaded_)return;auto srv=ctx_.server;auto p=*person_;ctx_.exec.async<util::Result<std::vector<plex::MediaItem>>>([srv,p]{return srv->person_items(p);},[this](auto r){loaded_=true;if(r){children_=std::move(*r);select_shelf(0);}else error_=r.error;},life_);return;}
    auto srv = ctx_.server;
    const std::string key = item_.rating_key;
    ctx_.exec.async<util::Result<plex::MediaItem>>(
        [srv, key] { return srv->metadata(key,{},true); },
        [this](util::Result<plex::MediaItem> r) {
            if (!r) { error_ = r.error; return; }
            loaded_ = true;
            error_.clear();
            if(r->thumb.empty())r->thumb=item_.thumb;
            if(r->art.empty())r->art=item_.art;
            if(r->grandparent_thumb.empty())r->grandparent_thumb=item_.grandparent_thumb;
            if(r->extras.empty()&&extras_loaded_)r->extras=item_.extras;
            item_ = *r;
            std::erase_if(item_.extras,[&](const auto& i){return !i.playable()||i.rating_key.empty()||i.rating_key==item_.rating_key||i.rating_key.find_first_not_of("0123456789")!=std::string::npos;});
            if(!extras_loaded_&&(item_.type=="movie"||item_.type=="show")){extras_loaded_=true;if(item_.extras.empty()){auto srv=ctx_.server;auto key=item_.rating_key;ctx_.exec.async<util::Result<std::vector<plex::MediaItem>>>([srv,key]{return srv->extras(key);},[this](auto extras){if(extras)item_.extras=std::move(*extras);},life_);}}
            if(!related_loaded_&&(item_.type=="movie"||item_.type=="show")){related_loaded_=true;auto srv=ctx_.server;auto key=item_.rating_key;ctx_.exec.async<util::Result<std::vector<plex::MediaItem>>>([srv,key]{return srv->related(key);},[this](auto r){if(r)related_=std::move(*r);},life_);}
            if((item_.type=="movie"||item_.type=="show")&&(!item_.guids.empty()||!item_.guid.empty()||!cloud_key_.empty())&&!watchlist_busy_&&!watchlist_known_){
                auto tv=ctx_.tv;auto token=ctx_.auth.token;auto item=item_;
                watchlist_busy_=true;
                ctx_.exec.async<util::Result<plex::MediaItem>>([tv,token,item]()mutable{auto m=tv.discover_match(token,item);if(m&&!m->watchlist_known){auto state=tv.watchlist_contains(token,m->rating_key);if(state){m->watchlisted=*state;m->watchlist_known=true;}}return m;},[this](auto m){watchlist_busy_=false;if(m){cloud_key_=m->rating_key;watchlisted_=m->watchlisted;watchlist_known_=m->watchlist_known;}},life_);
            }
            if (item_.has_children() && !kids_pending_) {
                kids_pending_=true;
                auto srv2=ctx_.server;const auto key=item_.rating_key;const bool show=item_.type=="show";
                using ChildrenResult=std::pair<util::Result<std::vector<plex::MediaItem>>,std::vector<plex::MediaItem>>;
                ctx_.exec.async<ChildrenResult>([srv2,key,show]{
                    auto children=srv2->children(key);std::vector<plex::MediaItem> episodes;
                    if(children&&show){auto leaves=srv2->episodes(key);if(leaves)episodes=std::move(*leaves);}
                    return ChildrenResult{std::move(children),std::move(episodes)};
                },[this](ChildrenResult result){
                    kids_pending_=false;auto& c=result.first;
                    if(!c){error_=c.error;return;}
                    const bool first=!kids_loaded_;kids_loaded_=true;
                    std::string old_key;if(shelf_==0&&kids_.index()<int(children_.size()))old_key=children_[kids_.index()].rating_key;
                    children_=std::move(*c);
                    if(shelf_==0)kids_.set_count(int(children_.size()));
                    if(first&&!shelf_interacted_&&!children_.empty())select_shelf(0);
                    if(!first&&shelf_!=0)return; // keep focus on cast/extras/related when returning
                    if(first&&shelf_interacted_)return;
                    int best=-1;
                    if(item_.type=="show"){
                        const int episode=plex::preferred_episode_index(result.second);
                        if(episode>=0){const auto& e=result.second[episode];for(int i=0;i<int(children_.size());++i){if(children_[i].rating_key==e.parent_rating_key||(e.parent_rating_key.empty()&&children_[i].index==e.parent_index)){best=i;preferred_episode_=e.rating_key;break;}}}
                        if(best<0)for(int i=0;i<int(children_.size());++i)if(!children_[i].watched()&&children_[i].index!=0){best=i;break;}
                    }else if(item_.type=="season"){
                        best=plex::preferred_episode_index(children_);
                        if(first)for(int i=0;i<int(children_.size());++i)if(!preferred_episode_.empty()&&children_[i].rating_key==preferred_episode_&&!children_[i].watched()){best=i;break;}
                    }
                    if(best<0&&!old_key.empty())for(int i=0;i<int(children_.size());++i)if(children_[i].rating_key==old_key){best=i;break;}
                    if(best>=0&&shelf_==0){kids_.set_index(best);shelf_indices_[0]=best;}
                },life_);
            }
        },
        life_);
}

void DetailScreen::toggle_watched() {
    if (!loaded_) return;
    auto srv = ctx_.server;
    const std::string key = item_.rating_key;
    const bool was_watched = item_.watched();
    WLOG_I("mark %s: %s", was_watched ? "unwatched" : "watched", key.c_str());
    ctx_.exec.async<util::Result<bool>>(
        [srv, key, was_watched] { return was_watched ? srv->mark_unwatched(key) : srv->mark_watched(key); },
        [this](util::Result<bool> r) {
            if (!r) { error_ = "Could not update watched state: " + r.error; return; }
            error_.clear();
            load();  // refresh the item (and its children's counts) from the server
        },
        life_);
}

void DetailScreen::update_watchlist(bool add){
    if(watchlist_busy_)return;
    watchlist_busy_=true;hint_="Updating Watchlist...";error_.clear();
    auto tv=ctx_.tv;auto token=ctx_.auth.token;auto key=cloud_key_;
    ctx_.exec.async<util::Result<bool>>([tv,token,key,add]()mutable{return tv.set_watchlist(token,key,add);},[this,add](auto r){watchlist_busy_=false;if(r)watchlisted_=add;hint_=r?(add?"Added to Watchlist":"Removed from Watchlist"):r.error;},life_);
}
void DetailScreen::on_key(Key k) {
    if (k == Key::Back) { ctx_.nav.pop(); return; }
    shelf_interacted_=true;
    if(person_){if(k==Key::Left)kids_.set_index(kids_.index()-1);else if(k==Key::Right)kids_.set_index(kids_.index()+1);else if(k==Key::Up)kids_.set_index(kids_.index()-7);else if(k==Key::Down)kids_.set_index(kids_.index()+7);else if(k==Key::Ok)open_selected();return;}
    const auto btns = buttons();
    if (in_children_) {
        kids_.set_count(shelf_count());
        if (k == Key::Left) kids_.move(Dir::Left);
        else if (k == Key::Right) kids_.move(Dir::Right);
        else if(k==Key::Up||k==Key::Down){auto s=shelves();auto it=std::find(s.begin(),s.end(),shelf_);if(it!=s.end()){if(k==Key::Down&&std::next(it)!=s.end())select_shelf(*std::next(it));else if(k==Key::Up){if(it!=s.begin())select_shelf(*std::prev(it));else if(!btns.empty())in_children_=false;}}}
        else if(k==Key::Ok)open_selected();
        return;
    }
    if (k == Key::Left) button_ = std::max(0, button_ - 1);
    else if (k == Key::Right) button_ = std::max(0,std::min(static_cast<int>(btns.size()) - 1, button_ + 1));
    else if (k == Key::Down && !shelves().empty()) select_shelf(shelves().front());
    else if (k == Key::Ok && button_ >=0 && button_ < static_cast<int>(btns.size())) {
        if (btns[button_].watchlist) {if(watchlist_known_)update_watchlist(!watchlisted_);else hint_="Watchlist state unavailable";return;}
        if (btns[button_].toggle_watched) { toggle_watched(); return; }
        if (!loaded_) { hint_ = "Still loading, try again in a moment"; WLOG_W("play pressed before metadata arrived"); return; }
        if (item_.parts.empty()) {
            error_ = "The server returned no playable file for this item";
            WLOG_W("no media parts for ratingKey %s", item_.rating_key.c_str());
            return;
        }
        WLOG_I("play ratingKey=%s start=%lldms duration=%lldms", item_.rating_key.c_str(), (long long)btns[button_].start_ms, (long long)item_.duration_ms);
        hint_.clear();
        ctx_.nav.push(std::make_unique<PlayerScreen>(ctx_, item_, btns[button_].start_ms));
    }
}

bool DetailScreen::on_pointer_click(int x,int y){return Screen::on_pointer_click(x,y);}
void DetailScreen::focus_hit(int id) {
    if(id>=1000){
        int section=person_?0:(id-1000)/1000,index=person_?id-1000:(id-1000)%1000;
        if(section<0||section>3)return;
        auto available=shelves();if(std::find(available.begin(),available.end(),section)==available.end())return;
        shelf_interacted_=true;if(shelf_!=section)select_shelf(section);
        if(index>=0&&index<shelf_count()){in_children_=true;kids_.set_count(shelf_count());kids_.set_index(index);}
    }else if(id>=0&&id<int(buttons().size())){shelf_interacted_=true;in_children_=false;button_=id;}
}

void DetailScreen::draw_shelf(IRenderer& r,int section,int y){
    const std::string label=section==0?(item_.type=="show"?"Seasons":"Episodes"):section==1?"Cast & Crew":section==2?"Extras":"Related Movies & TV Shows";
    const int count=section==0?int(children_.size()):section==1?int(item_.people.size()):section==2?int(item_.extras.size()):int(related_.size());
    if(count<=0)return;
    const int selected=std::clamp(section==shelf_?kids_.index():shelf_indices_[section],0,count-1);
    r.draw_text(label,kMargin,y-50,32,theme::kText);
    r.draw_text(std::to_string(selected+1)+" / "+std::to_string(count),kScreenW-kMargin,y-44,22,theme::kTextDim,Align::Right);
    const int cardW=section==2?330:kKidW,cardH=section==2?186:kKidH;
    const int visible=(kScreenW-2*kMargin+kKidGap)/(cardW+kKidGap);
    const int first=std::max(0,selected-visible+1);
    for(int i=first;i<std::min(count,first+visible)&&i<1000;++i){
        Rect rc{kMargin+(i-first)*(cardW+kKidGap),y,cardW,cardH};
        const bool focused=in_children_&&section==shelf_&&i==selected;
        if(section==1){const auto& p=item_.people[i];draw_card(r,rc,ctx_.images.get(ctx_.server->image_url(p.thumb,kKidW*2,kKidH*2)),p.name,p.role,focused,0,{},20);}
        else if(section==2){const auto& c=item_.extras[i];draw_wide_card(r,rc,ctx_.images.get(ctx_.server->image_url(c.landscape_image(),660,372)),c.title,{},focused,item_progress(c));}
        else{const auto& c=(section==0?children_:related_)[i];draw_card(r,rc,ctx_.images.get(ctx_.server->image_url(c.thumb,kKidW*2,kKidH*2)),c.type=="episode"?"E"+std::to_string(c.index)+"  "+c.title:c.title,{},focused,item_progress(c),{c.watched(),c.unwatched_count()});}
        add_hit({rc.x,rc.y,rc.w,rc.h+64},1000+section*1000+i);
    }
}

void DetailScreen::draw(IRenderer& r) {
    draw_background(r);
    if(person_){draw_header(r,person_->name,"Cast & Crew");r.draw_text(loaded_?(children_.empty()?"No matching library titles":"Movies & TV Shows"):"Loading library titles…",kMargin,150,36,theme::kText);if(!error_.empty())r.draw_text(error_,kMargin,210,26,theme::kTextDim);const int cols=7,first=std::max(0,kids_.index()/cols-1)*cols;for(int i=first;i<std::min(int(children_.size()),first+cols*2);++i){auto& c=children_[i];Rect rc{kMargin+(i-first)%cols*250,240+(i-first)/cols*400,180,270};draw_card(r,rc,ctx_.images.get(ctx_.server->image_url(c.thumb,360,540)),c.title,{},i==kids_.index(),item_progress(c),{});add_hit(rc,1000+i);}return;}
    const auto available=shelves();
    auto focused_shelf=std::find(available.begin(),available.end(),shelf_);
    if(in_children_&&focused_shelf!=available.end()&&focused_shelf!=available.begin()){
        draw_header(r,item_title(item_),"Details");
        r.draw_text("Up to return to overview  ·  Left / Right to browse",kMargin,155,26,theme::kTextDim);
        const int first=std::max(0,int(focused_shelf-available.begin())-1);
        for(int j=first;j<std::min(first+2,int(available.size()));++j)draw_shelf(r,available[j],290+(j-first)*375);
        return;
    }
    if (!item_.art.empty()||!item_.thumb.empty()) {
        const int art = ctx_.images.get(ctx_.server->image_url(item_.art.empty()?item_.thumb:item_.art, 1600, 900),1280);
        if (art) {
            r.draw_texture_cover(art, {0, 0, kScreenW, kScreenH});
            r.fill_rect({0, 0, kScreenW, kScreenH}, {6, 8, 14, 190});
            r.fill_gradient({0, kScreenH / 2, kScreenW, kScreenH / 2}, {6, 8, 14, 0}, {6, 8, 14, 255});
        }
    }
    const int tex = ctx_.images.get(ctx_.server->image_url(item_.thumb.empty() ? item_.grandparent_thumb : item_.thumb, kPosterW*2, kPosterH*2));
    r.fill_round_rect({kMargin + 6, kPosterY + 12, kPosterW, kPosterH}, 12, theme::kShadow);
    r.fill_round_rect({kMargin, kPosterY, kPosterW, kPosterH}, 12, theme::kPanel);
    if (tex) r.draw_texture_cover(tex, {kMargin + 2, kPosterY + 2, kPosterW - 4, kPosterH - 4});


    if(item_.watched()){r.fill_round_rect({kMargin+kPosterW-64,kPosterY+14,50,50},25,theme::kGreen);check_icon(r,kMargin+kPosterW-39,kPosterY+39,theme::kText);}
    const int x = kMargin + kPosterW + 60, w = kScreenW - x - kMargin;
    r.draw_text(item_title(item_), x, kPosterY, 60, theme::kText, Align::Left, w);
    std::string meta = item_.type == "episode" ? item_subtitle(item_) : std::string();
    auto add = [&](const std::string& s) { if (!s.empty()) meta += (meta.empty() ? "" : "   |   ") + s; };
    if (item_.type != "episode" && item_.year > 0) add(std::to_string(item_.year));
    add(item_.content_rating);
    
    if (item_.duration_ms > 0) add(std::to_string(item_.duration_ms / 60000) + " min");

    r.draw_text(meta, x, kPosterY + 84, 30, theme::kTextDim, Align::Left, w);

    int y = kPosterY + 125;
    std::string technical;for(const auto& v:{item_.video_resolution,item_.audio_codec,item_.hdr})if(!v.empty())technical+=(technical.empty()?"":"  ·  ")+v;
    if(!technical.empty()){r.draw_text(technical,x,y,20,theme::kTextDim,Align::Left,w);y+=27;}
    std::string tags;for(const auto& g:item_.genres){if(!tags.empty())tags+="  ·  ";tags+=g;}
    for(const auto& line:wrap_text(r,tags,25,w,3)){r.draw_text(line,x,y,25,theme::kTextDim,Align::Left,w);y+=31;}
    const auto ratings=item_ratings(item_);
    if(!ratings.empty()){r.draw_text(ratings,x,y,25,theme::kAccent,Align::Left,w);y+=34;}y+=10;
    for (const auto& l : wrap_text(r, item_.summary, 30, w, std::max(1,(kPosterY+kPosterH-100-y)/40))) { r.draw_text(l, x, y, 30, theme::kText); y += 40; }

    const auto btns = buttons();
    int bx = x;
    for (size_t i = 0; i < btns.size(); ++i) {
        const int bw = (btns[i].watchlist||btns[i].toggle_watched||btns[i].label=="Start over")?90:std::min((w-24*std::max(0,static_cast<int>(btns.size())-1))/std::max(1,static_cast<int>(btns.size())),std::max(220, r.text_width(btns[i].label, 34) + 80));
        if(btns[i].watchlist){
            bool focus=!in_children_&&int(i)==button_;auto ink=focus?theme::kAccentText:theme::kText;
            r.fill_round_rect({bx,kPosterY+kPosterH-90,bw,80},12,focus?theme::kAccent:theme::kPanelLight);
            int cx=bx+bw/2,cy=kPosterY+kPosterH-50;
            // Bookmark icon with a notched tail, drawn as vectors instead of font glyphs.
            r.fill_rect({cx-15,cy-21,30,3},ink);r.fill_rect({cx-15,cy-21,3,42},ink);r.fill_rect({cx+12,cy-21,3,42},ink);
            for(int j=0;j<13;++j){r.fill_rect({cx-12+j,cy+17-j/2,2,3},ink);r.fill_rect({cx+j,cy+11+j/2,2,3},ink);}
            if(watchlist_known_){r.fill_rect({cx-8,cy-5,16,3},ink);if(!watchlisted_)r.fill_rect({cx-1,cy-12,3,16},ink);}
            else r.draw_text("…",cx,cy-15,22,ink,Align::Center);
            if(focus)r.draw_text(btns[i].label,cx,kPosterY+kPosterH+6,22,theme::kText,Align::Center);
        }else if(btns[i].toggle_watched||btns[i].label=="Start over"){
            bool focus=!in_children_&&int(i)==button_;Rect rc{bx,kPosterY+kPosterH-90,bw,80};if(btns[i].toggle_watched){auto ink=focus?theme::kAccentText:theme::kText;r.fill_round_rect(rc,12,focus?theme::kAccent:theme::kPanelLight);int cx=rc.x+rc.w/2,cy=rc.y+rc.h/2;check_icon(r,cx,cy,ink);if(item_.watched())r.fill_round_rect({cx-15,cy+22,30,4},2,theme::kGreen);}else draw_button(r,rc,"↺",focus);
            if(focus)r.draw_text(btns[i].label,bx+bw/2,rc.y-30,20,theme::kText,Align::Center);
        }else draw_button(r, {bx, kPosterY + kPosterH - 90, bw, 80}, btns[i].label, !in_children_ && static_cast<int>(i) == button_);
        add_hit({bx, kPosterY + kPosterH - 90, bw, 80}, static_cast<int>(i));
        bx += bw + 24;
    }
    if (!loaded_ && error_.empty()) r.draw_text("Loading...", x, kPosterY + kPosterH - 70, 32, theme::kTextDim);
    if (!error_.empty()) r.draw_text(error_, x, kPosterY + kPosterH + 10, 30, theme::kAccent, Align::Left, w);
    else if (!hint_.empty()) r.draw_text(hint_, x, kPosterY + kPosterH + 10, 30, theme::kTextDim, Align::Left, w);

    if(!available.empty()){
        draw_shelf(r,available.front(),kKidsY);

    }

}

}  // namespace screens
