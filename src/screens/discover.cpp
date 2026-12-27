#include "plex/catalog_identity.h"
#include <cctype>
#include "screens/screens.h"
#include "plex/artwork.h"
#include "ui/widgets.h"
#include <algorithm>

namespace screens {
using namespace ui;

namespace {
void merge_cloud_details(plex::MediaItem& into,plex::MediaItem from){
    if(!from.title.empty())into.title=std::move(from.title);
    if(!from.alternate_display_title.empty())into.alternate_display_title=std::move(from.alternate_display_title);
    if(!from.summary.empty())into.summary=std::move(from.summary);
    if(!from.content_rating.empty())into.content_rating=std::move(from.content_rating);
    if(!from.thumb.empty())into.thumb=std::move(from.thumb);
    if(!from.art.empty())into.art=std::move(from.art);
    for(auto& g:from.guids)if(std::find(into.guids.begin(),into.guids.end(),g)==into.guids.end())into.guids.push_back(std::move(g));
    if(!from.guid.empty())into.guid=std::move(from.guid);
    if(from.year)into.year=from.year;
    if(from.duration_ms)into.duration_ms=from.duration_ms;
    if(!from.genres.empty())into.genres=std::move(from.genres);
    if(from.rating>=0){into.rating=from.rating;into.rating_image=from.rating_image;}
    if(from.audience_rating>=0){into.audience_rating=from.audience_rating;into.audience_rating_image=from.audience_rating_image;}
    if(from.user_rating>=0)into.user_rating=from.user_rating;
    if(from.watchlist_known){into.watchlisted=from.watchlisted;into.watchlist_known=true;}
}
std::string lower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char ch){return char(std::tolower(ch));});
    return text;
}
}  // namespace

void CatalogScreen::on_resume(){
    if (!session_.current(ctx_)) return;
    if(single_&&!details_){ctx_.nav.pop();return;}
    if(watchlist_&&!details_)load(offset_);
    if(details_)arr_detail_.refresh();
}
void CatalogScreen::update(int dt_ms){
    if (!session_.current(ctx_)) return;
    if(details_&&!busy_&&!hubs_.empty()){arr_detail_.update(ctx_,hubs_[row_].items[col_],dt_ms,life_);return;}
    if(single_||busy_||details_||catalog_filters_.is_open())return;
    if(catalog_dirty_)refresh_catalog_results();
    if(!watchlist_&&(!catalog_filtered()||hubs_.empty()||row_+2>=int(hubs_.size())))more_catalog();
    if(hubs_.empty()||catalog_filter_focus_||catalog_filtered())return;
    const auto& item=hubs_[row_].items[col_];
    if(preview_key_!=item.rating_key){preview_key_=item.rating_key;preview_delay_=350;}
    if(hydrated_.contains(preview_key_)||preview_busy_)return;
    preview_delay_-=dt_ms;if(preview_delay_>0)return;
    preview_busy_=true;auto key=preview_key_;auto tv=ctx_.tv;auto token=ctx_.auth.token;
    ctx_.exec.async<util::Result<plex::MediaItem>>([tv,token,key]()mutable{return tv.cloud_metadata(token,key);},[this,key](auto r){if(!session_.current(ctx_))return;
        preview_busy_=false;hydrated_.insert(key);
        if(r)for(auto* collection:{&hubs_,&all_hubs_,&catalog_sources_})for(auto& h:*collection)for(auto& i:h.items)if(i.rating_key==key){
            auto info=*r; // A preview must not overwrite a more recent Watchlist mutation.
            info.watchlist_known=false;merge_cloud_details(i,std::move(info));
        }
    },life_);
}
void CatalogScreen::load(int offset){
    if (!session_.current(ctx_)) return;
    if(busy_)return;
    busy_=true;status_="Loading...";hydrated_.clear();preview_key_.clear();
    auto tv=ctx_.tv;auto token=ctx_.auth.token;
    if(watchlist_)ctx_.exec.async<util::Result<plex::Page>>([tv,token,offset,flag=initial_cancel_]()mutable{return tv.watchlist(token,offset,{},[flag]{return flag->load();});},[this,offset](auto p){if(!session_.current(ctx_))return;
        busy_=false;if(!p){status_=p.error;return;}offset_=offset;more_=int(p->items.size())==25&&offset+int(p->items.size())<p->total;hubs_.clear();
        p->items.erase(std::remove_if(p->items.begin(),p->items.end(),[](const auto& item){return item.rating_key.empty()||(item.type!="movie"&&item.type!="show");}),p->items.end());
        for(auto& item:p->items)item.watchlisted=true;
        if(!p->items.empty())hubs_.push_back({"Your Watchlist","watchlist",std::move(p->items)});
        row_=col_=0;status_=hubs_.empty()?"Your Watchlist is empty":"";
    },life_);
    else ctx_.exec.async<util::Result<std::vector<plex::Hub>>>(
        [tv,token,flag=initial_cancel_]()mutable{return tv.discover(token,false,[flag]{return flag->load();});},
        [this](auto p){
            if(!session_.current(ctx_))return;
            busy_=false;
            initial_failed_=!p;
            if(!p){
                if (!catalog_filtered()) { status_=p.error;retry_focus_=catalog_filter_focus_=true; }
                return;
            }
            all_hubs_=std::move(*p);
            collect_catalog_genres();
            apply_catalog_filters();
        },life_);
}
void CatalogScreen::open_title(){
    if (!session_.current(ctx_)) return;
    if(busy_||hubs_.empty())return;
    arr_detail_.refresh();
    auto item=hubs_[row_].items[col_];auto srv=ctx_.server;auto tv=ctx_.tv;auto token=ctx_.auth.token;
    busy_=true;resolving_=true;action_=0;status_="Loading title details...";
    struct Resolved {plex::MediaItem cloud;std::optional<plex::MediaItem> local;std::string error;};
    ctx_.exec.async<Resolved>([srv,tv,token,item]()mutable{
        Resolved out{item,{}, {}};
        auto full=tv.cloud_metadata(token,item.rating_key);
        if(full)merge_cloud_details(out.cloud,std::move(*full));else out.error=full.error;
        if(!out.cloud.watchlist_known){auto membership=tv.watchlist_contains(token,item.rating_key);if(membership){out.cloud.watchlisted=*membership;out.cloud.watchlist_known=true;}else if(out.error.empty())out.error="Watchlist status unavailable: "+membership.error;}

        if(srv){
            const auto cloud_ids = plex::catalog_ids(out.cloud, true);
            int checked = 0;
            std::vector<std::string> seen;
            auto inspect = [&](plex::MediaItem match) {
                if (match.type != out.cloud.type || match.rating_key.empty() || checked >= 24 ||
                    std::find(seen.begin(), seen.end(), match.rating_key) != seen.end()) return false;
                seen.push_back(match.rating_key);
                ++checked;
                if (plex::same_catalog_identity(out.cloud, match)) { out.local = std::move(match); return true; }
                auto fresh = srv->metadata(match.rating_key);
                if (fresh && plex::same_catalog_identity(out.cloud, *fresh)) { out.local = std::move(*fresh); return true; }
                return false;
            };
            // Some servers return thin or empty results for GUID filters. A title
            // search generates candidates only; identity still requires a GUID match.
            for (const auto& guid : cloud_ids) {
                auto r = srv->lookup_guids(guid, item.type == "show");
                if (r) for (auto& match : *r) if (inspect(std::move(match))) return out;
            }
            if (!cloud_ids.empty() && checked < 24) {
                auto candidates = srv->search(out.cloud.title, 20);
                if (candidates) for (auto& h : *candidates) for (auto& match : h.items)
                    if (inspect(std::move(match))) return out;
            }

        }
        return out;
    },[this](Resolved r){if(!session_.current(ctx_))return;busy_=false;resolving_=false;status_=r.error; if(watchlist_){r.cloud.watchlisted=true;r.cloud.watchlist_known=true;}hubs_[row_].items[col_]=std::move(r.cloud);if(r.local){details_=false;ctx_.nav.push(std::make_unique<DetailScreen>(ctx_,std::move(*r.local),hubs_[row_].items[col_]));}else details_=true;},life_);
}
void CatalogScreen::action(int selected){
    if (!session_.current(ctx_)) return;
    if(busy_||hubs_.empty())return;
    if(selected==1){if(seerr_enabled(ctx_))ctx_.nav.push(seerr_request_screen(ctx_,hubs_[row_].items[col_]));return;}
    auto item=hubs_[row_].items[col_];auto tv=ctx_.tv;auto token=ctx_.auth.token;
    if(!item.watchlist_known){status_="Watchlist status unavailable. Reopen the title to retry.";return;}
    bool add=!item.watchlisted;busy_=true;status_="Updating Watchlist...";
    ctx_.exec.async<util::Result<bool>>([tv,token,item,add]()mutable{return tv.set_watchlist(token,item.rating_key,add);},[this,add](auto r){if(!session_.current(ctx_))return;
        busy_=false;status_=r?(add?"Added to Watchlist":"Removed from Watchlist"):r.error;
        if(r&&watchlist_&&!add){details_=false;load(offset_);}else if(r&&!hubs_.empty()){const auto key=hubs_[row_].items[col_].rating_key;for(auto* collection:{&hubs_,&all_hubs_,&catalog_sources_})for(auto& h:*collection)for(auto& i:h.items)if(i.rating_key==key){i.watchlisted=add;i.watchlist_known=true;}}
    },life_);
}
void CatalogScreen::collect_catalog_genres(){
    for(const auto* collection:{&all_hubs_,&catalog_sources_})for(const auto& h:*collection)for(const auto& i:h.items)for(const auto& g:i.genres)
        if(std::none_of(catalog_genres_.begin(),catalog_genres_.end(),[&](const auto& old){return lower(old)==lower(g);}))catalog_genres_.push_back(g);
}
void CatalogScreen::open_catalog_filters(){
    ui::OptionsMenu::Columns c;
    const char* types[]={"All titles","Movies","TV shows"};
    for(int i=0;i<3;++i)c[0].push_back({types[i],i,i==catalog_type_});
    c[1].push_back({"All genres",0,catalog_genre_==0});
    for(int i=0;i<int(catalog_genres_.size())&&i<99;++i)c[1].push_back({catalog_genres_[i],i+1,catalog_genre_==i+1});
    const char* sorts[]={"Recommended","Title A-Z","Release year"};
    for(int i=0;i<3;++i)c[2].push_back({sorts[i],i,i==catalog_sort_});
    catalog_filters_.set_titles({"Type","Genre","Sort"});catalog_filters_.open(c);
}
void CatalogScreen::choose_catalog_filter(int c,int v){
    if(c==0&&v>=0&&v<3)catalog_type_=v;
    if(c==1&&v>=0&&v<=int(catalog_genres_.size()))catalog_genre_=v;
    if(c==2&&v>=0&&v<3)catalog_sort_=v;
    // Recommendation pages survive filter changes. Only retry failed pages,
    // leaving exhausted sources and repeated-page guards intact.
    for (auto index : failed_recommendations_) {
        if (index < all_hubs_.size()) all_hubs_[index].page_more = true;
    }
    failed_recommendations_.clear();
    page_cancel_->store(true);
    page_cancel_ = std::make_shared<std::atomic_bool>(false);
    catalog_page_busy_ = retry_focus_ = false;
    failed_catalog_pages_.clear();
    source_ids_.clear();
    result_ids_.clear();
    projected_counts_.clear();
    hubs_.clear();
    row_ = col_ = 0;
    ++catalog_generation_;catalog_sources_requested_=false;catalog_limited_=false;catalog_page_failed_=false;catalog_sources_.clear();catalog_next_source_=0;catalog_first_row_=0;catalog_focus_results_=true;
    apply_catalog_filters();
}
bool CatalogScreen::on_pointer_click(int x,int y){
    if (!session_.current(ctx_)) return true;
    if(catalog_filters_.is_open()){int c=0,v=0;if(catalog_filters_.choose_hit(hit_at(x,y)-100000,&c,&v))choose_catalog_filter(c,v);else if(!catalog_filters_.inside(x,y))catalog_filters_.close();return true;}
    return Screen::on_pointer_click(x,y);
}
void CatalogScreen::append_results(std::vector<plex::MediaItem> items) {
    if (items.empty()) return;
    auto before = [this](const auto& a, const auto& b) {
        return catalog_sort_ == 1 ? a.title < b.title : a.year > b.year;
    };
    if (catalog_sort_) std::stable_sort(items.begin(), items.end(), before);

    // Seven cards per row. Merge backwards so existing cards move at most
    // once, and an already ordered page only touches the new slots.
    size_t old = hubs_.empty() ? 0 : (hubs_.size()-1)*7 + hubs_.back().items.size();
    size_t end = old + items.size();
    for (size_t i = old; i < end; ++i) {
        if (i % 7 == 0) {
            hubs_.push_back({"Results","filtered",{}});
            hubs_.back().items.reserve(7);
        }
        hubs_.back().items.emplace_back();
    }
    auto at = [this](size_t i) -> plex::MediaItem& { return hubs_[i/7].items[i%7]; };
    const size_t selected = size_t(row_)*7 + col_;
    while (!items.empty()) {
        --end;
        if (catalog_sort_ && old && before(items.back(), at(old-1))) {
            --old;
            at(end) = std::move(at(old));
            if (old == selected) {
                row_ = int(end/7);
                col_ = int(end%7);
            }
        } else {
            at(end) = std::move(items.back());
            items.pop_back();
        }
    }
}

void CatalogScreen::apply_catalog_filters(){
    catalog_dirty_=false;
    if (!catalog_filtered()) {
        hubs_ = all_hubs_;
        std::erase_if(hubs_, [](const auto& h){return h.items.empty();});
        row_ = col_ = 0;
    } else {
        auto& sources = catalog_limited_ ? all_hubs_ : catalog_sources_;
        projected_counts_.resize(sources.size());
        const auto genre = catalog_genre_ ? lower(catalog_genres_[catalog_genre_-1]) : std::string{};
        std::vector<plex::MediaItem> incoming;
        for (size_t n = 0; n < sources.size(); ++n) {
            auto& hub = sources[n];
            const bool server_genre = !catalog_limited_ && std::any_of(hub.page_params.begin(), hub.page_params.end(),
                [](const auto& q){return q.first=="genre";});
            for (size_t i = projected_counts_[n]; i < hub.items.size(); ++i) {
                auto& item = hub.items[i];
                if (item.rating_key.empty() || (catalog_type_==1 && item.type!="movie") ||
                    (catalog_type_==2 && item.type!="show")) continue;
                if (!genre.empty() && !(server_genre && item.genres.empty()) &&
                    std::none_of(item.genres.begin(),item.genres.end(),[&](const auto& g){return lower(g)==genre;})) continue;
                if (!result_ids_.insert(item.rating_key).second) continue;
                // Recommendations are reused when clearing filters. Dedicated
                // catalog pages belong to this grid alone.
                if (catalog_limited_) incoming.push_back(item);
                else incoming.push_back(std::move(item));
            }
            if (!catalog_limited_) hub.items.clear();
            projected_counts_[n] = hub.items.size();
        }
        append_results(std::move(incoming));
    }
    if(!watchlist_&&!single_){
        if(hubs_.empty()){catalog_filter_focus_=true;if(initial_failed_&&!catalog_filtered())retry_focus_=true;}
        else if(catalog_focus_results_){retry_focus_=catalog_filter_focus_=false;catalog_focus_results_=false;}
    }
    const auto& sources=catalog_limited_?all_hubs_:catalog_sources_;
    bool pending=catalog_filtered()&&(!catalog_sources_requested_||catalog_page_busy_||std::any_of(sources.begin(),sources.end(),[](const auto& h){return h.page_more;}));
    if (initial_failed_ && !catalog_filtered()) {status_="Discover unavailable";return;}
    status_=hubs_.empty()?(busy_?"Loading…":pending?"Searching catalog…":catalog_page_failed_?"Catalog page unavailable — change or reapply filters":catalog_limited_&&catalog_filtered()?"No matches in available recommendations":"No matching titles"):"";
}
void CatalogScreen::more_catalog(){
    if(catalog_page_busy_ || (retry_focus_ && !hubs_.empty()))return;
    auto cancelled = [flag=page_cancel_]{ return flag->load(); };
    auto tv=ctx_.tv;auto token=ctx_.auth.token;
    if(catalog_filtered()&&!catalog_sources_requested_){
        catalog_sources_requested_=true;catalog_page_busy_=true;
        auto generation=catalog_generation_;auto type=catalog_type_;auto sort=catalog_sort_;
        auto genre=catalog_genre_?catalog_genres_[catalog_genre_-1]:std::string{};
        ctx_.exec.async<util::Result<std::vector<plex::Hub>>>([tv,token,type,genre,sort,cancelled]()mutable{return tv.discover_sources(token,type,genre,sort,cancelled);},[this,generation](auto result){if(!session_.current(ctx_))return;
            if(generation!=catalog_generation_)return;
            catalog_page_busy_=false;
            if(result&&!result->empty())catalog_sources_=std::move(*result);
            else catalog_limited_=true;
            catalog_dirty_=true;
        },life_);return;
    }
    // Round-robin across available catalog and recommendation sources, so one large
    // section cannot starve other media types. Unfiltered mode only hydrates shelves.
    const bool browse=catalog_filtered()&&!catalog_limited_;
    auto& sources=browse?catalog_sources_:all_hubs_;
    size_t count=sources.size();
    if(!count)return;
    for(size_t n=0;n<count;++n){
        size_t slot=(catalog_next_source_+n)%count;
        size_t index=slot;
        auto& hub=sources[index];
        if(!hub.page_more||(!catalog_filtered()&&!hub.items.empty()))continue;
        catalog_next_source_=(slot+1)%count;
        auto path=hub.page_path;auto params=hub.page_params;int offset=hub.page_offset;auto generation=catalog_generation_;
        catalog_page_busy_=true;
        ctx_.exec.async<util::Result<plex::Page>>([tv,token,path,offset,params,cancelled]()mutable{return tv.discover_page(token,path,offset,params,cancelled);},[this,index,offset,browse,generation](auto page){if(!session_.current(ctx_))return;
            if(generation!=catalog_generation_)return;
            catalog_page_busy_=false;
            auto& sources=browse?catalog_sources_:all_hubs_;
            if(index>=sources.size())return;
            auto& hub=sources[index];
            if (!page) {
                hub.page_more = false;
                (browse ? failed_catalog_pages_ : failed_recommendations_).insert(index);
                catalog_page_failed_ = true;
                if (hubs_.empty()) retry_focus_ = catalog_filter_focus_ = true;
                catalog_dirty_ = true;
                return;
            }
            auto [entry, first] = source_ids_.try_emplace(index);
            auto& ids = entry->second;
            if (first) for (const auto& item : hub.items) ids.insert(item.rating_key);
            int added = 0;
            for (auto& item : page->items) {
                if (item.rating_key.empty() || (item.type!="movie" && item.type!="show") ||
                    !ids.insert(item.rating_key).second) continue;
                for (const auto& genre : item.genres) {
                    if (std::none_of(catalog_genres_.begin(), catalog_genres_.end(),
                        [&](const auto& old){ return lower(old)==lower(genre); })) catalog_genres_.push_back(genre);
                }
                hub.items.push_back(std::move(item));
                ++added;
            }
            hub.page_offset=offset+int(page->items.size());hub.page_more=!page->items.empty()&&hub.page_offset<page->total;
            // Stop a provider that ignores offsets rather than requesting forever.
            if(added==0&&++hub.empty_page_streak>=3&&hub.page_more){hub.page_more=false;if(generation==catalog_generation_&&catalog_filtered())catalog_page_failed_=true;}
            if(added>0)hub.empty_page_streak=0;
            catalog_dirty_=true;
            if(!details_&&!busy_&&!catalog_filters_.is_open())refresh_catalog_results();
        },life_);return;
    }
}

void CatalogScreen::refresh_catalog_results(){
    catalog_dirty_=false;
    if (catalog_filtered()) { apply_catalog_filters(); return; }
    std::string selected, shelf;
    if(!hubs_.empty()&&row_<int(hubs_.size())&&col_<int(hubs_[row_].items.size())){selected=hubs_[row_].items[col_].rating_key;shelf=hubs_[row_].identifier;}
    apply_catalog_filters();
    if(selected.empty())return;
    for(size_t r=0;r<hubs_.size();++r)if(hubs_[r].identifier==shelf)
        for(size_t c=0;c<hubs_[r].items.size();++c)if(hubs_[r].items[c].rating_key==selected){row_=int(r);col_=int(c);return;}
    for(size_t r=0;r<hubs_.size();++r)for(size_t c=0;c<hubs_[r].items.size();++c)if(hubs_[r].items[c].rating_key==selected){row_=int(r);col_=int(c);return;}
}
bool CatalogScreen::can_retry() const {
    if (watchlist_ || single_ || details_ || resolving_ || busy_ || catalog_page_busy_) return false;
    if (!catalog_filtered() && initial_failed_) return true;
    return catalog_filtered() && !catalog_limited_ ? !failed_catalog_pages_.empty() : !failed_recommendations_.empty();
}

void CatalogScreen::retry_catalog() {
    retry_focus_ = false;
    catalog_filter_focus_ = catalog_focus_results_ = hubs_.empty();
    if (!catalog_filtered() && initial_failed_) {
        initial_failed_ = false;
        load();
        return;
    }
    const bool browse = catalog_filtered() && !catalog_limited_;
    auto& sources = browse ? catalog_sources_ : all_hubs_;
    auto& failed = browse ? failed_catalog_pages_ : failed_recommendations_;
    catalog_next_source_ = *failed.begin();
    for (auto index : failed) sources[index].page_more = true;
    failed.clear();
    catalog_page_failed_ = false;
    status_.clear();
    more_catalog();
}

void CatalogScreen::on_key(Key k){
    if (!session_.current(ctx_)) {
        if (k == Key::Back) ctx_.nav.pop();
        return;
    }
    if(catalog_filters_.is_open()){int c=0,v=0;if(catalog_filters_.on_key(k,&c,&v))choose_catalog_filter(c,v);return;}
    if(!resolving_&&!details_&&!watchlist_&&!single_){
        if(hubs_.empty())catalog_filter_focus_=true;
        if(k==Key::Yellow){open_catalog_filters();return;}
        if (can_retry() && (k==Key::Green || (catalog_filter_focus_ && k==Key::Left) ||
            (!catalog_filter_focus_ && k==Key::Up && row_==0))) {
            retry_focus_=catalog_filter_focus_=true;
            catalog_focus_results_=false;
            return;
        }
        if (retry_focus_ && k!=Key::Back) {
            if(k==Key::Right) retry_focus_=false;
            if(k==Key::Down && !hubs_.empty()) retry_focus_=catalog_filter_focus_=false;
            if(k==Key::Ok && can_retry()) retry_catalog();
            return;
        }
        if(catalog_filter_focus_){if(k==Key::Ok){open_catalog_filters();return;}if(k==Key::Down){if(!hubs_.empty())catalog_filter_focus_=false;return;}if(k!=Key::Back)return;}
        if(k==Key::Up&&row_==0){catalog_filter_focus_=true;catalog_focus_results_=false;return;}
    }

    if(k==Key::Back){if(single_){ctx_.nav.pop();return;}if(busy_){ctx_.nav.pop();return;}if(details_){details_=false;status_.clear();}else ctx_.nav.pop();return;}
    if(busy_)return;
    if(watchlist_&&!details_&&(k==Key::Forward||k==Key::Rewind)){if(k==Key::Forward&&more_)load(offset_+25);if(k==Key::Rewind&&offset_>0)load(offset_-25);return;}
    if(hubs_.empty())return;
    if(details_){const bool enabled=seerr_enabled(ctx_);if(k==Key::Left)action_=0;if(k==Key::Right&&enabled)action_=1;if(!enabled)action_=0;if(k==Key::Ok)action(action_);return;}
    if(k==Key::Left)col_=std::max(0,col_-1);
    if(k==Key::Right)col_=std::min(int(hubs_[row_].items.size())-1,col_+1);
    if(k==Key::Up)row_=std::max(0,row_-1);
    if(k==Key::Down)row_=std::min(int(hubs_.size())-1,row_+1);
    col_=std::min(col_,int(hubs_[row_].items.size())-1);
    if(k==Key::Ok)open_title();
}
void CatalogScreen::focus_hit(int id){
    if (!session_.current(ctx_)) return;
    if(catalog_filters_.is_open()){catalog_filters_.hover(id-100000);return;}
    retry_focus_=false;
    if(id==9901 && can_retry()){retry_focus_=catalog_filter_focus_=true;catalog_focus_results_=false;return;}
    if(id==9900&&!details_&&!watchlist_&&!single_){catalog_filter_focus_=true;catalog_focus_results_=false;return;}
    if(busy_)return;
    if(!details_)catalog_filter_focus_=false;
    if(details_&&id>=9000&&id<9002)action_=id-9000;
    else if(!details_&&id>=200000){int index=id-200000;int row=index/7,col=index%7;if(row<int(hubs_.size())&&col<int(hubs_[row].items.size())){row_=row;col_=col;}}
    else if(!details_&&id>=0&&id<9000){int row=id/100,col=id%100;if(row<int(hubs_.size())&&col<int(hubs_[row].items.size())){row_=row;col_=col;}}
}
}  // namespace screens
