#include "screens/screens.h"
#include "plex/artwork.h"
#include "ui/widgets.h"
#include <algorithm>

namespace screens {
using namespace ui;

namespace {
std::string cloud_meta(const plex::MediaItem& item){
    std::string meta;auto add=[&](const std::string& x){if(!x.empty())meta+=(meta.empty()?"":"  |  ")+x;};
    if(item.year)add(std::to_string(item.year));
    add(item.content_rating);
    if(item.duration_ms)add(std::to_string(item.duration_ms/60000)+" min");

    return meta;
}

}
void CatalogScreen::draw(IRenderer& r){
    if (!session_.current(ctx_)) {
        draw_background(r);
        r.draw_text("Plex connection changed. Go back to reopen.", kMargin, 200, 32, theme::kText);
        return;
    }
    draw_background(r);
    if (!details_ && !resolving_ && !catalog_filtered() && !hubs_.empty()) {
        const auto& selected=hubs_[row_].items[col_];
        if (!selected.art.empty()) {
            const auto background=ctx_.images.get(plex::cloud_artwork(selected.art,ctx_.auth.token),1280);
            if (background) {
                r.draw_texture_cover(background,{0,-220,kScreenW,kScreenH});
                r.fill_rect({0,0,kScreenW,860},{9,10,12,95});
                r.fill_gradient({0,0,1600,860},theme::kBg,{9,10,12,0},true);
                r.fill_gradient({0,240,kScreenW,620},{9,10,12,0},theme::kBg);
            }
        }
    }
    draw_header(r,single_?"Title details":watchlist_?"Watchlist":"Discover",ctx_.auth.profile_name);
    if(resolving_){r.draw_text(hubs_[row_].items[col_].pretty_title(),kScreenW/2,470,52,theme::kText,Align::Center,1600);r.draw_text("Loading title details…",kScreenW/2,555,30,theme::kTextDim,Align::Center);return;}
    if(!hubs_.empty()){
        auto& item=hubs_[row_].items[col_];
        if(details_){
            if(auto bg=ctx_.images.get(plex::cloud_artwork(item.art.empty()?item.thumb:item.art,ctx_.auth.token),1280)){r.draw_texture_cover(bg,{0,0,kScreenW,kScreenH});r.fill_rect({0,0,kScreenW,kScreenH},{6,8,14,190});r.fill_gradient({0,480,kScreenW,600},{6,8,14,30},theme::kBg);draw_header(r,single_?"Title details":watchlist_?"Watchlist":"Discover",ctx_.auth.profile_name);}
            if(auto tex=ctx_.images.get(plex::cloud_artwork(item.thumb.empty()?item.art:item.thumb,ctx_.auth.token),800))r.draw_texture_cover(tex,{kMargin,180,360,540});
            else r.fill_round_rect({kMargin,180,360,540},15,theme::kPanel);
            draw_title_block(r,item.pretty_title(),{500,185,1300,76},56);
            r.draw_text(cloud_meta(item),500,265,32,theme::kTextDim,Align::Left,1300);
            std::string tags;for(const auto& g:item.genres){if(!tags.empty())tags+="  ·  ";tags+=g;}int y=310;for(const auto& line:wrap_text(r,tags,26,1230,3)){r.draw_text(line,500,y,26,theme::kTextDim,Align::Left,1230);y+=32;}const auto ratings=item_ratings(item);if(!ratings.empty()){r.draw_text(ratings,500,y,25,theme::kAccent,Align::Left,1230);y+=34;}y+=12;for(const auto& line:wrap_text(r,item.summary,32,1230,std::max(1,(580-y)/42))){r.draw_text(line,500,y,32,theme::kText);y+=42;}
            if(const auto* arr=arr_detail_.entry(ctx_,item);arr&&arr->status.show_progress(ctx_.settings.hide_completed_arr)){r.draw_text(arr->status.label,500,730,26,theme::kTextDim,Align::Left,1000);draw_acquisition_bar(r,{500,768,500,12},arr->status.fraction,arr->status.downloading);}
            const bool enabled=seerr_enabled(ctx_);r.draw_text("Not available for playback",500,585,25,theme::kTextDim);Rect rc{500,620,500,80};draw_button(r,rc,!item.watchlist_known?"Watchlist status unavailable":item.watchlisted?"Remove from Watchlist":"Add to Watchlist",action_==0||!enabled);add_hit(rc,9000);
            if(enabled){Rect request{1020,620,470,80};draw_button(r,request,"Request / Seerr status",action_==1);add_hit(request,9001);}
        }else if(catalog_filtered()&&!watchlist_&&!single_){
            constexpr int w=220,h=330,gap=24, pitch=420, left=(kScreenW-7*w-6*gap)/2;
            catalog_first_row_=std::clamp(catalog_first_row_,std::max(0,row_-1),row_);
            catalog_first_row_=std::min(catalog_first_row_,std::max(0,int(hubs_.size())-2));
            const int first=catalog_first_row_;

            for(int rr=first;rr<std::min(first+2,int(hubs_.size()));++rr){
                for(int cc=0;cc<int(hubs_[rr].items.size());++cc){
                    const auto& it=hubs_[rr].items[cc];Rect rc{left+cc*(w+gap),180+(rr-first)*pitch,w,h};
                    draw_card(r,rc,ctx_.images.get(plex::cloud_artwork(it.thumb.empty()?it.art:it.thumb,ctx_.auth.token),512),it.pretty_title(),item_subtitle(it),!catalog_filter_focus_&&rr==row_&&cc==col_,item_progress(it),{it.watched(),it.unwatched_count()});
                    add_hit({rc.x,rc.y,rc.w,rc.h+70},200000+rr*7+cc);
                }
            }
        }else{
            r.set_text_style(0,true);
            r.draw_text(item.pretty_title(),kMargin,120,48,theme::kText,Align::Left,watchlist_?1700:can_retry()?1080:1360);
            r.set_text_style(0,false);
            const auto ratings=item_ratings(item);
            r.draw_text(cloud_meta(item)+(ratings.empty()?"":"   ·   "+ratings),kMargin,186,26,theme::kTextDim,Align::Left,1700);
            int y=232;
            for(const auto& line:wrap_text(r,item.summary,27,1350,2)){
                r.draw_text(line,kMargin,y,27,theme::kText);
                y+=35;
            }
            const int first=std::clamp(row_,0,std::max(0,int(hubs_.size())-2));
            for(int h=first;h<std::min(first+2,int(hubs_.size()));++h){
                const auto& hub=hubs_[h];
                const int yy=345+(h-first)*310;
                r.set_text_style(0,true);
                r.draw_text(hub.title,kMargin,yy,31,h==row_?theme::kText:theme::kTextDim,Align::Left,kScreenW-2*kMargin);
                r.set_text_style(0,false);
                const int start=h==row_?std::max(0,col_-4):0;
                for(int i=start;i<std::min(start+5,int(hub.items.size()));++i){
                    const auto& it=hub.items[i];
                    const Rect rc{kMargin+(i-start)*354,yy+54,330,186};
                    const auto texture=ctx_.images.get(plex::cloud_artwork(it.landscape_image(),ctx_.auth.token),512);
                    draw_wide_card(r,rc,texture,it.pretty_title(),item_subtitle(it),!catalog_filter_focus_&&h==row_&&col_==i,item_progress(it),{it.type=="episode"&&it.watched(),0});
                    add_hit(rc,h*100+i);
                }
            }
            if(watchlist_&&(offset_||more_))r.draw_text("Page "+std::to_string(offset_/25+1)+"   Rewind / Forward: change page",kMargin,970,25,theme::kTextDim);
        }
    }
    if(catalog_filtered()&&!details_&&!resolving_&&!watchlist_&&!single_){
        r.draw_text("Results",kMargin,120,32,theme::kText);
        if(catalog_limited_)r.draw_text("Limited catalog — available recommendations only",kMargin+150,125,23,theme::kTextDim);
    }
    if(status_.empty()&&catalog_page_busy_&&!details_&&!resolving_)r.draw_text("Loading more titles…",kMargin,1016,24,theme::kTextDim);
    else if(status_.empty()&&catalog_page_failed_&&!hubs_.empty()&&!details_)r.draw_text(can_retry()?"Some catalog pages unavailable — Retry or reapply filters":"Catalog stopped returning new titles",kMargin,1016,24,theme::kTextDim);
    if(can_retry()){Rect retry{1200,112,270,62};draw_button(r,retry,"Retry · Green",retry_focus_);add_hit(retry,9901);}
    if(!details_&&!watchlist_&&!single_&&!resolving_){Rect rc{1500,112,330,62};draw_button(r,rc,catalog_filtered()?"Filters / Sort (active)":"Filters / Sort",catalog_filter_focus_&&!retry_focus_);add_hit(rc,9900);}
    if(!status_.empty())r.draw_text(status_,kMargin,1020,27,theme::kAccent,Align::Left,1740);
    if(catalog_filters_.is_open())catalog_filters_.draw(r,[this](Rect rc,int id){add_hit(rc,id+100000);});
}
}  // namespace screens
