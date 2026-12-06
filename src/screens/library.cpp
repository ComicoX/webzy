#include <algorithm>

#include "screens/screens.h"
#include "app/library_preferences.h"
#include "provider/merged.h"
#include "ui/widgets.h"

namespace screens {
using namespace ui;

namespace {
constexpr int kCardW = 220, kCardH = 330, kGapX = 24, kRowH = 420, kTop = 180;
constexpr int kLeft = (kScreenW - (7 * kCardW + 6 * kGapX)) / 2;
}  // namespace

namespace {
constexpr int kPanelX=200,kPanelY=105,kPanelW=1520,kPanelH=870,kFilterRows=10,kValueRows=10;
constexpr int kCategoryHit=100000,kValueHit=200000,kValueStride=4096,kApplyHit=300000,kResetHit=300001;
std::string value_of(const std::map<std::string,std::string>& values,const std::string& key){auto it=values.find(key);return it==values.end()?std::string{}:it->second;}
}
std::string LibraryScreen::filter_scope() const {
    if(merged_){auto j=util::Json::array();j.push(util::Json::string("merged"));j.push(util::Json::string(lib_.type));j.push(util::Json::string(merged_plex_?merged_plex_->scope().key():""));j.push(util::Json::string(merged_emby_?merged_emby_->scope().key():""));return j.dump();}
    return lib_.ref().key();
}
void LibraryScreen::init_filters(){
    if(preferences_loaded_)return;
    preferences_loaded_=true;
    filter_fields_={
      {"sort","Sort",{{"","Title A-Z"},{"addedAt:desc","Recently added"},{"year:desc","Newest release"},{"titleSort:desc","Title Z-A"},{"year:asc","Oldest release"},{"lastViewedAt:desc","Recently watched"},{"rating:desc","Critic rating"},{"audienceRating:desc","Audience rating"},{"userRating:desc","Personal rating"}},2},
      {"unwatched","Watch status",{{"","All"},{"1","Unwatched"},{"0","Watched"},{"progress","In progress"}},2},
      {"genre","Genre",{{"","All genres"}}}, {"year","Release year",{{"","Any year"}}}, {"decade","Decade",{{"","Any decade"}}},
      {"contentRating","Content rating",{{"","Any rating"}}}, {"userRating","Personal rating",{{"","Any rating"}},2}, {"studio","Studio",{{"","Any studio"}}},
      {"resolution","Resolution",{{"","Any resolution"}}}, {"hdr","Dynamic range",{{"","Any format"},{"1","HDR"},{"0","SDR"}},2},
      {"editionTitle","Edition",{{"","Any edition"}}}, {"audioLanguage","Audio language",{{"","Any language"}}},
      {"subtitleLanguage","Subtitle language",{{"","Any language"}}},
      {"title<","Title starts with",{{"","Any title"}},2},
      {"layout","View",{{"","Poster grid"},{"list","List"}},2}};
    if(merged_||lib_.source.kind==provider::Kind::Emby)filter_fields_={
      {"sort","Sort",{{"","Title A-Z"},{"addedAt:desc","Recently added"},{"year:desc","Newest release"},{"titleSort:desc","Title Z-A"}},2},
      {"unwatched","Watch status",{{"","All"},{"1","Unwatched"},{"0","Watched"},{"progress","In progress"}},2},
      {"layout","View",{{"","Poster grid"},{"list","List"}},2}};
    for(auto& f:filter_fields_){
        if(f.key=="userRating")for(int n=10;n>=1;--n)f.choices.emplace_back(std::to_string(n),std::to_string(n)+" / 10");
        if(f.key=="title<"){
            for(char ch='A';ch<='Z';++ch)f.choices.emplace_back(std::string(1,ch),std::string(1,ch));
            for(char ch='0';ch<='9';++ch)f.choices.emplace_back(std::string(1,ch),std::string(1,ch));
        }
    }
    if(lib_.ref().valid()){
        const auto values=merged_?app::library_preferences(ctx_.storage).get(filter_scope()):app::load_library_preferences(ctx_.storage,lib_.ref(),ctx_.auth.profile_uuid);
        for(const auto& f:filter_fields_){auto v=values.get(f.key).as_string();if(v.empty()||v.size()>256||std::any_of(v.begin(),v.end(),[](unsigned char c){return c<32||c==127;}))continue;
            if(f.state==2&&std::none_of(f.choices.begin(),f.choices.end(),[&](const auto& c){return c.first==v;}))continue;
            if(f.key=="layout")list_mode_=v=="list";else selected_filters_[f.key]=v;}
    }
    grid_.set_columns(columns());
}
void LibraryScreen::save_filter_preferences(){
    if(!lib_.ref().valid())return;
    auto root=app::library_preferences(ctx_.storage);
    auto values=util::Json::object();for(const auto& [key,v]:selected_filters_)values.set(key,util::Json::string(v));
    values.set("layout",util::Json::string(list_mode_?"list":""));root.set(filter_scope(),std::move(values));
    app::write_library_preferences(ctx_.storage,root);
}
util::Params LibraryScreen::filters() const {
    util::Params q;for(const auto& f:filter_fields_){if(f.key=="layout")continue;auto v=value_of(selected_filters_,f.key);if(!v.empty()){if(f.key=="unwatched"&&v=="progress")q.emplace_back("inProgress","1");else q.emplace_back(f.key,v);}}return q;
}
int LibraryScreen::active_filters() const {return int(selected_filters_.size())-int(selected_filters_.count("sort"));}
void LibraryScreen::load_filter_choices(int category){
    auto& f=filter_fields_[category];if(f.state!=0)return;
    f.state=1;auto srv=ctx_.server;auto id=lib_.id;auto field=f.key;
    ctx_.exec.async<util::Result<Choices>>([srv,id,field,cancel=group_cancel_]{return srv->library_filter_choices(id,field,[cancel]{return cancel->load();});},[this,category](auto result){
        auto& f=filter_fields_[category];f.choices.resize(1);f.state=result?2:3;
        if(result)for(auto& v:*result)f.choices.push_back(std::move(v));
        if(filters_open_&&filter_category_==category){auto current=value_of(draft_filters_,f.key);filter_value_=0;for(int i=0;i<int(f.choices.size());++i)if(f.choices[i].first==current)filter_value_=i;}
    },life_);
}
void LibraryScreen::open_filters(){
    init_filters();draft_filters_=selected_filters_;draft_list_=list_mode_;filters_open_=true;filter_category_=filter_value_=filter_pane_=category_first_=value_first_=0;
    // Retry unavailable fields on a new opening; hydrate selected labels without blocking navigation.
    for(int i=0;i<int(filter_fields_.size());++i){auto& f=filter_fields_[i];if(f.state==3)f.state=0;if(!value_of(draft_filters_,f.key).empty()||f.key=="genre")load_filter_choices(i);}
    select_filter_category(0);
}
void LibraryScreen::apply_filters(){
    filters_open_=false;bool changed=selected_filters_!=draft_filters_;selected_filters_=draft_filters_;list_mode_=draft_list_;grid_.set_columns(columns());save_filter_preferences();
    if(!changed){first_row_=std::max(0,grid_.row()-visible_rows()/2);ensure_visible();return;}
    first_row_=0;grid_.set_index(0);
    ++request_generation_;loading_=false;items_.clear();total_=-1;grid_.set_count(0);error_.clear();on_enter();
}
void LibraryScreen::select_filter_category(int n){
    filter_category_=std::clamp(n,0,int(filter_fields_.size())-1);
    load_filter_choices(filter_category_);
    auto& f=filter_fields_[filter_category_];
    auto current=f.key=="layout"?(draft_list_?"list":""):value_of(draft_filters_,f.key);
    filter_value_=value_first_=0;
    for(int i=0;i<int(f.choices.size());++i)if(f.choices[i].first==current){filter_value_=i;break;}
}
void LibraryScreen::filter_key(Key k){
    if(k==Key::Back){filters_open_=false;return;}
    if(k==Key::Green){apply_filters();return;}
    if(k==Key::Red){draft_filters_.clear();select_filter_category(filter_category_);return;}
    if(k==Key::Left){if(filter_pane_==1)filter_pane_=0;else if(filter_pane_==3)filter_pane_=2;return;}
    if(k==Key::Right){if(filter_pane_==0){filter_pane_=1;select_filter_category(filter_category_);}else if(filter_pane_==2)filter_pane_=3;return;}
    if(k==Key::Up){if(filter_pane_>=2)filter_pane_=1;else if(filter_pane_==0)select_filter_category(filter_category_-1);else filter_value_=std::max(0,filter_value_-1);return;}
    if(k==Key::Down){if(filter_pane_==0){if(filter_category_+1<int(filter_fields_.size()))select_filter_category(filter_category_+1);else filter_pane_=2;}else if(filter_pane_==1){if(filter_value_+1<int(filter_fields_[filter_category_].choices.size()))++filter_value_;else filter_pane_=3;}return;}
    if(k!=Key::Ok)return;
    if(filter_pane_==0){filter_pane_=1;select_filter_category(filter_category_);return;}
    if(filter_pane_==2){draft_filters_.clear();select_filter_category(filter_category_);return;}
    if(filter_pane_==3){apply_filters();return;}
    const auto& f=filter_fields_[filter_category_];if(filter_value_>=int(f.choices.size()))return;
    const auto& v=f.choices[filter_value_].first;if(f.key=="layout")draft_list_=v=="list";else if(v.empty())draft_filters_.erase(f.key);else draft_filters_[f.key]=v;
}
void LibraryScreen::filter_hit(int id,bool activate){
    if(id==kApplyHit)filter_pane_=3;else if(id==kResetHit)filter_pane_=2;
    else if(id>=kCategoryHit&&id<kValueHit&&id-kCategoryHit<int(filter_fields_.size())){if(filter_category_!=id-kCategoryHit)select_filter_category(id-kCategoryHit);filter_pane_=0;}
    else if(id>=kValueHit&&id<kApplyHit){
        const int category=(id-kValueHit)/kValueStride,index=(id-kValueHit)%kValueStride;
        if(category!=filter_category_||index>=int(filter_fields_[category].choices.size()))return;
        filter_value_=index;filter_pane_=1;
    }
    else return;
    if(activate)filter_key(Key::Ok);
}
void LibraryScreen::draw_filters(IRenderer& r){
    r.fill_rect({0,0,kScreenW,kScreenH},{0,0,0,180});
    r.fill_round_rect({kPanelX+8,kPanelY+10,kPanelW,kPanelH},24,theme::kShadow);
    r.fill_round_rect({kPanelX,kPanelY,kPanelW,kPanelH},24,theme::kPanel);
    r.draw_text("Filters & Sort",250,130,40,theme::kText);
    r.draw_text("Match all selected filters",250,181,20,theme::kTextDim);
    const int count=int(draft_filters_.size())-int(draft_filters_.count("sort"));
    r.draw_text(std::to_string(count)+" active filters",1660,150,26,theme::kAccent,Align::Right);
    r.fill_rect({250,206,1420,2},theme::kPanelLight);
    if(filter_category_<category_first_)category_first_=filter_category_;
    if(filter_category_>=category_first_+kFilterRows)category_first_=filter_category_-kFilterRows+1;
    category_first_=std::clamp(category_first_,0,std::max(0,int(filter_fields_.size())-kFilterRows));
    for(int i=category_first_;i<std::min(int(filter_fields_.size()),category_first_+kFilterRows);++i){
        auto& f=filter_fields_[i];Rect rc{250,224+(i-category_first_)*61,650,55};bool focus=filter_pane_==0&&i==filter_category_;
        if(focus||i==filter_category_)r.fill_round_rect(rc,12,focus?theme::kAccent:theme::kPanelLight);
        auto ink=focus?theme::kAccentText:theme::kText;auto dim=focus?theme::kAccentText:theme::kTextDim;
        auto current=f.key=="layout"?(draft_list_?"list":""):value_of(draft_filters_,f.key);std::string label=current.empty()?f.choices.front().second:"Selected";
        for(const auto& c:f.choices)if(c.first==current){label=c.second;break;}
        if(!focus&&!current.empty())r.fill_round_rect({rc.x+3,rc.y+12,4,31},2,theme::kAccent);
        r.draw_text(f.label,rc.x+18,rc.y+12,27,ink,Align::Left,300);r.draw_text(label,rc.x+rc.w-38,rc.y+14,23,dim,Align::Right,295);
        r.draw_text(">",rc.x+rc.w-20,rc.y+12,27,dim,Align::Center);add_hit(rc,kCategoryHit+i);
    }
    r.fill_rect({930,225,2,606},theme::kPanelLight);
    auto& f=filter_fields_[filter_category_];r.draw_text(f.label,970,225,31,theme::kText);
    auto current=f.key=="layout"?(draft_list_?"list":""):value_of(draft_filters_,f.key);
    if(filter_value_<value_first_)value_first_=filter_value_;
    if(filter_value_>=value_first_+kValueRows)value_first_=filter_value_-kValueRows+1;
    value_first_=std::clamp(value_first_,0,std::max(0,int(f.choices.size())-kValueRows));
    const int first=value_first_;
    for(int i=first;i<std::min(int(f.choices.size()),first+kValueRows);++i){Rect rc{965,270+(i-first)*54,690,49};bool focus=filter_pane_==1&&i==filter_value_,checked=f.choices[i].first==current;
        if(focus||checked)r.fill_round_rect(rc,10,focus?theme::kAccent:theme::kPanelLight);
        auto ink=focus?theme::kAccentText:theme::kText;r.draw_text(f.choices[i].second,rc.x+20,rc.y+10,26,ink,Align::Left,610);
        if(checked){r.fill_round_rect({rc.x+642,rc.y+15,18,18},9,focus?theme::kAccentText:theme::kAccent);}
        add_hit(rc,kValueHit+filter_category_*kValueStride+i);
    }
    if(f.state==1)r.draw_text("Loading choices…",985,340,26,theme::kTextDim);
    if(f.state==3)r.draw_text("Not available on this server",985,340,26,theme::kTextDim);
    if(f.state==2&&f.choices.size()==1)r.draw_text("No values available",985,340,26,theme::kTextDim);
    if(filter_fields_.size()>kFilterRows){
        const int h=610,thumb=h*kFilterRows/int(filter_fields_.size());
        r.fill_round_rect({914,224,4,h},2,theme::kPanelLight);
        r.fill_round_rect({914,224+category_first_*(h-thumb)/int(filter_fields_.size()-kFilterRows),4,thumb},2,theme::kTextDim);
    }
    if(f.choices.size()>kValueRows){
        const int h=540,thumb=std::max(12,h*kValueRows/int(f.choices.size()));
        r.fill_round_rect({1665,270,4,h},2,theme::kPanelLight);
        r.fill_round_rect({1665,270+first*(h-thumb)/int(f.choices.size()-kValueRows),4,thumb},2,theme::kTextDim);
        r.draw_text(std::to_string(filter_value_+1)+" / "+std::to_string(f.choices.size()),1655,818,22,theme::kTextDim,Align::Right);
    }
    r.fill_rect({250,850,1420,2},theme::kPanelLight);
    draw_button(r,{970,875,320,62},"Reset filters",filter_pane_==2);add_hit({970,875,320,62},kResetHit);
    draw_button(r,{1320,875,335,62},"Apply filters",filter_pane_==3);add_hit({1320,875,335,62},kApplyHit);
    if(ctx_.identity.platform=="webOS")
        r.draw_text("Back: cancel   Red: reset   Green: apply",250,895,24,theme::kTextDim,Align::Left,700);
}
void LibraryScreen::on_enter(){
    auto srv=ctx_.server;const auto id=lib_.id;
    if(!accepts_library()){error_="Library belongs to another connection";return;}
    if(merged_){init_filters();load_merged();return;}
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
    auto catalog=ctx_.catalog(lib_.source.kind);if(!catalog)return;
    if(lib_.source.legacy_plex())lib_.source=catalog->scope();
    init_filters();
    if(auto page=catalog->cached_page(lib_.ref(),kPage,filters());page&&!page->items.empty()){items_=std::move(page->items);total_=page->total;grid_.set_count(static_cast<int>(items_.size()));refresh();}
    else load_more();
}
void LibraryScreen::load_merged(){
    if(loading_||!accepts_library())return;
    loading_=true;error_.clear();
    if(merged_cancel_)merged_cancel_->store(true);
    auto cancel=merged_cancel_=std::make_shared<std::atomic_bool>(false);
    struct Pending {std::optional<provider::MergedLibrary> plex,emby;};
    auto pending=std::make_shared<Pending>();
    const auto generation=request_generation_;
    auto done=[this,pending,generation,cancel](bool plex,provider::MergedLibrary result){
        if(cancel->load()||generation!=request_generation_||!accepts_library())return;
        (plex?pending->plex:pending->emby)=std::move(result);
        if(!pending->plex||!pending->emby)return;
        auto q=filters();
        ctx_.exec.async<provider::MergedLibrary>([pending,q=std::move(q),cancel]{
            if(cancel->load())return provider::MergedLibrary{};
            auto result=provider::combine_libraries(std::move(*pending->plex),std::move(*pending->emby));
            for(const auto& [key,v]:q){
                if(key=="unwatched")std::erase_if(result.items,[&](const auto& m){return m.watched()==(v=="1");});
                else if(key=="inProgress")std::erase_if(result.items,[](const auto& m){return m.view_offset_ms<=0;});
            }
            auto sort=std::find_if(q.begin(),q.end(),[](const auto& f){return f.first=="sort";});
            provider::sort_merged(result.items,sort==q.end()?"":sort->second);return result;
        },[this,generation,cancel](auto result){
            if(cancel->load()||generation!=request_generation_||!accepts_library())return;
            loading_=false;std::string selected;if(grid_.index()>=0&&grid_.index()<int(items_.size()))selected=items_[grid_.index()].ref().key();
            items_=std::move(result.items);alternatives_=std::move(result.alternatives);total_=int(items_.size());error_=std::move(result.warning);
            grid_.set_count(total_);if(!selected.empty()){auto it=std::find_if(items_.begin(),items_.end(),[&](const auto& m){return m.ref().key()==selected;});if(it!=items_.end())grid_.set_index(int(it-items_.begin()));}
            if(items_.empty())filter_focus_=true;
            ensure_visible();
        },life_);
    };
    auto load=[&](std::shared_ptr<provider::Catalog> cat,bool plex){
        if(!cat){done(plex,{});return;}
        ctx_.exec.async<provider::MergedLibrary>([cat,type=lib_.type,cancel]{return provider::collect_library(cat,type,[cancel]{return cancel->load();});},
            [done,plex](auto result){done(plex,std::move(result));},life_);
    };
    load(merged_plex_,true);load(merged_emby_,false);
}
void LibraryScreen::load_more() {
    if(merged_){if(total_<0)load_merged();return;}
    if (loading_ || (total_ >= 0 && static_cast<int>(items_.size()) >= total_)) return;
    loading_ = true;
    auto srv = ctx_.providers.find(lib_.source);
    if(!srv){loading_=false;error_="Library connection unavailable";return;}
    const auto ref = lib_.ref();
    const int start = static_cast<int>(items_.size());
    ctx_.exec.async<util::Result<plex::Page>>(
        [srv, ref, start,q=filters()] { return srv->library_page(ref, start, kPage,q); },
        [this,srv,generation=request_generation_](util::Result<plex::Page> r) {
            if(generation!=request_generation_||!ctx_.providers.current(srv))return;
            loading_ = false;
            if (!r) {
                error_=r.unauthorized()?"Server denied access. Reconnect in Settings.":r.error;if(items_.empty())filter_focus_=true;
                return;
            }
            if(lib_.source.kind==provider::Kind::Emby){
                std::unordered_set<std::string> seen;for(const auto& item:items_)seen.insert(item.rating_key);
                for(const auto& item:r->items)if(!seen.insert(item.rating_key).second){error_="Emby returned repeated items. Reopen this library to retry.";return;}
            }
            items_.insert(items_.end(),std::make_move_iterator(r->items.begin()),std::make_move_iterator(r->items.end()));
            total_ = r->items.empty() ? static_cast<int>(items_.size()) : r->total;  // empty page: stop paging
            grid_.set_count(static_cast<int>(items_.size()));
            if(items_.empty())filter_focus_=true;
            ensure_visible();
        },
        life_);
}

void LibraryScreen::refresh() {
    if(merged_){load_merged();return;}
    if(group_){on_enter();return;}
    if (loading_ || items_.empty()) return;
    loading_ = true;
    auto srv = ctx_.providers.find(lib_.source);
    if(!srv){loading_=false;error_="Library connection unavailable";return;}
    const auto ref = lib_.ref();
    const int n = std::max(static_cast<int>(items_.size()), kPage);
    ctx_.exec.async<util::Result<plex::Page>>(
        [srv, ref, n,q=filters()] { return srv->library_page(ref, 0, n,q); },
        [this,srv,generation=request_generation_](util::Result<plex::Page> r) {
            if(generation!=request_generation_||!ctx_.providers.current(srv))return;
            loading_ = false;
            if (!r) {error_=r.unauthorized()?"Server denied access. Reconnect in Settings.":r.error;return; }  // keep what is shown for transient errors
            const auto selected=grid_.index()>=0&&grid_.index()<int(items_.size())?items_[grid_.index()].ref():provider::Ref{};
            items_=std::move(r->items);
            total_ = r->total;
            grid_.set_count(static_cast<int>(items_.size()));
            if(selected.valid()){auto it=std::find_if(items_.begin(),items_.end(),[&](const auto& m){return m.ref()==selected;});if(it!=items_.end())grid_.set_index(int(it-items_.begin()));}
            if(items_.empty())filter_focus_=true;
            ensure_visible();
        },
        life_);
}

void LibraryScreen::update(int) {
    if(group_||merged_)return;
    // Fetch the next page once the focus is within six rows of the end of what is loaded.
    const int loaded_rows = (static_cast<int>(items_.size()) + columns() - 1) / columns();
    if (!filters_open_ && !items_.empty() && grid_.row() >= loaded_rows - 6 && error_.empty()) load_more();
}

void LibraryScreen::on_key(Key k) {
    if(!accepts_library()){if(k==Key::Back)ctx_.nav.pop();return;}
    if(filters_open_){filter_key(k);return;}
    if((merged_||lib_.source.kind==provider::Kind::Emby)&&k==Key::Ok&&items_.empty()&&!loading_&&!error_.empty()){error_.clear();if(merged_)load_merged();else load_more();return;}
    if(group_play_pending_){if(k==Key::Back)ctx_.nav.pop();return;}
    const bool playlist=group_==plex::PlexServer::Group::PlaylistItems;
    if(!(collections_available()))collections_focus_=false;
    if(!group_&&k==Key::Yellow){open_filters();return;}
    if(!group_&&items_.empty())filter_focus_=true;
    if(filter_focus_){
        if(k==Key::Back)ctx_.nav.pop();
        else if(k==Key::Down){if(!items_.empty())filter_focus_=false;}
        else if(playlist){if(k==Key::Ok){grid_.set_index(0);ensure_visible();activate_item();}}
        else if(k==Key::Left)collections_focus_=(collections_available());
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
    if(item.source.kind==provider::Kind::Emby){if(ctx_.providers.find(item.source))ctx_.nav.push(std::make_unique<DetailScreen>(ctx_,std::move(item)));return;}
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
    std::optional<provider::Ref> alternate;
    if(auto it=alternatives_.find(item.ref().key());it!=alternatives_.end())alternate=it->second;
    ctx_.nav.push(std::make_unique<DetailScreen>(ctx_,std::move(item),std::nullopt,std::string{},false,std::move(alternate)));
}

void LibraryScreen::ensure_visible() {
    const int row = grid_.row();
    if (row < first_row_) first_row_ = row;
    if (row >= first_row_ + visible_rows()) first_row_ = row - visible_rows() + 1;
}

bool LibraryScreen::on_pointer_click(int x,int y){if(!accepts_library())return false;if(filters_open_){filter_hit(hit_at(x,y),true);return true;}if(hit_at(x,y)==99999){open_filters();return true;}if(hit_at(x,y)==99998&&!(collections_available()))return true;if(hit_at(x,y)==99998||hit_at(x,y)==99997){focus_hit(hit_at(x,y));on_key(Key::Ok);return true;}return Screen::on_pointer_click(x,y);}

void LibraryScreen::focus_hit(int id) {
    if(!accepts_library())return;
    if(filters_open_){filter_hit(id,false);return;}
    if(group_play_pending_)return;
    if(id==99998&&!(collections_available()))return;
    if(id==99999||id==99998||id==99997){filter_focus_=true;collections_focus_=id==99998;return;}
    if (id >= 0 && id < static_cast<int>(items_.size())) {filter_focus_=false;grid_.set_index(id);}
}

void LibraryScreen::draw(IRenderer& r) {
    if(!accepts_library()){draw_background(r);draw_header(r,"Library");r.draw_text("Library connection unavailable",kMargin,200,32,theme::kText);return;}
    draw_background(r);
    draw_header(r, lib_.title, total_ >= 0 ? std::to_string(total_) + " items" : std::string());
    if(!group_){
        if(!(collections_available()))collections_focus_=false;
        draw_button(r,{1470,100,370,60},(active_filters()?"Filters / sort ("+std::to_string(active_filters())+")":"Filters / sort"),filter_focus_&&!collections_focus_);add_hit({1470,100,370,60},99999);
        if((collections_available())){draw_button(r,{1080,100,370,60},"Collections",filter_focus_&&collections_focus_);add_hit({1080,100,370,60},99998);}
    }
    if(group_==plex::PlexServer::Group::PlaylistItems&&!items_.empty()){draw_button(r,{1470,100,370,60},"Play all",filter_focus_);add_hit({1470,100,370,60},99997);}
    if(group_play_pending_)r.draw_text("Loading playlist item…",960,115,26,theme::kTextDim,Align::Center);
    else if(!error_.empty()&&!items_.empty())r.draw_text(error_,960,115,26,theme::kAccent,Align::Center,1000);
    if (items_.empty()) {
        r.draw_text(!error_.empty() ? error_ : (loading_ ? "Loading..." : group_?"No items available":active_filters()?"No matching titles":"This library is empty"), kScreenW / 2, 480, 36, theme::kTextDim, Align::Center, 1500);
        if(filters_open_)draw_filters(r);
        return;
    }
    if(list_mode_&&!group_){
        for(int i=first_row_;i<std::min(int(items_.size()),first_row_+visible_rows());++i){
            const auto& it=items_[i];Rect rc{100,180+(i-first_row_)*102,1720,94};bool focus=!filter_focus_&&i==grid_.index();
            r.fill_round_rect(rc,12,focus?theme::kAccent:theme::kPanel);auto ink=focus?theme::kAccentText:theme::kText;
            int tex=ctx_.artwork(it,it.card_image(),112,168,168);r.fill_round_rect({rc.x+8,rc.y+5,56,84},6,theme::kPanelLight);if(tex)r.draw_texture_rounded(tex,{rc.x+8,rc.y+5,56,84},6);
            r.draw_text(item_title(it),rc.x+84,rc.y+12,30,ink,Align::Left,1320);
            r.draw_text(item_subtitle(it),rc.x+84,rc.y+52,24,focus?theme::kAccentText:theme::kTextDim,Align::Left,1320);
            if(it.watched())r.draw_text("Watched",rc.x+rc.w-28,rc.y+31,24,focus?theme::kAccentText:theme::kGreen,Align::Right);
            else if(it.unwatched_count()>0)r.draw_text(std::to_string(it.unwatched_count())+" unwatched",rc.x+rc.w-28,rc.y+31,24,ink,Align::Right);
            else if(auto progress=item_progress(it);progress>0){r.fill_round_rect({rc.x+rc.w-208,rc.y+42,180,8},4,theme::kBar);r.fill_round_rect({rc.x+rc.w-208,rc.y+42,int(180*std::clamp(progress,0.,1.)),8},4,focus?theme::kAccentText:theme::kAccent);}
            add_hit(rc,i);
        }
        for(int i=first_row_+visible_rows();i<std::min(int(items_.size()),first_row_+visible_rows()+4);++i)ctx_.artwork(items_[i],items_[i].card_image(),112,168,168);
        if(filters_open_)draw_filters(r);
        return;
    }
    for (int row = first_row_; row < first_row_ + kVisibleRows; ++row)
        for (int c = 0; c < kCols; ++c) {
            const int i = row * kCols + c;
            if (i >= static_cast<int>(items_.size())) break;
            const auto& it = items_[i];
            const Rect rc{kLeft + c * (kCardW + kGapX), kTop + (row - first_row_) * kRowH, kCardW, kCardH};
            const int tex = ctx_.artwork(it,it.card_image(),kCardW*2,kCardH*2,512);
            const bool folder=it.type=="collection"||it.type=="playlist";
            draw_card(r, rc, tex, item_title(it), item_subtitle(it), !filter_focus_ && i == grid_.index(), folder?-1:item_progress(it), {!folder&&it.watched(), folder?0:it.unwatched_count()});
            add_hit({rc.x, rc.y, rc.w, rc.h + 70}, i);
        }
    // Visible cards get priority; warm the following two rows when slots are available.
    for(int i=(first_row_+kVisibleRows)*kCols;i<std::min<int>(items_.size(),(first_row_+kVisibleRows+2)*kCols);++i)ctx_.artwork(items_[i],items_[i].card_image(),kCardW*2,kCardH*2,512);
    if(filters_open_)draw_filters(r);
}

}  // namespace screens
