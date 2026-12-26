#include <algorithm>

#include "screens/screens.h"
#include "app/library_preferences.h"
#include "provider/merged.h"
#include "plex/artwork.h"
#include <set>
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
    if(is_watchlist()){
        filter_fields_={
            {"sort","Sort",{{"","Title A-Z"},{"titleSort:desc","Title Z-A"},{"watchlist","Recently added to Watchlist"},{"availableAt","Recently added to library"},{"release","Release date (newest)"},{"download","Download progress"}},2},
            {"availability","Availability",{{"","All"},{"available","Available"},{"partial","Partially available"},{"downloading","Downloading"},{"requested","Requested"},{"upcoming","Upcoming"},{"missing","Missing"},{"unknown","Unknown"}},2},
            {"layout","View",{{"","Poster grid"},{"list","List"}},2}};
        return;
    }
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
    if(merged_){
        if(merged_plex_&&merged_emby_)filter_fields_.insert(filter_fields_.end()-1,{"provider","Provider",{{"","All providers"},{"plex","Plex"},{"emby","Emby"}},2});
        filter_fields_[0].choices.insert(filter_fields_[0].choices.end(),{{"year:asc","Oldest release"},{"lastViewedAt:desc","Recently watched"},{"audienceRating:desc","Audience rating"}});
        filter_fields_.insert(filter_fields_.end()-1,{{"genre","Genre",{{"","All genres"}},1},{"year","Release year",{{"","Any year"}},2},{"contentRating","Content rating",{{"","Any rating"}},1},{"videoCodec","Video codec",{{"","Any codec"},{"h264","H.264"},{"hevc","HEVC"},{"av1","AV1"},{"vp9","VP9"}},2},{"title<","Title starts with",{{"","Any title"}},2}});
    }
    if(!merged_&&lib_.source.kind==provider::Kind::Emby){
        filter_fields_[0].choices.insert(filter_fields_[0].choices.end(),{{"year:asc","Oldest release"},{"lastViewedAt:desc","Recently watched"},{"audienceRating:desc","Audience rating"}});
        filter_fields_.insert(filter_fields_.end()-1,{{"genre","Genre",{{"","All genres"}}},{"year","Release year",{{"","Any year"}},2},{"contentRating","Content rating",{{"","Any rating"}}},{"videoCodec","Video codec",{{"","Any codec"},{"h264","H.264"},{"hevc","HEVC"},{"av1","AV1"},{"vp9","VP9"}},2},{"title<","Title starts with",{{"","Any title"}},2}});
    }
    if(merged_&&lib_.type=="movie"){
        filter_fields_.insert(filter_fields_.end()-1,{{"resolution","Resolution",{{"","Any resolution"},{"4K","4K"},{"1080p","1080p"},{"720p","720p"},{"576p","576p"},{"480p","480p"},{"8K","8K"},{"SD","SD"}},2},{"hdr","Dynamic range",{{"","Any format"},{"1","HDR"},{"0","SDR"}},2},{"audioLanguage","Audio language",{{"","Any language"}},2},{"subtitleLanguage","Subtitle language",{{"","Any language"}},2}});
        for(auto& f:filter_fields_)if(f.key=="audioLanguage"||f.key=="subtitleLanguage")for(const auto& l:app::language_options())if(*l.code)f.choices.emplace_back(l.code,l.name);
    }
    for(auto& f:filter_fields_){
        if(f.key=="year"&&(merged_||lib_.source.kind==provider::Kind::Emby))for(int y=2030;y>=1900;--y)f.choices.emplace_back(std::to_string(y),std::to_string(y));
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
bool LibraryScreen::save_filter_preferences(){
    if(!lib_.ref().valid())return true;
    auto root=app::library_preferences(ctx_.storage);
    auto values=util::Json::object();for(const auto& [key,v]:draft_filters_)values.set(key,util::Json::string(v));
    values.set("layout",util::Json::string(draft_list_?"list":""));root.set(filter_scope(),std::move(values));
    return app::write_library_preferences(ctx_.storage,root);
}
util::Params LibraryScreen::filters() const {
    util::Params q;for(const auto& f:filter_fields_){if(f.key=="layout")continue;auto v=value_of(selected_filters_,f.key);if(!v.empty()){if(f.key=="unwatched"&&v=="progress")q.emplace_back("inProgress","1");else q.emplace_back(f.key,v);}}return q;
}
int LibraryScreen::active_filters() const {return int(selected_filters_.size())-int(selected_filters_.count("sort"));}
void LibraryScreen::load_filter_choices(int category){
    auto& f=filter_fields_[category];if(f.state!=0)return;
    f.state=1;auto srv=ctx_.server;auto id=lib_.id;auto field=f.key;auto ec=lib_.source.kind==provider::Kind::Emby?ctx_.providers.find(lib_.source):nullptr;auto ref=lib_.ref();
    ctx_.exec.async<util::Result<Choices>>([srv,id,field,ec,ref,cancel=group_cancel_]{if(ec)return emby::filter_choices(*ec,ref,field);if(!srv)return util::Result<Choices>::fail("Connection unavailable");return srv->library_filter_choices(id,field,[cancel]{return cancel->load();});},[this,category,ec](auto result){if(ec&&!ctx_.providers.current(ec))return;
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
    if (!save_filter_preferences()) {
        ctx_.settings_error_ms = 6000;
        return;
    }
    ctx_.settings_error_ms = 0;
    filters_open_=false;bool changed=selected_filters_!=draft_filters_;selected_filters_=draft_filters_;list_mode_=draft_list_;grid_.set_columns(columns());
    if(is_watchlist()){rebuild_watchlist();return;}
    if(!changed){first_row_=std::max(0,grid_.row()-visible_rows()/2);ensure_visible();return;}
    first_row_=0;grid_.set_index(0);
    retry_=Retry::None;retry_focus_=false;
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
    if(k==Key::Red){draft_filters_.clear();if(is_watchlist())draft_list_=false;select_filter_category(filter_category_);return;}
    if(k==Key::Left){if(filter_pane_==1)filter_pane_=0;else if(filter_pane_==3)filter_pane_=2;return;}
    if(k==Key::Right){if(filter_pane_==0){filter_pane_=1;select_filter_category(filter_category_);}else if(filter_pane_==2)filter_pane_=3;return;}
    if(k==Key::Up){if(filter_pane_>=2)filter_pane_=1;else if(filter_pane_==0)select_filter_category(filter_category_-1);else filter_value_=std::max(0,filter_value_-1);return;}
    if(k==Key::Down){if(filter_pane_==0){if(filter_category_+1<int(filter_fields_.size()))select_filter_category(filter_category_+1);else filter_pane_=2;}else if(filter_pane_==1){if(filter_value_+1<int(filter_fields_[filter_category_].choices.size()))++filter_value_;else filter_pane_=3;}return;}
    if(k!=Key::Ok)return;
    if(filter_pane_==0){filter_pane_=1;select_filter_category(filter_category_);return;}
    if(filter_pane_==2){draft_filters_.clear();if(is_watchlist())draft_list_=false;select_filter_category(filter_category_);return;}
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
    draw_panel(r,{kPanelX,kPanelY,kPanelW,kPanelH});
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
    configure_arr();
    if(shared_group_){
        if(is_watchlist())init_filters();
        load_shared_group();return;
    }
    if(merged_){init_filters();load_merged();return;}
    if(group_){
        if(loading_)return;
        loading_=true;error_.clear();retry_=Retry::None;retry_focus_=false;
        auto ec=emby_group_?ctx_.providers.find(lib_.source):nullptr;
        ctx_.exec.async<util::Result<std::vector<plex::MediaItem>>>([srv,id,ec,eg=emby_group_,group=*group_,cancel=group_cancel_]{if(eg){if(!ec)return util::Result<std::vector<plex::MediaItem>>::fail("Emby connection unavailable");return emby::browse(*ec,*eg,id,[cancel]{return cancel->load();});}return srv->group_items(group,id,[cancel]{return cancel->load();});},[this,ec](auto result){
            if(ec&&!ctx_.providers.current(ec))return;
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
void LibraryScreen::load_shared_group(){
    if(loading_||!accepts_library())return;
    loading_=true;error_.clear();retry_=Retry::None;retry_focus_=false;
    auto srv=ctx_.server;auto ec=merged_emby_;auto tv=ctx_.tv;auto token=shared_token_;auto mode=*shared_group_;auto cancel=group_cancel_;
    struct Result {std::vector<plex::MediaItem> items;std::string warning;};
    ctx_.exec.async<Result>([srv,ec,tv,token,mode,cancel]()mutable{
        Result out;std::set<std::string> seen;
        auto warn=[&](const std::string& name){if(!out.warning.empty())out.warning+=" · ";out.warning+=name+" list unavailable or incomplete";};
        auto add=[&](std::vector<plex::MediaItem> items,bool cloud=false){
            for(auto& item:items){if(item.rating_key.empty())continue;const auto key=cloud?"cloud:"+item.rating_key:item.ref().key();if(key.empty()||!seen.insert(key).second)continue;out.items.push_back(std::move(item));}
        };
        auto stopped=[cancel]{return cancel->load();};
        if(srv&&!stopped()){
            if(mode==SharedGroup::Watchlist&&srv->supports(provider::Capability::Watchlist)){
                int offset=0;std::set<std::string> pages;
                for(int n=0;n<200&&!stopped();++n){
                    auto page=tv.watchlist(token,offset,"watchlistedAt:desc",stopped);if(!page){warn("Plex");break;}
                    const int count=int(page->items.size());
                    if(!count){if(offset<page->total)warn("Plex");break;}
                    std::string signature;for(const auto& item:page->items)signature+=item.rating_key+"\n";
                    if(!pages.insert(signature).second){warn("Plex");break;}
                    std::erase_if(page->items,[](const auto& m){return m.type!="movie"&&m.type!="show";});
                    add(std::move(page->items),true);offset+=count;
                    if(offset>=page->total)break;
                    if(n==199)warn("Plex");
                }
            }else if(mode==SharedGroup::Playlists&&srv->supports(provider::Capability::Playlists)){
                auto result=srv->group_items(plex::PlexServer::Group::Playlists,{},stopped);if(result)add(std::move(*result));else warn("Plex");
            }else if(mode==SharedGroup::Collections&&srv->supports(provider::Capability::Collections)){
                auto libs=srv->libraries();bool failed=!libs;
                if(libs)for(const auto& lib:*libs){
                    if(stopped())break;
                    if(lib.type!="movie"&&lib.type!="show")continue;
                    if(out.items.size()>=10000){failed=true;break;}
                    auto result=srv->group_items(plex::PlexServer::Group::Collections,lib.id,stopped);
                    if(result){add(std::move(*result));if(out.items.size()>10000){out.items.resize(10000);failed=true;break;}}else failed=true;
                }
                if(failed)warn("Plex");
            }
        }
        if(ec&&!stopped()){
            auto result=emby::browse(*ec,mode==SharedGroup::Watchlist?emby::Browse::Favorites:mode==SharedGroup::Collections?emby::Browse::Collections:emby::Browse::Playlists,{},stopped);
            if(result)add(std::move(*result));else warn("Emby");
        }
        if(mode!=SharedGroup::Watchlist)provider::sort_merged(out.items,{});
        return out;
    },[this,cancel](Result result){
        if(cancel->load()||!accepts_library())return;
        loading_=false;
        if (!result.warning.empty()) {
            retry_=Retry::Watchlist;
            if (is_watchlist() ? !watchlist_items_.empty() : !items_.empty()) {
                error_=std::move(result.warning);
                return;
            }
            if (result.items.empty()) retry_focus_=filter_focus_=true;
        }
        if(is_watchlist()){
            // Preserve the same scoped title's confirmed status while a refresh is in flight.
            // Changed or removed identities never inherit a previous result.
            std::map<std::string,const plex::MediaItem*> previous;
            for(const auto& item:watchlist_items_)previous.emplace(provider::watchlist::key(item),&item);
            provider::watchlist::Inventory retained;
            for(const auto& item:result.items){
                const auto key=provider::watchlist::key(item);
                auto old=previous.find(key);auto state=watchlist_local_.find(key);
                if(old!=previous.end()&&state!=watchlist_local_.end()&&item.source.legacy_plex()&&old->second->type==item.type&&plex::catalog_ids(*old->second,true)==plex::catalog_ids(item,true))retained.emplace(key,state->second);
            }
            watchlist_items_=std::move(result.items);error_=std::move(result.warning);
            ++watchlist_generation_;watchlist_local_cancel_->store(true);watchlist_local_pending_=false;watchlist_local_=std::move(retained);watchlist_local_ms_=0;
            watchlist_seerr_ms_=0;rebuild_watchlist();return;
        }
        const auto old=grid_.index();std::optional<plex::MediaItem> selected;
        if(old>=0&&old<int(items_.size()))selected=items_[old];
        items_=std::move(result.items);total_=int(items_.size());error_=std::move(result.warning);grid_.set_count(total_);
        if(selected){auto it=std::find_if(items_.begin(),items_.end(),[&](const auto& m){return m.source==selected->source&&m.rating_key==selected->rating_key;});if(it!=items_.end())grid_.set_index(int(it-items_.begin()));}
        ensure_visible();
    },life_);
}
void LibraryScreen::load_merged(){
    if(loading_||!accepts_library())return;
    loading_=true;error_.clear();retry_=Retry::None;retry_focus_=false;
    if(merged_cancel_)merged_cancel_->store(true);
    auto cancel=merged_cancel_=std::make_shared<std::atomic_bool>(false);
    struct Pending {std::optional<provider::MergedLibrary> plex,emby;};
    struct Filtered {provider::MergedLibrary library;std::set<std::string> genres,ratings;};
    auto pending=std::make_shared<Pending>();
    const auto generation=request_generation_;
    auto done=[this,pending,generation,cancel](bool plex,provider::MergedLibrary result){
        if(cancel->load()||generation!=request_generation_||!accepts_library())return;
        (plex?pending->plex:pending->emby)=std::move(result);
        if(!pending->plex||!pending->emby)return;
        auto q=filters();
        ctx_.exec.async<Filtered>([pending,q=std::move(q),cancel]{
            if(cancel->load())return Filtered{};
            Filtered filtered;auto& result=filtered.library;
            for(const auto* source:{&*pending->plex,&*pending->emby})for(const auto& item:source->items){for(const auto& genre:item.genres)if(!genre.empty())filtered.genres.insert(genre);if(!item.content_rating.empty())filtered.ratings.insert(item.content_rating);}
            // Apply metadata filters before merging so a match on either provider is visible.
            for(const auto& [key,v]:q)for(auto* source:{&*pending->plex,&*pending->emby}){
                if(key=="genre")std::erase_if(source->items,[&](const auto& m){return std::none_of(m.genres.begin(),m.genres.end(),[&](const auto& g){return util::lowercase_trimmed(g)==util::lowercase_trimmed(v);});});
                else if(key=="contentRating")std::erase_if(source->items,[&](const auto& m){return m.content_rating!=v;});
            }
            result=provider::combine_libraries(std::move(*pending->plex),std::move(*pending->emby));
            for(const auto& [key,v]:q){
                if(key=="unwatched")std::erase_if(result.items,[&](const auto& m){return m.watched()==(v=="1");});
                else if(key=="inProgress")std::erase_if(result.items,[](const auto& m){return m.view_offset_ms<=0;});
                else if(key=="year")std::erase_if(result.items,[&](const auto& m){return std::to_string(m.year)!=v;});
                else if(key=="title<")std::erase_if(result.items,[&](const auto& m){return !util::lowercase_trimmed(m.pretty_title()).starts_with(util::lowercase_trimmed(v));});
            }
            auto sort=std::find_if(q.begin(),q.end(),[](const auto& f){return f.first=="sort";});
            provider::sort_merged(result.items,sort==q.end()?"":sort->second);return filtered;
        },[this,generation,cancel](Filtered filtered){
            if(cancel->load()||generation!=request_generation_||!accepts_library())return;
            auto& result=filtered.library;
            for(auto& f:filter_fields_)if(f.key=="genre"||f.key=="contentRating"){
                auto values=f.key=="genre"?std::move(filtered.genres):std::move(filtered.ratings);
                for(size_t n=1;n<f.choices.size();++n)values.insert(f.choices[n].first);
                const auto current=value_of(selected_filters_,f.key);if(!current.empty())values.insert(current);
                f.choices.resize(1);for(const auto& v:values)if(f.choices.size()<2001)f.choices.emplace_back(v,v);
                f.state=2;
                if(filters_open_&& &f==&filter_fields_[filter_category_]){auto draft=value_of(draft_filters_,f.key);filter_value_=0;for(int n=0;n<int(f.choices.size());++n)if(f.choices[n].first==draft)filter_value_=n;value_first_=std::max(0,filter_value_-kValueRows+1);}
            }
            loading_=false;std::string selected;if(grid_.index()>=0&&grid_.index()<int(items_.size()))selected=items_[grid_.index()].ref().key();
            if (!result.warning.empty()) {
                retry_=Retry::Merged;
                if (!items_.empty()) {
                    error_=std::move(result.warning);
                    return;
                }
                if (result.items.empty()) retry_focus_=filter_focus_=true;
            }
            items_=std::move(result.items);alternatives_=std::move(result.alternatives);total_=int(items_.size());error_=std::move(result.warning);
            grid_.set_count(total_);if(!selected.empty()){auto it=std::find_if(items_.begin(),items_.end(),[&](const auto& m){return m.ref().key()==selected;});if(it!=items_.end())grid_.set_index(int(it-items_.begin()));}
            if(items_.empty())filter_focus_=true;
            ensure_visible();
        },life_);
    };
    util::Params technical;for(const auto& [key,v]:filters())if(key=="resolution"||key=="hdr"||key=="audioLanguage"||key=="subtitleLanguage")technical.emplace_back(key,v);
    const auto provider_filter=value_of(selected_filters_,"provider");
    auto load=[&](std::shared_ptr<provider::Catalog> cat,bool plex){
        if(!cat||(provider_filter=="plex"&&!plex)||(provider_filter=="emby"&&plex)){done(plex,{});return;}
        ctx_.exec.async<provider::MergedLibrary>([cat,type=lib_.type,cancel,codec=value_of(selected_filters_,"videoCodec"),technical]{return provider::collect_library(cat,type,[cancel]{return cancel->load();},codec,technical);},
            [done,plex](auto result){done(plex,std::move(result));},life_);
    };
    load(merged_plex_,true);load(merged_emby_,false);
}
void LibraryScreen::load_more() {
    if(merged_){if(total_<0)load_merged();return;}
    if (loading_ || (total_ >= 0 && static_cast<int>(items_.size()) >= total_)) return;
    loading_ = true;
    error_.clear();retry_=Retry::None;retry_focus_=false;
    auto srv = ctx_.providers.find(lib_.source);
    if(!srv){loading_=false;error_="Library connection unavailable";return;}
    const auto ref = lib_.ref();
    const int start = static_cast<int>(items_.size());
    ctx_.exec.async<util::Result<plex::Page>>(
        [srv, ref, start,q=filters(),cancel=group_cancel_] {
            return srv->library_page(ref, start, kPage,q,[cancel]{return cancel->load();});
        },
        [this,srv,generation=request_generation_](util::Result<plex::Page> r) {
            if(generation!=request_generation_||!ctx_.providers.current(srv))return;
            loading_ = false;
            if (!r) {
                if (!r.unauthorized()) {
                    retry_ = Retry::Page;
                    retry_focus_ = items_.empty();
                }
                error_=r.unauthorized()?"Server denied access. Reconnect in Settings.":r.error;if(items_.empty())filter_focus_=true;
                return;
            }
            // Library entries have unique provider IDs. Playlist occurrences use
            // a separate path where the same title can legitimately appear twice.
            if (!items_.empty() || lib_.source.kind == provider::Kind::Emby) {
                std::unordered_set<std::string_view> seen;
                for (const auto& item : items_) seen.insert(item.rating_key);
                for (const auto& item : r->items) {
                    if (!seen.insert(item.rating_key).second) {
                        error_ = lib_.source.kind == provider::Kind::Emby
                            ? "Emby returned repeated items. Reopen this library to retry."
                            : "Plex returned repeated items. Reopen this library to retry.";
                        return;
                    }
                }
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
    configure_arr();
    if(shared_group_){on_enter();return;}
    if(merged_){load_merged();return;}
    if(group_){on_enter();return;}
    if (loading_ || items_.empty()) return;
    loading_ = true;
    error_.clear();retry_=Retry::None;retry_focus_=false;
    auto srv = ctx_.providers.find(lib_.source);
    if(!srv){loading_=false;error_="Library connection unavailable";return;}
    const auto ref = lib_.ref();
    const int n = lib_.source.kind==provider::Kind::Emby?std::min(100,std::max(static_cast<int>(items_.size()),kPage)):std::max(static_cast<int>(items_.size()), kPage);
    ctx_.exec.async<util::Result<plex::Page>>(
        [srv, ref, n,q=filters(),cancel=group_cancel_] {
            return srv->library_page(ref, 0, n,q,[cancel]{return cancel->load();});
        },
        [this,srv,generation=request_generation_](util::Result<plex::Page> r) {
            if(generation!=request_generation_||!ctx_.providers.current(srv))return;
            loading_ = false;
            if (!r) {if(!r.unauthorized())retry_=Retry::Refresh;error_=r.unauthorized()?"Server denied access. Reconnect in Settings.":r.error;return; }  // keep what is shown for transient errors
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

void LibraryScreen::configure_arr(){
    const auto scope=ctx_.settings_admin()&&(!group_||shared_group_==SharedGroup::Watchlist)?ctx_.selected_settings_profile():std::string{};
    const bool scope_changed=scope!=arr_scope_;
    for(int i=0;i<2;++i){auto c=arr::load(ctx_.storage,scope,i?arr::Service::Radarr:arr::Service::Sonarr);if(scope!=arr_scope_||c!=arr_connections_[i]){arr_connections_[i]=std::move(c);arr_snapshots_[i]={};arr_pending_[i]=false;++arr_generation_[i];}arr_refresh_ms_[i]=0;}
    arr_scope_=scope;
    if(is_watchlist()){
        auto c=arr::load(ctx_.storage,scope,arr::Service::Seerr);
        if(scope_changed||c!=watchlist_seerr_){watchlist_seerr_=std::move(c);watchlist_requests_={};watchlist_seerr_pending_=false;++watchlist_seerr_generation_;}
        watchlist_seerr_ms_=0;
    }
}
void LibraryScreen::refresh_arr(int dt_ms){
    if(arr_scope_.empty()||!ctx_.settings_admin()||ctx_.selected_settings_profile()!=arr_scope_||!accepts_library()||(is_watchlist()?watchlist_items_.empty():items_.empty()))return;
    for(int i=0;i<2;++i){
        if(!arr_connections_[i].configured()||arr_pending_[i]||(!shared_group_&&lib_.type!=(i?"movie":"show")))continue;
        arr_refresh_ms_[i]=std::max(0,arr_refresh_ms_[i]-std::clamp(dt_ms,0,1000));if(arr_refresh_ms_[i])continue;
        const auto connection=arr_connections_[i];auto cancel=group_cancel_;auto* http=&ctx_.http;const auto generation=++arr_generation_[i];const auto scope=arr_scope_;
        arr_pending_[i]=true;
        ctx_.exec.async<arr::Snapshot>([http,connection,cancel,i]{return arr::fetch(*http,i?arr::Service::Radarr:arr::Service::Sonarr,connection,[cancel]{return cancel->load();});},[this,i,generation,scope](auto result){
            if(generation!=arr_generation_[i])return;
            arr_pending_[i]=false;arr_refresh_ms_[i]=30000;
            if(!accepts_library()||!ctx_.settings_admin()||ctx_.selected_settings_profile()!=scope)return;
            arr_snapshots_[i]=std::move(result);
            if(is_watchlist())rebuild_watchlist();
        },life_);
    }
}
const arr::Status* LibraryScreen::arr_status(const plex::MediaItem& item)const{
    if(arr_scope_.empty()||!ctx_.settings_admin()||ctx_.selected_settings_profile()!=arr_scope_)return nullptr;
    const auto* status=item.type=="show"?arr_snapshots_[0].match(item):item.type=="movie"?arr_snapshots_[1].match(item):nullptr;
    return status&&status->show_progress(ctx_.settings.hide_completed_arr)?status:nullptr;
}
void LibraryScreen::rebuild_watchlist(){
    if(!is_watchlist()||!accepts_library())return;
    std::string selected;
    if(grid_.index()>=0&&grid_.index()<int(items_.size()))selected=provider::watchlist::key(items_[grid_.index()]);
    const auto now=provider::watchlist::today();
    const bool admin=!arr_scope_.empty()&&ctx_.settings_admin()&&ctx_.selected_settings_profile()==arr_scope_;
    watchlist_states_.clear();items_.clear();
    for(const auto& item:watchlist_items_){
        const auto key=provider::watchlist::key(item);provider::watchlist::Local local;
        if(auto it=watchlist_local_.find(key);it!=watchlist_local_.end())local=it->second;
        else if(item.source.valid())local={item.playable()||item.leaf_count>0,item.playable()||item.leaf_count>0,item.leaf_count,item.added_at};
        const auto* acquisition=admin?(item.type=="show"?arr_snapshots_[0].find(item):item.type=="movie"?arr_snapshots_[1].find(item):nullptr):nullptr;
        const auto state=provider::watchlist::classify(item,local,acquisition,admin?watchlist_requests_.match(item):seerr::MediaStatus{},now);
        watchlist_states_.emplace(key,state);
        if(state.matches(value_of(selected_filters_,"availability")))items_.push_back(item);
    }
    provider::watchlist::sort(items_,watchlist_states_,value_of(selected_filters_,"sort"));
    total_=int(items_.size());grid_.set_count(total_);
    if(!selected.empty()){auto it=std::find_if(items_.begin(),items_.end(),[&](const auto& m){return provider::watchlist::key(m)==selected;});if(it!=items_.end())grid_.set_index(int(it-items_.begin()));}
    first_row_=std::clamp(first_row_,0,std::max(0,(total_+columns()-1)/columns()-visible_rows()));ensure_visible();
    if(items_.empty())filter_focus_=true;
}
std::string LibraryScreen::watchlist_label(const plex::MediaItem& item)const{
    if(auto it=watchlist_states_.find(provider::watchlist::key(item));it!=watchlist_states_.end())return it->second.label();
    return {};
}
void LibraryScreen::refresh_watchlist(int dt_ms){
    if(!is_watchlist()||!accepts_library()||watchlist_items_.empty()||loading_)return;
    const auto tick=std::clamp(dt_ms,0,1000);
    watchlist_local_ms_=std::max(0,watchlist_local_ms_-tick);
    if(!watchlist_local_pending_&&!watchlist_local_ms_){
        watchlist_local_pending_=true;const auto generation=++watchlist_generation_;auto cancel=watchlist_local_cancel_=std::make_shared<std::atomic_bool>(false);auto plex=merged_plex_;auto titles=watchlist_items_;
        ctx_.exec.async<provider::watchlist::Inventory>([cancel,plex,titles=std::move(titles)]{
            const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(20);
            return provider::watchlist::resolve(plex,titles,[cancel,deadline]{return cancel->load()||std::chrono::steady_clock::now()>=deadline;});
        },[this,generation](auto result){
            if(generation!=watchlist_generation_||!accepts_library())return;
            watchlist_local_pending_=false;watchlist_local_ms_=120000;watchlist_local_=std::move(result);rebuild_watchlist();
        },life_);
    }
    if(arr_scope_.empty()||!ctx_.settings_admin()||ctx_.selected_settings_profile()!=arr_scope_||!watchlist_seerr_.configured())return;
    watchlist_seerr_ms_=std::max(0,watchlist_seerr_ms_-tick);
    if(!watchlist_seerr_pending_&&!watchlist_seerr_ms_){
        watchlist_seerr_pending_=true;auto* http=&ctx_.http;auto connection=watchlist_seerr_;auto cancel=group_cancel_;const auto generation=++watchlist_seerr_generation_;const auto scope=arr_scope_;
        ctx_.exec.async<seerr::MediaSnapshot>([http,connection,cancel]{return seerr::fetch_media(*http,connection,[cancel]{return cancel->load();});},[this,generation,scope](auto result){
            if(generation!=watchlist_seerr_generation_||!accepts_library()||!ctx_.settings_admin()||ctx_.selected_settings_profile()!=scope)return;
            watchlist_seerr_pending_=false;watchlist_seerr_ms_=30000;watchlist_requests_=std::move(result);rebuild_watchlist();
        },life_);
    }
}
void LibraryScreen::update(int dt_ms) {
    if (!accepts_library()) {
        // Rebuild every account-scoped filter, status and row together. Retire
        // the old screen's callbacks before loading the remaining provider.
        if (is_watchlist() && (ctx_.catalog() || ctx_.catalog(provider::Kind::Emby))) {
            ctx_.nav.replace(std::make_unique<LibraryScreen>(ctx_, lib_, SharedGroup::Watchlist));
        }
        return;
    }
    refresh_arr(dt_ms);
    refresh_watchlist(dt_ms);
    if(group_||merged_)return;
    // Fetch the next page once the focus is within six rows of the end of what is loaded.
    const int loaded_rows = (static_cast<int>(items_.size()) + columns() - 1) / columns();
    if (!filters_open_ && !items_.empty() && grid_.row() >= loaded_rows - 6 && error_.empty()) load_more();
}

bool LibraryScreen::playlist_edit_available() const {
    if(loading_||group_play_pending_)return false;
    if(group_==plex::PlexServer::Group::PlaylistItems)return lib_.source.valid()&&ctx_.providers.find(lib_.source)!=nullptr;
    if(group_==plex::PlexServer::Group::Playlists||shared_group_==SharedGroup::Playlists){const int i=grid_.index();return i>=0&&i<int(items_.size())&&items_[i].type=="playlist"&&items_[i].ref().valid();}
    return false;
}
void LibraryScreen::open_playlist_editor(){
    if(!playlist_edit_available())return;
    const bool contents=group_==plex::PlexServer::Group::PlaylistItems;
    plex::MediaItem target;if(contents){target.type="playlist";target.rating_key=lib_.id;target.title=lib_.title;target.source=lib_.source;}else target=items_[grid_.index()];
    ctx_.nav.push(playlist_editor(ctx_,std::move(target),false,contents));
}

void LibraryScreen::retry_library() {
    const auto retry = retry_;
    retry_ = Retry::None;
    retry_focus_ = filter_focus_ = collections_focus_ = false;
    error_.clear();
    switch (retry) {
        case Retry::Page: load_more(); break;
        case Retry::Refresh: refresh(); break;
        case Retry::Merged: load_merged(); break;
        case Retry::Watchlist: load_shared_group(); break;
        case Retry::None: break;
    }
}

void LibraryScreen::on_key(Key k) {
    if(!accepts_library()){if(k==Key::Back)ctx_.nav.pop();return;}
    if(filters_open_){filter_key(k);return;}
    if (retry_ != Retry::None && !loading_) {
        if (k==Key::Green || (!filter_focus_ && k==Key::Up && grid_.row()==0) ||
            (filter_focus_ && k==Key::Left && (collections_focus_ || !collections_available()))) {
            retry_focus_=filter_focus_=true;
            collections_focus_=playlist_edit_focus_=false;
            return;
        }
        if (retry_focus_) {
            if (k==Key::Ok) { retry_library(); return; }
            if (k==Key::Right && (!group_ || is_watchlist())) {
                retry_focus_=false;
                collections_focus_=collections_available();
                return;
            }
            if (k==Key::Back) { ctx_.nav.pop(); return; }
            if (k==Key::Down && !items_.empty()) { retry_focus_=filter_focus_=false; return; }
            if (k!=Key::Yellow) return;
            retry_focus_=false;
        }
    }
    if(k==Key::Yellow&&playlist_edit_available()){open_playlist_editor();return;}
    if(playlist_edit_focus_&&!playlist_edit_available())playlist_edit_focus_=false;
    if(filter_focus_&&playlist_edit_focus_){
        if(k==Key::Ok){open_playlist_editor();return;}
        if(k==Key::Back){ctx_.nav.pop();return;}
        if(k==Key::Down){filter_focus_=false;playlist_edit_focus_=false;return;}
        if(k==Key::Right&&group_==plex::PlexServer::Group::PlaylistItems&&!items_.empty()){playlist_edit_focus_=false;return;}
        return;
    }
    if(group_play_pending_){if(k==Key::Back)ctx_.nav.pop();return;}
    const bool playlist=group_==plex::PlexServer::Group::PlaylistItems;
    if(!(collections_available()))collections_focus_=false;
    if((!group_||is_watchlist())&&k==Key::Yellow){open_filters();return;}
    if((!group_||is_watchlist())&&items_.empty())filter_focus_=true;
    if(filter_focus_){
        if(k==Key::Back)ctx_.nav.pop();
        else if(k==Key::Down){if(!items_.empty())filter_focus_=false;}
        else if(playlist){if(k==Key::Left&&playlist_edit_available()){playlist_edit_focus_=true;return;}if(k==Key::Ok){grid_.set_index(0);ensure_visible();activate_item();}}
        else if(k==Key::Left)collections_focus_=(collections_available());
        else if(k==Key::Right)collections_focus_=false;
        else if(k==Key::Ok){
            if(collections_focus_){if(lib_.source.kind==provider::Kind::Emby)ctx_.nav.push(std::make_unique<LibraryScreen>(ctx_,plex::Library{lib_.id,lib_.title+" · Collections",lib_.type,lib_.source},emby::Browse::Collections));else ctx_.nav.push(std::make_unique<LibraryScreen>(ctx_,plex::Library{lib_.id,lib_.title+" · Collections",lib_.type},plex::PlexServer::Group::Collections));}
            else open_filters();
        }
        return;
    }
    if(k==Key::Up&&grid_.row()==0&&(!group_||is_watchlist()||(playlist&&!items_.empty())||playlist_edit_available())){filter_focus_=true;playlist_edit_focus_=playlist_edit_available()&&(!playlist||items_.empty());return;}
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
    if(shared_group_==SharedGroup::Watchlist&&item.source.legacy_plex()){ctx_.nav.push(std::make_unique<CatalogScreen>(ctx_,std::move(item)));return;}
    if(item.source.kind==provider::Kind::Emby){if(!ctx_.providers.find(item.source))return;
        if(item.type=="collection"||item.type=="playlist")ctx_.nav.push(std::make_unique<LibraryScreen>(ctx_,plex::Library{item.rating_key,item.pretty_title(),item.type,item.source},item.type=="collection"?emby::Browse::CollectionItems:emby::Browse::PlaylistItems));
        else if(emby_group_==emby::Browse::PlaylistItems){if(ctx_.watch&&ctx_.watch->active()){error_="Leave Watch Together before playing a playlist";return;}ctx_.nav.push(emby_player(ctx_,item.ref(),false,{},0,{},-1,-1,items_,index,lib_.title));}
        else ctx_.nav.push(std::make_unique<DetailScreen>(ctx_,std::move(item)));
        return;
    }
    if(item.type=="collection"||item.type=="playlist"){
        ctx_.nav.push(std::make_unique<LibraryScreen>(ctx_,plex::Library{item.rating_key,item.pretty_title(),item.type,item.source},item.type=="collection"?Group::CollectionItems:Group::PlaylistItems));return;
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

bool LibraryScreen::on_pointer_click(int x,int y){if(!accepts_library())return false;if(filters_open_){filter_hit(hit_at(x,y),true);return true;}if(hit_at(x,y)==99996){open_playlist_editor();return true;}if(hit_at(x,y)==99999){open_filters();return true;}if(hit_at(x,y)==99998&&!(collections_available()))return true;if(hit_at(x,y)==99998||hit_at(x,y)==99997){focus_hit(hit_at(x,y));on_key(Key::Ok);return true;}return Screen::on_pointer_click(x,y);}

void LibraryScreen::focus_hit(int id) {
    if(!accepts_library())return;
    if(filters_open_){filter_hit(id,false);return;}
    if(group_play_pending_)return;
    retry_focus_=false;
    if(id==99995 && retry_!=Retry::None && !loading_){
        retry_focus_=filter_focus_=true;
        collections_focus_=playlist_edit_focus_=false;
        return;
    }
    if(id==99998&&!(collections_available()))return;
    if(id==99996&&playlist_edit_available()){filter_focus_=true;playlist_edit_focus_=true;return;}
    if(id==99999||id==99998||id==99997){filter_focus_=true;playlist_edit_focus_=false;collections_focus_=id==99998;return;}
    if (id >= 0 && id < static_cast<int>(items_.size())) {filter_focus_=false;playlist_edit_focus_=false;grid_.set_index(id);}
}

void LibraryScreen::draw(IRenderer& r) {
    if(!accepts_library()){draw_background(r);draw_header(r,"Library");r.draw_text("Library connection unavailable",kMargin,200,32,theme::kText);return;}
    draw_background(r);
    if(retry_!=Retry::None && !loading_){
        Rect button{810,100,250,60};
        draw_button(r,button,"Retry · Green",retry_focus_);
        add_hit(button,99995);
    }
    draw_header(r, lib_.title, total_ >= 0 ? std::to_string(total_) + " items" : std::string());
    if(!group_||is_watchlist()){
        if(!(collections_available()))collections_focus_=false;
        draw_button(r,{1470,100,370,60},(active_filters()?"Filters / sort ("+std::to_string(active_filters())+")":"Filters / sort"),filter_focus_&&!collections_focus_&&!retry_focus_);add_hit({1470,100,370,60},99999);
        if((collections_available())){draw_button(r,{1080,100,370,60},"Collections",filter_focus_&&collections_focus_&&!retry_focus_);add_hit({1080,100,370,60},99998);}
    }
    if(group_==plex::PlexServer::Group::PlaylistItems&&!items_.empty()){draw_button(r,{1470,100,370,60},"Play all",filter_focus_&&!playlist_edit_focus_);add_hit({1470,100,370,60},99997);}
    if(playlist_edit_available()){Rect edit{group_==plex::PlexServer::Group::PlaylistItems&&!items_.empty()?1080:1470,100,370,60};draw_button(r,edit,"Edit playlist",filter_focus_&&playlist_edit_focus_);add_hit(edit,99996);}
    if(group_play_pending_)r.draw_text("Loading playlist item…",kMargin,120,26,theme::kTextDim,Align::Left,960);
    else if(!error_.empty()&&!items_.empty())r.draw_text(error_,kMargin,120,26,theme::kAccent,Align::Left,retry_==Retry::None?960:700);
    if(error_.empty()&&!arr_scope_.empty()&&ctx_.settings_admin()&&ctx_.selected_settings_profile()==arr_scope_){
        std::string warning;
        for(int i=0;i<2;++i)if(arr_connections_[i].configured()&&!arr_pending_[i]&&arr_refresh_ms_[i]>0&&!arr_snapshots_[i].available){if(!warning.empty())warning+=" · ";warning+=i?"Radarr unavailable":"Sonarr unavailable";}
        if(is_watchlist()&&watchlist_seerr_.configured()&&!watchlist_seerr_pending_&&watchlist_seerr_ms_>0&&!watchlist_requests_.available){if(!warning.empty())warning+=" · ";warning+="Seerr unavailable";}
        if(!warning.empty())r.draw_text(warning,kMargin,120,25,theme::kTextDim,Align::Left,960);
    }
    if (items_.empty()) {
        r.draw_text(!error_.empty() ? error_ : (loading_ ? "Loading..." : is_watchlist()?(watchlist_local_pending_||watchlist_seerr_pending_||arr_pending_[0]||arr_pending_[1]?"Checking availability…":active_filters()?"No matching titles":"Your Watchlist is empty"):group_?"No items available":active_filters()?"No matching titles":"This library is empty"), kScreenW / 2, 480, 36, theme::kTextDim, Align::Center, 1500);
        if(filters_open_)draw_filters(r);
        return;
    }
    if(list_mode_&&(!group_||is_watchlist())){
        for(int i=first_row_;i<std::min(int(items_.size()),first_row_+visible_rows());++i){
            const auto& it=items_[i];Rect rc{100,180+(i-first_row_)*102,1720,94};bool focus=!filter_focus_&&i==grid_.index();
            draw_list_surface(r,rc,focus);auto ink=focus?theme::kAccentText:theme::kText;
            int tex=is_watchlist()&&it.source.legacy_plex()?ctx_.images.get(plex::cloud_artwork(it.card_image(),shared_token_),168):ctx_.artwork(it,it.card_image(),112,168,168);r.fill_round_rect({rc.x+8,rc.y+5,56,84},6,theme::kPanelLight);if(tex)r.draw_texture_rounded(tex,{rc.x+8,rc.y+5,56,84},6);
            r.draw_text(item_title(it),rc.x+84,rc.y+12,30,ink,Align::Left,1320);
            const auto* acquisition=arr_status(it);
            r.draw_text(acquisition?acquisition->label:is_watchlist()?watchlist_label(it):item_subtitle(it),rc.x+84,rc.y+52,24,focus?theme::kAccentText:theme::kTextDim,Align::Left,acquisition?1000:1320);
            if(acquisition)draw_acquisition_bar(r,{rc.x+1100,rc.y+64,260,8},acquisition->fraction,acquisition->downloading);
            if(it.watched())r.draw_text("Watched",rc.x+rc.w-28,rc.y+31,24,focus?theme::kAccentText:theme::kGreen,Align::Right);
            else if(it.unwatched_count()>0)r.draw_text(std::to_string(it.unwatched_count())+" unwatched",rc.x+rc.w-28,rc.y+31,24,ink,Align::Right);
            else if(auto progress=item_progress(it);progress>0){r.fill_round_rect({rc.x+rc.w-208,rc.y+42,180,8},4,theme::kBar);r.fill_round_rect({rc.x+rc.w-208,rc.y+42,int(180*std::clamp(progress,0.,1.)),8},4,focus?theme::kAccentText:theme::kAccent);}
            add_hit(rc,i);
        }
        draw_scrollbar(r,{1844,180,5,visible_rows()*102-8},int(items_.size()),visible_rows(),first_row_);
        for(int i=first_row_+visible_rows();i<std::min(int(items_.size()),first_row_+visible_rows()+4);++i){const auto& item=items_[i];if(is_watchlist()&&item.source.legacy_plex())ctx_.images.get(plex::cloud_artwork(item.card_image(),shared_token_),168);else ctx_.artwork(item,item.card_image(),112,168,168);}
        if(filters_open_)draw_filters(r);
        return;
    }
    auto artwork=[this](const plex::MediaItem& item){return shared_group_==SharedGroup::Watchlist&&item.source.legacy_plex()?ctx_.images.get(plex::cloud_artwork(item.card_image(),shared_token_),512):ctx_.artwork(item,item.card_image(),kCardW*2,kCardH*2,512);};
    for (int row = first_row_; row < first_row_ + kVisibleRows; ++row)
        for (int c = 0; c < kCols; ++c) {
            const int i = row * kCols + c;
            if (i >= static_cast<int>(items_.size())) break;
            const auto& it = items_[i];
            const Rect rc{kLeft + c * (kCardW + kGapX), kTop + (row - first_row_) * kRowH, kCardW, kCardH};
            const int tex = artwork(it);
            const bool folder=it.type=="collection"||it.type=="playlist";
            auto subtitle=item_subtitle(it);
            if(shared_group_&&merged_plex_&&merged_emby_)subtitle+=(subtitle.empty()?"":" · ")+std::string(it.source.kind==provider::Kind::Emby?"Emby":"Plex");
            const auto* acquisition=arr_status(it);
            if(acquisition)subtitle=acquisition->label;
            else if(is_watchlist())subtitle=watchlist_label(it);
            draw_card(r, rc, tex, item_title(it), subtitle, !filter_focus_ && i == grid_.index(), folder?-1:item_progress(it), {!folder&&it.watched(), folder?0:it.unwatched_count()},0,acquisition!=nullptr);
            if(acquisition)draw_acquisition_bar(r,{rc.x+2,rc.y+rc.h+12,rc.w-4,8},acquisition->fraction,acquisition->downloading);
            add_hit({rc.x, rc.y, rc.w, rc.h + 70}, i);
        }
    draw_scrollbar(r,{1844,kTop,5,kVisibleRows*kRowH-32},(int(items_.size())+kCols-1)/kCols,kVisibleRows,first_row_);
    // Visible cards get priority; warm the following two rows when slots are available.
    for(int i=(first_row_+kVisibleRows)*kCols;i<std::min<int>(items_.size(),(first_row_+kVisibleRows+2)*kCols);++i)artwork(items_[i]);
    if(filters_open_)draw_filters(r);
}

}  // namespace screens
