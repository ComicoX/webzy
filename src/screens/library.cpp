#include <algorithm>

#include "screens/screens.h"
#include "ui/widgets.h"

namespace screens {
using namespace ui;

namespace {
constexpr int kCardW = 220, kCardH = 330, kGapX = 24, kRowH = 420, kTop = 180;
constexpr int kLeft = (kScreenW - (7 * kCardW + 6 * kGapX)) / 2;
}  // namespace

util::Params LibraryScreen::filters() const {
    util::Params q;const char* sorts[]={"titleSort:asc","addedAt:desc","year:desc","titleSort:desc"};
    if(sort_)q.emplace_back("sort",sorts[sort_]);
    if(watch_filter_==1)q.emplace_back("unwatched","1");
    if(watch_filter_==2)q.emplace_back("unwatched","0");
    if(genre_>0&&genre_<=int(genres_.size()))q.emplace_back("genre",genres_[genre_-1].first);
    return q;
}
void LibraryScreen::open_filters(){ui::OptionsMenu::Columns c;const char* sorts[]={"Title A-Z","Recently added","Release year","Title Z-A"};for(int i=0;i<4;++i)c[0].push_back({sorts[i],i,i==sort_});const char* watch[]={"All","Unwatched","Watched"};for(int i=0;i<3;++i)c[1].push_back({watch[i],i,i==watch_filter_});c[2].push_back({"All genres",0,genre_==0});for(int i=0;i<int(genres_.size())&&i<99;++i)c[2].push_back({genres_[i].second,i+1,genre_==i+1});filters_menu_.set_titles({"Sort","Watch status","Genre"});filters_menu_.open(c);}
void LibraryScreen::apply_filter(int col,int value){if(col==0)sort_=value;else if(col==1)watch_filter_=value;else if(col==2)genre_=value;else return;++request_generation_;loading_=false;items_.clear();total_=-1;first_row_=0;grid_.set_count(0);error_.clear();on_enter();}
void LibraryScreen::on_enter(){
    auto srv=ctx_.server;const auto id=lib_.id;
    if(group_){
        if(loading_)return;
        loading_=true;error_.clear();
        ctx_.exec.async<util::Result<std::vector<plex::MediaItem>>>([srv,id,group=*group_,cancel=group_cancel_]{return srv->group_items(group,id,[cancel]{return cancel->load();});},[this](auto result){
            loading_=false;if(!result){error_=result.error;return;}
            const int old=grid_.index();std::string key,entry;
            if(old>=0&&old<int(items_.size())){key=items_[old].rating_key;entry=items_[old].playlist_item_id;}
            items_=std::move(*result);total_=int(items_.size());grid_.set_count(total_);if(items_.empty())filter_focus_=false;
            if(!key.empty()&&!(old<int(items_.size())&&items_[old].rating_key==key&&items_[old].playlist_item_id==entry)){
                auto found=std::find_if(items_.begin(),items_.end(),[&](const auto& it){return it.rating_key==key&&(entry.empty()||entry==it.playlist_item_id);});
                if(found!=items_.end())grid_.set_index(int(found-items_.begin()));
            }
            first_row_=std::clamp(first_row_,0,std::max(0,(total_+kCols-1)/kCols-kVisibleRows));ensure_visible();
        },life_);return;
    }
    if(!genres_loaded_){genres_loaded_=true;ctx_.exec.async<util::Result<std::vector<std::pair<std::string,std::string>>>>([srv,id]{return srv->library_genres(id);},[this](auto r){if(r)genres_=std::move(*r);},life_);}
    if(auto page=ctx_.server->cached_library_page(lib_.id,kPage,filters());page&&!page->items.empty()){items_=std::move(page->items);total_=page->total;grid_.set_count(static_cast<int>(items_.size()));refresh();}
    else load_more();
}
void LibraryScreen::load_more() {
    if (loading_ || (total_ >= 0 && static_cast<int>(items_.size()) >= total_)) return;
    loading_ = true;
    auto srv = ctx_.server;
    const std::string id = lib_.id;
    const int start = static_cast<int>(items_.size());
    ctx_.exec.async<util::Result<plex::Page>>(
        [srv, id, start,q=filters()] { return srv->library_items(id, start, kPage,q); },
        [this,generation=request_generation_](util::Result<plex::Page> r) {
            if(generation!=request_generation_)return;
            loading_ = false;
            if (!r) {
                if (r.unauthorized()) { ctx_.sign_out(); ctx_.nav.reset(std::make_unique<LoginScreen>(ctx_)); }
                else error_ = r.error;
                return;
            }
            items_.insert(items_.end(), r->items.begin(), r->items.end());
            total_ = r->items.empty() ? static_cast<int>(items_.size()) : r->total;  // empty page: stop paging
            grid_.set_count(static_cast<int>(items_.size()));
            ensure_visible();
        },
        life_);
}

void LibraryScreen::refresh() {
    if(group_){on_enter();return;}
    if (loading_ || items_.empty()) return;
    loading_ = true;
    auto srv = ctx_.server;
    const std::string id = lib_.id;
    const int n = std::max(static_cast<int>(items_.size()), kPage);
    ctx_.exec.async<util::Result<plex::Page>>(
        [srv, id, n,q=filters()] { return srv->library_items(id, 0, n,q); },
        [this,generation=request_generation_](util::Result<plex::Page> r) {
            if(generation!=request_generation_)return;
            loading_ = false;
            if (!r) { if(r.unauthorized()){ctx_.sign_out();ctx_.nav.reset(std::make_unique<LoginScreen>(ctx_));}return; }  // keep what is shown for transient errors
            items_ = r->items;
            total_ = r->total;
            grid_.set_count(static_cast<int>(items_.size()));
            ensure_visible();
        },
        life_);
}

void LibraryScreen::update(int) {
    if(group_)return;
    // Fetch the next page once the focus is within six rows of the end of what is loaded.
    const int loaded_rows = (static_cast<int>(items_.size()) + kCols - 1) / kCols;
    if (!filters_menu_.is_open() && !items_.empty() && grid_.row() >= loaded_rows - 6 && error_.empty()) load_more();
}

void LibraryScreen::on_key(Key k) {
    if(filters_menu_.is_open()){int c=0,v=0;if(filters_menu_.on_key(k,&c,&v))apply_filter(c,v);return;}
    if(group_play_pending_){if(k==Key::Back)ctx_.nav.pop();return;}
    const bool playlist=group_==plex::PlexServer::Group::PlaylistItems;
    if(!ctx_.settings.show_collections)collections_focus_=false;
    if(!group_&&k==Key::Yellow){open_filters();return;}
    if(filter_focus_){
        if(k==Key::Back)ctx_.nav.pop();
        else if(k==Key::Down)filter_focus_=false;
        else if(playlist){if(k==Key::Ok){grid_.set_index(0);ensure_visible();activate_item();}}
        else if(k==Key::Left)collections_focus_=ctx_.settings.show_collections;
        else if(k==Key::Right)collections_focus_=false;
        else if(k==Key::Ok){
            if(collections_focus_)ctx_.nav.push(std::make_unique<LibraryScreen>(ctx_,plex::Library{lib_.id,lib_.title+" · Collections",lib_.type},plex::PlexServer::Group::Collections));
            else open_filters();
        }
        return;
    }
    if(k==Key::Up&&grid_.row()==0&&(!group_||(playlist&&!items_.empty()))){filter_focus_=true;return;}
    if(k==Key::Ok&&group_&&!loading_&&!error_.empty()&&items_.empty()){on_enter();return;}
    switch (k) {
        case Key::Left: grid_.move(Dir::Left); break;
        case Key::Right: grid_.move(Dir::Right); break;
        case Key::Up: grid_.move(Dir::Up); break;
        case Key::Down: grid_.move(Dir::Down); break;
        case Key::Back: ctx_.nav.pop(); break;
        case Key::Ok:
            activate_item();
            break;
        default: break;
    }
    ensure_visible();
}

void LibraryScreen::activate_item(){
    using Group=plex::PlexServer::Group;
    int index=grid_.index();if((group_&&loading_)||index<0||index>=int(items_.size())||group_play_pending_)return;
    auto item=items_[index];
    if(item.type=="collection"||item.type=="playlist"){
        ctx_.nav.push(std::make_unique<LibraryScreen>(ctx_,plex::Library{item.rating_key,item.pretty_title(),item.type},item.type=="collection"?Group::CollectionItems:Group::PlaylistItems));return;
    }
    if(group_==Group::PlaylistItems){
        group_play_pending_=true;error_.clear();auto srv=ctx_.server;
        ctx_.exec.async<util::Result<plex::MediaItem>>([srv,item,cancel=group_cancel_]{return srv->metadata(item.rating_key,[cancel]{return cancel->load();});},[this,index,item,srv](auto result){
            group_play_pending_=false;
            if(!result||result->rating_key!=item.rating_key||result->type!=item.type||result->parts.empty()){error_="Could not load playlist item";return;}
            ctx_.nav.push(std::make_unique<PlayerScreen>(ctx_,std::move(*result),0,srv,std::string{},items_,index,lib_.title));
        },life_);return;
    }
    ctx_.nav.push(std::make_unique<DetailScreen>(ctx_,std::move(item)));
}

void LibraryScreen::ensure_visible() {
    const int row = grid_.row();
    if (row < first_row_) first_row_ = row;
    if (row >= first_row_ + kVisibleRows) first_row_ = row - kVisibleRows + 1;
}

bool LibraryScreen::on_pointer_click(int x,int y){if(filters_menu_.is_open()){int c=0,v=0;if(filters_menu_.choose_hit(hit_at(x,y)-100000,&c,&v))apply_filter(c,v);else if(!filters_menu_.inside(x,y))filters_menu_.close();return true;}if(hit_at(x,y)==99999){open_filters();return true;}if(hit_at(x,y)==99998&&!ctx_.settings.show_collections)return true;if(hit_at(x,y)==99998||hit_at(x,y)==99997){focus_hit(hit_at(x,y));on_key(Key::Ok);return true;}return Screen::on_pointer_click(x,y);}

void LibraryScreen::focus_hit(int id) {
    if(filters_menu_.is_open()){filters_menu_.hover(id-100000);return;}
    if(group_play_pending_)return;
    if(id==99998&&!ctx_.settings.show_collections)return;
    if(id==99999||id==99998||id==99997){filter_focus_=true;collections_focus_=id==99998;return;}
    if (id >= 0 && id < static_cast<int>(items_.size())) {filter_focus_=false;grid_.set_index(id);}
}

void LibraryScreen::draw(IRenderer& r) {
    draw_background(r);
    draw_header(r, lib_.title, total_ >= 0 ? std::to_string(total_) + " items" : std::string());
    if(!group_){
        if(!ctx_.settings.show_collections)collections_focus_=false;
        draw_button(r,{1470,100,370,60},"Filters / sort",filter_focus_&&!collections_focus_);add_hit({1470,100,370,60},99999);
        if(ctx_.settings.show_collections){draw_button(r,{1080,100,370,60},"Collections",filter_focus_&&collections_focus_);add_hit({1080,100,370,60},99998);}
    }
    if(group_==plex::PlexServer::Group::PlaylistItems&&!items_.empty()){draw_button(r,{1470,100,370,60},"Play all",filter_focus_);add_hit({1470,100,370,60},99997);}
    if(group_play_pending_)r.draw_text("Loading playlist item…",960,115,26,theme::kTextDim,Align::Center);
    else if(!error_.empty()&&!items_.empty())r.draw_text(error_,960,115,26,theme::kAccent,Align::Center,1000);
    if (items_.empty()) {
        r.draw_text(!error_.empty() ? error_ : (loading_ ? "Loading..." : group_?"No items available":"This library is empty"), kScreenW / 2, 480, 36, theme::kTextDim, Align::Center, 1500);
        if(filters_menu_.is_open())filters_menu_.draw(r,[this](Rect rc,int id){add_hit(rc,id+100000);});
        return;
    }
    for (int row = first_row_; row < first_row_ + kVisibleRows; ++row)
        for (int c = 0; c < kCols; ++c) {
            const int i = row * kCols + c;
            if (i >= static_cast<int>(items_.size())) break;
            const auto& it = items_[i];
            const Rect rc{kLeft + c * (kCardW + kGapX), kTop + (row - first_row_) * kRowH, kCardW, kCardH};
            const int tex = ctx_.images.get(ctx_.server->image_url(it.card_image(), kCardW*2, kCardH*2),512);
            const bool folder=it.type=="collection"||it.type=="playlist";
            draw_card(r, rc, tex, item_title(it), item_subtitle(it), !filter_focus_ && i == grid_.index(), folder?-1:item_progress(it), {!folder&&it.watched(), folder?0:it.unwatched_count()});
            add_hit({rc.x, rc.y, rc.w, rc.h + 70}, i);
        }
    // Visible cards get priority; warm the following two rows when slots are available.
    for(int i=(first_row_+kVisibleRows)*kCols;i<std::min<int>(items_.size(),(first_row_+kVisibleRows+2)*kCols);++i)ctx_.images.get(ctx_.server->image_url(items_[i].card_image(),kCardW*2,kCardH*2),512);
    if(filters_menu_.is_open())filters_menu_.draw(r,[this](Rect rc,int id){add_hit(rc,id+100000);});
}

}  // namespace screens
