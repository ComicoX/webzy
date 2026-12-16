#include "app/progress_sync.h"
#include "app/server_quality.h"
#include "provider/best_version.h"
#include "emby/playback_choices.h"
#include <algorithm>
#include <cmath>
#include <chrono>
#include <set>
#include <thread>

#include "screens/screens.h"
#include "provider/merged.h"
#include "provider/media_info.h"
#include "plex/resume_selection.h"
#include "plex/media_versions.h"
#include "app/preferred_versions.h"
#include "app/preferred_provider.h"
#include "plex/preplay_tracks.h"
#include "plex/cinema_clip.h"
#include "ui/widgets.h"
#include "util/log.h"
#include "util/strutil.h"

namespace screens {
using namespace ui;

namespace {
// Source-file properties, not the negotiated output of a future transcode.
std::string source_label(const std::string& name,const provider::MediaItem& item,const std::string& audio_lang={}){
    auto out=name;util::append_media_field(out,provider::media_video(item));util::append_media_field(out,provider::media_audio(item,audio_lang));return out;
}
constexpr int kPosterW = 360, kPosterH = 540, kPosterY = 170;
constexpr int kKidW = 160, kKidH = 208, kKidsY = 760;
void check_icon(IRenderer& r,int cx,int cy,Color ink){
    for(int j=0;j<12;++j)r.fill_round_rect({cx-20+j,cy+j-3,6,6},2,ink);
    for(int j=0;j<24;++j)r.fill_round_rect({cx-9+j,cy+8-j,6,6},2,ink);
}
template<int Radius> void draw_star(IRenderer& r,int cx,int cy,int amount){
    // Rasterize each star size once; no glyph or font dependency.
    struct Span{int x,y,w;};
    static const auto spans=[] {
        std::vector<Span> result;double px[10],py[10];
        for(int i=0;i<10;++i){const double angle=-1.57079632679+i*0.628318530718,radius=i%2?Radius*20.0/47:Radius;px[i]=radius*std::cos(angle);py[i]=radius*std::sin(angle);}
        for(int y=-Radius;y<=Radius;++y){
            std::vector<double> xs;
            for(int i=0;i<10;++i){int j=(i+1)%10;if((py[i]<=y&&py[j]>y)||(py[j]<=y&&py[i]>y))xs.push_back(px[i]+(y-py[i])*(px[j]-px[i])/(py[j]-py[i]));}
            std::sort(xs.begin(),xs.end());
            for(size_t i=0;i+1<xs.size();i+=2){int l=int(std::ceil(xs[i])),rr=int(std::floor(xs[i+1]))+1;if(rr>l)result.push_back({l,y,rr-l});}
        }
        return result;
    }();
    for(const auto& span:spans){
        r.fill_rect({cx+span.x,cy+span.y,span.w,1},theme::kBar);
        const int fill=amount==2?span.w:amount==1?std::clamp(-span.x,0,span.w):0;
        if(fill>0)r.fill_rect({cx+span.x,cy+span.y,fill,1},theme::kAccent);
    }
}
}  // namespace

void ArrDetailState::update(AppContext& ctx,const plex::MediaItem& item,int dt,const util::Lifetime& life,std::function<void()> changed){
    const auto scope=ctx.settings_admin()?ctx.selected_settings_profile():std::string{};
    const auto service=item.type=="show"?arr::Service::Sonarr:arr::Service::Radarr;
    const auto target=(item.type=="show"||item.type=="movie")?item.source.key()+":"+item.type+":"+item.rating_key:std::string{};
    if(scope!=scope_||target!=target_||ctx.auth.token!=token_){
        cancel_->store(true);cancel_=std::make_shared<std::atomic_bool>(false);scope_=scope;target_=target;token_=ctx.auth.token;
        const bool had_snapshot=snapshot_.available;
        connection_=arr::load(ctx.storage,scope,service);snapshot_={};remaining_=0;pending_=false;
        if(had_snapshot&&changed)changed();
    }
    if(scope.empty()||target.empty()||pending_)return;
    remaining_=std::max(0,remaining_-std::clamp(dt,0,1000));if(remaining_)return;
    // Re-read settings on every refresh; never retain an old key after changing origin.
    auto fresh=arr::load(ctx.storage,scope,service);if(fresh!=connection_){connection_=std::move(fresh);snapshot_={};if(changed)changed();}
    if(!connection_.configured()){remaining_=30000;return;}
    const auto connection=connection_;auto cancel=cancel_;auto* http=&ctx.http;pending_=true;
    ctx.exec.async<arr::Snapshot>([http,connection,service,cancel,item]{return arr::fetch(*http,service,connection,[cancel]{return cancel->load();},item);},[this,&ctx,cancel,scope,changed](auto result){
        if(cancel!=cancel_)return;
        pending_=false;remaining_=30000;
        if(!ctx.settings_admin()||ctx.selected_settings_profile()!=scope||ctx.auth.token!=token_){snapshot_={};if(changed)changed();return;}
        const bool had_snapshot=snapshot_.available;
        snapshot_=std::move(result);if((had_snapshot||snapshot_.available)&&changed)changed();
    },life);
}
const arr::Entry* ArrDetailState::entry(const AppContext& ctx,const plex::MediaItem& item)const{
    if(!ctx.settings_admin()||scope_.empty()||ctx.selected_settings_profile()!=scope_||ctx.auth.token!=token_||target_!=item.source.key()+":"+item.type+":"+item.rating_key)return nullptr;
    return snapshot_.find(item);
}
const arr::Entry* DetailScreen::arr_entry()const{
    if(!accepts_detail())return nullptr;
    return arr_detail_.entry(ctx_,series_.type=="show"?series_:item_);
}
void DetailScreen::update(int dt){
    if(person_||!accepts_detail())return;
    if(item_.type=="movie"||((item_.type=="show"||tv_view_)&&kids_loaded_&&series_.type=="show")){
        const auto target=series_.type=="show"?series_:item_;
        arr_detail_.update(ctx_,target,dt,life_,[this]{reconcile_arr();});
    }
}
std::optional<arr::Status> DetailScreen::acquisition(const plex::MediaItem& media)const{
    const auto* entry=arr_entry();if(!entry)return {};
    const auto visible=[&](arr::Status status)->std::optional<arr::Status>{
        if(status.show_progress(ctx_.settings.hide_completed_arr))return status;
        if(media.arr_placeholder){status.label="Imported · awaiting library";return status;}
        return {};
    };
    if(media.type=="movie"||media.type=="show")return visible(entry->status);
    if(media.type=="season"&&media.index_known){auto it=entry->seasons.find(media.index);if(it!=entry->seasons.end())return visible(it->second);}
    if(media.type=="episode"&&media.index_known&&media.parent_index_known){
        for(const auto& e:entry->episodes)if(e.season==media.parent_index&&e.number==media.index){
            if(!media.arr_placeholder&&!e.status.downloading&&!e.has_file)return {}; // local file is authoritative for playability
            auto status=e.status;if(media.arr_placeholder&&e.has_file&&!status.downloading)status.label="Imported · awaiting library";
            return visible(std::move(status));
        }
    }
    return {};
}
void DetailScreen::merge_arr_season_children(){
    if(!tv_view_||season_index_<0||season_index_>=int(seasons_.size()))return;
    children_=arr::merge_episodes(std::move(children_),series_,seasons_[season_index_],arr_entry());
}
void DetailScreen::reconcile_arr(){
    if(!kids_loaded_||series_.type!="show"||!accepts_detail())return;
    const auto* entry=arr_entry();
    if(!entry&&!std::any_of(seasons_.begin(),seasons_.end(),[](const auto& s){return s.arr_placeholder;})&&!std::any_of(children_.begin(),children_.end(),[](const auto& e){return e.arr_placeholder;}))return;
    const int old_index=season_index_;
    const auto old_season=tv_view_&&old_index>=0&&old_index<int(seasons_.size())?seasons_[old_index].rating_key:std::string{};
    const int selected=tv_view_?shelf_indices_[0]:shelf_==0?kids_.index():shelf_indices_[0];
    const auto old_key=selected>=0&&selected<int(children_.size())?children_[selected].rating_key:std::string{};
    // Do not mix synthetic seasons into Emby's flat episode layout or ambiguous numbering.
    if(!tv_view_&&std::any_of(children_.begin(),children_.end(),[](const auto& e){return e.type!="season";}))return;
    std::erase_if(seasons_,[](const auto& s){return s.arr_placeholder;});
    if(entry&&entry->episodes_available&&!std::any_of(seasons_.begin(),seasons_.end(),[](const auto& s){return !s.index_known;})){
        std::set<int> present;for(const auto& s:seasons_)present.insert(s.index);
        for(const auto& e:entry->episodes)if(present.insert(e.season).second){
            plex::MediaItem season;season.type="season";season.arr_placeholder=true;season.source=series_.source;
            season.rating_key="arr-season-";season.rating_key+=std::to_string(e.season);season.index=e.season;season.index_known=true;
            season.parent_rating_key=series_.rating_key;season.parent_title=series_.title;season.thumb=series_.thumb;season.art=series_.art;
            seasons_.push_back(std::move(season));
        }
        std::stable_sort(seasons_.begin(),seasons_.end(),[](const auto& a,const auto& b){return a.index<b.index;});
    }
    if(!tv_view_){children_=seasons_;}
    else{
        auto season=std::find_if(seasons_.begin(),seasons_.end(),[&](const auto& s){return s.rating_key==old_season;});
        if(season==seasons_.end()){
            // A vanished synthetic season must not leave a playable or stale card behind.
            if(seasons_.empty()||arr_opened_from_overview_){++episode_generation_;tv_view_=false;arr_opened_from_overview_=false;item_=series_;children_=seasons_;season_focus_=false;shelf_=0;in_children_=!children_.empty();kids_.set_count(int(children_.size()));kids_.set_index(0);shelf_indices_[0]=0;return;}
            select_season(std::clamp(old_index,0,int(seasons_.size())-1));return;
        }
        season_index_=int(season-seasons_.begin());merge_arr_season_children();
    }
    auto found=std::find_if(children_.begin(),children_.end(),[&](const auto& e){return e.rating_key==old_key;});
    const int next=found!=children_.end()?int(found-children_.begin()):std::clamp(selected,0,std::max(0,int(children_.size())-1));
    shelf_indices_[0]=next;if(shelf_==0){kids_.set_count(int(children_.size()));kids_.set_index(next);}
    if(tv_view_){if(children_.empty()){++episode_generation_;item_=seasons_[season_index_];loaded_=true;in_children_=false;pending_play_.reset();}else if(found==children_.end()||item_.rating_key!=children_[next].rating_key)select_episode(next);}
}

const plex::MediaItem* DetailScreen::selected_overview_season() const {
    if(tv_view_||item_.type!="show"||!kids_loaded_)return nullptr;
    const int index=shelf_==0?kids_.index():shelf_indices_[0];
    if(index<0||index>=int(children_.size())||children_[index].type!="season"||children_[index].arr_placeholder)return nullptr;
    return &children_[index];
}

std::vector<DetailScreen::Button> DetailScreen::buttons() const {
    std::vector<Button> b;
    if(item_.arr_placeholder)return b;
    if(emby_detail()){
        if(item_.playable()){
            if(item_.view_offset_ms>0&&(item_.duration_ms==0||item_.view_offset_ms<item_.duration_ms)){
                b.push_back({"Resume from "+util::format_clock(item_.view_offset_ms),item_.view_offset_ms,false});
                b.push_back({"Start over",0,false});
            }else b.push_back({"Play",0,false});
            if(loaded_){b.push_back({item_.watched()?"Mark unwatched":"Mark watched",0,true});
                if((!ctx_.watch||!ctx_.watch->active())&&(item_.versions.size()>1||(!emby_version()&&!item_.versions.empty())))b.push_back({"Version",0,false,false,true});
                
            }
        }
        if(loaded_&&selected_overview_season())b.push_back({selected_overview_season()->watched()?"Mark season unwatched":"Mark season watched",0,true,true});
        if(loaded_)b.push_back({"More",0,false,false,false,true});
        return b;
    }
    if (!item_.playable()) {
        if (loaded_&&!tv_view_&&item_.type!="show") b.push_back({item_.watched() ? "Mark as unwatched" : "Mark as watched", 0, true});
        if(loaded_)if(const auto* season=selected_overview_season())b.push_back({season->watched()?"Mark season unwatched":"Mark season watched",0,true,true});
        if(loaded_&&(item_.type=="show"||item_.type=="season"||item_.type=="movie"||item_.type=="episode")&&!item_.rating_key.empty())b.push_back({"More",0,false,false,false,true});
        return b;
    }
    const bool resumable = item_.view_offset_ms > 0 && (item_.duration_ms == 0 || item_.view_offset_ms < item_.duration_ms * 95 / 100);
    if (resumable) {
        b.push_back({"Resume from " + util::format_clock(item_.view_offset_ms), item_.view_offset_ms, false});
        b.push_back({"Start over", 0, false});
    } else {
        b.push_back({"Play", 0, false});
    }
    b.push_back({item_.watched() ? "Mark episode unwatched" : "Mark episode watched", 0, true});
    if(item_.type!="episode")b.back().label=item_.watched()?"Mark unwatched":"Mark watched";
    if(loaded_&&plex::supports_version_selection(item_)&&item_.versions.size()>1&&std::any_of(item_.versions.begin(),item_.versions.end(),plex::selectable_version))b.push_back({"Version",0,false,false,true});
    if(loaded_&&(item_.type=="movie"||item_.type=="episode")&&!item_.rating_key.empty())b.push_back({"More",0,false,false,false,true});
    return b;
}

std::vector<std::pair<std::string,int>> DetailScreen::more_actions() const {
    std::vector<std::pair<std::string,int>> actions;
    const auto& seerr_title=tv_view_?series_:item_;
    if((seerr_title.type=="show"||seerr_title.type=="movie")&&seerr_enabled(ctx_))actions.emplace_back("Request / Seerr status",15);
    if(emby_detail()){
        if(item_.watchlist_known)actions.emplace_back(item_.watchlisted?"Remove from Watchlist":"Add to Watchlist",8);
        if(from_continue_&&item_.rating_key==continue_key_)actions.emplace_back("Remove from Continue Watching",2);
        if((!ctx_.watch||!ctx_.watch->active())&&std::any_of(item_.extras.begin(),item_.extras.end(),[](const auto& e){return e.subtype=="trailer";}))actions.emplace_back("Watch Trailer",12);
        actions.emplace_back("Like",9);actions.emplace_back("Dislike",10);actions.emplace_back("Clear rating",11);
        if(const auto* v=emby_version();v&&!v->parts.empty()&&(!ctx_.watch||!ctx_.watch->active())){
            if(std::any_of(v->parts.front().streams.begin(),v->parts.front().streams.end(),[](const auto& t){return t.type==2&&t.index>=0;}))actions.emplace_back("Audio",5);
            actions.emplace_back("Subtitles",6);
        }
        if(loaded_&&provider::playlist::eligible(item_)&&ctx_.supports(provider::Capability::Playlists,item_.source.kind))actions.emplace_back("Add to playlist",16);
        return actions;
    }
    actions.emplace_back("Rate",0);
    if(item_.type=="movie"&&(!ctx_.watch||!ctx_.watch->active())&&std::any_of(item_.extras.begin(),item_.extras.end(),[](const auto& e){return e.trailer()&&!e.rating_key.empty()&&e.rating_key.find_first_not_of("0123456789")==std::string::npos;}))actions.emplace_back("Watch Trailer",4);
    if(selected_overview_season())actions.emplace_back("Rate season",1);
    if((item_.type=="show"||tv_view_)&&alternate_&&ctx_.providers.find(alternate_->scope))actions.emplace_back("Browse Emby episodes",7);
    if(from_continue_&&!continue_key_.empty()&&item_.rating_key==continue_key_)actions.emplace_back("Remove from Continue Watching",2);
    const auto& title=tv_view_?series_:item_;
    if((item_.type=="movie"||item_.type=="show"||tv_view_)&&(!title.guids.empty()||!title.guid.empty()||!cloud_key_.empty()))
        actions.emplace_back(watchlist_busy_?"Updating Watchlist…":!watchlist_known_?"Watchlist state unavailable":watchlisted_?"Remove from Watchlist":"Add to Watchlist",3);
    // Keep infrequently used track actions in More, not the primary action row.
    if(const auto* part=loaded_?plex::preplay_part(item_):nullptr){
        if(std::any_of(part->streams.begin(),part->streams.end(),[](const auto& s){return s.type==2&&s.id>0;}))actions.emplace_back("Audio",5);
        actions.emplace_back("Subtitles",6);
    }
    if((!ctx_.watch||!ctx_.watch->active())&&provider_pair()){
        actions.emplace_back("Preferred playback source",13);
        if(item_.type=="movie"||(!alternate_&&item_.type=="episode"))actions.emplace_back("Copy watched status",14);
    }
    if(loaded_&&provider::playlist::eligible(item_)&&ctx_.supports(provider::Capability::Playlists,item_.source.kind))actions.emplace_back("Add to playlist",16);
    return actions;
}
void DetailScreen::open_more(){more_focus_=0;more_menu_=true;}
void DetailScreen::activate_more(){
    const auto actions=more_actions();
    more_menu_=false;
    if(more_focus_<0||more_focus_>=int(actions.size()))return;
    const int action=actions[more_focus_].second;
    if(action==16){if(accepts_detail()&&provider::playlist::eligible(item_))ctx_.nav.push(playlist_editor(ctx_,item_,true));return;}
    if(action==15){if(seerr_enabled(ctx_)&&accepts_detail())ctx_.nav.push(seerr_request_screen(ctx_,tv_view_?series_:item_));return;}
    if(emby_detail()&&action==12){auto it=std::find_if(item_.extras.begin(),item_.extras.end(),[](const auto& e){return e.subtype=="trailer";});if(it!=item_.extras.end()&&ctx_.providers.find(it->source)&&(!ctx_.watch||!ctx_.watch->active()))ctx_.nav.push(emby_player(ctx_,it->ref(),false));return;}
    if(emby_detail()&&action>=8&&action<=11){
        auto catalog=ctx_.providers.find(item_.source);if(!catalog||rating_busy_)return;
        const auto ref=item_.ref();const bool add=!item_.watchlisted;rating_busy_=true;
        ctx_.exec.async<util::Result<bool>>([catalog,ref,action,add]{return action==8?emby::favorite(*catalog,ref,add):emby::rate(*catalog,ref,action==9?1:action==10?0:-1);},[this,catalog,ref,action,add](auto result){rating_busy_=false;if(!ctx_.providers.current(catalog)||item_.ref()!=ref)return;if(!result){hint_=result.error;return;}if(action==8){item_.watchlisted=add;hint_=add?"Added to Watchlist":"Removed from Watchlist";}else{item_.user_rating=action==9?10:action==10?0:-1;hint_=action==11?"Rating removed":"Rating saved";}},life_);return;
    }
    if(action==13){open_provider_preference();return;}
    if(action==14){open_watched_sync();return;}
    if(action==7&&alternate_&&ctx_.providers.find(alternate_->scope)){provider::MediaItem show;show.type="show";show.rating_key=alternate_->id;show.source=alternate_->scope;show.title=tv_view_?series_.pretty_title():item_.pretty_title();ctx_.nav.push(std::make_unique<DetailScreen>(ctx_,std::move(show)));return;}
    if(action==4){
        auto it=std::find_if(item_.extras.begin(),item_.extras.end(),[](const auto& e){return e.trailer()&&!e.rating_key.empty()&&e.rating_key.find_first_not_of("0123456789")==std::string::npos;});
        if(it!=item_.extras.end()){
            if(trailer_loading_)return;
            auto srv=ctx_.server;auto key=it->rating_key;auto movie=item_.rating_key;auto preview=*it;
            if(auto selected=plex::select_cinema_clip(preview)){ctx_.nav.push(std::make_unique<PlayerScreen>(ctx_,std::move(*selected),0,srv));return;}
            trailer_loading_=true;auto generation=++trailer_generation_;hint_="Loading trailer…";
            ctx_.exec.async<util::Result<plex::MediaItem>>([srv,key]{return srv->metadata(key);},[this,key,movie,srv,generation](auto result){
                if(generation!=trailer_generation_)return;
                trailer_loading_=false;
                if(item_.rating_key!=movie||ctx_.server!=srv||(ctx_.watch&&ctx_.watch->active()))return;
                if(!result||result->rating_key!=key||!result->trailer()){hint_="Trailer unavailable";return;}
                auto selected=plex::select_cinema_clip(*result);if(!selected){hint_="Trailer unavailable";return;}
                hint_.clear();ctx_.nav.push(std::make_unique<PlayerScreen>(ctx_,std::move(*selected),0,srv));
            },life_);
        }
    }
    else if(action==2)remove_continue();
    else if(action==3){if(watchlist_known_&&!cloud_key_.empty())update_watchlist(!watchlisted_);else hint_="Watchlist state unavailable";}
    else if(action==5||action==6)open_tracks(action==5);
    else open_rating(action==1);
}
void DetailScreen::draw_more(IRenderer& r){
    const auto actions=more_actions();
    const int height=128+actions.size()*78,y=(kScreenH-height)/2;
    hits_.clear();r.fill_rect({0,0,kScreenW,kScreenH},theme::kOverlay);
    r.fill_round_rect({530,y,860,height},22,theme::kPanel);
    r.draw_text("More actions",570,y+28,37,theme::kText);
    for(int i=0;i<int(actions.size());++i){
        Rect rc{560,y+92+i*78,800,68};const bool focus=i==more_focus_;
        r.fill_round_rect(rc,12,focus?theme::kAccent:theme::kPanelLight);
        const bool track=actions[i].second==5||actions[i].second==6;
        r.draw_text(actions[i].first,rc.x+24,rc.y+16,28,focus?theme::kAccentText:theme::kText,Align::Left,track?220:rc.w-48);
        if(track)r.draw_text(track_summary(actions[i].second==5),rc.x+rc.w-24,rc.y+19,23,focus?theme::kAccentText:theme::kTextDim,Align::Right,rc.w-274);
        add_hit(rc,8100+i);
    }
}
void DetailScreen::open_rating(bool season){
    if(rating_busy_)return;
    const auto* target=season?selected_overview_season():&item_;if(!target||target->rating_key.empty())return;
    rating_target_=*target;rating_menu_=true;
    rating_value_=rating_focus_=target->user_rating>=0?std::clamp(int(std::lround(target->user_rating)),1,10):1;
}
void DetailScreen::draw_rating(IRenderer& r){
    hits_.clear();r.fill_rect({0,0,kScreenW,kScreenH},theme::kOverlay);
    r.fill_round_rect({450,315,1020,450},24,theme::kPanel);
    r.draw_text("Your rating — "+rating_target_->type,960,352,40,theme::kText,Align::Center);
    r.draw_text(rating_target_->pretty_title(),960,409,28,theme::kTextDim,Align::Center,900);
    const int value=rating_value_;
    for(int star=0;star<5;++star){
        const int cx=720+star*120,cy=530,amount=std::clamp(value-2*star,0,2);
        draw_star<47>(r,cx,cy,amount);
        if(rating_focus_>=0&&star==std::max(0,value-1)/2)
            r.fill_round_rect({cx-22,583,44,4},2,theme::kAccent);
        add_hit({cx-60,475,60,110},8001+star*2);add_hit({cx,475,60,110},8002+star*2);
    }
    r.draw_text(std::to_string(value/2)+(value%2?".5":".0")+" / 5",960,598,30,theme::kText,Align::Center);
    Rect save{490,657,300,68},remove{810,657,300,68},cancel{1130,657,300,68};
    draw_button(r,save,"Save rating",rating_focus_==-3);draw_button(r,remove,"Remove rating",rating_focus_==-1);draw_button(r,cancel,"Cancel",rating_focus_==-2);
    add_hit(save,8013);add_hit(remove,8011);add_hit(cancel,8012);
}
void DetailScreen::choose_detail_option(int value){
    if(!rating_menu_){
        switch(detail_option_){
        case DetailOption::Provider:choose_source(value);break;
        case DetailOption::PreferredProvider:save_provider_preference(value);break;
        case DetailOption::WatchedSync:prepare_watched_sync(value);break;
        case DetailOption::Version:choose_version(value);break;
        case DetailOption::Audio:choose_track(true,value);break;
        case DetailOption::Subtitles:if(value==-100)open_subtitle_languages();else choose_track(false,value);break;
        case DetailOption::SubtitleLanguage:search_preplay_subtitles(value);break;
        case DetailOption::SubtitleResults:download_preplay_subtitle(value);break;
        }
        return;
    }
    rating_menu_=false;if(!rating_target_||rating_busy_)return;
    auto target=*rating_target_;rating_target_.reset();rating_busy_=true;auto srv=ctx_.server;
    ctx_.exec.async<util::Result<bool>>([srv,target,value]{return srv->rate_item(target.rating_key,value);},[this,target,value](auto result){
        rating_busy_=false;if(!result){error_="Could not update rating: "+result.error;return;}
        auto update=[&](plex::MediaItem& item){if(item.rating_key==target.rating_key)item.user_rating=value;};
        update(item_);update(series_);for(auto& i:children_)update(i);for(auto& i:seasons_)update(i);for(auto& i:episodes_)update(i);
        error_.clear();hint_=value<0?"Rating removed":"Rating saved";
    },life_);
}
void DetailScreen::remove_continue(){
    if(continue_busy_||!from_continue_||item_.rating_key!=continue_key_)return;
    if(emby_detail()){
        auto catalog=ctx_.providers.find(item_.source);if(!catalog)return;const auto ref=item_.ref();continue_busy_=true;
        ctx_.exec.async<util::Result<bool>>([catalog,ref]{return emby::hide_resume(*catalog,ref);},[this,catalog,ref](auto result){continue_busy_=false;if(!ctx_.providers.current(catalog)||item_.ref()!=ref)return;if(!result){hint_=result.error;return;}from_continue_=false;ctx_.nav.pop();},life_);return;
    }
    continue_busy_=true;hint_="Removing from Continue Watching…";error_.clear();auto srv=ctx_.server;auto key=continue_key_;auto series=continue_series_key_;
    ctx_.exec.async<util::Result<bool>>([srv,key,series]{return srv->remove_continue_watching(key,series);},[this](auto result){continue_busy_=false;hint_.clear();if(!result){error_="Could not remove from Continue Watching: "+result.error;return;}from_continue_=false;ctx_.nav.pop();},life_);
}

std::string DetailScreen::track_problem(const plex::MediaStream& s) const {
    const bool room=ctx_.watch&&ctx_.watch->active();
    const bool transcode=ctx_.settings.allow_server_transcoding&&ctx_.player.supports_hls()&&!room;
    if(s.type==3){
        if(webzy::native_bitmap_codec(s.codec)&&(!s.key.empty()||!ctx_.player.supports_client_subtitles()))return transcode?"":"Requires server rendering";
        if(!s.key.empty())return plex::local_external_text(s.codec)?"":"Unsupported external subtitle";
        if((room||!transcode||(ctx_.settings.allow_direct_play&&ctx_.settings.quality==0))&&!ctx_.player.supports_client_subtitles()&&!webzy::native_text_codec(s.codec))return "Unsupported subtitle format";
    }
    if((room||!transcode||(ctx_.settings.allow_direct_play&&ctx_.settings.quality==0))&&!webzy::valid_stream_index(s.index))return "Stream index unavailable";
    return {};
}
const provider::MediaVersion* DetailScreen::emby_version() const {
    if(item_.versions.empty())return nullptr;
    const auto found=emby_choices_.find(item_.ref().key());
    if(found==emby_choices_.end()||found->second.source.empty())return &item_.versions.front();
    for(const auto& v:item_.versions)if(v.id==found->second.source)return &v;
    return nullptr;
}
void DetailScreen::restore_emby_choice(){
    if(!emby_detail())return;
    auto it=emby_choices_.find(item_.ref().key());
    if(!ctx_.watch||!ctx_.watch->active()){
        if(auto choice=emby::load_choice(ctx_.storage,item_.ref());choice&&std::any_of(item_.versions.begin(),item_.versions.end(),[&](const auto& v){return v.id==choice->source;})){
            emby_choices_[item_.ref().key()]={choice->source,choice->audio,choice->subtitle};
        }
        it=emby_choices_.find(item_.ref().key());
    }
    if(it==emby_choices_.end())return;
    const auto* v=emby_version();if(!v){hint_="Selected version is no longer available";return;}
    item_.width=v->width;item_.height=v->height;item_.hdr=v->hdr;item_.video_codec=v->video_codec;item_.audio_codec=v->audio_codec;
    item_.container=v->container;item_.bitrate_kbps=v->bitrate_kbps;item_.frame_rate=v->frame_rate;item_.parts=v->parts;
    if(v->duration_ms>0)item_.duration_ms=v->duration_ms;
    if(!item_.parts.empty())for(auto& t:item_.parts.front().streams){int index=t.type==2?it->second.audio:it->second.subtitle;if(index!=-1)t.selected=t.index==index;}

}
void DetailScreen::save_emby_choice(){
    const auto it=emby_choices_.find(item_.ref().key());if(it==emby_choices_.end()||!item_.ref().valid())return;
    if(!emby::save_choice(ctx_.storage,item_.ref(),{it->second.source,it->second.audio,it->second.subtitle}))hint_="Could not save playback preference";
}
std::string DetailScreen::track_summary(bool audio) const {
    if(emby_detail()){
        auto it=emby_choices_.find(item_.ref().key());int index=it==emby_choices_.end()?-1:audio?it->second.audio:it->second.subtitle;
        if(index==-2)return "Off";
        if(const auto* v=emby_version();v&&!v->parts.empty())for(const auto& t:v->parts.front().streams)if(t.type==(audio?2:3)&&t.index==index)return t.label();
        return "Automatic";
    }
    if(const auto* part=plex::preplay_part(item_))for(const auto& s:part->streams)if(s.type==(audio?2:3)&&s.selected)return s.label();
    return audio?"Automatic":"Off";
}
void DetailScreen::open_tracks(bool audio){
    if(emby_detail()){
        const auto* v=emby_version();if(!v||v->parts.empty())return;
        detail_option_=audio?DetailOption::Audio:DetailOption::Subtitles;OptionsMenu::Columns cols;
        auto it=emby_choices_.find(item_.ref().key());int selected=it==emby_choices_.end()?-1:audio?it->second.audio:it->second.subtitle;
        cols[0].push_back({"Automatic",-1,selected==-1});if(!audio)cols[0].push_back({"Off",-2,selected==-2});
        for(const auto& t:v->parts.front().streams)if(t.type==(audio?2:3)&&t.index>=0&&cols[0].size()<100)cols[0].push_back({t.label(),t.index,t.index==selected});
        version_menu_.set_titles({audio?"Audio":"Subtitles","",""});version_menu_.open(cols,0);return;
    }
    auto target=plex::preplay_target(item_);if(!target)return;
    detail_option_=audio?DetailOption::Audio:DetailOption::Subtitles;OptionsMenu::Columns cols;
    const auto& streams=target->parts.front().streams;
    if(!audio){cols[0].push_back({"Search subtitles online",-100,false});cols[0].push_back({"Off",0,std::none_of(streams.begin(),streams.end(),[](const auto& s){return s.type==3&&s.selected;})});}
    for(const auto& s:streams)if(s.type==(audio?2:3)&&plex::preplay_stream(*target,audio,s.id)&&cols[0].size()<100){const auto problem=track_problem(s);cols[0].push_back({s.label()+(problem.empty()?"":" · "+problem),s.id,s.selected});}
    version_menu_.set_titles({audio?"Audio":"Subtitles","",""});version_menu_.open(cols,0);
}
void DetailScreen::choose_track(bool audio,int id){
    if(emby_detail()){
        const auto* v=emby_version();if(!v||v->parts.empty())return;
        if(id!=-1&&(audio||id!=-2)&&std::none_of(v->parts.front().streams.begin(),v->parts.front().streams.end(),[&](const auto& t){return t.type==(audio?2:3)&&t.index==id;}))return;
        auto& choice=emby_choices_[item_.ref().key()];choice.source=v->id;if(audio)choice.audio=id;else choice.subtitle=id;save_emby_choice();restore_emby_choice();return;
    }
    if(track_busy_)return;
    auto choice=plex::preplay_target(item_);if(!choice)return;auto target=std::move(*choice);
    if(audio||id!=0){const auto* s=plex::preplay_stream(target,audio,id);if(!s)return;auto problem=track_problem(*s);if(!problem.empty()){hint_=problem;return;}}
    auto srv=ctx_.server;auto generation=++track_generation_;
    track_busy_=true;track_cancelable_=false;hint_="Saving track selection…";error_.clear();
    ctx_.exec.async<util::Result<bool>>([srv,target,audio,id]{srv->flush_stream_selections();return srv->select_stream(target.parts.front().id,audio,id,{},false);},[this,srv,target,audio,id,generation](auto result){
        if(generation!=track_generation_)return;
        track_busy_=false;
        auto current=plex::preplay_target(item_);if(ctx_.server!=srv||!current||!plex::same_preplay_part(*current,target))return;
        if(!result){hint_="Could not save track: "+result.error;return;}
        if(!plex::record_preplay_track(*current,audio,id)){hint_="Selected track is no longer available";return;}
        item_=std::move(*current);
        for(auto& e:children_)if(e.rating_key==item_.rating_key)e=item_;
        for(auto& e:episodes_)if(e.rating_key==item_.rating_key)e=item_;
        hint_.clear();open_more();
    },life_);
}
namespace {
constexpr const char* track_languages[]={"English","Romanian","Spanish","French","German","Italian","Portuguese","Hungarian","Polish","Russian","Japanese","Korean","Chinese","Arabic","Turkish"};
constexpr const char* track_codes[]={"en","ro","es","fr","de","it","pt","hu","pl","ru","ja","ko","zh","ar","tr"};
}
void DetailScreen::open_subtitle_languages(){
    detail_option_=DetailOption::SubtitleLanguage;OptionsMenu::Columns cols;
    for(int i=0;i<15;++i)cols[0].push_back({track_languages[i],i,false});
    version_menu_.set_titles({"Subtitle language","",""});version_menu_.open(cols,0);
}
void DetailScreen::search_preplay_subtitles(int language){
    if(language<0||language>=15||track_busy_)return;
    auto choice=plex::preplay_target(item_);if(!choice)return;
    auto srv=ctx_.server;auto target=std::move(*choice);auto generation=++track_generation_;std::string lang=track_codes[language];
    track_busy_=track_cancelable_=true;hint_="Searching Plex for subtitles…";
    ctx_.exec.async<util::Result<std::vector<plex::PlexServer::SubtitleResult>>>([srv,target,lang]{return srv->search_subtitles(target.rating_key,lang);},[this,srv,target,generation](auto result){
        if(generation!=track_generation_)return;
        track_busy_=track_cancelable_=false;
        auto current=plex::preplay_target(item_);if(ctx_.server!=srv||!current||!plex::same_preplay_part(*current,target))return;
        if(!result||result->empty()){hint_=result?"No subtitles found":"Subtitle search failed: "+result.error;return;}
        preplay_subtitle_results_=std::move(*result);detail_option_=DetailOption::SubtitleResults;OptionsMenu::Columns cols;
        for(size_t i=0;i<preplay_subtitle_results_.size()&&i<100;++i){const auto& r=preplay_subtitle_results_[i];cols[0].push_back({r.label+(r.provider.empty()?"":" · "+r.provider)+(r.forced?" · Forced":"")+(r.hearing_impaired?" · SDH":"")+" ["+r.codec+"]",int(i),false});}
        hint_.clear();version_menu_.set_titles({"Subtitle results","",""});version_menu_.open(cols,0);
    },life_);
}
void DetailScreen::download_preplay_subtitle(int index){
    if(track_busy_||index<0||size_t(index)>=preplay_subtitle_results_.size())return;
    auto choice=plex::preplay_target(item_);if(!choice)return;
    auto srv=ctx_.server;auto target=std::move(*choice);auto selected=preplay_subtitle_results_[index];auto generation=++track_generation_;
    std::set<int> known;for(const auto& v:target.versions)for(const auto& p:v.parts)for(const auto& s:p.streams)if(s.type==3)known.insert(s.id);for(const auto* s:target.subtitle_streams())known.insert(s->id);
    track_busy_=true;track_cancelable_=false;hint_="Downloading subtitle on Plex…";
    using Download=util::Result<std::pair<plex::MediaItem,int>>;
    ctx_.exec.async<Download>([srv,target,selected,known]{
        auto downloaded=srv->download_subtitle(target.rating_key,selected);if(!downloaded)return Download::fail(downloaded.error,downloaded.http_status);
        for(int i=0;i<8;++i){if(i)std::this_thread::sleep_for(std::chrono::milliseconds(750));auto m=srv->metadata(target.rating_key);if(!m)continue;
            if(!plex::same_preplay_part(*m,target)){auto v=plex::find_media_version(*m,target);auto choice=v?plex::select_media_version(*m,*v):std::optional<plex::MediaItem>{};if(!choice||!plex::same_preplay_part(*choice,target))continue;*m=std::move(*choice);}
            std::vector<int> candidates;for(const auto* sub:m->subtitle_streams())if(sub->id>0&&!known.count(sub->id)&&sub->codec==selected.codec&&!sub->key.empty()&&plex::preplay_stream(*m,false,sub->id))candidates.push_back(sub->id);
            if(candidates.size()==1)return Download::ok({std::move(*m),candidates.front()});
        }
        return Download::fail("Downloaded; reopen the title to identify the new subtitle");
    },[this,srv,target,generation](Download result){
        if(generation!=track_generation_)return;
        track_busy_=false;
        auto current=plex::preplay_target(item_);if(ctx_.server!=srv||!current||!plex::same_preplay_part(*current,target))return;
        if(!result){hint_=result.error;return;}
        current->parts.front().streams=result->first.parts.front().streams;
        for(auto& v:current->versions)for(auto& p:v.parts)if(p.id==current->parts.front().id&&p.key==current->parts.front().key)p.streams=current->parts.front().streams;
        // Refresh the exact file; choose the downloaded stream explicitly rather than
        // trusting a title-wide download to identify which version PMS modified.
        if(target.preplay_tracks.active())plex::retain_preplay_tracks(*current,target);
        item_=std::move(*current);hint_.clear();open_tracks(false);
    },life_);
}
void DetailScreen::draw_track_busy(IRenderer& r){
    hits_.clear();r.fill_rect({0,0,kScreenW,kScreenH},theme::kOverlay);r.fill_round_rect({530,415,860,230},22,theme::kPanel);
    r.draw_text(hint_,960,505,30,theme::kText,Align::Center,800);
    if(track_cancelable_)r.draw_text("Back to cancel",960,565,24,theme::kTextDim,Align::Center);
}

void DetailScreen::open_versions(){
    rating_menu_=false;rating_target_.reset();detail_option_=DetailOption::Version;
    OptionsMenu::Columns cols;
    for(size_t i=0;i<item_.versions.size()&&cols[0].size()<100;++i)if(emby_detail()||plex::selectable_version(item_.versions[i]))cols[0].push_back({plex::version_label(item_.versions[i],i),int(i),emby_detail()?emby_version()==&item_.versions[i]:i==item_.media_index});
    version_menu_.set_titles({item_.type=="episode"?"Episode version":"Movie version","",""});version_menu_.open(cols,0);
}
void DetailScreen::choose_version(int index){
    if(index<0)return;
    if(emby_detail()){
        if(size_t(index)>=item_.versions.size())return;
        emby_choices_[item_.ref().key()]={item_.versions[index].id,-1,-1};hint_.clear();save_emby_choice();restore_emby_choice();return;
    }
    if(auto selected=plex::select_media_version(item_,size_t(index))){
        item_=std::move(*selected);error_.clear();hint_.clear();
        if((!ctx_.watch||!ctx_.watch->active())&&!app::PreferredVersions::remember(ctx_.storage,ctx_.auth,item_))hint_="Version selected for this visit; preference could not be saved";
        // Keep the current episode browser copies consistent with the saved choice.
        if(tv_view_){
            for(auto& e:children_)if(e.rating_key==item_.rating_key)e=item_;
            for(auto& e:episodes_)if(e.rating_key==item_.rating_key)e=item_;
        }
        button_=std::min(button_,std::max(0,int(buttons().size())-1));
    }
}

const std::vector<plex::Person>& DetailScreen::shelf_people() const {
    return tv_view_ && item_.people.empty() ? series_.people : item_.people;
}
const std::vector<plex::MediaItem>& DetailScreen::shelf_extras() const {
    return tv_view_ && item_.extras.empty() ? series_.extras : item_.extras;
}
std::vector<int> DetailScreen::shelves() const {
    std::vector<int> s;
    if(item_.type=="show"&&!tv_view_&&!kids_loaded_)return s;
    if(!children_.empty())s.push_back(0);
    // Never replace the reserved episode row with metadata arriving early.
    if((item_.type=="episode"||item_.type=="season")&&!tv_view_)return s;
    if(!shelf_people().empty())s.push_back(1);
    if(!shelf_extras().empty())s.push_back(2);
    if(!related_.empty())s.push_back(3);
    return s;
}
int DetailScreen::shelf_count() const {return int(shelf_==0?children_.size():shelf_==1?shelf_people().size():shelf_==2?shelf_extras().size():related_.size());}
void DetailScreen::select_shelf(int s){shelf_indices_[shelf_]=kids_.index();shelf_=s;kids_.set_count(shelf_count());kids_.set_index(shelf_indices_[shelf_]);in_children_=shelf_count()>0;}
void DetailScreen::open_selected(){
    int i=kids_.index();if(i<0||i>=shelf_count())return;
    if(shelf_==1){const auto& person=shelf_people()[i];if(!emby_detail())ctx_.nav.push(std::make_unique<DetailScreen>(ctx_,person));else if(!person.id.empty()&&ctx_.providers.find(person.source))ctx_.nav.push(std::make_unique<LibraryScreen>(ctx_,plex::Library{person.id,person.name,"movie",person.source},emby::Browse::Person));return;}
    auto child=(shelf_==0?children_:shelf_==2?shelf_extras():related_)[i];
    if(child.arr_placeholder){
        if(shelf_==0&&child.type=="season"&&item_.type=="show"){
            auto it=std::find_if(seasons_.begin(),seasons_.end(),[&](const auto& s){return s.rating_key==child.rating_key;});
            if(it!=seasons_.end()){arr_opened_from_overview_=true;tv_view_=true;in_children_=true;select_season(int(it-seasons_.begin()));}
        }
        return;
    }
    if(emby_detail()&&shelf_==2&&child.playable()&&ctx_.providers.find(child.source)){if(!ctx_.watch||!ctx_.watch->active())ctx_.nav.push(emby_player(ctx_,child.ref(),false));else hint_="Leave Watch Together to play extras";return;}
    if(shelf_==0&&item_.type=="show"&&child.type=="season"){if(emby_detail()&&child.grandparent_rating_key.empty())child.grandparent_rating_key=item_.rating_key;if(child.parent_rating_key.empty())child.parent_rating_key=item_.rating_key;if(child.parent_title.empty())child.parent_title=item_.title;if(child.art.empty())child.art=item_.art;}
    ctx_.nav.push(std::make_unique<DetailScreen>(ctx_,std::move(child),std::nullopt,shelf_==0?preferred_episode_:std::string{},false,shelf_==0&&item_.type=="show"?alternate_:std::nullopt));
}
void DetailScreen::load_tv(const std::string& key){
    if(tv_pending_||tv_view_)return;
    tv_pending_=true;auto srv=ctx_.server;
    struct Data { util::Result<plex::MediaItem> show; util::Result<std::vector<plex::MediaItem>> seasons, episodes, extras, related; };
    ctx_.exec.async<Data>([srv,key]{auto show=srv->metadata(key,{},true);auto seasons=srv->children(key);auto episodes=srv->episodes(key);
        if(seasons){
            std::vector<plex::MediaItem> leaves=episodes?*episodes:std::vector<plex::MediaItem>{};
            for(const auto& season:*seasons){if(season.type!="season")continue;
                const bool present=std::any_of(leaves.begin(),leaves.end(),[&](const auto& e){return e.parent_rating_key==season.rating_key||(e.parent_rating_key.empty()&&e.parent_index_known&&e.parent_index==season.index);});
                if(present)continue;
                auto items=srv->children(season.rating_key);if(items)for(auto& e:*items){if(e.type!="episode")continue;e.parent_rating_key=season.rating_key;if(!e.parent_index_known){e.parent_index=season.index;e.parent_index_known=season.index_known;}if(std::none_of(leaves.begin(),leaves.end(),[&](const auto& old){return old.rating_key==e.rating_key;}))leaves.push_back(std::move(e));}
            }
            if(!leaves.empty())episodes=util::Result<std::vector<plex::MediaItem>>::ok(std::move(leaves));
        }
        return Data{std::move(show),std::move(seasons),std::move(episodes),srv->extras(key),srv->related(key)};},[this,key,srv](Data d){
        tv_pending_=false;
        if(ctx_.server!=srv||!accepts_detail())return;
        if(!d.seasons){kids_loaded_=true;hint_="Seasons unavailable";return;}
        if(!d.episodes)d.episodes=util::Result<std::vector<plex::MediaItem>>::ok(episodes_);
        const auto previous=series_;
        series_=d.show?*d.show:item_;
        if(!d.show&&item_.type!="show"){series_={};series_.title=item_.type=="season"?item_.parent_title:item_.grandparent_title;series_.rating_key=key;series_.type="show";series_.thumb=item_.grandparent_thumb;series_.art=item_.art;}
        if(previous.rating_key==key){
            if(series_.thumb.empty())series_.thumb=previous.thumb;
            if(series_.art.empty())series_.art=previous.art;
            if(series_.people.empty())series_.people=previous.people;
            if(series_.extras.empty())series_.extras=previous.extras;
        }
        if(series_.thumb.empty())series_.thumb=item_.type=="show"?item_.thumb:item_.grandparent_thumb;
        if(series_.art.empty())series_.art=item_.art;
        if(d.extras&&series_.extras.empty())series_.extras=std::move(*d.extras);
        if(item_.type=="show"&&series_.extras.empty())series_.extras=item_.extras;
        if(item_.type=="show"&&series_.people.empty())series_.people=item_.people;
        if(d.related)related_=std::move(*d.related);
        std::erase_if(series_.extras,[](const auto& e){return !e.playable()||e.rating_key.empty()||e.rating_key.find_first_not_of("0123456789")!=std::string::npos;});
        seasons_=std::move(*d.seasons);episodes_=std::move(*d.episodes);
        std::erase_if(seasons_,[](const auto& s){return s.type!="season"||s.rating_key.empty();});
        std::erase_if(episodes_,[](const auto& e){return e.type!="episode"||e.rating_key.empty();});
        
        std::stable_sort(seasons_.begin(),seasons_.end(),[](const auto& a,const auto& b){return a.index<b.index;});
        std::stable_sort(episodes_.begin(),episodes_.end(),[](const auto& a,const auto& b){return a.parent_index==b.parent_index?a.index<b.index:a.parent_index<b.parent_index;});
        int best=plex::preferred_episode_index(episodes_);
        for(int i=0;i<int(episodes_.size());++i)if(episodes_[i].rating_key==preferred_episode_){best=i;break;}
        if(best<0&&!episodes_.empty())best=0;
        const auto e=best>=0?episodes_[best]:plex::MediaItem{};int season=0;
        for(int i=0;i<int(seasons_.size());++i)if(seasons_[i].rating_key==e.parent_rating_key||(e.parent_rating_key.empty()&&e.parent_index_known&&seasons_[i].index==e.parent_index)){season=i;break;}
        if(!preferred_season_.empty())for(int i=0;i<int(seasons_.size());++i)if(seasons_[i].rating_key==preferred_season_){season=i;break;}
        if(item_.type=="show"){
            const bool first=!kids_loaded_;kids_loaded_=true;
            const auto old=shelf_==0&&kids_.index()<int(children_.size())?children_[kids_.index()].rating_key:std::string{};
            item_=series_;children_=seasons_;preferred_episode_=e.rating_key;
            if(first||shelf_==0){kids_.set_count(int(children_.size()));if(!first&&!old.empty())for(int i=0;i<int(children_.size());++i)if(children_[i].rating_key==old){season=i;break;}kids_.set_index(season);shelf_indices_[0]=kids_.index();if(first&&!children_.empty()&&!shelf_interacted_&&!confirm_watched_){shelf_=0;in_children_=true;}if(children_.empty())in_children_=false;}
        }else if(!seasons_.empty()){
            in_children_=item_.type=="season";tv_view_=true;kids_loaded_=true;button_=0;select_season(season,e.rating_key);
        }else{kids_loaded_=true;hint_="Episode browser unavailable";}

        if(arr_entry())reconcile_arr();
        if(!watchlist_known_&&!watchlist_busy_&&(!series_.guid.empty()||!series_.guids.empty()||!cloud_key_.empty())){
            auto tv=ctx_.tv;auto token=ctx_.auth.token;auto item=series_;watchlist_busy_=true;
            ctx_.exec.async<util::Result<plex::MediaItem>>([tv,token,item]()mutable{auto m=tv.discover_match(token,item);if(m&&!m->watchlist_known){auto state=tv.watchlist_contains(token,m->rating_key);if(state){m->watchlisted=*state;m->watchlist_known=true;}}return m;},[this](auto m){watchlist_busy_=false;if(m){cloud_key_=m->rating_key;watchlisted_=m->watchlisted;watchlist_known_=m->watchlist_known;}},life_);
        }
    },life_);
}
void DetailScreen::select_season(int index,const std::string& preferred){
    if(index<0||index>=int(seasons_.size()))return;
    if(emby_detail()&&!seasons_[index].arr_placeholder){load_emby_season(index,preferred);return;}
    version_menu_.close();pending_play_.reset();season_index_=index;children_.clear();shelf_first_[0]=0;const auto& season=seasons_[index];
    for(const auto& e:episodes_)if(e.parent_rating_key==season.rating_key||(e.parent_rating_key.empty()&&e.parent_index_known&&e.parent_index==season.index))children_.push_back(e);
    merge_arr_season_children();
    int best=plex::preferred_episode_index(children_);
    for(int i=0;i<int(children_.size());++i)if(children_[i].rating_key==preferred){best=i;break;}
    shelf_=0;kids_.set_count(int(children_.size()));kids_.set_index(std::max(0,best));shelf_indices_[0]=kids_.index();
    if(children_.empty()){in_children_=false;++episode_generation_;item_=seasons_[season_index_];loaded_=true;button_=0;hint_="No episodes in this season";return;}
    select_episode(kids_.index());
}
void DetailScreen::select_episode(int index){
    if(index<0||index>=int(children_.size()))return;
    version_menu_.close();pending_play_.reset();shelf_indices_[0]=index;item_=children_[index];loaded_=false;button_=0;hint_.clear();error_.clear();
    if(item_.grandparent_title.empty())item_.grandparent_title=series_.pretty_title();
    if(item_.grandparent_rating_key.empty())item_.grandparent_rating_key=series_.rating_key;
    if(item_.art.empty())item_.art=series_.art;
    if(item_.arr_placeholder){++episode_generation_;loaded_=true;return;}
    if(emby_detail()){load_emby_episode();return;}
    auto srv=ctx_.server;auto generation=++episode_generation_;
    ctx_.exec.async<util::Result<plex::MediaItem>>([srv,key=item_.rating_key]{return srv->metadata(key,{},true);},[this,generation](auto result){
        if(generation!=episode_generation_)return;
        if(!result){pending_play_.reset();error_=result.error;return;}
        if(result->rating_key!=item_.rating_key||result->type!="episode"){pending_play_.reset();error_="Unexpected episode metadata";return;}
        auto fresh=std::move(*result);
        if(fresh.grandparent_title.empty())fresh.grandparent_title=item_.grandparent_title;
        if(fresh.grandparent_rating_key.empty())fresh.grandparent_rating_key=item_.grandparent_rating_key;
        if(fresh.parent_rating_key.empty())fresh.parent_rating_key=item_.parent_rating_key;
        if(!fresh.parent_index_known){fresh.parent_index=item_.parent_index;fresh.parent_index_known=item_.parent_index_known;}
        if(!fresh.index_known){fresh.index=item_.index;fresh.index_known=item_.index_known;}
        fresh.episode_numbers_known=fresh.index_known&&fresh.parent_index_known;
        if(fresh.title.empty())fresh.title=item_.title;
        if(fresh.alternate_display_title.empty())fresh.alternate_display_title=item_.alternate_display_title;
        if(fresh.alternate_display_title.empty()&&!item_.title.empty()&&!util::looks_like_media_filename(item_.title))fresh.alternate_display_title=item_.title;
        if(fresh.summary.empty())fresh.summary=item_.summary;
        if(fresh.art.empty())fresh.art=item_.art;
        if(fresh.thumb.empty())fresh.thumb=item_.thumb;
        if(fresh.grandparent_thumb.empty())fresh.grandparent_thumb=item_.grandparent_thumb;
        if(fresh.people.empty())fresh.people=item_.people;
        if(fresh.extras.empty())fresh.extras=item_.extras;
        if(item_.explicit_version){
            const auto index=plex::find_media_version(fresh,item_);
            auto selected=index?plex::select_media_version(fresh,*index):std::optional<plex::MediaItem>{};
            if(selected)fresh=std::move(*selected);
            else {pending_play_.reset();hint_="Selected version is no longer available";}
        }
        if(!item_.explicit_version&&(!ctx_.watch||!ctx_.watch->active()))app::PreferredVersions::restore(ctx_.storage,ctx_.auth,fresh);
        if(item_.preplay_tracks.active()&&!plex::retain_preplay_tracks(fresh,item_)){pending_play_.reset();hint_="Selected tracks are no longer available";}
        std::erase_if(fresh.extras,[](const auto& e){return !e.playable()||e.rating_key.empty()||e.rating_key.find_first_not_of("0123456789")!=std::string::npos;});
        item_=std::move(fresh);loaded_=true;
        if(in_children_&&shelf_!=0){if(shelf_count()==0)select_shelf(0);else kids_.set_count(shelf_count());}
        for(auto& e:children_)if(e.rating_key==item_.rating_key)e=item_;
        for(auto& e:episodes_)if(e.rating_key==item_.rating_key)e=item_;
        if(pending_play_){const auto start=pending_primary_&&!buttons().empty()?buttons().front().start_ms:*pending_play_;pending_play_.reset();play_selected(start,pending_primary_);}
    },life_);
}
void DetailScreen::load() {
    if(!accepts_detail()){error_="Item belongs to another connection";return;}
    if(emby_detail()){load_emby();return;}
    if(person_){if(loaded_)return;auto srv=ctx_.server;auto p=*person_;ctx_.exec.async<util::Result<std::vector<plex::MediaItem>>>([srv,p]{return srv->person_items(p);},[this](auto r){loaded_=true;if(r){children_=std::move(*r);select_shelf(0);}else error_=r.error;},life_);return;}
    auto srv = ctx_.server;
    const std::string key = item_.rating_key;
    ctx_.exec.async<util::Result<plex::MediaItem>>(
        [srv, key] { return srv->scope().valid()?srv->item({srv->scope(),provider::Resource::Item,key}):srv->metadata(key,{},true); },
        [this,srv,key](util::Result<plex::MediaItem> r) {
            if(ctx_.server!=srv||!accepts_detail()||item_.rating_key!=key)return;
            if (!r) { error_ = r.error; return; }
            if(r->rating_key!=key||r->type!=item_.type){error_="Unexpected metadata identity";return;}
            loaded_ = true;
            error_.clear();
            if(r->thumb.empty())r->thumb=item_.thumb;
            if(r->art.empty())r->art=item_.art;
            if(r->grandparent_thumb.empty())r->grandparent_thumb=item_.grandparent_thumb;
            if(r->grandparent_rating_key.empty())r->grandparent_rating_key=item_.grandparent_rating_key;
            if(r->parent_rating_key.empty())r->parent_rating_key=item_.parent_rating_key;
            if(r->parent_title.empty())r->parent_title=item_.parent_title;
            if(r->grandparent_title.empty())r->grandparent_title=item_.grandparent_title;
            if(r->title.empty())r->title=item_.title;
            if(r->alternate_display_title.empty())r->alternate_display_title=item_.alternate_display_title;
            if(!r->parent_index_known&&item_.parent_index_known){r->parent_index=item_.parent_index;r->parent_index_known=true;}
            if(r->extras.empty())r->extras=item_.extras;
            if(r->people.empty())r->people=item_.people;
            version_menu_.close();
            if(item_.explicit_version){
                auto index=plex::find_media_version(*r,item_);
                if(index){if(auto chosen=plex::select_media_version(*r,*index))*r=std::move(*chosen);}
                else {hint_="Selected version is no longer available";version_menu_.close();}
            }
            if(!item_.explicit_version&&(!ctx_.watch||!ctx_.watch->active())&&r->rating_key==item_.rating_key&&r->type==item_.type)app::PreferredVersions::restore(ctx_.storage,ctx_.auth,*r);
            item_ = *r;
            if(item_.type=="episode"){preferred_episode_=item_.rating_key;if(item_.grandparent_rating_key.empty())kids_loaded_=true;}
            if(item_.type=="season"&&!item_.parent_rating_key.empty()){preferred_season_=item_.rating_key;load_tv(item_.parent_rating_key);return;}
            if(item_.type=="show"||(item_.type=="episode"&&!item_.grandparent_rating_key.empty())){load_tv(item_.type=="show"?item_.rating_key:item_.grandparent_rating_key);return;}
            std::erase_if(item_.extras,[&](const auto& i){return !i.playable()||i.rating_key.empty()||i.rating_key==item_.rating_key||i.rating_key.find_first_not_of("0123456789")!=std::string::npos;});
            if(!extras_loaded_&&(item_.type=="movie"||item_.type=="show")){extras_loaded_=true;if(item_.extras.empty()){auto srv=ctx_.server;auto key=item_.rating_key;ctx_.exec.async<util::Result<std::vector<plex::MediaItem>>>([srv,key]{return srv->extras(key);},[this](auto extras){if(extras){std::erase_if(*extras,[&](const auto& e){return !e.playable()||e.rating_key.empty()||e.rating_key==item_.rating_key||e.rating_key.find_first_not_of("0123456789")!=std::string::npos;});if(!extras->empty())item_.extras=std::move(*extras);}},life_);}}
            if(!related_loaded_&&(item_.type=="movie"||item_.type=="show")){related_loaded_=true;auto srv=ctx_.server;auto key=item_.rating_key;ctx_.exec.async<util::Result<std::vector<plex::MediaItem>>>([srv,key]{return srv->related(key);},[this](auto r){if(r)related_=std::move(*r);},life_);}
            if((item_.type=="movie"||item_.type=="show")&&(!item_.guids.empty()||!item_.guid.empty()||!cloud_key_.empty())&&!watchlist_busy_&&!watchlist_known_){
                auto tv=ctx_.tv;auto token=ctx_.auth.token;auto item=item_;
                watchlist_busy_=true;
                ctx_.exec.async<util::Result<plex::MediaItem>>([tv,token,item]()mutable{auto m=tv.discover_match(token,item);if(m&&!m->watchlist_known){auto state=tv.watchlist_contains(token,m->rating_key);if(state){m->watchlisted=*state;m->watchlist_known=true;}}return m;},[this](auto m){watchlist_busy_=false;if(m){cloud_key_=m->rating_key;watchlisted_=m->watchlisted;watchlist_known_=m->watchlist_known;}},life_);
            }
            if ((item_.has_children() || (item_.type=="episode"&&!item_.grandparent_rating_key.empty())) && !kids_pending_) {
                kids_pending_=true;
                auto srv2=ctx_.server;const bool episode=item_.type=="episode";const auto key=episode?item_.grandparent_rating_key:item_.rating_key;const bool show=item_.type=="show";
                using ChildrenResult=std::pair<util::Result<std::vector<plex::MediaItem>>,std::vector<plex::MediaItem>>;
                ctx_.exec.async<ChildrenResult>([srv2,key,show]{
                    auto children=srv2->children(key);std::vector<plex::MediaItem> episodes;
                    if(children&&show){auto leaves=srv2->episodes(key);if(leaves)episodes=std::move(*leaves);}
                    return ChildrenResult{std::move(children),std::move(episodes)};
                },[this](ChildrenResult result){
                    kids_pending_=false;auto& c=result.first;
                    if(!c){error_=c.error;return;}
                    const bool first=!kids_loaded_;kids_loaded_=true;
                    const int old_index=shelf_==0?kids_.index():shelf_indices_[0];
                    std::string old_key;if(old_index<int(children_.size()))old_key=children_[old_index].rating_key;
                    children_=std::move(*c);
                    if(item_.type=="episode"){
                        std::erase_if(children_,[](const auto& season){return season.type!="season"||season.rating_key.empty();});
                        // This shelf is additive: never steal focus from Resume or another shelf.
                        // On refresh, preserve the selected season by identity, not row position.
                        int best=-1;
                        if(!old_key.empty())for(int i=0;i<int(children_.size());++i)if(children_[i].rating_key==old_key){best=i;break;}
                        if(best<0)for(int i=0;i<int(children_.size());++i){
                            const auto& season=children_[i];
                            if((!item_.parent_rating_key.empty()&&season.rating_key==item_.parent_rating_key)||
                               (item_.parent_rating_key.empty()&&item_.parent_index_known&&season.index_known&&season.index==item_.parent_index)){best=i;break;}
                        }
                        shelf_indices_[0]=std::clamp(best<0?old_index:best,0,std::max(0,int(children_.size())-1));
                        if(shelf_==0){kids_.set_count(int(children_.size()));kids_.set_index(shelf_indices_[0]);}
                        return;
                    }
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
                        if(first)for(int i=0;i<int(children_.size());++i)if(!preferred_episode_.empty()&&children_[i].rating_key==preferred_episode_){best=i;break;}
                    }
                    if(best<0&&!old_key.empty())for(int i=0;i<int(children_.size());++i)if(children_[i].rating_key==old_key){best=i;break;}
                    if(best>=0&&shelf_==0){kids_.set_index(best);shelf_indices_[0]=best;}
                },life_);
            }
        },
        life_);
}

void DetailScreen::toggle_watched(bool season) {
    if(watched_busy_||(!loaded_&&!season))return;
    pending_play_.reset();
    const auto* selected=season?selected_overview_season():nullptr;
    if(season&&!selected)return;
    if(tv_view_&&!item_.playable())return;
    auto target=selected?*selected:item_;
    if(target.rating_key.empty()||target.type=="show")return;
    if(target.watched()){apply_watched(std::move(target));return;}
    confirm_watched_=std::move(target);confirm_yes_=false;
}
void DetailScreen::apply_watched(plex::MediaItem target){
    if(watched_busy_)return;
    if(emby_detail()){
        auto catalog=ctx_.providers.find(target.source);if(!catalog||!catalog->owns(target.ref(),provider::Resource::Item))return;
        watched_busy_=true;const auto ref=target.ref();const bool watched=!target.watched();
        ctx_.exec.async<util::Result<bool>>([catalog,ref,watched]{return emby::set_watched(*catalog,ref,watched);},[this,catalog,ref,watched,target](auto r){
            watched_busy_=false;if(!ctx_.providers.current(catalog))return;if(!r){error_="Could not update watched state: "+r.error;return;}error_.clear();
            auto update=[&](plex::MediaItem& e){if(e.ref()==ref||(target.type=="season"&&e.source==ref.scope&&e.parent_rating_key==ref.id)){e.view_offset_ms=0;e.view_count=watched?1:0;e.viewed_leaf_count=watched?e.leaf_count:0;}};
            update(item_);for(auto& e:children_)update(e);for(auto& e:episodes_)update(e);for(auto& e:seasons_)update(e);
            if(tv_view_)load_emby_episode();else load();
        },life_);return;
    }
    watched_busy_=true;++season_generation_;auto srv=ctx_.server;const auto key=target.rating_key;const bool was_watched=target.watched();
    ctx_.exec.async<util::Result<bool>>([srv,key,was_watched]{return was_watched?srv->mark_unwatched(key):srv->mark_watched(key);},[this,target,was_watched](auto r){
        watched_busy_=false;
        if(!r){error_="Could not update watched state: "+r.error;return;}
        error_.clear();
        auto update=[&](plex::MediaItem& e){if(e.rating_key==target.rating_key||(target.type=="season"&&e.parent_rating_key==target.rating_key)||(target.type=="show"&&(e.grandparent_rating_key==target.rating_key||e.parent_rating_key==target.rating_key))){e.view_offset_ms=0;e.view_count=was_watched?0:1;e.viewed_leaf_count=was_watched?0:e.leaf_count;}};
        update(item_);for(auto& e:children_)update(e);for(auto& e:episodes_)update(e);for(auto& e:seasons_)update(e);
        if(tv_view_){
            // Refresh counts from Plex without replacing the selected episode or focus.
            refresh_seasons();
            // Rehydrate only the selected episode after successful mutation. It remains selected.
            if(!children_.empty())select_episode(shelf_indices_[0]);
        }else load();
    },life_);
}
void DetailScreen::refresh_seasons(){
    if(emby_detail()||!tv_view_||series_.rating_key.empty())return;
    auto srv=ctx_.server;auto series_key=series_.rating_key;const auto generation=++season_generation_;
    ctx_.exec.async<util::Result<std::vector<plex::MediaItem>>>([srv,series_key]{return srv->children(series_key);},[this,generation](auto result){
        if(generation!=season_generation_||!result)return;
        for(auto& season:seasons_)for(const auto& fresh:*result)if(fresh.rating_key==season.rating_key){season.viewed_leaf_count=fresh.viewed_leaf_count;if(fresh.leaf_count>0)season.leaf_count=fresh.leaf_count;break;}
    },life_);
}
std::optional<std::pair<provider::Ref,provider::Ref>> DetailScreen::provider_pair() const {
    if(emby_detail()||!ctx_.server||!loaded_)return {};
    auto plex=item_.ref();auto emby=alternate_;
    if(tv_view_&&alternate_)plex=series_.ref();
    else if(!emby&&item_.type=="episode"&&item_.rating_key==episode_alternate_key_)emby=episode_alternate_;
    if(!emby||!emby->valid()||!ctx_.server->owns(plex,provider::Resource::Item)||emby->scope.kind!=provider::Kind::Emby||!ctx_.providers.find(emby->scope))return {};
    return std::pair{plex,*emby};
}
int DetailScreen::preferred_provider() const {
    if(auto pair=provider_pair();pair&&(!ctx_.watch||!ctx_.watch->active())){
        const int chosen=app::PreferredProvider::choice(ctx_.storage,pair->first,pair->second);
        if(chosen)return chosen==3?0:chosen==4?3:chosen;
    }
    return ctx_.settings.shared_content_preference;
}
void DetailScreen::open_provider_preference(){
    auto pair=provider_pair();if(!pair)return;
    const int choice=app::PreferredProvider::choice(ctx_.storage,pair->first,pair->second);
    OptionsMenu::Columns cols;cols[0]={{"Use global preference",0,choice==0},{"Ask",3,choice==3},{"Plex",1,choice==1},{"Emby",2,choice==2},{"Best available",4,choice==4}};
    detail_option_=DetailOption::PreferredProvider;version_menu_.set_titles({"Preferred playback source","",""});version_menu_.open(cols,0);
}
void DetailScreen::save_provider_preference(int value){
    auto pair=provider_pair();if(!pair||!app::PreferredProvider::remember(ctx_.storage,pair->first,pair->second,value)){hint_="Could not save playback preference";return;}
    hint_="Playback preference saved";
}
namespace {
// Copy only an unambiguous, freshly resolved movie/episode with matching identity, edition metadata and similar runtime.
// A partial viewing position is not a watched-state decision.
bool safe_watched_pair(const provider::MediaItem& a,const provider::MediaItem& b){
    if((a.type!="movie"&&a.type!="episode")||!provider::same_external_title(a,b)||a.edition_title!=b.edition_title||(a.year>0&&b.year>0&&a.year!=b.year)||a.duration_ms<=0||b.duration_ms<=0)return false;
    const auto difference=std::max(a.duration_ms,b.duration_ms)-std::min(a.duration_ms,b.duration_ms);
    return difference<=std::min<int64_t>(90000,std::min(a.duration_ms,b.duration_ms)/50);
}
}
void DetailScreen::open_watched_sync(){
    auto pair=provider_pair();if(!pair)return;
    OptionsMenu::Columns cols;const bool enabled=app::sync_enabled(ctx_.storage,pair->first,pair->second);cols[0]={{"Plex to Emby",1,false},{"Emby to Plex",2,false},{enabled?"Disable progress sync":"Enable progress sync",enabled?4:3,false}};
    detail_option_=DetailOption::WatchedSync;version_menu_.set_titles({"Copy watched status","",""});version_menu_.open(cols,0);
}
void DetailScreen::prepare_watched_sync(int direction){
    auto pair=provider_pair();if(!pair||(direction<1||direction>4)||sync_busy_||(ctx_.watch&&ctx_.watch->active()))return;
    if(direction==4){hint_=app::set_sync(ctx_.storage,pair->first,pair->second,false)?"Progress sync disabled":"Could not save preference";return;}
    auto plex=ctx_.server;auto emby=ctx_.providers.find(pair->second.scope);if(!plex||!emby)return;
    sync_busy_=true;hint_="Checking matching media...";error_.clear();
    using R=util::Result<WatchedSync>;
    ctx_.exec.async<R>([plex,emby,pair=*pair,direction]{
        auto a=plex->item(pair.first),b=emby->item(pair.second);
        if(!a||!b||a->ref()!=pair.first||b->ref()!=pair.second||!safe_watched_pair(*a,*b))return R::fail("Could not verify the same movie or episode on both servers.");
        const auto& from=direction==1?*a:*b;
        if(direction==3&&!app::safe_sync_pair(*a,*b))return R::fail("Could not verify matching media.");
        if(direction!=3&&from.view_offset_ms!=0)return R::fail("The source has a resume position. Watched status was not copied.");
        return R::ok({std::move(*a),std::move(*b),direction==1});
    },[this,plex,emby,pair=*pair,direction](auto result){
        sync_busy_=false;hint_.clear();if(ctx_.server!=plex||!ctx_.providers.current(emby)||provider_pair()!=std::optional{pair})return;
        if(!result){hint_=result.error;return;}
        if(direction==3){hint_=app::set_sync(ctx_.storage,pair.first,pair.second,true)?"Progress sync enabled":"Could not save preference";return;}
        const auto& from=result->to_emby?result->plex:result->emby;const auto& to=result->to_emby?result->emby:result->plex;
        if(from.watched()==to.watched()&&to.view_offset_ms==0){hint_="Watched status is already the same";return;}
        watched_sync_=std::move(*result);confirm_yes_=false;
    },life_);
}
void DetailScreen::apply_watched_sync(){
    if(!watched_sync_||sync_busy_||(ctx_.watch&&ctx_.watch->active()))return;
    auto copy=std::move(*watched_sync_);watched_sync_.reset();auto pair=provider_pair();if(!pair||pair->first!=copy.plex.ref()||pair->second!=copy.emby.ref())return;
    auto plex=ctx_.server;auto emby=ctx_.providers.find(pair->second.scope);if(!plex||!emby)return;
    sync_busy_=true;hint_="Updating watched status...";
    ctx_.exec.async<util::Result<bool>>([plex,emby,copy]{
        auto a=plex->item(copy.plex.ref()),b=emby->item(copy.emby.ref());
        if(!a||!b||a->ref()!=copy.plex.ref()||b->ref()!=copy.emby.ref()||!safe_watched_pair(*a,*b)||a->watched()!=copy.plex.watched()||b->watched()!=copy.emby.watched()||a->view_offset_ms!=copy.plex.view_offset_ms||b->view_offset_ms!=copy.emby.view_offset_ms)return util::Result<bool>::fail("Playback status changed. Please try again.");
        if(copy.to_emby)return emby::set_watched(*emby,b->ref(),a->watched());
        return b->watched()?plex->mark_watched(a->rating_key):plex->mark_unwatched(a->rating_key);
    },[this,plex,emby,copy](auto result){
        sync_busy_=false;hint_.clear();if(ctx_.server!=plex||!ctx_.providers.current(emby))return;
        if(!result){hint_=result.error;return;}
        if(!copy.to_emby&&item_.ref()==copy.plex.ref()){item_.view_offset_ms=0;item_.view_count=copy.emby.watched()?1:0;}
        hint_="Watched status copied";
    },life_);
}
void DetailScreen::play_selected(int64_t start,bool primary){
    if(item_.arr_placeholder)return;
    if(emby_detail()){
        if(!item_.playable())return;
        if(!ctx_.providers.find(item_.source)){error_="Emby connection unavailable";return;}
        if(!loaded_){hint_="Still loading, try again in a moment";return;}
        hint_.clear();error_.clear();EmbyChoice choice;
        if((!ctx_.watch||!ctx_.watch->active()))if(auto it=emby_choices_.find(item_.ref().key());it!=emby_choices_.end()){
            if(!emby_version()){hint_="Selected version is no longer available";return;}choice=it->second;
        }
        if(choice.source.empty()&&ctx_.settings.shared_content_preference==3&&(!ctx_.watch||!ctx_.watch->active())){
            auto cap=app::quality_options()[app::effective_quality(ctx_.storage,item_.source,ctx_.settings)].max_kbps;
            if(auto best=provider::best_version(item_,cap,start))choice.source=item_.versions[*best].id;
        }
        ctx_.nav.push(emby_player(ctx_,item_.ref(),primary||start>0,{},0,choice.source,choice.audio,choice.subtitle));return;
    }
    source_resume_=primary||start>0;
    if(!loaded_){if(tv_view_&&!error_.empty())return;if(tv_view_){pending_play_=start;pending_primary_=primary;hint_="Loading episode…";}else hint_="Still loading, try again in a moment";return;}
    if(item_.type=="episode"&&item_.rating_key==episode_alternate_key_&&episode_alternate_&&ctx_.providers.find(episode_alternate_->scope)&&preferred_provider()!=1){offer_sources(start,*episode_alternate_);return;}
    auto catalog=alternate_?ctx_.providers.find(alternate_->scope):nullptr;
    if(!catalog||catalog->scope().kind!=provider::Kind::Emby||preferred_provider()==1){play_plex(start);return;}
    if(item_.type=="movie"){offer_sources(start,*alternate_);return;}
    if(item_.type!="episode"||!item_.episode_numbers_known){play_plex(start);return;}
    auto show=*alternate_;auto episode=item_;auto srv=ctx_.server;auto generation=++source_generation_;
    source_checking_=true;hint_="Checking playback sources…";error_.clear();
    ctx_.exec.async<util::Result<std::optional<provider::Ref>>>([catalog,show,episode]{return provider::matching_episode(*catalog,show,episode);},[this,catalog,srv,generation,episode,start](auto result){
        if(generation!=source_generation_)return;
        source_checking_=false;hint_.clear();
        if(ctx_.server!=srv||!ctx_.providers.current(catalog)||item_.ref()!=episode.ref())return;
        if(!result){hint_="Could not check Emby. Choose Plex to play now.";source_start_=start;play_catalog_=nullptr;play_alternate_.reset();detail_option_=DetailOption::Provider;OptionsMenu::Columns cols;cols[0].push_back({source_label("Plex",item_),1,true});version_menu_.set_titles({"Play from", "", ""});version_menu_.open(cols,0);return;}
        if(*result)offer_sources(start,**result);else play_plex(start);
    },life_);
}
void DetailScreen::offer_sources(int64_t start,const provider::Ref& alternate){
    play_catalog_=ctx_.providers.find(alternate.scope);if(!play_catalog_){play_plex(start);return;}
    source_start_=start;play_alternate_=alternate;
    if(preferred_provider()==2){choose_source(2);return;}
    auto catalog=play_catalog_;auto srv=ctx_.server;auto item=item_.ref();auto generation=++source_generation_;
    source_checking_=true;hint_="Checking playback sources…";error_.clear();
    ctx_.exec.async<util::Result<provider::MediaItem>>([catalog,alternate]{return catalog->item(alternate);},[this,catalog,srv,item,alternate,generation,start](auto result){
        if(generation!=source_generation_)return;
        source_checking_=false;hint_.clear();
        if(ctx_.server!=srv||item_.ref()!=item||!ctx_.accepts_plex(item_.source))return;
        if(!ctx_.providers.current(catalog)){play_catalog_.reset();play_alternate_.reset();error_="Emby connection unavailable";return;}
        if(preferred_provider()==3&&result&&result->ref()==alternate&&safe_watched_pair(item_,*result)&&(!ctx_.watch||!ctx_.watch->active())&&!item_.explicit_version&&!item_.preplay_tracks.active()){
            const int pc=app::quality_options()[app::effective_quality(ctx_.storage,item_.source,ctx_.settings)].max_kbps;
            const int ec=app::quality_options()[app::effective_quality(ctx_.storage,alternate.scope,ctx_.settings)].max_kbps;
            auto plex_item=item_;auto emby_item=*result;std::string emby_source;int audio=-1,subtitle=-1;
            if(auto n=provider::best_version(plex_item,pc,start))if(auto v=plex::select_media_version(plex_item,*n))plex_item=std::move(*v);
            const int64_t emby_start=source_resume_?emby_item.view_offset_ms:0;
            std::optional<size_t> best;
            if(auto saved=emby::load_choice(ctx_.storage,alternate)){
                for(size_t n=0;n<emby_item.versions.size();++n)if(emby_item.versions[n].id==saved->source&&emby_item.versions[n].duration_ms>emby_start){best=n;audio=saved->audio;subtitle=saved->subtitle;break;}
            }else best=provider::best_version(emby_item,ec,emby_start);
            if(best){const auto& v=emby_item.versions[*best];emby_source=v.id;emby_item.width=v.width;emby_item.height=v.height;emby_item.bitrate_kbps=v.bitrate_kbps;}
            auto p=provider::source_rank(plex_item.width,plex_item.height,plex_item.bitrate_kbps,pc),e=provider::source_rank(emby_item.width,emby_item.height,emby_item.bitrate_kbps,ec);
            if(p&&e){
                play_catalog_.reset();play_alternate_.reset();
                if(*e>*p){ctx_.nav.push(emby_player(ctx_,alternate,source_resume_,{},0,emby_source,audio,subtitle));return;}
                hint_.clear();error_.clear();ctx_.nav.push(std::make_unique<PlayerScreen>(ctx_,std::move(plex_item),start));return;
            }
        }
        OptionsMenu::Columns cols;
        cols[0].push_back({source_label("Plex",item_),1,false});
        cols[0].push_back({source_label("Emby",result&&result->ref()==alternate?*result:provider::MediaItem{},ctx_.settings.audio_lang),2,false});
        detail_option_=DetailOption::Provider;version_menu_.set_titles({"Play from", "", ""});version_menu_.open(cols,0);
    },life_);
}
void DetailScreen::choose_source(int value){
    const bool emby_available=play_alternate_&&play_catalog_&&ctx_.providers.current(play_catalog_)&&play_catalog_->owns(*play_alternate_,provider::Resource::Item);
    auto selected=play_alternate_;
    play_catalog_.reset();play_alternate_.reset();
    if(value==1){play_plex(source_start_);return;}
    if(value==2){hint_.clear();if(!emby_available){error_="Emby connection unavailable";return;}error_.clear();ctx_.nav.push(emby_player(ctx_,*selected,source_resume_));}
}
void DetailScreen::play_plex(int64_t start){
    if(!ctx_.accepts_plex(item_.source))return;
    if(item_.parts.empty()){error_="The server returned no playable file for this item";return;}
    if(item_.explicit_version&&item_.duration_ms>0&&start>=item_.duration_ms){error_="Resume position is outside this version; choose Start over";return;}
    auto playback=item_;
    if(preferred_provider()==3&&!playback.explicit_version&&!playback.preplay_tracks.active()&&(!ctx_.watch||!ctx_.watch->active())){
        auto cap=app::quality_options()[app::effective_quality(ctx_.storage,playback.source,ctx_.settings)].max_kbps;
        if(auto n=provider::best_version(playback,cap,start))if(auto selected=plex::select_media_version(playback,*n))playback=std::move(*selected);
    }
    // The intent is for this launch only; returning from playback reads fresh PMS preferences
    // (including changes made in the player). Pin the selected part during metadata refresh.
    if(playback.preplay_tracks.active()&&playback.media_index<playback.versions.size()&&plex::selectable_version(playback.versions[playback.media_index]))playback.explicit_version=true;
    item_.preplay_tracks={};
    for(auto& e:children_)if(e.rating_key==item_.rating_key)e.preplay_tracks={};
    for(auto& e:episodes_)if(e.rating_key==item_.rating_key)e.preplay_tracks={};
    hint_.clear();error_.clear();ctx_.nav.push(std::make_unique<PlayerScreen>(ctx_,std::move(playback),start));
}

void DetailScreen::update_watchlist(bool add){
    if(watchlist_busy_)return;
    watchlist_busy_=true;hint_="Updating Watchlist...";error_.clear();
    auto tv=ctx_.tv;auto token=ctx_.auth.token;auto key=cloud_key_;
    ctx_.exec.async<util::Result<bool>>([tv,token,key,add]()mutable{return tv.set_watchlist(token,key,add);},[this,add](auto r){watchlist_busy_=false;if(r)watchlisted_=add;hint_=r?(add?"Added to Watchlist":"Removed from Watchlist"):r.error;},life_);
}
void DetailScreen::on_key(Key k) {
    if(!accepts_detail()){if(k==Key::Back)ctx_.nav.pop();return;}
    if(sync_busy_)return;
    if(watched_sync_){
        if(k==Key::Back){watched_sync_.reset();return;}
        if(k==Key::Left||k==Key::Right){confirm_yes_=k==Key::Right;return;}
        if(k==Key::Ok){if(confirm_yes_)apply_watched_sync();else watched_sync_.reset();}return;
    }
    if(source_checking_){if(k==Key::Back){++source_generation_;source_checking_=false;hint_.clear();}return;}
    if(track_busy_){if(k==Key::Back&&track_cancelable_){++track_generation_;track_busy_=track_cancelable_=false;hint_.clear();open_tracks(false);}return;}
    if(trailer_loading_){if(k==Key::Back){++trailer_generation_;trailer_loading_=false;hint_.clear();}return;}
    if(continue_busy_||(rating_busy_&&k!=Key::Back))return;
    if(more_menu_){
        if(k==Key::Back)more_menu_=false;
        else if(k==Key::Up)more_focus_=std::max(0,more_focus_-1);
        else if(k==Key::Down)more_focus_=std::min(int(more_actions().size())-1,more_focus_+1);
        else if(k==Key::Ok)activate_more();
        return;
    }
    if(rating_menu_){
        if(k==Key::Back||(k==Key::Ok&&rating_focus_==-2)){rating_menu_=false;rating_target_.reset();return;}
        if(k==Key::Left){if(rating_focus_==-2)rating_focus_=-1;else if(rating_focus_==-1)rating_focus_=-3;else if(rating_focus_>=0)rating_focus_=std::max(1,rating_focus_-1);}
        if(k==Key::Right){if(rating_focus_==-3)rating_focus_=-1;else if(rating_focus_==-1)rating_focus_=-2;else if(rating_focus_>=0)rating_focus_=std::min(10,rating_focus_+1);}
        if(k==Key::Down&&rating_focus_>=0)rating_focus_=-3;
        if(k==Key::Up&&rating_focus_<0)rating_focus_=rating_value_;
        if(rating_focus_>=0)rating_value_=rating_focus_;
        if(k==Key::Ok){if(rating_focus_>=0)rating_focus_=-3;else choose_detail_option(rating_focus_==-3?rating_value_:-1);}return;
    }
    if(version_menu_.is_open()){int c=0,v=0;if(version_menu_.on_key(k,&c,&v))choose_detail_option(v);else if(k==Key::Back&&detail_option_==DetailOption::Provider){play_catalog_.reset();play_alternate_.reset();}else if(k==Key::Back&&detail_option_!=DetailOption::Version){if(detail_option_==DetailOption::SubtitleLanguage||detail_option_==DetailOption::SubtitleResults)open_tracks(false);else open_more();}return;}
    if(confirm_watched_){
        if(k==Key::Back){confirm_watched_.reset();return;}
        if(k==Key::Left||k==Key::Right){confirm_yes_=k==Key::Right;return;}
        if(k==Key::Ok){auto target=*confirm_watched_;confirm_watched_.reset();if(confirm_yes_)apply_watched(std::move(target));}return;
    }
    if(k!=Key::Ok)pending_play_.reset();
    if (k == Key::Back) {
        if(arr_opened_from_overview_){++episode_generation_;++season_generation_;arr_opened_from_overview_=false;tv_view_=false;item_=series_;children_=seasons_;shelf_=0;season_focus_=false;in_children_=!children_.empty();kids_.set_count(int(children_.size()));kids_.set_index(season_index_);shelf_indices_[0]=kids_.index();loaded_=true;hint_.clear();error_.clear();return;}
        ctx_.nav.pop(); return;
    }
    shelf_interacted_=true;
    if(person_){kids_.set_columns(7);if(k==Key::Left)kids_.move(Dir::Left);else if(k==Key::Right)kids_.move(Dir::Right);else if(k==Key::Up)kids_.move(Dir::Up);else if(k==Key::Down)kids_.move(Dir::Down);else if(k==Key::Ok)open_selected();return;}
    const auto btns = buttons();
    if(tv_view_&&season_focus_){
        if((k==Key::Left||k==Key::Right)&&!seasons_.empty()){int next=std::clamp(season_index_+(k==Key::Left?-1:1),0,int(seasons_.size())-1);if(next!=season_index_)select_season(next);}
        else if(k==Key::Down||k==Key::Ok){season_focus_=false;in_children_=false;button_=0;}
        return;
    }
    if(tv_view_&&in_children_&&shelf_==0){
        if(k==Key::Left||k==Key::Right){int old=kids_.index();kids_.move(k==Key::Left?Dir::Left:Dir::Right);if(old!=kids_.index())select_episode(kids_.index());return;}
        if(k==Key::Up){in_children_=false;button_=0;return;}
        if(k==Key::Ok){if(!btns.empty()&&!children_.empty())play_selected(btns.front().start_ms,true);return;}
    }
    if (in_children_) {
        kids_.set_count(shelf_count());
        if (k == Key::Left) kids_.move(Dir::Left);
        else if (k == Key::Right) kids_.move(Dir::Right);
        else if(k==Key::Up||k==Key::Down){auto s=shelves();auto it=std::find(s.begin(),s.end(),shelf_);if(it!=s.end()){if(k==Key::Down&&std::next(it)!=s.end())select_shelf(*std::next(it));else if(k==Key::Up){if(it!=s.begin())select_shelf(*std::prev(it));else if(tv_view_){season_focus_=true;in_children_=false;}else if(!btns.empty())in_children_=false;}}}
        else if(k==Key::Ok)open_selected();
        return;
    }
    if (k == Key::Left) button_ = std::max(0, button_ - 1);
    else if (k == Key::Right) button_ = std::max(0,std::min(static_cast<int>(btns.size()) - 1, button_ + 1));
    else if(k==Key::Up&&tv_view_)season_focus_=true;
    else if (k == Key::Down && !shelves().empty()) select_shelf(shelves().front());
    else if (k == Key::Ok && button_ >=0 && button_ < static_cast<int>(btns.size())) {
        if (btns[button_].more){open_more();return;}
        if (btns[button_].version){open_versions();return;}
        if (btns[button_].toggle_watched) { toggle_watched(btns[button_].season_watched); return; }
        play_selected(btns[button_].start_ms,button_==0);
    }
}

bool DetailScreen::on_pointer_click(int x,int y){if(sync_busy_)return true;if(watched_sync_){if(hit_at(x,y)!=6000&&hit_at(x,y)!=6001)return true;return Screen::on_pointer_click(x,y);}if(source_checking_||track_busy_||trailer_loading_||continue_busy_||rating_busy_)return true;if(more_menu_){const int id=hit_at(x,y);if(id>=8100&&id<8100+int(more_actions().size())){more_focus_=id-8100;activate_more();}else more_menu_=false;return true;}if(rating_menu_){int id=hit_at(x,y);if(id>=8001&&id<=8013){focus_hit(id);if(id>8010)on_key(Key::Ok);}return true;}if(version_menu_.is_open()){int c=0,v=0;if(version_menu_.choose_hit(hit_at(x,y)-7000,&c,&v))choose_detail_option(v);else if(!version_menu_.inside(x,y))version_menu_.close();return true;}if(confirm_watched_&&hit_at(x,y)!=6000&&hit_at(x,y)!=6001)return false;return Screen::on_pointer_click(x,y);}
void DetailScreen::on_pointer_move(int x,int y){
    const int id=hit_at(x,y);
    // Do not move a different shelf out from under the pointer before a click.
    if(!person_&&in_children_&&shelf_!=0&&id>=1000&&id<5000&&(id-1000)/1000!=shelf_)return;
    Screen::on_pointer_move(x,y);
}
void DetailScreen::focus_hit(int id) {
    if(sync_busy_)return;
    if(watched_sync_){if(id==6000||id==6001)confirm_yes_=id==6001;return;}
    if(source_checking_)return;
    if(continue_busy_||rating_busy_||track_busy_)return;
    if(more_menu_){if(id>=8100&&id<8100+int(more_actions().size()))more_focus_=id-8100;return;}
    if(rating_menu_){if(id>=8001&&id<=8013){rating_focus_=id<=8010?id-8000:id==8011?-1:id==8012?-2:-3;if(rating_focus_>=0)rating_value_=rating_focus_;}return;}
    if(version_menu_.is_open()){version_menu_.hover(id-7000);return;}
    if(confirm_watched_){if(id==6000||id==6001)confirm_yes_=id==6001;return;}
    if(tv_view_&&id>=5000&&id<5000+int(seasons_.size())){season_focus_=true;in_children_=false;if(id-5000!=season_index_)select_season(id-5000);return;}
    season_focus_=false;
    if(id>=1000){
        int section=person_?0:(id-1000)/1000,index=person_?id-1000:(id-1000)%1000;
        if(section<0||section>3)return;
        auto available=shelves();if(std::find(available.begin(),available.end(),section)==available.end())return;
        shelf_interacted_=true;if(shelf_!=section)select_shelf(section);
        if(index>=0&&index<shelf_count()){in_children_=true;kids_.set_count(shelf_count());kids_.set_index(index);if(tv_view_&&section==0&&index!=shelf_indices_[0])select_episode(index);}
    }else if(id>=0&&id<int(buttons().size())){if(in_children_||button_!=id)pending_play_.reset();shelf_interacted_=true;in_children_=false;button_=id;}
}

void DetailScreen::draw_shelf(IRenderer& r,int section,int y){
    const std::string label=section==0?(item_.type=="show"&&(children_.empty()||children_.front().type!="episode")?"Seasons":"Episodes"):section==1?"Cast & Crew":section==2?"Extras":"Related Movies & TV Shows";
    const int count=section==0?int(children_.size()):section==1?int(shelf_people().size()):section==2?int(shelf_extras().size()):int(related_.size());
    if(count<=0)return;
    const int selected=std::clamp(section==shelf_?kids_.index():shelf_indices_[section],0,count-1);
    r.draw_text(label,kMargin,y-50,32,theme::kText);
    r.draw_text(std::to_string(selected+1)+" / "+std::to_string(count),kScreenW-kMargin,y-44,22,theme::kTextDim,Align::Right);
    const auto sections=shelves();
    const auto here=std::find(sections.begin(),sections.end(),section);
    if(here!=sections.end()&&std::next(here)!=sections.end()&&here==sections.begin()){
        const char* names[]={"Episodes","Cast & Crew","Extras","Related"};
        r.draw_text(std::string("Down: ")+names[*std::next(here)],kScreenW-kMargin-165,y-44,22,theme::kTextDim,Align::Right);
    }
    const bool episode_cards=section==0&&(tv_view_||item_.type=="season"||(!children_.empty()&&children_.front().type=="episode"));
    const bool wide=section==2||episode_cards;
    const int usable=kScreenW-2*kMargin, gap=wide?24:20;
    const int visible=std::max(1,(usable+gap)/((wide?320:150)+gap));
    const int cardW=(usable-(visible-1)*gap)/visible;
    const int cardH=wide?cardW*9/16:cardW*kKidH/kKidW;
    int& first=shelf_first_[section];
    first=std::clamp(first,0,std::max(0,count-visible));
    if(selected<first)first=selected;
    else if(selected>=first+visible)first=selected-visible+1;
    for(int i=first;i<std::min(count,first+visible)&&i<1000;++i){
        Rect rc{kMargin+(i-first)*(cardW+gap),y,cardW,cardH};
        const bool focused=in_children_&&section==shelf_&&i==selected;
        if(section==1){const auto& p=shelf_people()[i];int tex=0;if(emby_detail()){provider::MediaItem person;person.source=p.source;person.rating_key=p.id;tex=ctx_.artwork(person,p.thumb,kKidW*2,kKidH*2,416);}else tex=ctx_.plex_artwork(p.thumb,kKidW*2,kKidH*2,416);draw_card(r,rc,tex,p.name,p.role,focused,0,{},20);}
        else if(episode_cards){const auto& c=children_[i];const auto status=acquisition(c);draw_wide_card(r,rc,c.arr_placeholder?0:ctx_.artwork(c,c.thumb,660,372,660),std::string("E") + std::to_string(c.index)+"  "+c.pretty_title(),status?status->label:std::string{},focused,c.arr_placeholder?-1:item_progress(c),{!c.arr_placeholder&&c.watched(),0},c.arr_placeholder);if(status&&status->show_progress(ctx_.settings.hide_completed_arr))draw_acquisition_bar(r,{rc.x+2,rc.y+rc.h+12,rc.w-4,8},status->fraction,status->downloading);}
        else if(section==2){const auto& c=shelf_extras()[i];draw_wide_card(r,rc,ctx_.artwork(c,c.landscape_image(),660,372,660),c.pretty_title(),{},focused,item_progress(c));}
        else{const auto& c=(section==0?children_:related_)[i];const auto status=section==0?acquisition(c):std::optional<arr::Status>{};draw_card(r,rc,ctx_.artwork(c.arr_placeholder?series_:c,c.thumb,kKidW*2,kKidH*2,416),c.type=="episode"?std::string("E") + std::to_string(c.index)+"  "+c.pretty_title():c.pretty_title(),status?status->label:std::string{},focused,c.arr_placeholder?-1:item_progress(c),{!c.arr_placeholder&&c.watched(),c.unwatched_count()},0,status&&status->show_progress(ctx_.settings.hide_completed_arr),c.arr_placeholder);if(status&&status->show_progress(ctx_.settings.hide_completed_arr))draw_acquisition_bar(r,{rc.x+2,rc.y+rc.h+12,rc.w-4,8},status->fraction,status->downloading);}
        add_hit({rc.x,rc.y,rc.w,rc.h+(wide?0:80)},1000+section*1000+i);
    }
}

void DetailScreen::draw(IRenderer& r) {
    draw_background(r);
    if(!accepts_detail()){draw_header(r,"Details");r.draw_text("Item connection unavailable",kMargin,200,32,theme::kText);return;}
    if(person_){draw_header(r,person_->name,"Cast & Crew");r.draw_text(loaded_?(children_.empty()?"No matching library titles":"Movies & TV Shows"):"Loading library titles…",kMargin,150,36,theme::kText);if(!error_.empty())r.draw_text(error_,kMargin,210,26,theme::kTextDim);const int cols=7,first=std::max(0,kids_.index()/cols-1)*cols;for(int i=first;i<std::min(int(children_.size()),first+cols*2);++i){auto& c=children_[i];Rect rc{kMargin+(i-first)%cols*250,240+(i-first)/cols*400,180,270};draw_card(r,rc,ctx_.artwork(c,c.thumb,360,540,540),c.pretty_title(),{},i==kids_.index(),item_progress(c),{});add_hit(rc,1000+i);}return;}
    const auto available=shelves();
    auto focused_shelf=std::find(available.begin(),available.end(),shelf_);
    if(!confirm_watched_&&in_children_&&focused_shelf!=available.end()&&(focused_shelf!=available.begin()||(tv_view_&&shelf_!=0))){
        draw_header(r,item_title(item_),"Details");
        r.draw_text("Up to return to overview  ·  Left / Right to browse",kMargin,155,26,theme::kTextDim);
        const int first=std::max(0,int(focused_shelf-available.begin())-1);
        for(int j=first;j<std::min(first+2,int(available.size()));++j)draw_shelf(r,available[j],290+(j-first)*375);
        return;
    }
    if (!item_.art.empty()||!item_.thumb.empty()) {
        const int art = ctx_.artwork(item_.arr_placeholder?series_:item_,item_.art.empty()?item_.thumb:item_.art,1600,900,1280);
        if (art) {
            r.draw_texture_cover(art, {0, 0, kScreenW, kScreenH});
            r.fill_rect({0, 0, kScreenW, kScreenH}, {6, 8, 14, 190});
            r.fill_gradient({0, kScreenH / 2, kScreenW, kScreenH / 2}, {6, 8, 14, 0}, {6, 8, 14, 255});
        }
    }
    // Choose the layout from the incoming media type, not the arrival of async data.
    // The top tabs and bottom shelf occupy their final positions from frame one.
    const bool episode_layout=tv_view_||item_.type=="episode"||item_.type=="season";
    const int posterY=episode_layout?150:kPosterY, posterH=episode_layout?500:kPosterH;
    if(episode_layout){
        r.draw_text(tv_view_?series_.pretty_title():item_.type=="episode"?item_.grandparent_title:item_.parent_title,kMargin,24,34,theme::kText,Align::Left,1700);
        r.draw_text("Seasons",kMargin,88,26,theme::kTextDim);
        if(!tv_view_){
            const std::string label=item_.type=="season"?item_.pretty_title():item_.parent_index_known?"Season "+std::to_string(item_.parent_index):kids_loaded_||!error_.empty()?"Unavailable":"Loading seasons…";
            draw_chip(r,{kMargin+180,76,205,54},label,false,true);
        }
        const int visible=7,first=std::max(0,season_index_-visible+1);
        for(int i=first;i<std::min(int(seasons_.size()),first+visible);++i){Rect rc{kMargin+180+(i-first)*218,76,205,54};draw_chip(r,rc,seasons_[i].pretty_title(),season_focus_&&i==season_index_,i==season_index_);add_hit(rc,5000+i);}
    }
    const auto poster=tv_view_&&!series_.thumb.empty()?series_.thumb:episode_layout&&!item_.grandparent_thumb.empty()?item_.grandparent_thumb:item_.thumb.empty()?item_.grandparent_thumb:item_.thumb;
    const int tex = emby_detail()?ctx_.artwork(tv_view_&&!series_.thumb.empty()?series_:item_,poster,kPosterW*2,posterH*2,posterH*2):ctx_.plex_artwork(poster,kPosterW*2,posterH*2,posterH*2);
    r.fill_round_rect({kMargin + 6, posterY + 12, kPosterW, posterH}, 12, theme::kShadow);
    r.fill_round_rect({kMargin, posterY, kPosterW, posterH}, 12, theme::kPanel);
    if (tex) r.draw_texture_cover(tex, {kMargin + 2, posterY + 2, kPosterW - 4, posterH - 4});


    if(item_.watched()){r.fill_round_rect({kMargin+kPosterW-64,posterY+14,50,50},25,theme::kGreen);check_icon(r,kMargin+kPosterW-39,posterY+39,theme::kText);}
    const int x = kMargin + kPosterW + 60, w = kScreenW - x - kMargin;
    r.draw_text(episode_layout?item_.pretty_title():item_title(item_), x, posterY, 60, theme::kText, Align::Left, w);
    std::string meta = item_.type == "episode" ? (episode_layout?std::string("S") + std::to_string(item_.parent_index)+"E"+std::to_string(item_.index):item_subtitle(item_)) : std::string();
    auto add = [&](const std::string& s) { if (!s.empty()) meta += (meta.empty() ? "" : "   |   ") + s; };
    if (item_.type != "episode" && item_.year > 0) add(std::to_string(item_.year));
    add(item_.content_rating);
    if(item_.type=="movie")add(item_.edition_title);
    
    if (item_.duration_ms > 0) add(std::to_string(item_.duration_ms / 60000) + " min");

    r.draw_text(meta, x, posterY + 84, 30, theme::kTextDim, Align::Left, w);

    int y = posterY + 125;
    auto status=acquisition(item_);
    if(status){const bool bar=status->show_progress(ctx_.settings.hide_completed_arr);r.draw_text(status->label,x,y,25,theme::kTextDim,Align::Left,bar?w-280:w);if(bar)draw_acquisition_bar(r,{x+w-260,y+10,250,10},status->fraction,status->downloading);y+=36;}
    std::string technical=provider::media_summary(item_);
    if(plex::supports_version_selection(item_)&&item_.versions.size()>1)technical=plex::version_label(item_.versions[item_.media_index<item_.versions.size()?item_.media_index:0],item_.media_index<item_.versions.size()?item_.media_index:0);
    if(!technical.empty()){r.draw_text(technical,x,y,20,theme::kTextDim,Align::Left,w);y+=27;}
    std::string tags;for(const auto& g:item_.genres){if(!tags.empty())tags+="  ·  ";tags+=g;}
    for(const auto& line:wrap_text(r,tags,25,w,3)){r.draw_text(line,x,y,25,theme::kTextDim,Align::Left,w);y+=31;}
    const auto ratings=item_ratings(item_,false);
    if(!ratings.empty()){r.draw_text(ratings,x,y,25,theme::kAccent,Align::Left,w);y+=34;}
    if(emby_detail()&&(item_.user_rating==10||item_.user_rating==0)){r.draw_text(item_.user_rating==10?"Liked":"Disliked",x,y,25,theme::kTextDim);y+=31;}
    else if(!emby_detail()&&std::isfinite(item_.user_rating)&&item_.user_rating>=0&&item_.user_rating<=10){
        const int value=std::clamp(int(std::lround(item_.user_rating)),0,10);
        const int sx=x;
        for(int i=0;i<5;++i)draw_star<12>(r,sx+12+i*29,y+14,std::clamp(value-i*2,0,2));
        y+=31;
    }
    y+=10;
    for (const auto& l : wrap_text(r, item_.summary, 30, w, std::max(1,(posterY+posterH-100-y)/40))) { r.draw_text(l, x, y, 30, theme::kText); y += 40; }

    const auto btns = buttons();
    int bx = x;
    for (size_t i = 0; i < btns.size(); ++i) {
        const auto compact=[](const Button& b){return b.more||b.toggle_watched||b.label=="Start over";};
        const int small=int(std::count_if(btns.begin(),btns.end(),compact));
        const int wide=std::max(1,int(btns.size())-small);
        const int budget=(w-24*std::max(0,int(btns.size())-1)-small*90)/wide;
        const int bw=compact(btns[i])?90:std::min(budget,std::max(220,r.text_width(btns[i].label,34)+80));
        if(btns[i].more){
            Rect rc{bx,posterY+posterH-90,bw,80};bool focus=!in_children_&&!season_focus_&&int(i)==button_;r.fill_round_rect(rc,12,focus?theme::kAccent:theme::kPanelLight);auto ink=focus?theme::kAccentText:theme::kText;for(int j=-1;j<=1;++j)r.fill_round_rect({rc.x+rc.w/2+j*16-4,rc.y+36,8,8},4,ink);if(focus)r.draw_text("More",bx+bw/2,rc.y-30,20,theme::kText,Align::Center);
        }else if(btns[i].toggle_watched||btns[i].label=="Start over"){
            bool focus=!in_children_&&!season_focus_&&int(i)==button_;Rect rc{bx,posterY+posterH-90,bw,80};if(btns[i].toggle_watched){auto ink=focus?theme::kAccentText:theme::kText;r.fill_round_rect(rc,12,focus?theme::kAccent:theme::kPanelLight);int cx=rc.x+rc.w/2,cy=rc.y+rc.h/2;check_icon(r,cx,cy,ink);if(btns[i].season_watched?selected_overview_season()->watched():item_.watched())r.fill_round_rect({cx-15,cy+22,30,4},2,theme::kGreen);}else draw_button(r,rc,"↺",focus);
            if(focus)r.draw_text(btns[i].label,bx+bw/2,rc.y-30,20,theme::kText,Align::Center);
            if(btns[i].season_watched)r.draw_text(selected_overview_season()->pretty_title(),bx+bw/2,rc.y+rc.h+2,20,theme::kTextDim,Align::Center);
            else if(btns[i].toggle_watched&&episode_layout&&item_.type=="episode")r.draw_text("Episode",bx+bw/2,rc.y+rc.h+2,20,theme::kTextDim,Align::Center);
        }else draw_button(r, {bx, posterY + posterH - 90, bw, 80}, btns[i].label, !in_children_ && !season_focus_ && static_cast<int>(i) == button_);
        add_hit({bx, posterY + posterH - 90, bw, 80}, static_cast<int>(i));
        bx += bw + 24;
    }
    if (!loaded_ && error_.empty() && (!tv_view_||!children_.empty())) r.draw_text("Loading...", x, posterY + posterH - 115, 24, theme::kTextDim);
    if (!error_.empty()) r.draw_text(error_, x, tv_view_?posterY+posterH-120:posterY+posterH+10, 24, theme::kAccent, Align::Left, w);

    else if (!hint_.empty()) r.draw_text(hint_, x, tv_view_?posterY+posterH-120:posterY+posterH+10, 24, theme::kTextDim, Align::Left, w);

    if(episode_layout){
        if(!children_.empty())draw_shelf(r,0,755);
        else {r.draw_text("Episodes",kMargin,705,32,theme::kText);r.draw_text(!error_.empty()||kids_loaded_?"Episodes unavailable":tv_view_?"No episodes in this season":"Loading episodes…",kMargin,755,26,theme::kTextDim);}
    }else if(item_.type=="show"&&!kids_loaded_){
        r.draw_text("Seasons",kMargin,kKidsY-50,32,theme::kText);
        r.draw_text("Loading seasons…",kMargin,kKidsY,26,theme::kTextDim);
    }else if(!available.empty()){
        draw_shelf(r,available.front(),kKidsY);

    }

    if(version_menu_.is_open()){hits_.clear();version_menu_.draw(r,[this](Rect rc,int id){add_hit(rc,7000+id);});}
    if(more_menu_)draw_more(r);
    if(rating_menu_)draw_rating(r);
    if(track_busy_)draw_track_busy(r);
    if(watched_sync_){
        hits_.clear();r.fill_rect({0,0,kScreenW,kScreenH},theme::kOverlay);Rect panel{440,350,1040,380};r.fill_round_rect(panel,22,theme::kPanel);
        const auto& from=watched_sync_->to_emby?watched_sync_->plex:watched_sync_->emby;
        const auto& to=watched_sync_->to_emby?watched_sync_->emby:watched_sync_->plex;
        r.draw_text("Copy watched status?",960,395,42,theme::kText,Align::Center);
        r.draw_text(std::string("Mark ")+(watched_sync_->to_emby?"Emby":"Plex")+(from.watched()?" as watched":" as unwatched"),960,460,31,theme::kText,Align::Center,980);
        r.draw_text(to.pretty_title(),960,507,27,theme::kTextDim,Align::Center,960);
        if(to.view_offset_ms>0)r.draw_text("The destination resume position will be cleared.",960,550,27,theme::kAccent,Align::Center,960);
        Rect no{650,610,290,72},yes{980,610,290,72};draw_button(r,no,"No",!confirm_yes_);draw_button(r,yes,"Yes",confirm_yes_);add_hit(no,6000);add_hit(yes,6001);
    }
    if(confirm_watched_){
        hits_.clear();r.fill_rect({0,0,kScreenW,kScreenH},theme::kOverlay);
        Rect panel{440,350,1040,380};r.fill_round_rect(panel,22,theme::kPanel);
        const auto& type=confirm_watched_->type;
        const std::string kind=type=="season"?"season":type=="episode"?"episode":type=="movie"?"movie":"item";
        r.draw_text("Mark as watched",960,395,42,theme::kText,Align::Center);
        r.draw_text("Are you sure you want to mark this "+kind+" as watched?",960,480,31,theme::kText,Align::Center,980);
        r.draw_text(confirm_watched_->pretty_title(),960,530,27,theme::kTextDim,Align::Center,960);
        Rect no{650,610,290,72},yes{980,610,290,72};draw_button(r,no,"No",!confirm_yes_);draw_button(r,yes,"Yes",confirm_yes_);add_hit(no,6000);add_hit(yes,6001);
    }
}

}  // namespace screens
