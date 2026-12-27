#include <algorithm>
#include <cctype>
#include <unordered_map>

#include "screens/screens.h"
#include "app/home_shelves.h"
#ifdef WEBZY_TV_LAUNCHER
#include "app/launcher_bridge.h"
#endif
#include "plex/catalog_identity.h"
#include "provider/merged.h"
#include "plex/media_versions.h"
#include "plex/artwork.h"
#include "screens/party_room.h"
#include "ui/widgets.h"
#include "ui/brand_icon.h"
#include "util/log.h"

namespace screens {
using namespace ui;

namespace {
constexpr int kCardW = 330, kCardH = 186, kGap = 24;
constexpr int kDrawerW=490;
// Drawer symbols use the same logical coordinates as the row hit targets.
void drawer_icon(IRenderer& r,int kind,int x,int y,Color ink,Color background) {
    auto bar=[&](int dx,int dy,int w,int h){r.fill_round_rect({x+dx,y+dy,w,h},2,ink);};
    auto outline=[&](int dx,int dy,int w,int h,int radius){
        r.fill_round_rect({x+dx,y+dy,w,h},radius,ink);
        r.fill_round_rect({x+dx+3,y+dy+3,w-6,h-6},radius-3,background);
    };
    switch(kind) {
        case 0: // Search
            outline(0,0,23,23,11);
            for (int i=17;i<27;++i)bar(i,i,4,4);
            break;
        case 3: case 6: // Profiles and Watch Together
            outline(7,0,15,15,7);
            outline(1,17,27,13,6);
            if(kind==6){bar(28,5,3,11);bar(24,9,11,3);}
            break;
        case 4: // TV
            outline(0,2,31,21,5);bar(8,26,15,3);break;
        case 5: // Settings
            for(int i=0;i<3;++i){bar(0,4+10*i,30,3);bar(i==1?17:6,10*i,6,11);}
            break;
        case 7: // Discover
            outline(0,0,30,30,15);
            for(int i=0;i<11;++i)bar(8+i,18-i,4,4);
            break;
        case 8: // Watchlist
            outline(1,1,28,28,7);bar(8,13,14,3);bar(13,8,3,14);break;
        case 9: // Playlists
            for(int i=0;i<3;++i){bar(0,4+9*i,4,4);bar(9,4+9*i,20,4);}
            break;
        case 14: // Upcoming
            outline(0,4,30,25,5);bar(2,11,26,3);bar(7,0,3,8);bar(20,0,3,8);break;
        default: // Library or collection
            for(int i=0;i<4;++i)bar((i%2)*16,(i/2)*16,13,13);
    }
}

bool is_cloud(const plex::Hub& h){return h.identifier.starts_with("cloud:");}
std::string lower(std::string s){for(auto& c:s)c=char(std::tolower(static_cast<unsigned char>(c)));return s;}
bool recent(const plex::Hub& h){return !is_cloud(h)&&(lower(h.identifier).find("recent")!=std::string::npos||lower(h.title).find("recently added")!=std::string::npos);}


}  // namespace

HomeScreen::~HomeScreen(){if(drawer_logo_)ctx_.renderer.destroy_texture(drawer_logo_);}

void HomeScreen::on_enter() {
    plex_home_catalog_=ctx_.catalog();emby_home_catalog_=ctx_.catalog(provider::Kind::Emby);
    load_continue();load_discovery();load_dvr_availability();
    if(ctx_.server)load_cloud_shelves();
    load_custom_shelves();
}
void HomeScreen::update(int){
    auto plex=ctx_.catalog();auto emby=ctx_.catalog(provider::Kind::Emby);
    if(plex==plex_home_catalog_&&emby==emby_home_catalog_){
        if (plex && cloud_token_ != ctx_.auth.token) {
            load_cloud_shelves();
            return;
        }
        if(ctx_.server&&!cloud_loading_&&cloud_refresh_at_ && ctx_.steady_now() >= *cloud_refresh_at_)load_cloud_shelves();
        return;
    }
    shelf_inventory_.clear();ctx_.home_shelves.clear();
    const bool plex_changed=plex!=plex_home_catalog_;
    if(plex_changed){
        plex_home_catalog_=plex;plex_home_.clear();plex_cw_.clear();libs_.clear();libs_loaded_=libs_loading_=false;pending_plex_hubs_.reset();has_dvr_=false;
#ifdef WEBZY_TV_LAUNCHER
        launcher_recent_.clear();launcher_recent_ready_=false;launcher_cw_ready_=false;
#endif
        ++cloud_generation_;cloud_loading_=false;cloud_home_.clear();cloud_refresh_at_.reset();cloud_token_.clear();
        replace_shelf_group({},0);
    }
    if(emby!=emby_home_catalog_){emby_home_catalog_=emby;emby_home_.clear();emby_cw_.clear();has_emby_dvr_=false;
#ifdef WEBZY_TV_LAUNCHER
        launcher_emby_cw_ready_=launcher_emby_recent_ready_=false;ctx_.storage.remove("glasshouse-home.json");ctx_.images.prefetch_disk({});
#endif
    }
    load_dvr_availability();
    error_.clear();refresh_continue();refresh_local_shelves();
    load_continue();load_discovery();if(plex_changed&&ctx_.server)load_cloud_shelves();load_custom_shelves();
}
void HomeScreen::on_resume() {
    if(returning_from_settings_){
        returning_from_settings_=false;libs_loaded_=false;
        refresh_local_shelves();replace_shelf_group(cloud_home_,0);load_custom_shelves();
        const auto entries=tiles();
        auto selected=std::find_if(entries.begin(),entries.end(),[](const Tile& t){return t.kind==5;});
        if(selected!=entries.end()){tile_col_=int(selected-entries.begin());drawer_selection_=*selected;}
    }
    auto emby=ctx_.catalog(provider::Kind::Emby);
    if(ctx_.catalog()!=plex_home_catalog_||emby!=emby_home_catalog_)update(0);else{load_continue();load_discovery();if(ctx_.server)load_cloud_shelves();load_dvr_availability();}
}

void HomeScreen::load_dvr_availability() {
    auto srv = ctx_.server;
    const auto generation = ++dvr_generation_;
    if(auto emby=ctx_.catalog(provider::Kind::Emby))ctx_.exec.async<util::Result<std::vector<plex::Channel>>>([emby]{return emby::live_channels(*emby);},[this,emby,generation](auto r){
        if(generation!=dvr_generation_||emby!=ctx_.catalog(provider::Kind::Emby))return;
        reconcile_drawer(tiles());
        has_emby_dvr_=r&&!r->empty();
        reconcile_drawer(tiles());
    },life_);else has_emby_dvr_=false;
#ifdef WEBZY_TV_LAUNCHER
    launcher_dvr_checked_=false;
#endif
    if (!srv || !ctx_.supports(provider::Capability::LiveTv)) {
        has_dvr_ = false;
#ifdef WEBZY_TV_LAUNCHER
        launcher_dvr_checked_=true;
        if(ctx_.launcher_bridge)app::publish_launcher_live_setup(ctx_.storage,ctx_.auth,false);
#endif
        return;
    }
    ctx_.exec.async<util::Result<std::vector<plex::Dvr>>>(
        [srv] { return srv->dvrs(); },
        [this, srv, generation](util::Result<std::vector<plex::Dvr>> r) {
            if (generation != dvr_generation_ || srv != ctx_.server) return;
            reconcile_drawer(tiles());
            has_dvr_ = r && !r->empty();
#ifdef WEBZY_TV_LAUNCHER
            launcher_dvr_checked_=true;
            if(ctx_.launcher_bridge&&!app::temporary_dvr_failure(r))app::publish_launcher_live_setup(ctx_.storage,ctx_.auth,has_dvr_,ctx_.now_epoch());
#endif
            reconcile_drawer(tiles());
        }, life_);
}

void HomeScreen::handle_error(const std::string& err, bool unauthorized) {
    if(unauthorized){error_="Plex server denied access. Reconnect in Settings.";return;}
    error_ = err;
}

void HomeScreen::load_libraries() {
    auto srv = ctx_.catalog();if(!srv||libs_loading_)return;
    if(libs_loaded_&&std::chrono::steady_clock::now()-libs_fetched_<std::chrono::seconds(60))return;
    libs_loading_=true;
    ctx_.exec.async<util::Result<std::vector<plex::Library>>>(
        [srv] { auto pms=std::dynamic_pointer_cast<plex::PlexServer>(srv);return pms?pms->browse_libraries():srv->libraries(); },
        [this,srv](util::Result<std::vector<plex::Library>> r) {
            if(!ctx_.providers.current(srv))return;
            libs_loading_=false;libs_loaded_=bool(r);
            if(r){libs_=std::move(*r);libs_fetched_=std::chrono::steady_clock::now();}
            else handle_error(r.error,r.unauthorized());
            load_plex_recent_fallback();
        },
        life_);
}

void HomeScreen::reconcile_continue_focus(){
    cw_col_=std::clamp(cw_col_,0,std::max(0,int(cw_.size())-1));
    if(cw_.empty()){
        const int next=discovery_.empty()?1:2;
        if(row_==0)row_=next;
        if(drawer_return_row_==0)drawer_return_row_=next;
    }
}
void HomeScreen::refresh_continue(){
    const auto selected=cw_.empty()?provider::Ref{}:cw_[std::clamp(cw_col_,0,int(cw_.size())-1)].ref();
    if(emby_home_catalog_){
        auto merged=provider::merge_libraries(plex_cw_,emby_cw_);cw_=std::move(merged.items);cw_alternatives_=std::move(merged.alternatives);
        std::stable_sort(cw_.begin(),cw_.end(),[](const auto& a,const auto& b){return a.last_viewed_at>b.last_viewed_at;});
    }else{cw_=plex_cw_;cw_alternatives_.clear();}
    for(size_t n=0;n<cw_.size();++n){auto alt=cw_alternatives_.find(cw_[n].ref().key());if(cw_[n].ref()==selected||(alt!=cw_alternatives_.end()&&alt->second==selected)){cw_col_=int(n);break;}}
    reconcile_continue_focus();
}
void HomeScreen::load_continue() {
    auto srv=ctx_.server;auto emby=emby_home_catalog_;
    const auto generation=++cw_generation_;
    if(srv){
        const auto prior_size=plex_cw_.size();srv->reconcile_continue(plex_cw_,false);
        if(plex_cw_.size()!=prior_size){refresh_continue();publish_launcher();}
        ctx_.exec.async<util::Result<std::vector<plex::MediaItem>>>(
            [srv] { return srv->continue_watching(); },
            [this,srv,generation](auto r) {
                if(generation!=cw_generation_||srv!=ctx_.server)return;
                cw_loaded_=true;
                if(r){srv->reconcile_continue(*r,true);plex_cw_=std::move(*r);
#ifdef WEBZY_TV_LAUNCHER
                    launcher_cw_ready_=true;
#endif
                    refresh_continue();publish_launcher();}
                else handle_error(r.error,r.unauthorized());
            },life_);
    }else{plex_cw_.clear();cw_loaded_=!emby;}
    if(emby)ctx_.exec.async<util::Result<std::vector<plex::MediaItem>>>([emby]{return emby->continue_watching();},[this,emby,generation](auto r){
        if(generation!=cw_generation_||!ctx_.providers.current(emby))return;
        cw_loaded_=true;
        if(r){emby_cw_=std::move(*r);
#ifdef WEBZY_TV_LAUNCHER
            launcher_emby_cw_ready_=true;
#endif
            refresh_continue();publish_launcher();}else error_=r.error;
    },life_);
}
std::optional<provider::Ref> HomeScreen::alternative(const plex::MediaItem& item,bool continuing) const {
    const auto& first=continuing?cw_alternatives_:home_alternatives_;const auto& second=continuing?home_alternatives_:cw_alternatives_;
    for(const auto* map:{&first,&second})if(auto it=map->find(item.ref().key());it!=map->end()&&ctx_.providers.find(it->second.scope))return it->second;
    return {};
}

std::string HomeScreen::shelf_key(const plex::Hub& h) const {
    if(app::home::custom(h.identifier))return h.identifier;
    if(h.identifier=="shared.recent.tv"||h.identifier=="shared.recent.movies"||(h.identifier=="shared.recommendations"&&!h.source.valid()))return h.identifier;
    if(is_cloud(h))return app::home::hub_key("cloud",h.identifier);
    auto scope=h.source;
    if(!scope.valid()&&!h.items.empty())scope=h.items.front().source;
    if(!scope.valid()&&plex_home_catalog_)scope=plex_home_catalog_->scope();
    return app::home::hub_key(scope.key(),h.identifier);
}
void HomeScreen::load_custom_shelves(){
    const auto generation=++custom_generation_;
    auto p=ctx_.catalog(),e=ctx_.catalog(provider::Kind::Emby);
    auto settings=ctx_.settings;
    std::vector<plex::Hub> retained;
    for (const auto& hub : discovery_) {
        if (!app::home::custom(hub.identifier) || !app::home::visible(settings,hub.identifier)) continue;
        if ((p && p->scope()==hub.source) || (e && e->scope()==hub.source)) retained.push_back(hub);
    }
    replace_shelf_group(std::move(retained),1);
    if(std::none_of(settings.home_shelf_order.begin(),settings.home_shelf_order.end(),[&](const auto& k){return app::home::custom(k)&&app::home::visible(settings,k);}))return;
    ctx_.exec.async<std::vector<plex::Hub>>([p,e,settings]{
        std::vector<plex::Hub> out;
        const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(25);
        auto stopped=[deadline]{return std::chrono::steady_clock::now()>=deadline;};
        int scanned=0;
        for(const auto& key:settings.home_shelf_order){
            if(scanned>=32||stopped())break;
            if(!app::home::custom(key)||!app::home::visible(settings,key))continue;
            for(const auto& cat:{p,e}){
                if(!cat)continue;
                auto ref=app::home::custom_ref(key,cat->scope());if(!ref.valid())continue;
                ++scanned;
                plex::Hub hub;hub.identifier=key;hub.source=cat->scope();
                if(ref.resource==provider::Resource::Library){
                    auto libs=cat->libraries();if(!libs)continue;
                    auto lib=std::find_if(libs->begin(),libs->end(),[&](const auto& l){return l.id==ref.id&&(l.type=="movie"||l.type=="show"||l.type=="mixed");});
                    if(lib==libs->end())continue;
                    hub.title=lib->title;auto page=cat->library_page(ref,0,25);if(page)hub.items=std::move(page->items);
                }else{
                    auto meta=cat->item(ref,stopped);if(!meta||meta->type!="collection")continue;
                    hub.title=meta->pretty_title();
                    if(auto srv=std::dynamic_pointer_cast<plex::PlexServer>(cat)){auto r=srv->group_items(plex::PlexServer::Group::CollectionItems,ref.id,stopped);if(r)hub.items=std::move(*r);}
                    else {auto r=emby::browse(*cat,emby::Browse::CollectionItems,ref.id,stopped);if(r)hub.items=std::move(*r);}
                }
                if(hub.items.size()>25)hub.items.resize(25);
                if(!hub.items.empty())out.push_back(std::move(hub));
            }
        }return out;
    },[this,p,e,generation](auto hubs){if(generation==custom_generation_&&p==ctx_.catalog()&&e==ctx_.catalog(provider::Kind::Emby))replace_shelf_group(std::move(hubs),1);},life_);
}
// Independent requests keep local content available even when Plex cloud is slow.
void HomeScreen::replace_shelf_group(std::vector<plex::Hub> hubs,int group){
    auto group_of=[](const plex::Hub& h){return is_cloud(h)?0:app::home::custom(h.identifier)?1:2;};
    if(group==0)std::erase_if(hubs,[](const auto& h){auto name=h.identifier+" "+h.title;std::transform(name.begin(),name.end(),name.begin(),[](unsigned char c){return char(std::tolower(c));});return name.find("watchlist")!=std::string::npos;});
    // The drawer temporarily owns focus, but its return row still tracks a shelf.
    int& content_row = drawer_open_ ? drawer_return_row_ : row_;
    std::string selected;
    int old_col = 0;
    std::string cloud_id;
    provider::Ref selected_ref;
    if (content_row >= 2 && content_row - 2 < int(discovery_.size())) {
        const auto& h = discovery_[content_row - 2];
        selected = shelf_key(h);
        old_col = discovery_cols_[content_row - 2];
        if (old_col >= 0 && old_col < int(h.items.size())) {
            if (is_cloud(h)) cloud_id = h.items[old_col].rating_key;
            else selected_ref = h.items[old_col].ref();
        }
    }
    auto& inventory=shelf_inventory_[group];inventory.clear();
    std::vector<plex::MediaItem> recent_seen;
    if(group!=1)std::erase_if(hubs,[](const auto& h){auto title=lower(h.title);auto id=lower(h.identifier);return title=="continue watching"||title=="on deck"||(title.find("follower")!=std::string::npos&&title.find("favorite")!=std::string::npos)||(id.find("follower")!=std::string::npos&&id.find("favorite")!=std::string::npos);});
    if(group==2)std::stable_partition(hubs.begin(),hubs.end(),recent);
    for(auto& h:hubs){
        if(h.identifier.empty())h.identifier=h.page_path.empty()?h.title:h.page_path;
        if(group==0)h.identifier="cloud:discover:"+h.identifier;
        h.items.erase(std::remove_if(h.items.begin(),h.items.end(),[group](const auto& i){return group!=0?(!i.playable()&&!i.has_children()):(i.rating_key.empty()||(i.type!="movie"&&i.type!="show"));}),h.items.end());
        if(!h.items.empty()&&std::none_of(inventory.begin(),inventory.end(),[&](const auto& entry){return entry.first==shelf_key(h);}))inventory.emplace_back(shelf_key(h),h.title);
        if(group==2&&recent(h)&&app::home::visible(ctx_.settings,shelf_key(h))){
            auto key=[](const plex::MediaItem& item){return item.type=="episode"&&!item.grandparent_rating_key.empty()?item.grandparent_rating_key:item.type=="season"&&!item.parent_rating_key.empty()?item.parent_rating_key:item.rating_key;};
            std::vector<plex::MediaItem> unique;
            for(auto& item:h.items){if(unique.size()>=25)break;const auto id=key(item);if(!id.empty()&&std::any_of(recent_seen.begin(),recent_seen.end(),[&](const auto& prior){return item.source==prior.source&&(key(prior)==id||(!plex::distinct_movie_editions(item,prior)&&plex::same_catalog_identity(item,prior)));}))continue;recent_seen.push_back(item);unique.push_back(std::move(item));}
            h.items=std::move(unique);
        }
        if(h.items.size()>25)h.items.resize(25);
    }
    hubs.erase(std::remove_if(hubs.begin(),hubs.end(),[&](const auto& h){return h.items.empty()||!app::home::visible(ctx_.settings,shelf_key(h));}),hubs.end());
    ctx_.home_shelves.clear();
    for(auto g:{2,0})for(const auto& entry:shelf_inventory_[g])ctx_.home_shelves.push_back(entry);
    auto same_row=[this](const plex::Hub& a,const plex::Hub& b){
        if(app::home::custom(a.identifier)||app::home::custom(b.identifier))return shelf_key(a)==shelf_key(b);
        if(shelf_key(a)==shelf_key(b)||((is_cloud(a)||is_cloud(b)||a.source==b.source)&&!a.title.empty()&&lower(a.title)==lower(b.title)))return true;
        if(a.items.size()!=b.items.size())return false;
        return std::all_of(a.items.begin(),a.items.end(),[&](const auto& item){return std::any_of(b.items.begin(),b.items.end(),[&](const auto& prior){return (!is_cloud(a)&&!is_cloud(b)&&item.source==prior.source&&!item.rating_key.empty()&&item.rating_key==prior.rating_key)||((is_cloud(a)||is_cloud(b)||item.source==prior.source)&&!plex::distinct_movie_editions(item,prior)&&plex::same_catalog_identity(item,prior));});});
    };
    std::vector<plex::Hub> unique_hubs;
    for(auto& h:hubs){
        auto duplicate=std::find_if(unique_hubs.begin(),unique_hubs.end(),[&](const auto& old){return same_row(old,h);});
        if(duplicate==unique_hubs.end())unique_hubs.push_back(std::move(h));
        else for(auto& item:h.items){if(duplicate->items.size()>=25)break;if(std::none_of(duplicate->items.begin(),duplicate->items.end(),[&](const auto& prior){return item.source==prior.source&&(item.rating_key==prior.rating_key||(!plex::distinct_movie_editions(item,prior)&&plex::same_catalog_identity(item,prior)));}))duplicate->items.push_back(std::move(item));}
    }
    hubs=std::move(unique_hubs);
    if(hubs.size()>32&&group==1)hubs.resize(32);else if(group!=1&&hubs.size()>24)hubs.resize(24);
    for(size_t i=discovery_.size();i-->0;)if(group_of(discovery_[i])==group){discovery_.erase(discovery_.begin()+i);discovery_cols_.erase(discovery_cols_.begin()+i);}
    auto it=std::find_if(discovery_.begin(),discovery_.end(),[&](const auto& h){return group_of(h)<group;});
    const auto at=it-discovery_.begin();const auto count=hubs.size();
    discovery_.insert(it,std::make_move_iterator(hubs.begin()),std::make_move_iterator(hubs.end()));
    discovery_cols_.insert(discovery_cols_.begin()+at,count,0);
    // Local shelves take precedence over equivalent cloud rows, regardless of arrival order.
    for(size_t i=0;i<discovery_.size();++i)if(is_cloud(discovery_[i]))for(size_t j=i+1;j<discovery_.size();++j)if(!is_cloud(discovery_[j])&&same_row(discovery_[i],discovery_[j])){std::swap(discovery_[i],discovery_[j]);std::swap(discovery_cols_[i],discovery_cols_[j]);break;}
    for(size_t i=0;i<discovery_.size();++i){for(size_t j=i+1;j<discovery_.size();){if(same_row(discovery_[i],discovery_[j])){discovery_.erase(discovery_.begin()+j);discovery_cols_.erase(discovery_cols_.begin()+j);}else ++j;}}
    // Sort the current shelf objects and their column state together.
    std::vector<size_t> order(discovery_.size());for(size_t i=0;i<order.size();++i)order[i]=i;
    std::stable_sort(order.begin(),order.end(),[&](size_t a,size_t b){const auto ra=app::home::rank(ctx_.settings,shelf_key(discovery_[a])),rb=app::home::rank(ctx_.settings,shelf_key(discovery_[b]));return ra!=rb?ra<rb:group_of(discovery_[a])>group_of(discovery_[b]);});
    std::vector<plex::Hub> sorted;std::vector<int> cols;
    for(auto i:order){sorted.push_back(std::move(discovery_[i]));cols.push_back(discovery_cols_[i]);}discovery_=std::move(sorted);discovery_cols_=std::move(cols);
    if (content_row < 2) return;
    if (discovery_.empty()) {
        content_row = cw_.empty() ? 1 : 0;
        return;
    }
    int nearest = std::min(content_row - 2, int(discovery_.size()) - 1);
    for (int i = 0; i < int(discovery_.size()); ++i)
        if (shelf_key(discovery_[i]) == selected) { nearest = i; break; }
    content_row = nearest + 2;
    discovery_cols_[nearest] = std::min(old_col, int(discovery_[nearest].items.size()) - 1);
    // A title can move to another shelf when a fallback is replaced or hidden.
    for (int distance = 0; distance < int(discovery_.size()); ++distance) {
        for (int i : {nearest + distance, nearest - distance}) {
            if (i < 0 || i >= int(discovery_.size())) continue;
            const auto& h = discovery_[i];
            for (int n = 0; n < int(h.items.size()); ++n) {
                const auto& item = h.items[n];
                if (is_cloud(h)) {
                    if (cloud_id.empty() || item.rating_key != cloud_id) continue;
                } else {
                    if (!selected_ref.valid()) continue;
                    const auto ref = item.ref();
                    const auto alt = home_alternatives_.find(ref.key());
                    if (ref != selected_ref && (alt == home_alternatives_.end() || alt->second != selected_ref)) continue;
                }
                content_row = i + 2;
                discovery_cols_[i] = n;
                return;
            }
            if (!distance) break;
        }
    }
}
void HomeScreen::refresh_local_shelves(){
    home_alternatives_.clear();
    if(!emby_home_catalog_||!ctx_.server){
        replace_shelf_group(emby_home_catalog_?emby_home_:plex_home_,2);return;
    }
    // Combine recent movies and TV into common shelves; retain Plex recommendations.
    std::vector<plex::Hub> hubs;
    auto hidden_hub=[&](const auto& h){return !app::home::visible(ctx_.settings,shelf_key(h));};
    std::vector<plex::MediaItem> recommended_plex,recommended_emby;
    auto recommendation=[](const auto& h){return lower(h.title)=="recommended for you"||h.identifier=="shared.recommendations";};
    for(const auto& h:plex_home_){
        if(recent(h)||recommendation(h)){
            if(recommendation(h)&&!hidden_hub(h))recommended_plex.insert(recommended_plex.end(),h.items.begin(),h.items.end());
        }else hubs.push_back(h);
    }
    for(const auto& h:emby_home_)if(recent(h)||recommendation(h)){
        if(recommendation(h)&&!hidden_hub(h))recommended_emby.insert(recommended_emby.end(),h.items.begin(),h.items.end());
    }else hubs.push_back(h);
    auto suggestions=provider::merge_libraries(std::move(recommended_plex),std::move(recommended_emby));
    home_alternatives_.insert(suggestions.alternatives.begin(),suggestions.alternatives.end());
    if(!suggestions.items.empty()){plex::Hub h;h.title="Recommended for you";h.identifier="shared.recommendations";h.items=std::move(suggestions.items);hubs.push_back(std::move(h));}
    for(bool tv:{false,true}){
        std::vector<plex::MediaItem> p,e;
        auto collect=[&](const auto& from,auto& out){for(const auto& h:from)if(recent(h)&&!hidden_hub(h))for(const auto& i:h.items)if(tv?(i.type=="show"||i.type=="season"||i.type=="episode"):i.type=="movie")out.push_back(i);};
        collect(plex_home_,p);collect(emby_home_,e);
        auto merged=provider::merge_libraries(std::move(p),std::move(e));
        home_alternatives_.insert(merged.alternatives.begin(),merged.alternatives.end());
        std::stable_sort(merged.items.begin(),merged.items.end(),[](const auto& a,const auto& b){return a.added_at>b.added_at;});
        plex::Hub h;h.title=tv?"Recently Added TV Shows":"Recently Added Movies";h.identifier=tv?"shared.recent.tv":"shared.recent.movies";h.items=std::move(merged.items);hubs.push_back(std::move(h));
    }
    replace_shelf_group(std::move(hubs),2);
}
namespace {
using HomeHubs=util::Result<std::vector<plex::Hub>>;
std::vector<plex::Library> missing_recent_libraries(const std::vector<plex::Hub>& hubs,const std::vector<plex::Library>& libs){
    std::vector<plex::Library> missing;
    for(const auto& lib:libs){
        if(lib.type!="movie"&&lib.type!="show")continue;
        const std::string prefix=lib.type=="show"?"tv.recentlyadded":"movie.recentlyadded";
        if(std::none_of(hubs.begin(),hubs.end(),[&](const auto& h){return h.identifier==prefix||h.identifier==prefix+"."+lib.id;}))missing.push_back(lib);
    }
    return missing;
}
std::vector<plex::Hub> recent_fallback(provider::Catalog& srv,const std::vector<plex::Library>& missing){
    std::vector<plex::Hub> hubs;
    for(const auto& lib:missing){
        auto page=srv.library_page(lib.ref(),0,25,{{"sort","addedAt:desc"}});
        if(page&&!page->items.empty()){
            plex::Hub hub;hub.title="Recently Added · "+lib.title;hub.identifier="recent:"+lib.id;
            hub.items=std::move(page->items);hub.source=srv.scope();hubs.push_back(std::move(hub));
        }
    }
    return hubs;
}
}
void HomeScreen::apply_plex_hubs(std::vector<plex::Hub> hubs,bool complete){
    // Keep the previous fallback selectable until its replacement arrives.
    if (!complete) for (const auto& old : plex_home_) {
        if (old.identifier.starts_with("recent:") && std::none_of(hubs.begin(), hubs.end(),
            [&](const auto& h){ return h.identifier == old.identifier; })) hubs.push_back(old);
    }
    plex_home_=std::move(hubs);
#ifdef WEBZY_TV_LAUNCHER
    if(complete){
        launcher_recent_.clear();for(const auto& h:plex_home_)if(recent(h))for(const auto& i:h.items)launcher_recent_.push_back(i);
        launcher_recent_ready_=true;publish_launcher();
    }
#else
    (void)complete;
#endif
    refresh_local_shelves();
}
void HomeScreen::load_plex_recent_fallback(){
    auto srv=plex_home_catalog_;
    if(!pending_plex_hubs_||libs_loading_||!ctx_.providers.current(srv))return;
    auto result=std::move(*pending_plex_hubs_);pending_plex_hubs_.reset();
    if(!libs_loaded_){if(result)apply_plex_hubs(std::move(*result),true);return;}
    std::vector<plex::Hub> hubs;if(result)hubs=std::move(*result);
    auto missing=missing_recent_libraries(hubs,libs_);
    if(missing.empty()){apply_plex_hubs(std::move(hubs),true);return;}
    // Let available server shelves render without waiting for missing-library fallbacks.
    if(!hubs.empty())apply_plex_hubs(hubs,false);
    ctx_.exec.async<std::vector<plex::Hub>>([srv,missing=std::move(missing)]{return recent_fallback(*srv,missing);},
        [this,srv,generation=home_generation_,hubs=std::move(hubs)](auto extra)mutable{
            if(generation!=home_generation_||!ctx_.providers.current(srv))return;
            hubs.insert(hubs.end(),std::make_move_iterator(extra.begin()),std::make_move_iterator(extra.end()));
            apply_plex_hubs(std::move(hubs),true);
        },life_);
}
void HomeScreen::load_discovery() {
    const auto generation=++home_generation_;pending_plex_hubs_.reset();
    if(auto srv=ctx_.catalog()){
        load_libraries();
        ctx_.exec.async<HomeHubs>([srv]{return srv->home_hubs();},[this,srv,generation](auto r){
            if(generation!=home_generation_||!ctx_.providers.current(srv))return;
            // If library discovery is still busy, show the available shelves now.
            if(libs_loading_&&r&&!r->empty())apply_plex_hubs(*r,false);
            pending_plex_hubs_=std::move(r);load_plex_recent_fallback();
        },life_);
    }
    if(auto srv=emby_home_catalog_)ctx_.exec.async<HomeHubs>([srv]{
        auto result=srv->home_hubs();if(result&&!result->empty())return result;
        auto libs=srv->libraries();if(!libs)return result;
        std::vector<plex::Hub> hubs;if(result)hubs=std::move(*result);
        auto extra=recent_fallback(*srv,missing_recent_libraries(hubs,*libs));
        hubs.insert(hubs.end(),std::make_move_iterator(extra.begin()),std::make_move_iterator(extra.end()));
        return HomeHubs::ok(std::move(hubs));
    },[this,srv,generation](auto r){
        if(generation!=home_generation_||!ctx_.providers.current(srv))return;
        if(r){emby_home_=std::move(*r);
#ifdef WEBZY_TV_LAUNCHER
            launcher_emby_recent_ready_=true;publish_launcher();
#endif
            refresh_local_shelves();}else error_=r.error;
    },life_);
}
#ifdef WEBZY_TV_LAUNCHER
void HomeScreen::publish_launcher(){
    if(!ctx_.launcher_bridge||(!ctx_.server&&!emby_home_catalog_))return;
    if(emby_home_catalog_!=ctx_.catalog(provider::Kind::Emby)||plex_home_catalog_!=ctx_.catalog())return;
    auto items=launcher_recent_;
    for(const auto& h:emby_home_)if(recent(h))items.insert(items.end(),h.items.begin(),h.items.end());
    auto continuing=plex_cw_;continuing.insert(continuing.end(),emby_cw_.begin(),emby_cw_.end());
    std::stable_sort(continuing.begin(),continuing.end(),[](const auto& a,const auto& b){return a.last_viewed_at>b.last_viewed_at;});
    const auto emby_scope=emby_home_catalog_?emby_home_catalog_->scope():provider::Scope{};
    std::unordered_map<std::string,ui::ImageCache::ScopedArtwork> sources;
    auto artwork=[&](const auto& item){
        auto c=ctx_.providers.find(item.source);if(!c&&item.source.legacy_plex())c=ctx_.catalog();if(!c)return std::string{};
        const auto& landscape=item.landscape_image();const auto& fallback=item.card_image();
        auto path=landscape.empty()?(!item.art.empty()?item.art:fallback):landscape;
        auto ref=item.ref();if(item.source.legacy_plex())ref.scope=c->scope();
        auto url=c->artwork_url(ref,path,kCardW*2,kCardH*2);auto key=ui::ImageCache::disk_artwork_key(c->scope(),url);
        if(!key.empty())sources.emplace(key,ui::ImageCache::ScopedArtwork{c->scope(),std::move(url),c->artwork_headers()});
        return key;
    };
    app::publish_launcher_home(ctx_.storage,ctx_.auth,continuing,items,ctx_.now_epoch(),artwork,
        (!ctx_.server||launcher_cw_ready_)&&(!emby_home_catalog_||launcher_emby_cw_ready_),
        (!ctx_.server||launcher_recent_ready_)&&(!emby_home_catalog_||launcher_emby_recent_ready_),emby_scope);
    for(const auto* row:{&continuing,&items})for(const auto& item:*row)artwork(item);
    if(auto raw=ctx_.storage.read("glasshouse-home.json"))if(auto snapshot=util::parse_json(*raw);snapshot&&snapshot->get("scope").as_string()==app::launcher_scope(ctx_.auth,emby_scope)){
        const auto cw=snapshot->get("continueWatching"),recent_row=snapshot->get("recentlyAdded");
        std::vector<ui::ImageCache::ScopedArtwork> urls;
        for(size_t i=0;i<25;++i)for(const auto* row:{&cw,&recent_row})if(row->is_array()&&i<row->size()){
            auto found=sources.find((*row)[i].get("artwork").as_string());if(found!=sources.end())urls.push_back(found->second);
        }
        ctx_.images.prefetch_scoped_disk(std::move(urls));
    }
}
std::optional<plex::MediaItem> HomeScreen::launcher_item(const std::string& id) const {
    auto find=[&](const auto& items)->std::optional<plex::MediaItem>{for(const auto& i:items)if(app::launcher_item_id(i)==id&&(ctx_.providers.find(i.source)||(i.source.legacy_plex()&&ctx_.server)))return i;return {};};
    if(auto item=find(plex_cw_))return item;
    if(auto item=find(emby_cw_))return item;
    if(auto item=find(launcher_recent_))return item;
    for(const auto& h:emby_home_)if(recent(h))if(auto item=find(h.items))return item;
    return {};
}
#endif
void HomeScreen::load_cloud_shelves(){
    auto srv=ctx_.catalog();auto tv=ctx_.tv;auto token=ctx_.auth.token;
    if(cloud_token_!=token){++cloud_generation_;cloud_loading_=false;cloud_home_.clear();cloud_refresh_at_.reset();cloud_token_=token;replace_shelf_group({},0);}
    if(!ctx_.supports(provider::Capability::Discover)||token.empty()||cloud_loading_)return;
    if(cloud_refresh_at_ && ctx_.steady_now() < *cloud_refresh_at_){
        replace_shelf_group(cloud_home_,0);return;
    }
    cloud_loading_=true;const auto generation=++cloud_generation_;
    ctx_.exec.async<util::Result<std::vector<plex::Hub>>>([tv,token]()mutable{return tv.discover(token);},[this,srv,token,generation](auto r){
        if(generation!=cloud_generation_||!ctx_.providers.current(srv)||ctx_.auth.token!=token)return;
        cloud_loading_=false;ctx_.cloud_status=r?AppContext::CloudStatus::Available:AppContext::CloudStatus::Unavailable;
        if (r) {
            cloud_home_ = std::move(*r);
            if (cloud_home_.size() > 24) cloud_home_.resize(24);
            for (auto& hub : cloud_home_) if (hub.items.size() > 25) hub.items.resize(25);
            cloud_refresh_at_ = ctx_.steady_now() + std::chrono::minutes(5);
            replace_shelf_group(cloud_home_, 0);
        } else if (r.unauthorized()) {
            cloud_home_.clear();
            cloud_refresh_at_.reset();
            replace_shelf_group({}, 0);
        } else {
            // Keep the last good shelves without retrying on every frame.
            cloud_refresh_at_ = ctx_.steady_now() + std::chrono::seconds(30);
        }
    },life_);
}
std::vector<HomeScreen::Tile> HomeScreen::tiles() const {
    std::vector<Tile> t;
    if(ctx_.catalog()||ctx_.catalog(provider::Kind::Emby))t.push_back({"Search", 0, {}});
    if(ctx_.supports(provider::Capability::Discover))t.push_back({"Discover", 7, {}});
    const auto emby=ctx_.catalog(provider::Kind::Emby);
    if(ctx_.supports(provider::Capability::Watchlist)||emby)t.push_back({"Watchlist", 8, {}});
    if(emby){
        auto primary=ctx_.catalog();const auto scope=primary?primary->scope():emby->scope();
        t.push_back({"Movies",10,{"@merged-movies","Movies","movie",scope}});
        t.push_back({"TV Shows",10,{"@merged-shows","TV Shows","show",scope}});
        if(ctx_.settings.show_collections&&(ctx_.supports(provider::Capability::Collections)||emby->supports(provider::Capability::Collections)))t.push_back({"Collections",13,{}});
    }else if(ctx_.catalog())for(const auto& l:libs_)if(l.type=="movie"||l.type=="show"||(lower(l.type)!="livetv"&&lower(l.type)!="channel"&&lower(l.title)!="live tv"))t.push_back({l.title,1,l});
    if ((has_dvr_&&ctx_.server&&ctx_.supports(provider::Capability::LiveTv))||(has_emby_dvr_&&ctx_.catalog(provider::Kind::Emby))) t.push_back({"Live TV", 4, {}});
    if(ctx_.settings.show_playlists&&(ctx_.supports(provider::Capability::Playlists)||(emby&&emby->supports(provider::Capability::Playlists))))t.push_back({"Playlists", 9, {}});
    if ((ctx_.supports(provider::Capability::WatchTogether)||ctx_.supports(provider::Capability::WatchTogether,provider::Kind::Emby))&&ctx_.party_transport && !ctx_.party_relay.empty()) t.push_back({"Watch Together", 6, {}});
    if ((ctx_.supports(provider::Capability::Profiles)&&!ctx_.auth.account_token.empty())||!ctx_.server) t.push_back({"Switch profile", 3, {}});
    if(ctx_.catalog()||emby)t.push_back({"Upcoming", 14, {}});
    t.push_back({"Settings", 5, {}});

    return t;
}

void HomeScreen::reconcile_drawer(const std::vector<Tile>& entries) {
    if (drawer_selection_) {
        auto it = std::find_if(entries.begin(), entries.end(), [&](const Tile& tile) {
            return tile.kind == drawer_selection_->kind && tile.lib.ref() == drawer_selection_->lib.ref();
        });
        if (it != entries.end()) tile_col_ = int(it - entries.begin());
    }
    tile_col_ = std::clamp(tile_col_, 0, int(entries.size()) - 1);
    drawer_selection_ = entries[tile_col_];
}

void HomeScreen::on_key(Key k) {
    if(ctx_.catalog()!=plex_home_catalog_||ctx_.catalog(provider::Kind::Emby)!=emby_home_catalog_||(ctx_.server&&cloud_token_!=ctx_.auth.token)){update(0);return;}
    const auto tl = tiles();
    reconcile_drawer(tl);
    if(drawer_open_){
        if(k==Key::Back||k==Key::Left||k==Key::Right){drawer_open_=false;row_=drawer_return_row_;if(row_>=2&&row_-2>=int(discovery_.size()))row_=1;if(row_==0&&cw_.empty())row_=1;return;}
        if(k==Key::Up){tile_col_=std::max(0,tile_col_-1);drawer_selection_=tl[tile_col_];return;}
        if(k==Key::Down){tile_col_=std::min(int(tl.size())-1,tile_col_+1);drawer_selection_=tl[tile_col_];return;}
        if(k!=Key::Ok)return;
        drawer_open_=false;
    }else if(row_==1&&(k==Key::Ok||k==Key::Left)){
        drawer_return_row_=1;
        drawer_open_=true;return;
    }
    int& col = row_ == 0 ? cw_col_ : row_ == 1 ? tile_col_ : discovery_cols_[row_-2];
    const int count = row_ == 0 ? int(cw_.size()) : row_ == 1 ? int(tl.size()) : int(discovery_[row_-2].items.size());
    switch (k) {
        case Key::Yellow: break;
        case Key::Left: if (col > 0) --col; else if(row_!=1){drawer_return_row_=row_;row_=1;drawer_open_=true;} break;
        case Key::Right: if(row_==1){row_=!cw_.empty()?0:!discovery_.empty()?2:1;}else if (col + 1 < count) ++col; break;
        case Key::Up: if(row_>2)--row_;else if(row_==2)row_=cw_.empty()?1:0;else if(row_==0)row_=1;break;
        case Key::Down: if(row_==1){if(!cw_.empty())row_=0;else if(!discovery_.empty())row_=2;}else if(row_==0){if(!discovery_.empty())row_=2;}else if(row_+1<2+int(discovery_.size()))++row_;break;
        case Key::Back: ctx_.quit = true; break;
        case Key::Ok:
            if (row_ == 0 && cw_col_ < static_cast<int>(cw_.size())) {
                ctx_.nav.push(std::make_unique<DetailScreen>(ctx_, cw_[cw_col_],std::nullopt,std::string{},true,alternative(cw_[cw_col_],true)));
            } else if(row_>=2 && col<count) {
                if(is_cloud(discovery_[row_-2]))ctx_.nav.push(std::make_unique<CatalogScreen>(ctx_,discovery_[row_-2].items[col]));
                else if(discovery_[row_-2].items[col].source.kind==provider::Kind::Emby){if(ctx_.providers.find(discovery_[row_-2].items[col].source))ctx_.nav.push(std::make_unique<DetailScreen>(ctx_,discovery_[row_-2].items[col]));}
                else ctx_.nav.push(std::make_unique<DetailScreen>(ctx_,discovery_[row_-2].items[col],std::nullopt,std::string{},false,alternative(discovery_[row_-2].items[col],false)));
            } else if (row_ == 1 && tile_col_ < static_cast<int>(tl.size())) {
                const Tile& t = tl[tile_col_];
                if (t.kind == 0) ctx_.nav.push(std::make_unique<SearchScreen>(ctx_));
                else if(t.kind==14)ctx_.nav.push(upcoming_screen(ctx_));
                else if(t.kind==13)ctx_.nav.push(std::make_unique<LibraryScreen>(ctx_,plex::Library{"","Collections","collection"},LibraryScreen::SharedGroup::Collections));
                else if (t.kind == 10) ctx_.nav.push(std::make_unique<LibraryScreen>(ctx_,t.lib,true));
                else if (t.kind == 4) { if(ctx_.watch)ctx_.watch->leave(); auto live=has_dvr_&&ctx_.server?std::make_shared<provider::LiveTv>(ctx_.server):std::make_shared<provider::LiveTv>(ctx_.catalog(provider::Kind::Emby));ctx_.nav.push(std::make_unique<LiveTvScreen>(ctx_,false,false,false,live,has_dvr_&&has_emby_dvr_)); }
                else if (t.kind == 6) ctx_.nav.push(std::make_unique<PartyRoomScreen>(ctx_));
                else if(t.kind==8)ctx_.nav.push(std::make_unique<LibraryScreen>(ctx_,plex::Library{"","Watchlist","movie"},LibraryScreen::SharedGroup::Watchlist));
                else if (t.kind == 7) ctx_.nav.push(std::make_unique<CatalogScreen>(ctx_,false));
                else if(t.kind==9&&ctx_.catalog(provider::Kind::Emby))ctx_.nav.push(std::make_unique<LibraryScreen>(ctx_,plex::Library{"","Playlists","playlist"},LibraryScreen::SharedGroup::Playlists));
                else if (t.kind == 9) ctx_.nav.push(std::make_unique<LibraryScreen>(ctx_,plex::Library{"","Playlists","playlist"},plex::PlexServer::Group::Playlists));
                else if (t.kind == 5) {row_=drawer_return_row_;returning_from_settings_=true;ctx_.nav.push(std::make_unique<SettingsScreen>(ctx_));}
                else if (t.kind == 1) ctx_.nav.push(std::make_unique<LibraryScreen>(ctx_, t.lib));
                else if (t.kind == 3) { ctx_.watch.reset(); ctx_.nav.push(std::make_unique<ProfileScreen>(ctx_,false,!ctx_.server&&ctx_.auth.token.empty())); }
                else {
                    ctx_.sign_out_plex();
                    ctx_.nav.reset(std::make_unique<BootScreen>(ctx_));
                }
            }
            break;
        default: break;
    }
}

bool HomeScreen::on_pointer_click(int x,int y){
    int id=hit_at(x,y);if(id==9500){if(drawer_open_){drawer_open_=false;row_=drawer_return_row_;}else{reconcile_drawer(tiles());drawer_return_row_=row_;row_=1;drawer_open_=true;}return true;}
    if(!drawer_open_&&id>=1000&&id<2000)return true;
    if(drawer_open_&&id==9501){drawer_open_=false;row_=drawer_return_row_;return true;}
    return Screen::on_pointer_click(x,y);
}
void HomeScreen::focus_hit(int id) {
    if(id==9500){row_=1;return;}
    if(drawer_open_&&(id<1000||id>=2000))return;
    if(id>=2000&&id<20000)return;
    if (id < 1000) { if (id >= 0 && id < static_cast<int>(cw_.size())) { row_ = 0; cw_col_ = id; } }
    else if(id<2000 && id-1000<int(tiles().size())) {row_=1;tile_col_=id-1000;drawer_selection_=tiles()[tile_col_];}
    else if(id>=20000){int hub=(id-20000)/100,col=(id-20000)%100;if(hub<int(discovery_.size())&&col<int(discovery_[hub].items.size())){row_=hub+2;discovery_cols_[hub]=col;}}
}

void HomeScreen::draw(IRenderer& r) {
    if(ctx_.catalog()!=plex_home_catalog_||ctx_.catalog(provider::Kind::Emby)!=emby_home_catalog_||(ctx_.server&&cloud_token_!=ctx_.auth.token))update(0);
    draw_background(r);
    const plex::MediaItem* featured=nullptr;
    if(row_>=2)featured=&discovery_[row_-2].items[discovery_cols_[row_-2]];
    else if(!cw_.empty())featured=&cw_[std::clamp(cw_col_,0,int(cw_.size())-1)];
    else if(!discovery_.empty())featured=&discovery_[0].items[0];
    const int visible_rows=ctx_.settings.home_rows;
    const bool preview=featured && visible_rows<3;
    const bool compact=visible_rows==2;
    if (preview) {
        const auto art=featured->art.empty()?featured->landscape_image():featured->art;
        const bool cloud=row_>=2?is_cloud(discovery_[row_-2]):cw_.empty()&&!discovery_.empty()&&is_cloud(discovery_[0]);
        const auto tex=cloud?ctx_.images.get(plex::cloud_artwork(art,ctx_.auth.token),1280):ctx_.artwork(*featured,art,1600,900,1280);
        const int fade_end=compact?636:864;
        if (tex) {
            // Keep the subject to the right of the title and fade into the shelf surface.
            r.draw_texture_cover(tex,{240,compact?-210:-72,1680,945});
            r.fill_rect({0,0,320,fade_end},theme::kBg);
            r.fill_gradient({320,0,1340,fade_end},theme::kBg,{9,10,12,0},true);
            r.fill_gradient({0,fade_end-480,kScreenW,480},{9,10,12,0},theme::kBg);
            r.fill_rect({0,fade_end,kScreenW,kScreenH-fade_end},theme::kBg);
        }
    }
    r.fill_gradient({0,0,kScreenW,180},{9,10,12,222},{9,10,12,0});
    const Rect menu{kMargin,38,68,60};
    const bool menu_focus=row_==1&&!drawer_open_;
    // Align the glyph with the wordmark while retaining the full pointer target.
    const int center_x=menu.x+menu.w/2;
    const int center_y=63;
    if(menu_focus)r.fill_round_rect({center_x-30,center_y-30,60,60},15,theme::kText);
    for(int offset : {-12,0,12}){
        r.fill_round_rect({center_x-18,center_y+offset-2,36,4},2,menu_focus?theme::kBg:theme::kText);
    }
    add_hit(menu,9500);
    r.set_text_style(0,true);
    r.draw_text("webzy",kMargin+86,37,42,theme::kText);
    r.set_text_style(0,false);
    std::string right=ctx_.settings.show_home_server&&ctx_.server?ctx_.server->name():std::string();
    if(!ctx_.server){if(ctx_.settings.show_home_server&&ctx_.catalog(provider::Kind::Emby))right=ctx_.catalog(provider::Kind::Emby)->name();if(!ctx_.emby_auth.user_name.empty())right+=(right.empty()?"":"  /  ")+ctx_.emby_auth.user_name;}
    else if(!ctx_.auth.profile_name.empty())right+=(right.empty()?"":"  /  ")+ctx_.auth.profile_name;
    if(ctx_.server&&ctx_.cloud_status==AppContext::CloudStatus::Unavailable)right+=(right.empty()?"":"  /  ")+std::string("Plex cloud unavailable");
    if(!right.empty()){
        const int width=std::min(1100,r.text_width(right,24))+48;
        r.fill_round_rect({kScreenW-kMargin-width,39,width,52},26,{16,18,24,205});
        r.draw_text(right,kScreenW-kMargin-24,49,24,theme::kText,Align::Right,width-48);
    }
    if(ctx_.update_release&&ctx_.update_release->available)r.draw_text("Update available · Settings",kScreenW-kMargin,96,22,theme::kAccent,Align::Right,600);
    if (preview) {
        const int top=compact?135:222;
        const std::string label=row_>=2?discovery_[row_-2].title:!cw_.empty()?"CONTINUE WATCHING":"DISCOVER";
        r.fill_round_rect({kMargin,top+13,36,4},2,theme::kAccent);
        r.set_text_style(0,true);
        r.draw_text(label,kMargin+52,top,22,theme::kAccent,Align::Left,925);
        draw_title_block(r,item_title(*featured),{kMargin,top+37,1030,compact?76:98},compact?60:76);
        r.set_text_style(0,false);

        std::string meta=item_subtitle(*featured);
        auto add=[&](const std::string& value){
            if(value.empty())return;
            if(!meta.empty())meta+="   ·   ";
            meta+=value;
        };
        if(featured->year>0 && featured->type!="movie")add(std::to_string(featured->year));
        add(featured->content_rating);
        if (featured->duration_ms>0) add(std::to_string(featured->duration_ms/60000)+" min");
        add(item_ratings(*featured));
        const int meta_y=top+(compact?130:153);
        r.draw_text(meta,kMargin,meta_y,26,theme::kTextDim,Align::Left,1000);
        int y=meta_y+(meta.empty()?0:50);
        for(const auto& line:wrap_text(r,featured->summary,27,830,compact?3:4)){
            r.draw_text(line,kMargin,y,27,theme::kText);
            y+=36;
        }
        const double progress=item_progress(*featured);
        if (!compact && progress>0 && progress<1) {
            const auto left=1+(featured->duration_ms-featured->view_offset_ms-1)/60000;
            y+=32;
            r.fill_round_rect({kMargin,y+13,240,6},3,theme::kPanelLight);
            r.fill_round_rect({kMargin,y+13,std::max(1,int(240*progress)),6},3,theme::kAccent);
            r.draw_text(std::to_string(left)+" min left",kMargin+260,y,24,theme::kTextDim);
        }
    }else if(!featured&&visible_rows<3)r.draw_text(!ctx_.server&&!ctx_.catalog(provider::Kind::Emby)?(ctx_.emby_busy?"Connecting to Emby...":"Emby disconnected · Settings"):cw_loaded_?"Browse your libraries":"Loading your library...",kMargin,280,46,theme::kText);
    auto draw_row=[&](const std::string& title,const std::vector<plex::MediaItem>& items,int selected,int base,bool focused,int y,bool cloud=false){
        if(items.empty())return;
        r.set_text_style(0,true);
        r.draw_text(title,kMargin,y,31,focused?theme::kText:theme::kTextDim,Align::Left,1450);
        r.set_text_style(0,false);
        if(focused)r.draw_text(std::to_string(selected+1)+" / "+std::to_string(items.size()),kScreenW-kMargin,y+7,22,theme::kTextDim,Align::Right,240);
        const int visible=(kScreenW-2*kMargin+kGap)/(kCardW+kGap);
        const int first=std::max(0,selected-visible+1);
        for(int i=first;i<std::min(int(items.size()),first+visible)&&i<100;++i){
            const auto& it=items[i];Rect rc{kMargin+(i-first)*(kCardW+kGap),y+53,kCardW,kCardH};
            const auto tex=(cloud?ctx_.images.get(plex::cloud_artwork(it.landscape_image(),ctx_.auth.token),660):ctx_.artwork(it,it.landscape_image(),kCardW*2,kCardH*2,660));
            draw_wide_card(r,rc,tex,item_title(it),item_subtitle(it),focused&&i==selected,item_progress(it),{it.type=="episode"&&it.watched(),0});add_hit(rc,base+i);
        }
        for(int i=first+visible;i<std::min(int(items.size()),first+visible+3);++i){const auto& it=items[i];(cloud?ctx_.images.get(plex::cloud_artwork(it.landscape_image(),ctx_.auth.token),660):ctx_.artwork(it,it.landscape_image(),kCardW*2,kCardH*2,660));}
    };
    // Keep the chosen number of shelves visible; shift only when focus leaves the viewport.
    const int cw_count=cw_.empty()?0:1;
    const int shelf_count=cw_count+int(discovery_.size());
    const int focus_shelf=row_==0?0:row_>=2?row_-2+cw_count:-1;
    if(focus_shelf>=0){if(focus_shelf<shelf_first_)shelf_first_=focus_shelf;else if(focus_shelf>shelf_first_+visible_rows-1)shelf_first_=focus_shelf-visible_rows+1;}
    shelf_first_=std::clamp(shelf_first_,0,std::max(0,shelf_count-visible_rows));
    for(int j=shelf_first_;j<std::min(shelf_first_+visible_rows,shelf_count);++j){
        const int y=(visible_rows==1?760:visible_rows==2?500:180)+(j-shelf_first_)*270;
        if(cw_count&&j==0)draw_row("Continue Watching",cw_,cw_col_,0,row_==0,y);
        else {const int h=j-cw_count;draw_row(discovery_[h].title,discovery_[h].items,discovery_cols_[h],20000+h*100,row_==h+2,y,is_cloud(discovery_[h]));
}

    }
    if(drawer_open_){
        r.fill_rect({0,0,kScreenW,kScreenH},{0,0,0,150});add_hit({0,0,kScreenW,kScreenH},9501);
        r.fill_gradient({0,0,kDrawerW,kScreenH},theme::kBgTop,theme::kBg);
        r.fill_rect({kDrawerW-1,0,1,kScreenH},{255,255,255,32});
        if(!drawer_logo_)drawer_logo_=r.create_texture(brand_icon,sizeof(brand_icon));
        if(drawer_logo_)r.draw_texture(drawer_logo_,{32,32,64,64});
        r.set_text_style(0,true);
        r.draw_text("webzy",112,36,44,theme::kText);
        r.set_text_style(0,false);
        const auto tl=tiles();reconcile_drawer(tl);const int first=std::clamp(tile_col_-10,0,std::max(0,int(tl.size())-11));
        for(int i=first;i<std::min(int(tl.size()),first+11);++i){
            const Rect rc{28,125+(i-first)*74,kDrawerW-56,66};
            const bool focus=i==tile_col_;
            if(focus)r.fill_round_rect(rc,33,theme::kText);
            drawer_icon(r,tl[i].kind,rc.x+23,rc.y+18,focus?theme::kAccentText:theme::kTextDim,focus?theme::kText:theme::kPanel);
            r.draw_text(tl[i].label,rc.x+78,rc.y+15,29,focus?theme::kAccentText:theme::kText,Align::Left,rc.w-102);
            add_hit(rc,1000+i);
        }
        draw_scrollbar(r,{kDrawerW-16,125,5,11*74-8},int(tl.size()),11,first);
    }
    if(!error_.empty())r.draw_text(error_,kMargin,1040,25,theme::kAccent,Align::Left,1700);
}
}  // namespace screens
