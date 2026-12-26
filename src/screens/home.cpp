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
    // Cinematic backdrop with horizontal and vertical scrims; no stretched poster art.
    const int visible_rows=ctx_.settings.home_rows;
    if(featured&&visible_rows<3){
        const auto art=featured->art.empty()?featured->landscape_image():featured->art;
        const bool cloud=row_>=2?is_cloud(discovery_[row_-2]):cw_.empty()&&!discovery_.empty()&&is_cloud(discovery_[0]);
        if(const auto tex=(cloud?ctx_.images.get(plex::cloud_artwork(art,ctx_.auth.token),1280):ctx_.artwork(*featured,art,1600,900,1280)))r.draw_texture_cover(tex,{320,-120,1600,900});
        for(int x=0;x<1450;x+=8){double t=std::clamp((x-400)/1050.0,0.0,1.0);r.fill_rect({x,0,8,790},{9,10,12,static_cast<uint8_t>(255*(1-t)*(1-t))});}
        r.fill_gradient({0,390,kScreenW,390},{9,10,12,0},theme::kBg);
    }
    r.fill_gradient({0,0,kScreenW,180},{9,10,12,248},{9,10,12,70});
    const Rect menu{kMargin,38,68,60};
    r.fill_round_rect(menu,12,row_==1&&!drawer_open_?theme::kText:theme::kPanel);
    for(int j=0;j<3;++j)r.fill_round_rect({menu.x+18,menu.y+17+j*12,32,4},2,row_==1&&!drawer_open_?theme::kAccentText:theme::kText);
    add_hit(menu,9500);r.draw_text("webzy",kMargin+92,37,42,theme::kText);
    std::string right=ctx_.settings.show_home_server&&ctx_.server?ctx_.server->name():std::string();
    if(!ctx_.server){if(ctx_.settings.show_home_server&&ctx_.catalog(provider::Kind::Emby))right=ctx_.catalog(provider::Kind::Emby)->name();if(!ctx_.emby_auth.user_name.empty())right+=(right.empty()?"":"  /  ")+ctx_.emby_auth.user_name;}
    else if(!ctx_.auth.profile_name.empty())right+=(right.empty()?"":"  /  ")+ctx_.auth.profile_name;
    if(ctx_.server&&ctx_.cloud_status==AppContext::CloudStatus::Unavailable)right+=(right.empty()?"":"  /  ")+std::string("Plex cloud unavailable");
    r.draw_text(right,kScreenW-kMargin,48,25,theme::kTextDim,Align::Right,1100);
    if(ctx_.update_release&&ctx_.update_release->available)r.draw_text("Update available · Settings",kScreenW-kMargin,82,22,theme::kAccent,Align::Right,600);
    if(featured&&visible_rows<3){
        const int preview_shift=visible_rows==1?0:-78;
        r.draw_text(row_>=2?discovery_[row_-2].title:!cw_.empty()?"CONTINUE WATCHING":"DISCOVER",kMargin,212+preview_shift,24,theme::kAccent);
        draw_title_block(r,item_title(*featured),{kMargin,253+preview_shift,1050,76},62);
        std::string meta=item_subtitle(*featured);if(featured->year>0 && featured->type!="movie")meta+=(meta.empty()?"":"  |  ")+std::to_string(featured->year);
        if(!featured->content_rating.empty())meta+="  |  "+featured->content_rating;
        const auto ratings=item_ratings(*featured);if(!ratings.empty())meta+=(meta.empty()?"":"  |  ")+ratings;
        r.draw_text(meta,kMargin,334+preview_shift,28,theme::kTextDim,Align::Left,1000);
        int y=385+preview_shift;for(const auto& line:wrap_text(r,featured->summary,27,870,3)){r.draw_text(line,kMargin,y,27,theme::kText);y+=35;}

    }else if(!featured&&visible_rows<3)r.draw_text(!ctx_.server&&!ctx_.catalog(provider::Kind::Emby)?(ctx_.emby_busy?"Connecting to Emby...":"Emby disconnected · Settings"):cw_loaded_?"Browse your libraries":"Loading your library...",kMargin,280,46,theme::kText);
    auto draw_row=[&](const std::string& title,const std::vector<plex::MediaItem>& items,int selected,int base,bool focused,int y,bool cloud=false){
        if(items.empty())return;
        r.draw_text(title,kMargin,y,32,theme::kText,Align::Left,1450);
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
        r.fill_rect({0,0,kDrawerW,kScreenH},theme::kPanel);
        if(!drawer_logo_)drawer_logo_=r.create_texture(brand_icon,sizeof(brand_icon));
        if(drawer_logo_)r.draw_texture(drawer_logo_,{32,32,64,64});
        r.draw_text("webzy",112,42,46,theme::kText);
        const auto tl=tiles();reconcile_drawer(tl);const int first=std::clamp(tile_col_-10,0,std::max(0,int(tl.size())-11));
        for(int i=first;i<std::min(int(tl.size()),first+11);++i){
            Rect rc{28,125+(i-first)*74,kDrawerW-56,66};bool focus=i==tile_col_;if(focus)r.fill_round_rect(rc,12,theme::kText);
            r.draw_text(tl[i].label,rc.x+28,rc.y+17,30,focus?theme::kAccentText:theme::kText,Align::Left,rc.w-56);add_hit(rc,1000+i);
        }
        draw_scrollbar(r,{kDrawerW-16,125,5,11*74-8},int(tl.size()),11,first);
    }
    if(!error_.empty())r.draw_text(error_,kMargin,1040,25,theme::kAccent,Align::Left,1700);
}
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
std::string cloud_meta(const plex::MediaItem& item){
    std::string meta;auto add=[&](const std::string& x){if(!x.empty())meta+=(meta.empty()?"":"  |  ")+x;};
    if(item.year)add(std::to_string(item.year));
    add(item.content_rating);
    if(item.duration_ms)add(std::to_string(item.duration_ms/60000)+" min");

    return meta;
}

}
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
void CatalogScreen::draw(IRenderer& r){
    if (!session_.current(ctx_)) {
        draw_background(r);
        r.draw_text("Plex connection changed. Go back to reopen.", kMargin, 200, 32, theme::kText);
        return;
    }
    draw_background(r);draw_header(r,single_?"Title details":watchlist_?"Watchlist":"Discover",ctx_.auth.profile_name);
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
            r.draw_text(item.pretty_title(),kMargin,130,46,theme::kText,Align::Left,watchlist_?1700:can_retry()?1080:1360);r.draw_text(cloud_meta(item)+(item_ratings(item).empty()?"":"  |  "+item_ratings(item)),kMargin,190,28,theme::kTextDim,Align::Left,1700);
            int y=232;for(auto& line:wrap_text(r,item.summary,28,1600,2)){r.draw_text(line,kMargin,y,28,theme::kText);y+=35;}
            int first=std::clamp(row_,0,std::max(0,int(hubs_.size())-2));
            for(int h=first;h<std::min(first+2,int(hubs_.size()));++h){
                auto& hub=hubs_[h];int yy=345+(h-first)*310;if(!(catalog_type_||catalog_genre_||catalog_sort_)||h==first)r.draw_text(hub.title,kMargin,yy,32,theme::kText);
                int start=h==row_?std::max(0,col_-6):0;
                for(int i=start;i<std::min(start+7,int(hub.items.size()));++i){auto& it=hub.items[i];Rect rc{kMargin+(i-start)*252,yy+46,224,200};
                    draw_wide_card(r,rc,ctx_.images.get(plex::cloud_artwork(it.landscape_image(),ctx_.auth.token),512),it.pretty_title(),item_subtitle(it),!catalog_filter_focus_&&h==row_&&col_==i,item_progress(it),{it.type=="episode"&&it.watched(),0});add_hit(rc,(catalog_type_||catalog_genre_||catalog_sort_?200000:0)+h*100+i);}
            }
            if(watchlist_&&(offset_||more_))r.draw_text("Page "+std::to_string(offset_/25+1)+"   Rewind / Forward: change page",kMargin,970,25,theme::kTextDim);
        }
    }
    if(catalog_filtered()&&!details_&&!resolving_&&!watchlist_&&!single_){
        r.draw_text("Results",kMargin,120,32,theme::kText);
        if(catalog_limited_)r.draw_text("Limited catalog — available recommendations only",kMargin+150,125,23,theme::kTextDim);
    }
    if(catalog_page_busy_&&!details_&&!resolving_)r.draw_text("Loading more titles…",kMargin,990,24,theme::kTextDim);
    else if(catalog_page_failed_&&!hubs_.empty()&&!details_)r.draw_text(can_retry()?"Some catalog pages unavailable — Retry or reapply filters":"Catalog stopped returning new titles",kMargin,990,24,theme::kTextDim);
    if(can_retry()){Rect retry{1200,112,270,62};draw_button(r,retry,"Retry · Green",retry_focus_);add_hit(retry,9901);}
    if(!details_&&!watchlist_&&!single_&&!resolving_){Rect rc{1500,112,330,62};draw_button(r,rc,catalog_filtered()?"Filters / Sort (active)":"Filters / Sort",catalog_filter_focus_&&!retry_focus_);add_hit(rc,9900);}
    if(!status_.empty())r.draw_text(status_,kMargin,1020,27,theme::kAccent,Align::Left,1740);
    if(catalog_filters_.is_open())catalog_filters_.draw(r,[this](Rect rc,int id){add_hit(rc,id+100000);});
}
}  // namespace screens
