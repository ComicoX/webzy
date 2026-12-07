#include <algorithm>
#include <unordered_map>

#include "screens/screens.h"
#ifdef WEBZY_TV_LAUNCHER
#include "app/launcher_bridge.h"
#endif
#include "ui/widgets.h"
#include "util/log.h"
#include "util/strutil.h"

namespace screens {
using namespace ui;
using util::format_hhmm;

namespace {
constexpr int kTabY = 120, kBodyY = 230;
constexpr int kGuideHitBase=20000, kChannelHitBase=15000000;
constexpr int kGuideX0 = 360, kGuideRowH = 90, kPxPerMin = 8, kGuideMinutes = 180, kGuideHeaderY = 184;
constexpr int kWoW = 400, kWoH = 225, kWoGapX = 40, kWoRowH = 260, kWoRows = 2;
constexpr int kSheetX = 330, kSheetY = 260, kSheetW = 1260, kSheetH = 560;

struct LiveLoad {
    bool ok = false;
    std::string error, dvr_key;
    std::vector<plex::EpgProvider> providers;
    std::vector<plex::Dvr> dvrs;
    std::vector<plex::Channel> channels;
    std::vector<plex::Program> programs;
};

int64_t floor30(int64_t t) { return t - (t % 1800); }
std::string clock_range(const plex::Program& p) { return format_hhmm(p.begins_at) + " - " + format_hhmm(p.ends_at); }
std::string clock_range_g(const plex::Grab& g) { return format_hhmm(g.begins_at) + " - " + format_hhmm(g.ends_at); }
}  // namespace

void LiveTvScreen::load_favorites(){
    const auto& scope=live_->catalog()->scope();
    favorites_.load(ctx_.storage,live_->is_emby()?"emby:"+scope.server:ctx_.auth.server_id,live_->is_emby()?scope.user:ctx_.auth.profile_uuid);
}
int LiveTvScreen::live_artwork(const std::string& path,int width,int height,int max_side){
    if(!live_->is_emby())return ctx_.plex_artwork(path,width,height,max_side);
    if(!path.starts_with("/Items/"))return 0;
    auto end=path.find('/',7);if(end==std::string::npos)return 0;
    auto c=live_->catalog();provider::Ref ref{c->scope(),provider::Resource::Item,path.substr(7,end-7)};
    return ctx_.images.get_scoped(c->scope(),c->artwork_url(ref,path,width,height),max_side,c->artwork_headers());
}
void LiveTvScreen::play_recording(const plex::MediaItem& item){
    if(live_->is_emby())ctx_.nav.push(emby_player(ctx_,item.ref(),true));
    else ctx_.nav.push(std::make_unique<PlayerScreen>(ctx_,item,item.view_offset_ms));
}
void LiveTvScreen::switch_source(bool emby){
    if(!other_available_||preview_select_||service_mode_||emby==live_->is_emby()) {sheet_=Sheet::None;return;}
    auto c=ctx_.catalog(provider::Kind::Emby);if((emby&&!c)||(!emby&&!ctx_.server))return;
    live_=emby?std::make_shared<provider::LiveTv>(c):std::make_shared<provider::LiveTv>(ctx_.server);
    ++record_generation_;++tune_generation_;dvr_key_.clear();providers_.clear();rows_.clear();guide_rows_.clear();wo_rows_.clear();whats_on_.set_count(0);grabs_.clear();rules_.clear();completed_.clear();history_.clear();calendar_.clear();dvrs_.clear();error_.clear();loaded_=false;sheet_=Sheet::None;g_row_=g_first_row_=rec_idx_=0;guide_filter_=GuideFilter::All;
    load();load_recordings();
}
// ------------------------------------------------------------------ loading
void LiveTvScreen::load() {
    load_favorites();
    auto srv = live_;
    const int64_t now = ctx_.now_epoch();
    const auto requested=dvr_key_;const auto generation=++guide_generation_;
    ctx_.exec.async<LiveLoad>(
        [srv, now, requested] {
            LiveLoad r;
            if(srv->is_emby()){
                auto chans=srv->channels({});if(!chans||chans->empty()){r.error=chans?"No Live TV channels available":chans.error;return r;}
                r.channels=std::move(*chans);r.dvr_key="emby";
                auto guide=srv->guide({},now-3600,now+12*3600);if(guide)r.programs=std::move(*guide);
                r.ok=true;return r;
            }
            auto dvrs = srv->dvrs();
            if (!dvrs) { r.error = dvrs.error; return r; }
            if (dvrs->empty()) { r.error = "No DVR is set up on this Plex server"; return r; }
            r.dvrs=*dvrs;
            auto selected=std::find_if(dvrs->begin(),dvrs->end(),[&](const auto& d){return d.key==requested;});
            if(requested.empty())selected=dvrs->size()==1?dvrs->begin():std::find_if(dvrs->begin(),dvrs->end(),[](const auto& d){return d.has_mappings;});
            if(selected==dvrs->end()){r.error=requested.empty()?"No DVR has a separate channel mapping":"The selected DVR is no longer available";return r;}
            const plex::Dvr& dvr=*selected;
            r.dvr_key = dvr.key;
            if(dvrs->size()>1&&!dvr.has_mappings){r.error="This DVR has no separate channel mapping";return r;}
            auto provs = srv->epg_providers();
            if (!provs) { r.error = provs.error; return r; }
            if (provs->empty()) { r.error = "The server has no live TV guide provider"; return r; }
            r.providers = *provs;
            auto chans = srv->channels(r.providers);
            if (!chans) { r.error = chans.error; return r; }
            for (auto& c : *chans) {  // only channels enabled in the DVR lineup, when it lists any
                const bool enabled = !dvr.has_mappings || std::find(dvr.enabled_channels.begin(), dvr.enabled_channels.end(), c.key) != dvr.enabled_channels.end() ||
                                     std::find(dvr.enabled_channels.begin(), dvr.enabled_channels.end(), c.identifier) != dvr.enabled_channels.end();
                if (enabled) r.channels.push_back(c);
            }
            auto guide = srv->guide(r.providers, now - 3600, now + 12 * 3600);
            if (!guide) { r.error = guide.error; return r; }
            r.programs = *guide;
            r.ok = true;
            return r;
        },
        [this,generation,srv](LiveLoad r) {
            if(generation!=guide_generation_||srv!=live_)return;
            loaded_ = true;dvrs_=std::move(r.dvrs);
            if (!r.ok) { auto_live_=false;error_ = r.error; WLOG_W("live tv: %s", r.error.c_str()); return; }
            error_.clear();
            dvr_key_ = r.dvr_key;load_groups();
            providers_ = r.providers;
            wo_rows_.clear();
            rows_.clear();
            std::unordered_map<std::string,std::vector<const plex::Program*>> by_channel;
            for(const auto& p:r.programs)if(!p.channel_id.empty())by_channel[p.channel_id].push_back(&p);
            for (const auto& c : r.channels) {
                Row row{c, {}};
                auto append=[&](const std::string& id){auto it=by_channel.find(id);if(it!=by_channel.end())for(const auto* p:it->second)row.progs.push_back(*p);};
                append(c.key);if(c.identifier!=c.key)append(c.identifier);
                if (row.progs.empty()&&!live_->is_emby()) continue;
                std::sort(row.progs.begin(), row.progs.end(), [](const plex::Program& a, const plex::Program& b) { return a.begins_at < b.begins_at; });
                rows_.push_back(std::move(row));
            }
            const int64_t now = ctx_.now_epoch();
            if (view_start_ == 0) { view_start_ = floor30(now); g_focus_time_ = now; }
            rebuild_guide();
            if(live_->is_emby()&&wo_rows_.empty()&&!rows_.empty()&&tab_==Tab::WhatsOn){tab_=Tab::Guide;tab_cursor_=1;}
            g_row_ = std::clamp(g_row_, 0, std::max(0, static_cast<int>(guide_rows_.size()) - 1));
            g_first_row_ = std::clamp(g_first_row_, 0, g_row_);
            if(preview_select_){auto it=std::find_if(guide_rows_.begin(),guide_rows_.end(),[this](const Row& row){return row.ch.key==preview_channel_;});if(it!=guide_rows_.end()){g_row_=int(it-guide_rows_.begin());g_first_row_=std::max(0,g_row_-1);}}
            WLOG_I("live tv: %d channels with guide data", static_cast<int>(rows_.size()));
            if(record_current_){record_current_=false;auto it=std::find_if(rows_.begin(),rows_.end(),[this](const Row& row){return row.ch.key==preview_channel_;});if(it!=rows_.end()){if(auto* p=current_program(*it)){open_sheet(*p,it->ch,true);if(p->subscription_id.empty())begin_record();}}if(sheet_==Sheet::None){status_="No current program available to record";status_ms_=5000;}}
#ifdef WEBZY_TV_LAUNCHER
            if(ctx_.launcher_bridge&&!srv->is_emby()&&srv->catalog()==ctx_.server&&!dvrs_.empty())
                app::publish_launcher_live_setup(ctx_.storage,ctx_.auth,true,ctx_.now_epoch());
            if(auto_live_)launcher_live();
#endif
        },
        life_);
}

void LiveTvScreen::load_recordings() {
    auto srv = live_;
    struct Rec { std::vector<plex::Grab> grabs; std::vector<plex::RecordingRule> rules; std::vector<plex::MediaItem> completed; plex::RecordingSchedule schedule; };
    ctx_.exec.async<Rec>(
        [srv] {
            Rec r;
            if (auto g = srv->scheduled_recordings()) r.grabs = *g;
            if (auto u = srv->recording_rules()) r.rules = *u;
            if(auto c=srv->completed_recordings(r.rules,r.grabs))r.completed=std::move(*c);
            if(srv->is_emby())for(auto& u:r.rules)for(const auto& g:r.grabs)if(g.subscription_id==u.key)u.upcoming.push_back(g);
            r.schedule=plex::organize_recordings(r.rules,r.grabs);return r;
        },
        [this,srv](Rec r) {
            if(srv!=live_)return;
            completed_=std::move(r.completed);
            grabs_ = std::move(r.schedule.upcoming);history_=std::move(r.schedule.history);calendar_=grabs_;calendar_.insert(calendar_.end(),history_.begin(),history_.end());std::stable_sort(calendar_.begin(),calendar_.end(),[](const auto& a,const auto& b){return a.begins_at<b.begins_at;});
            rules_ = std::move(r.rules);
            rec_idx_ = std::min(rec_idx_, std::max(0, recording_count() - 1));
        },
        life_);
}

const plex::Program* LiveTvScreen::current_program(const Row& r) const {
    const int64_t now = ctx_.now_epoch();
    for (const auto& p : r.progs) if (p.airing_at(now)) return &p;
    return nullptr;
}

const char* LiveTvScreen::guide_filter_label(GuideFilter f) {
    switch(f){case GuideFilter::All:return "All channels";case GuideFilter::Favorites:return "Favorites";case GuideFilter::HD:return "HD channels";case GuideFilter::Movies:return "Movies";case GuideFilter::Series:return "TV shows";case GuideFilter::Sports:return "Sports";case GuideFilter::News:return "News";case GuideFilter::Kids:return "Kids";case GuideFilter::Live:return "Live programs";case GuideFilter::Scheduled:return "Scheduled recordings";case GuideFilter::Group1:return "Group 1";case GuideFilter::Group2:return "Group 2";case GuideFilter::Group3:return "Group 3";case GuideFilter::Group4:return "Group 4";}return "All channels";
}
std::vector<std::string> LiveTvScreen::available_favorites() const {
    std::vector<std::string> ids;for(const auto& row:rows_)if(favorites_.contains(row.ch.key)&&std::find(ids.begin(),ids.end(),row.ch.key)==ids.end())ids.push_back(row.ch.key);return ids;
}
void LiveTvScreen::load_groups(){const auto& scope=live_->catalog()->scope();for(int i=0;i<4;++i)groups_[i].load(ctx_.storage,live_->is_emby()?"emby:"+scope.server:ctx_.auth.server_id,live_->is_emby()?scope.user:ctx_.auth.profile_uuid,dvr_key_,i+1);}
bool LiveTvScreen::reminder_set() const {
    return std::any_of(ctx_.live_reminders.begin(),ctx_.live_reminders.end(),[this](const auto& r){return ctx_.same_live_reminder(r,dvr_key_,sheet_chan_.key,sheet_prog_.begins_at,live_->catalog()->scope().kind);});
}
void LiveTvScreen::toggle_reminder(){
    auto& reminders=ctx_.live_reminders;
    auto it=std::find_if(reminders.begin(),reminders.end(),[this](const auto& r){return ctx_.same_live_reminder(r,dvr_key_,sheet_chan_.key,sheet_prog_.begins_at,live_->catalog()->scope().kind);});
    if(it!=reminders.end()){reminders.erase(it);status_="Reminder removed";}
    else if(sheet_prog_.begins_at<=ctx_.now_epoch()||sheet_prog_.ends_at<=sheet_prog_.begins_at||sheet_chan_.key.empty()||dvr_key_.empty())return;
    else if(reminders.size()>=64)status_="Reminder list is full";
    else {const auto& scope=live_->catalog()->scope();reminders.push_back({live_->is_emby()?scope.key():ctx_.auth.account_scope,live_->is_emby()?scope.server:ctx_.auth.server_id,live_->is_emby()?scope.user:ctx_.auth.profile_uuid,dvr_key_,sheet_chan_.key,sheet_prog_.display_title()+" · "+sheet_chan_.title,sheet_prog_.begins_at,sheet_prog_.ends_at,scope.kind});status_="Reminder set";}
    sheet_=Sheet::None;status_ms_=5000;
}
void LiveTvScreen::rebuild_guide(){
    const int wo=whats_on_.index();
    const std::string wo_selected=wo>=0&&wo<int(wo_rows_.size())&&wo_rows_[wo]>=0&&wo_rows_[wo]<int(rows_.size())?rows_[wo_rows_[wo]].ch.key:std::string();
    const std::string selected=g_row_>=0&&g_row_<int(guide_rows_.size())?guide_rows_[g_row_].ch.key:std::string();
    std::stable_sort(rows_.begin(),rows_.end(),[this](const Row& a,const Row& b){auto ar=favorites_.rank(a.ch.key),br=favorites_.rank(b.ch.key);if(ar!=br)return ar<br;return a.ch.number_value()<b.ch.number_value();});
    guide_rows_.clear();
    for(const auto& row:rows_){
        if(guide_filter_==GuideFilter::Favorites&&!favorites_.contains(row.ch.key))continue;
        if(guide_filter_==GuideFilter::HD&&!row.ch.hd)continue;
        const int group=int(guide_filter_)-int(GuideFilter::Group1);
        if(group>=0&&group<4&&!groups_[group].contains(row.ch.key))continue;
        Row filtered{row.ch,{}};
        for(const auto& p:row.progs){
            const auto genre=[&](const std::string& tag){return std::any_of(p.genres.begin(),p.genres.end(),[&](const auto& g){std::string value=g;std::transform(value.begin(),value.end(),value.begin(),[](unsigned char c){return static_cast<char>(std::tolower(c));});return value==tag;});};
            bool match=true;
            switch(guide_filter_){
                case GuideFilter::Movies:match=p.type=="movie";break;
                case GuideFilter::Series:match=p.type=="episode"||p.type=="show";break;
                case GuideFilter::Sports:match=p.type=="sport"||p.type=="sports"||genre("sport")||genre("sports");break;
                case GuideFilter::News:match=p.type=="news"||genre("news");break;
                case GuideFilter::Kids:match=p.type=="kids"||genre("children")||genre("kids")||genre("children's");break;
                case GuideFilter::Live:match=p.live;break;
                case GuideFilter::Scheduled:match=!p.subscription_id.empty();break;
                default:break;
            }
            if(match)filtered.progs.push_back(p);
        }
        if(!filtered.progs.empty()||(live_->is_emby()&&(guide_filter_==GuideFilter::All||guide_filter_==GuideFilter::Favorites||guide_filter_==GuideFilter::HD||group>=0)))guide_rows_.push_back(std::move(filtered));
    }
    auto it=std::find_if(guide_rows_.begin(),guide_rows_.end(),[&](const Row& row){return row.ch.key==selected;});
    g_row_=it==guide_rows_.end()?0:int(it-guide_rows_.begin());g_first_row_=std::max(0,std::min(g_first_row_,g_row_));guide_scroll_into_view();
    wo_rows_.clear();for(size_t i=0;i<rows_.size();++i)if(current_program(rows_[i]))wo_rows_.push_back(int(i));whats_on_.set_count(int(wo_rows_.size()));
    for(size_t i=0;i<wo_rows_.size();++i)if(rows_[wo_rows_[i]].ch.key==wo_selected){whats_on_.set_index(int(i));break;}
    wo_first_row_=std::clamp(wo_first_row_,std::max(0,whats_on_.row()-kWoRows+1),whats_on_.row());
}
void LiveTvScreen::open_guide_filters(){
    if(!loaded_||(!error_.empty()&&!other_available_&&(preview_select_||dvrs_.size()<2)))return;
    if(!error_.empty()){sheet_=other_available_?Sheet::SourceList:Sheet::DvrList;sheet_btn_=0;return;}
    sheet_=Sheet::GuideFilters;tab_focus_=false;guide_filter_focus_=true;
    auto btns=sheet_buttons();const int filter=int(guide_filter_);const int action=filter<=int(GuideFilter::Scheduled)?60+filter:80+filter-int(GuideFilter::Group1);
    auto it=std::find_if(btns.begin(),btns.end(),[&](const auto& b){return b.second==action;});sheet_btn_=it==btns.end()?0:int(it-btns.begin());
}

const plex::Program* LiveTvScreen::guide_selection() const {
    if (g_row_ < 0 || g_row_ >= static_cast<int>(guide_rows_.size())) return nullptr;
    const auto& progs = guide_rows_[g_row_].progs;
    for (const auto& p : progs) if (p.begins_at <= g_focus_time_ && g_focus_time_ < p.ends_at) return &p;
    for (const auto& p : progs) if (p.begins_at > g_focus_time_) return &p;  // gap: the next airing
    return progs.empty() ? nullptr : &progs.back();
}

void LiveTvScreen::guide_scroll_into_view() {
    if (const plex::Program* p = guide_selection()) {
        const int64_t view_end = view_start_ + kGuideMinutes * 60;
        if (p->begins_at < view_start_ && p->ends_at < view_start_ + 600) view_start_ = floor30(p->begins_at);
        else if (p->begins_at < view_start_ && g_focus_time_ == p->begins_at) view_start_ = floor30(p->begins_at);
        else if (p->begins_at >= view_end) view_start_ = floor30(p->begins_at);
    }
    if (g_row_ < g_first_row_) g_first_row_ = g_row_;
    if (g_row_ >= g_first_row_ + guide_row_count()) g_first_row_ = g_row_ - guide_row_count() + 1;
}

void LiveTvScreen::guide_move(int dx, int dy) {
    if (dy) { g_row_ = std::clamp(g_row_ + dy, 0, std::max(0, static_cast<int>(guide_rows_.size()) - 1)); }
    if (dx) {
        const plex::Program* sel = guide_selection();
        if (sel) {
            const auto& progs = guide_rows_[g_row_].progs;
            const size_t i = static_cast<size_t>(sel - progs.data());
            if (dx > 0 && i + 1 < progs.size()) g_focus_time_ = progs[i + 1].begins_at;
            else if (dx < 0 && i > 0) g_focus_time_ = progs[i - 1].begins_at;
        }
    }
    guide_scroll_into_view();
}

void LiveTvScreen::update(int dt_ms) {
    wo_rows_.clear();
    for (size_t i = 0; i < rows_.size(); ++i) if (current_program(rows_[i])) wo_rows_.push_back(static_cast<int>(i));
    whats_on_.set_count(static_cast<int>(wo_rows_.size()));
    if (status_ms_ > 0) { status_ms_ -= dt_ms; if (status_ms_ <= 0) status_.clear(); }
}

// ------------------------------------------------------------------ sheet
void LiveTvScreen::open_sheet(const plex::Program& p, const plex::Channel& c,bool details) {
    if(preview_select_&&!details&&(p.airing_at(ctx_.now_epoch())||(live_->is_emby()&&p.key.empty()))){preview_select_(c,p);return;}
    sheet_prog_ = p;
    sheet_chan_ = c;
    sheet_ = Sheet::Details;
    sheet_btn_ = 0;
    status_.clear();
}

std::vector<std::pair<std::string, int>> LiveTvScreen::sheet_buttons() const {
    std::vector<std::pair<std::string, int>> b;
    if (sheet_ == Sheet::Details) {
        if ((live_->is_emby()&&sheet_prog_.key.empty())||sheet_prog_.airing_at(ctx_.now_epoch())) b.push_back({"Watch live", 1});
        if(!live_->is_emby()||!sheet_prog_.key.empty()){if (sheet_prog_.subscription_id.empty()) b.push_back({"Record", 2});else b.push_back({"Remove recording", 3});}
        if(favorites_.enabled() && !sheet_chan_.key.empty()) b.push_back({favorites_.contains(sheet_chan_.key)?"Unfavorite":"Favorite", 4});
        if(groups_[0].enabled()&&!sheet_chan_.key.empty())b.push_back({"Channel groups",5});
        if(sheet_prog_.begins_at>ctx_.now_epoch())b.push_back({reminder_set()?"Remove reminder":"Remind me",6});
    } else if(sheet_==Sheet::GuideFilters){
        for(int i=0;i<=int(GuideFilter::Scheduled);++i)b.push_back({std::string(i==int(guide_filter_)?"Selected: ":"")+guide_filter_label(static_cast<GuideFilter>(i)),60+i});
        if(favorites_.enabled())b.push_back({"Reorder favorites",70});
        if(groups_[0].enabled())for(int i=0;i<4;++i)b.push_back({std::string(int(guide_filter_)==int(GuideFilter::Group1)+i?"Selected: ":"")+guide_filter_label(static_cast<GuideFilter>(int(GuideFilter::Group1)+i)),80+i});
        if(!preview_select_&&dvrs_.size()>1)b.push_back({"DVR source",84});
        if(other_available_&&!preview_select_&&!service_mode_)b.push_back({"TV source",85});
    } else if(sheet_==Sheet::SourceList){
        b.push_back({live_->is_emby()?"Plex":"Selected: Plex",86});b.push_back({live_->is_emby()?"Selected: Emby":"Emby",87});
    } else if(sheet_==Sheet::GroupList){
        for(int i=0;i<4;++i)b.push_back({std::string(groups_[i].contains(sheet_chan_.key)?"Remove from ":"Add to ")+guide_filter_label(static_cast<GuideFilter>(int(GuideFilter::Group1)+i)),90+i});
        b.push_back({"Done",94});
    } else if(sheet_==Sheet::DvrList){
        for(const auto& d:dvrs_)b.push_back({std::string(d.key==dvr_key_?"Selected: ":"")+(d.lineup_title.empty()?d.lineup.empty()?"DVR "+d.key:d.lineup:d.lineup_title)+(d.has_mappings?"":" (unavailable)"),95});
    } else if(sheet_==Sheet::FavoriteList){
        for(const auto& id:available_favorites()){auto it=std::find_if(rows_.begin(),rows_.end(),[&](const Row& row){return row.ch.key==id;});b.push_back({it->ch.number+"  "+it->ch.title,71});}b.push_back({"Done",72});
    } else if(sheet_==Sheet::FavoriteMove){
        auto ids=available_favorites();auto it=std::find(ids.begin(),ids.end(),favorite_edit_);if(it!=ids.end()){if(it!=ids.begin())b.push_back({"Move up",73});if(it+1!=ids.end())b.push_back({"Move down",74});}b.push_back({"Done",72});
    } else if (sheet_ == Sheet::StartChoice) {
        b.push_back({"Watch from start (" + std::to_string(start_.minutes_ago) + " min ago)", 10});
        b.push_back({"Watch live", 11});
    } else if (sheet_ == Sheet::Record) {
        for (size_t i = 0; i < templates_.size(); ++i)
            b.push_back({templates_[i].title.empty() ? (templates_[i].type == 2 ? "Record series" : "Record this airing") : templates_[i].title, 20 + static_cast<int>(i)});
    } else if (sheet_ == Sheet::Destination) {
        for(size_t i=0;i<record_targets_.size();++i)b.push_back({record_targets_[i].second,100+static_cast<int>(i)});
    } else if(sheet_==Sheet::Options){
        for(const auto& p:draft_record_.options){auto i=std::find_if(p.choices.begin(),p.choices.end(),[&](const auto& c){return c.first==p.value;});b.push_back({p.label+": "+(i==p.choices.end()?p.value:i->second),40});}
        b.push_back({edit_rule_key_.empty()?"Schedule recording":"Save changes",41});b.push_back({"Cancel",42});
    } else if(sheet_==Sheet::RuleActions){
        b.push_back({"Edit recording options",43});
        auto it=std::find_if(rules_.begin(),rules_.end(),[&](const auto& u){return u.key==action_rule_.key;});
        if(!live_->is_emby()&&it!=rules_.end()){if(it!=rules_.begin()){b.push_back({"Move to highest priority",44});b.push_back({"Move up",45});}if(it+1!=rules_.end())b.push_back({"Move down",46});}b.push_back({"Delete rule",47});
    } else if(sheet_==Sheet::Conflict){
        if(!live_->is_emby()&&!plex::subscription_id(action_grab_.subscription_id).empty()&&std::any_of(rules_.begin(),rules_.end(),[&](const auto& u){return plex::subscription_id(u.key)==plex::subscription_id(action_grab_.subscription_id);}))b.push_back({"Prefer this recording",48});
        if(!live_->is_emby())b.push_back({"Manage priorities",49});
        if(action_grab_.can_cancel())b.push_back({"Cancel recording",50});
    } else if (sheet_ == Sheet::Confirm) {
        b.push_back({"Yes", 30});
        b.push_back({"No", 31});
    }
    return b;
}

void LiveTvScreen::release_tune() {
    if (!tune_) return;  // a tuned session left unused must be released, or the tuner stays busy
    auto srv = live_;
    const plex::TuneResult t = *tune_;
    ctx_.exec.submit([srv, t] { srv->live_timeline(t, "stopped", 0, 0); });
    tune_.reset();
}

std::vector<std::pair<plex::Channel,plex::Program>> LiveTvScreen::current_channels() const {
    std::vector<std::pair<plex::Channel,plex::Program>> channels;
    for(const auto& row:rows_){if(auto p=current_program(row))channels.emplace_back(row.ch,*p);else if(live_->is_emby()){plex::Program p;p.title=row.ch.title;p.channel_id=row.ch.key;channels.emplace_back(row.ch,std::move(p));}}
    return channels;
}
std::vector<plex::Program> LiveTvScreen::channel_schedule() const {
    std::vector<plex::Program> schedule;
    for(const auto& row:rows_)schedule.insert(schedule.end(),row.progs.begin(),row.progs.end());
    return schedule;
}
void LiveTvScreen::open_player(std::optional<int> offset) {
    if (!tune_) return;
    plex::TuneResult t = *tune_;
    tune_.reset();  // the player owns the session from here on
    sheet_ = Sheet::None;
    ctx_.nav.push(std::make_unique<LivePlayerScreen>(ctx_, std::move(t), sheet_prog_, sheet_chan_, offset,dvr_key_,current_channels(),service_mode_,channel_schedule(),live_));
}

#ifdef WEBZY_TV_LAUNCHER
bool LiveTvScreen::launcher_live(){
    if(sheet_!=Sheet::None)return false;
    if(!loaded_){auto_live_=true;return true;}
    auto_live_=false;
    auto saved=app::last_live_channel(ctx_.storage,ctx_.auth);
    auto it=std::find_if(rows_.begin(),rows_.end(),[&](const Row& row){return row.ch.key==saved&&current_program(row);});
    if(it==rows_.end()){status_="No last-watched channel is available";status_ms_=6000;return false;}
    if(!ctx_.player.available()||!ctx_.player.supports_hls()){status_="Live playback is unavailable";status_ms_=6000;return false;}
    sheet_chan_=it->ch;sheet_prog_=*current_program(*it);auto_live_=true;tune_and_watch();return true;
}
#endif
void LiveTvScreen::tune_and_watch() {
    if(!ctx_.settings.allow_server_transcoding){status_="Live TV requires server streaming; enable server side transcoding";status_ms_=6000;return;}
    if (!ctx_.player.available()) { status_ = "Native video playback is not available in this build"; status_ms_ = 6000; return; }
    if(!ctx_.player.supports_hls()){status_="Live TV/HLS is not supported by this native playback build";status_ms_=6000;return;}
    sheet_ = Sheet::Busy;
    status_.clear();
    auto srv = live_;
    const std::string dvr = dvr_key_, chan = sheet_chan_.identifier.empty() ? sheet_prog_.channel_id : sheet_chan_.identifier;
    WLOG_I("live tv: tuning %s on dvr %s", chan.c_str(), dvr.c_str());
    auto token=life_.token();auto* exec=&ctx_.exec;const auto generation=++tune_generation_;
    exec->submit([this,exec,token,srv,dvr,chan,generation]{
        auto r=srv->tune(dvr,chan);
        exec->post_main([this,exec,token,srv,generation,r=std::move(r)]() mutable {
            if(!*token || generation!=tune_generation_ || sheet_ != Sheet::Busy) {  // the user backed out while tuning: give the tuner back
                if (r) { plex::TuneResult t = *r; exec->submit([srv, t] { srv->live_timeline(t, "stopped", 0, 0); }); }
                return;
            }
            if (!r) { auto_live_=false;sheet_ = Sheet::Details; status_ = "Could not tune: " + r.error; status_ms_ = 6000; return; }
            tune_ = *r;
            start_ = plex::decide_start(*tune_, sheet_prog_.begins_at, ctx_.now_epoch());
            if(auto_live_){auto_live_=false;open_player(std::nullopt);}
            else if (start_.offer_from_start) { sheet_ = Sheet::StartChoice; sheet_btn_ = 0; }
            else open_player(std::nullopt);
        });
    });
}

void LiveTvScreen::begin_record() {
    sheet_ = Sheet::Busy;
    auto srv = live_;
    const std::string guid = live_->is_emby()?sheet_prog_.key:sheet_prog_.guid;const auto generation=++record_generation_;
    using Options=std::pair<util::Result<std::vector<plex::RuleTemplate>>,util::Result<std::vector<plex::Library>>>;
    ctx_.exec.async<Options>(
        [srv, guid] { auto t=srv->recording_templates(guid); auto l=srv->libraries(); return Options{std::move(t),std::move(l)}; },
        [this,generation](Options options) {
            if(sheet_!=Sheet::Busy||generation!=record_generation_)return;
            auto& r=options.first;
            record_libraries_=options.second?std::move(*options.second):std::vector<plex::Library>{};
            if (!r || r->empty()) { sheet_ = Sheet::Details; status_ = r ? "Recording is not available for this program" : "Could not load recording options: " + r.error; status_ms_ = 6000; return; }
            templates_ = *r;
            sheet_ = Sheet::Record;
            sheet_btn_ = 0;
            for (size_t i = 0; i < templates_.size(); ++i) if (templates_[i].selected) sheet_btn_ = static_cast<int>(i);
        },
        life_);
}

void LiveTvScreen::do_record(int index) {
    if (index < 0 || index >= static_cast<int>(templates_.size())) return;
    record_template_=index;
    const auto& t=templates_[index];
    record_targets_.clear();
    if(t.target_section>0)record_targets_.push_back({t.target_section,"Server default"});
    const std::string kind=sheet_prog_.type=="movie"?"movie":(sheet_prog_.type=="episode"||sheet_prog_.type=="show"||sheet_prog_.type=="season")?"show":"";
    for(const auto& lib:record_libraries_) {
        if(kind.empty()||lib.type!=kind)continue;
        int id=0;try {size_t n=0;id=std::stoi(lib.id,&n);if(n!=lib.id.size())continue;}catch(...){continue;}
        if(id<=0||id==t.target_section)continue;
        record_targets_.push_back({id,lib.title});
    }
    if(record_targets_.empty()){recording_options(t);return;}
    sheet_=Sheet::Destination;sheet_btn_=0;
}
void LiveTvScreen::recording_options(plex::RuleTemplate t,std::string key){
    draft_record_=std::move(t);edit_rule_key_=std::move(key);
    if(draft_record_.options.empty()&&edit_rule_key_.empty()){submit_record(draft_record_);return;}
    sheet_=Sheet::Options;sheet_btn_=0;
}
void LiveTvScreen::change_rule_priority(int dir){
    auto it=std::find_if(rules_.begin(),rules_.end(),[&](const auto& r){return r.key==action_rule_.key;});if(it==rules_.end())return;
    int n=int(it-rules_.begin());std::string after;
    if(dir==1){if(n+1>=int(rules_.size()))return;after=rules_[n+1].key;}else if(dir==-1){if(n==0)return;if(n>1)after=rules_[n-2].key;}else if(n==0)return;
    recording_mutation_=true;sheet_=Sheet::Busy;auto srv=live_;auto key=action_rule_.key;ctx_.exec.async<util::Result<bool>>([srv,key,after]{return srv->move_recording(key,after);},[this](auto r){recording_mutation_=false;sheet_=Sheet::None;status_=r?"Recording priority updated":"Could not update priority: "+r.error;status_ms_=5000;load_recordings();},life_);
}
void LiveTvScreen::submit_record(plex::RuleTemplate t) {
    recording_mutation_=true;sheet_ = Sheet::Busy;
    auto srv = live_;
    ctx_.exec.async<util::Result<bool>>(
        [srv, t] { return srv->create_recording(t); },
        [this](util::Result<bool> r) {
            recording_mutation_=false;sheet_ = Sheet::None;
            status_ = r ? "Recording scheduled" : "Could not schedule: " + r.error;
            status_ms_ = 5000;
            if (r) { load(); if(!preview_select_)load_recordings(); }
        },
        life_);
}

void LiveTvScreen::remove_recording() {
    const std::string key = sheet_prog_.subscription_id;
    if(key.empty())return;
    auto srv = live_;
    confirm_text_ = "Remove the recording of " + sheet_prog_.display_title() + "?";
    confirm_yes_ = [this,srv,key] {
        recording_mutation_=true;sheet_ = Sheet::Busy;
        ctx_.exec.async<util::Result<bool>>(
            [srv, key] { return srv->is_emby()?srv->cancel_grab(key):srv->delete_recording_rule(key); },
            [this](util::Result<bool> r) {
                recording_mutation_=false;sheet_ = Sheet::None;
                status_ = r ? "Recording removed" : "Could not remove: " + r.error;
                status_ms_ = 5000;
                if (r) { load(); if(!preview_select_)load_recordings(); }
            },
            life_);
    };
    sheet_=Sheet::Confirm;sheet_btn_=1;
}

void LiveTvScreen::sheet_key(Key k) {
    if (sheet_ == Sheet::Busy) {
        if (k == Key::Back&&!recording_mutation_) {sheet_ = Sheet::None;++record_generation_;++tune_generation_;auto_live_=false;}  // abandon; a tune that completes later is released
        return;
    }
    const auto btns = sheet_buttons();
    if (k == Key::Back) {
        if(sheet_==Sheet::Confirm)confirm_yes_={};
        if(sheet_==Sheet::GroupList){sheet_=Sheet::Details;sheet_btn_=0;return;}
        if(sheet_==Sheet::DvrList||sheet_==Sheet::SourceList){if(error_.empty())open_guide_filters();else sheet_=Sheet::None;return;}
        if(sheet_==Sheet::FavoriteMove){sheet_=Sheet::FavoriteList;sheet_btn_=0;return;}
        if(sheet_==Sheet::FavoriteList){open_guide_filters();return;}
        if (sheet_ == Sheet::StartChoice) release_tune();
        if(sheet_==Sheet::Destination){sheet_=Sheet::Record;sheet_btn_=record_template_;return;}
        sheet_ = (sheet_ == Sheet::Record || sheet_ == Sheet::StartChoice) ? Sheet::Details : Sheet::None;
        sheet_btn_ = 0;
        return;
    }
    if(sheet_==Sheet::Options){
        if(k==Key::Up||k==Key::Down){sheet_btn_=std::clamp(sheet_btn_+(k==Key::Up?-1:1),0,int(btns.size())-1);return;}
        if(sheet_btn_>=0&&sheet_btn_<int(draft_record_.options.size())&&(k==Key::Left||k==Key::Right||k==Key::Ok)){auto& p=draft_record_.options[sheet_btn_];auto it=std::find_if(p.choices.begin(),p.choices.end(),[&](const auto& c){return c.first==p.value;});int i=it==p.choices.end()?0:int(it-p.choices.begin());int n=int(p.choices.size());p.value=p.choices[(i+n+(k==Key::Left?-1:1))%n].first;return;}
        if(k==Key::Left||k==Key::Right)return;
    }
    if((sheet_==Sheet::Destination||sheet_==Sheet::RuleActions||sheet_==Sheet::Conflict||sheet_==Sheet::GuideFilters||sheet_==Sheet::FavoriteList||sheet_==Sheet::FavoriteMove||sheet_==Sheet::GroupList||sheet_==Sheet::DvrList||sheet_==Sheet::SourceList) && (k==Key::Up||k==Key::Down))k=k==Key::Up?Key::Left:Key::Right;
    if(btns.empty())return;
    if(sheet_==Sheet::Details&&(k==Key::Up||k==Key::Down)){sheet_btn_=std::clamp(sheet_btn_+(k==Key::Up?-3:3),0,int(btns.size())-1);return;}
    if (k == Key::Left) sheet_btn_ = std::max(0, sheet_btn_ - 1);
    else if (k == Key::Right) sheet_btn_ = std::min(static_cast<int>(btns.size()) - 1, sheet_btn_ + 1);
    else if (k == Key::Ok && sheet_btn_ < static_cast<int>(btns.size())) {
        switch (btns[sheet_btn_].second) {
            case 1: if(preview_select_){sheet_=Sheet::None;preview_select_(sheet_chan_,sheet_prog_);}else tune_and_watch(); break;
            case 2: begin_record(); break;
            case 3: remove_recording(); break;
            case 4: {
                const bool ok=favorites_.toggle(ctx_.storage,sheet_chan_.key);
                status_=!ok?"Could not save favorite":favorites_.contains(sheet_chan_.key)?"Channel added to favorites":"Channel removed from favorites";
                status_ms_=5000; if(ok)rebuild_guide();break;
            }
            case 5: sheet_=Sheet::GroupList;sheet_btn_=0;break;
            case 6: toggle_reminder();break;
            case 80:case 81:case 82:case 83:guide_filter_=static_cast<GuideFilter>(int(GuideFilter::Group1)+btns[sheet_btn_].second-80);sheet_=Sheet::None;guide_filter_focus_=false;rebuild_guide();break;
            case 84:sheet_=Sheet::DvrList;sheet_btn_=0;break;
            case 90:case 91:case 92:case 93:{const int group=btns[sheet_btn_].second-90;if(groups_[group].toggle(ctx_.storage,sheet_chan_.key))rebuild_guide();else{status_="Could not save group";status_ms_=5000;}break;}
            case 85:sheet_=Sheet::SourceList;sheet_btn_=live_->is_emby()?1:0;break;
            case 86:switch_source(false);break;
            case 87:switch_source(true);break;
            case 94:sheet_=Sheet::Details;sheet_btn_=0;break;
            case 95:{if(sheet_btn_<0||sheet_btn_>=int(dvrs_.size()))break;const auto& d=dvrs_[sheet_btn_];if(d.key==dvr_key_&&error_.empty()){sheet_=Sheet::None;break;}if(!d.has_mappings){status_="This DVR has no separate channel mapping";status_ms_=5000;break;}dvr_key_=d.key;sheet_=Sheet::None;loaded_=false;rows_.clear();guide_rows_.clear();wo_rows_.clear();guide_filter_=GuideFilter::All;guide_filter_focus_=false;load();break;}
            case 10: open_player(start_.offset_seconds); break;
            case 11: open_player(std::nullopt); break;
            case 30: { auto f = std::move(confirm_yes_); sheet_ = Sheet::None; if (f) f(); break; }
            case 31: confirm_yes_={}; sheet_ = Sheet::None; break;
            case 41: {
                if(edit_rule_key_.empty()){for(const auto& p:draft_record_.options)for(auto& pref:draft_record_.prefs)if(pref.first==p.id)pref.second=p.value;submit_record(draft_record_);}
                else {std::vector<std::pair<std::string,std::string>> prefs;for(const auto& p:draft_record_.options){auto old=std::find_if(action_rule_.options.begin(),action_rule_.options.end(),[&](const auto& o){return o.id==p.id;});if(old!=action_rule_.options.end()&&old->value!=p.value)prefs.emplace_back(p.id,p.value);}if(prefs.empty()){sheet_=Sheet::None;break;}auto srv=live_;auto key=edit_rule_key_;recording_mutation_=true;sheet_=Sheet::Busy;ctx_.exec.async<util::Result<bool>>([srv,key,prefs]{return srv->edit_recording(key,prefs);},[this](auto r){recording_mutation_=false;sheet_=Sheet::None;status_=r?"Recording updated":"Could not update: "+r.error;status_ms_=5000;load_recordings();load();},life_);}break;
            }
            case 42: sheet_=Sheet::None;break;
            case 43:{auto srv=live_;auto key=action_rule_.key;auto gen=++record_generation_;sheet_=Sheet::Busy;ctx_.exec.async<util::Result<plex::RecordingRule>>([srv,key]{return srv->recording_rule(key);},[this,gen](auto result){if(sheet_!=Sheet::Busy||gen!=record_generation_)return;if(!result||result->options.empty()){sheet_=Sheet::RuleActions;sheet_btn_=0;status_=result?"Server did not return editable preferences":"Could not load recording rule: "+result.error;status_ms_=5000;return;}action_rule_=std::move(*result);plex::RuleTemplate t;t.options=action_rule_.options;recording_options(std::move(t),action_rule_.key);},life_);break;}
            case 44:change_rule_priority(0);break;
            case 45:change_rule_priority(-1);break;
            case 46:change_rule_priority(1);break;
            case 47:ask_delete_rule(action_rule_);break;
            case 48:{auto id=plex::subscription_id(action_grab_.subscription_id);auto it=std::find_if(rules_.begin(),rules_.end(),[&](const auto& u){return plex::subscription_id(u.key)==id;});if(it!=rules_.end()){action_rule_=*it;if(it==rules_.begin()){sheet_=Sheet::None;status_="Already highest priority";status_ms_=5000;}else change_rule_priority(0);}break;}
            case 49:sheet_=Sheet::None;rec_tab_=RecTab::Rules;rec_area_=RecArea::List;rec_idx_=0;break;
            case 50:ask_cancel_grab(action_grab_);break;
            case 70:sheet_=Sheet::FavoriteList;sheet_btn_=0;break;
            case 71:{auto ids=available_favorites();if(sheet_btn_>=0&&sheet_btn_<int(ids.size())){favorite_edit_=ids[sheet_btn_];sheet_=Sheet::FavoriteMove;sheet_btn_=0;}break;}
            case 72:if(sheet_==Sheet::FavoriteMove){sheet_=Sheet::FavoriteList;auto ids=available_favorites();sheet_btn_=int(std::find(ids.begin(),ids.end(),favorite_edit_)-ids.begin());}else{open_guide_filters();}break;
            case 73:case 74:{
                const int action=btns[sheet_btn_].second;auto ids=available_favorites();auto it=std::find(ids.begin(),ids.end(),favorite_edit_);int i=int(it-ids.begin()),j=i+(action==73?-1:1);
                if(i<int(ids.size())&&j>=0&&j<int(ids.size())){if(favorites_.swap_order(ctx_.storage,ids[i],ids[j]))rebuild_guide();else{status_="Could not save favorite order";status_ms_=5000;}}
                auto next=sheet_buttons();auto focused=std::find_if(next.begin(),next.end(),[&](const auto& b){return b.second==action;});sheet_btn_=focused==next.end()?int(next.size())-1:int(focused-next.begin());break;
            }
            default: if(sheet_==Sheet::GuideFilters&&btns[sheet_btn_].second>=60&&btns[sheet_btn_].second<=69){guide_filter_=static_cast<GuideFilter>(btns[sheet_btn_].second-60);sheet_=Sheet::None;guide_filter_focus_=false;rebuild_guide();if(const auto* p=guide_selection()){if(p->ends_at<=view_start_||p->begins_at>=view_start_+kGuideMinutes*60){g_focus_time_=p->begins_at;view_start_=floor30(p->begins_at);}}break;} if(sheet_==Sheet::Destination){auto t=templates_[record_template_];int target=record_targets_[sheet_btn_].first;if(target!=t.target_section)t.target_location=0;t.target_section=target;recording_options(std::move(t));break;} if (btns[sheet_btn_].second >= 20 && btns[sheet_btn_].second < 30) do_record(btns[sheet_btn_].second - 20); break;
        }
    }
}

// ------------------------------------------------------------------ input
void LiveTvScreen::ask_cancel_grab(const plex::Grab& g) {
    auto srv = live_;
    confirm_text_ = (g.recording_now() ? "Stop and delete the recording of " : "Cancel the recording of ") + g.title + "?";
    confirm_yes_ = [this, srv, g] {
        ctx_.exec.async<util::Result<bool>>([srv, g] { return srv->cancel_grab(g.id); },
            [this](util::Result<bool> r) { status_ = r ? "Recording cancelled" : "Could not cancel: " + r.error; status_ms_ = 5000; load_recordings(); }, life_);
    };
    sheet_ = Sheet::Confirm;
    sheet_btn_ = 1;  // default to "No"
}

void LiveTvScreen::ask_delete_rule(const plex::RecordingRule& u) {
    auto srv = live_;
    confirm_text_ = "Delete the recording rule for " + u.title + "? Its scheduled recordings will be removed too.";
    confirm_yes_ = [this, srv, u] {
        ctx_.exec.async<util::Result<bool>>([srv, u] { return srv->delete_recording_rule(u.key); },
            [this](util::Result<bool> r) { status_ = r ? "Rule deleted" : "Could not delete: " + r.error; status_ms_ = 5000; load_recordings(); load(); }, life_);
    };
    sheet_ = Sheet::Confirm;
    sheet_btn_ = 1;
}

void LiveTvScreen::recordings_key(Key k) {
    const bool up = rec_tab_ != RecTab::Rules && rec_tab_ != RecTab::Completed;
    const bool done=rec_tab_==RecTab::Completed;
    const int n = recording_count();
    if (rec_area_ == RecArea::Chips) {
        if (k == Key::Left) {rec_tab_=static_cast<RecTab>(std::max(0,static_cast<int>(rec_tab_)-1));rec_idx_=0;}
        else if (k == Key::Right) {rec_tab_=static_cast<RecTab>(std::min(4,static_cast<int>(rec_tab_)+1));rec_idx_=0;}
        else if (k == Key::Up) tab_focus_ = true, tab_cursor_ = static_cast<int>(tab_);
        else if (k == Key::Down || k == Key::Ok) { rec_area_ = RecArea::List; rec_idx_ = 0; }
        return;
    }
    if(done){
        if(k==Key::Up){if(rec_idx_==0)rec_area_=RecArea::Chips;else --rec_idx_;}
        else if(k==Key::Down)rec_idx_=std::min(rec_idx_+1,std::max(0,n-1));
        else if(k==Key::Ok&&rec_idx_>=0&&rec_idx_<n){if(service_mode_){status_="Open Webzy from the launcher to watch recordings";status_ms_=5000;}else play_recording(completed_[rec_idx_]);}
        else if(k==Key::Left)rec_area_=RecArea::Chips;
        return;
    }
    if (rec_area_ == RecArea::Panel) {
        if (k == Key::Left || k == Key::Back) { rec_area_ = RecArea::List; return; }
        if (k == Key::Ok && n > 0 && rec_idx_ >= 0 && rec_idx_ < n) {
            if (up) {const auto& g=recording_rows()[rec_idx_];if(g.conflicting()){action_grab_=g;sheet_=Sheet::Conflict;sheet_btn_=0;}else if(g.can_cancel())ask_cancel_grab(g);else if(g.completed()){auto it=std::find_if(completed_.begin(),completed_.end(),[&](const auto& m){return m.rating_key==g.rating_key;});if(it!=completed_.end()){if(service_mode_){status_="Open Webzy from the launcher to watch recordings";status_ms_=5000;}else play_recording(*it);}}} else {action_rule_=rules_[rec_idx_];sheet_=Sheet::RuleActions;sheet_btn_=0;}
        }
        return;
    }
    if (k == Key::Up) { if (rec_idx_ == 0) rec_area_ = RecArea::Chips; else --rec_idx_; }
    else if (k == Key::Down) rec_idx_ = std::min(rec_idx_ + 1, std::max(0, n - 1));
    else if (k == Key::Right || k == Key::Ok) { if (n > 0) { rec_area_ = RecArea::Panel; panel_btn_ = 0; } }
    else if (k == Key::Left) { rec_tab_ = RecTab::Upcoming; rec_idx_ = 0; }
}

void LiveTvScreen::on_key(Key k) {
    if (sheet_ != Sheet::None) { sheet_key(k); return; }
    if(preview_select_&&(k==Key::Back||k==Key::Guide))return;
    if (k == Key::Back) {
        auto_live_=false;
        if (tab_ == Tab::Recordings && !tab_focus_ && rec_area_ == RecArea::Panel) { rec_area_ = RecArea::List; return; }
        if(!service_mode_)ctx_.nav.pop();
        return;
    }
    if(tab_==Tab::Guide&&k==Key::Green){open_guide_filters();return;}
    if(tab_==Tab::Guide&&!error_.empty()&&dvrs_.size()>1&&k==Key::Ok&&!tab_focus_){sheet_=Sheet::DvrList;sheet_btn_=0;return;}
    if(tab_==Tab::Guide&&guide_filter_focus_){if(k==Key::Ok){open_guide_filters();return;}if(k==Key::Down){guide_filter_focus_=false;tab_focus_=false;return;}if(k==Key::Left||k==Key::Up){guide_filter_focus_=false;tab_focus_=!preview_select_;return;}}
    if (tab_focus_) {
        if(k==Key::Up&&tab_==Tab::Guide){guide_filter_focus_=true;tab_focus_=false;return;}
        if (k == Key::Left && tab_cursor_ > 0) { --tab_cursor_; tab_ = static_cast<Tab>(tab_cursor_); }
        else if (k == Key::Right && tab_cursor_ < 2) { ++tab_cursor_; tab_ = static_cast<Tab>(tab_cursor_); }
        else if (k == Key::Ok) {
            if (tab_cursor_ != static_cast<int>(tab_)) tab_ = static_cast<Tab>(tab_cursor_);  // a click on another tab switches to it
            else tab_focus_ = false;
        }
        else if (k == Key::Down) tab_focus_ = false;
        if (!tab_focus_ && tab_ == Tab::Recordings) rec_area_ = RecArea::Chips;
        return;
    }
    switch (tab_) {
        case Tab::WhatsOn:
            if (k == Key::Up && whats_on_.row() == 0) { tab_focus_ = true; tab_cursor_ = static_cast<int>(tab_); }
            else if (k == Key::Up) whats_on_.move(Dir::Up);
            else if (k == Key::Down) whats_on_.move(Dir::Down);
            else if (k == Key::Left) whats_on_.move(Dir::Left);
            else if (k == Key::Right) whats_on_.move(Dir::Right);
            else if (k == Key::Ok && whats_on_.index() < static_cast<int>(wo_rows_.size())) {
                const Row& row = rows_[wo_rows_[whats_on_.index()]];
                if (const plex::Program* p = current_program(row)) open_sheet(*p, row.ch);
            }
            { const int r = whats_on_.row(); if (r < wo_first_row_) wo_first_row_ = r; if (r >= wo_first_row_ + kWoRows) wo_first_row_ = r - kWoRows + 1; }
            break;
        case Tab::Guide:
            if (k == Key::Up && g_row_ == 0 && !preview_select_) { tab_focus_ = true; tab_cursor_ = static_cast<int>(tab_); }
            else if(k==Key::Up&&g_row_==0&&preview_select_)guide_filter_focus_=true;
            else if (k == Key::Up) guide_move(0, -1);
            else if (k == Key::Down) guide_move(0, 1);
            else if (k == Key::Left) guide_move(-1, 0);
            else if (k == Key::Right) guide_move(1, 0);
            else if (k == Key::Forward) { view_start_ += 5400; g_focus_time_ += 5400; }   // page by 90 minutes
            else if (k == Key::Rewind) { view_start_ -= 5400; g_focus_time_ -= 5400; }
            else if (k == Key::Ok||k==Key::Yellow) { if (const plex::Program* p = guide_selection()) open_sheet(*p, guide_rows_[g_row_].ch,k==Key::Yellow);else if(live_->is_emby()&&g_row_>=0&&g_row_<int(guide_rows_.size())){const auto& c=guide_rows_[g_row_].ch;plex::Program p;p.title=c.title;p.channel_id=c.key;open_sheet(p,c,k==Key::Yellow);} }
            break;
        case Tab::Recordings: recordings_key(k); break;
    }
}

void LiveTvScreen::focus_hit(int id) {
    if (sheet_ != Sheet::None) { if (id >= 5000&&id<5000+int(sheet_buttons().size())) sheet_btn_ = id - 5000; return; }
    if(id==9101){guide_filter_focus_=true;tab_focus_=false;return;}
    guide_filter_focus_=false;
    if(preview_select_&&id<0)return;
    if (id >= 9000 && id < 9100) { tab_focus_ = true; tab_cursor_ = id - 9000; return; }  // hover only highlights; click (OK) switches
    tab_focus_ = false;
    if (tab_ == Tab::Recordings) {
        if (id >= 8500 && id < 8505) { rec_area_ = RecArea::Chips; if(rec_tab_!=static_cast<RecTab>(id-8500))rec_idx_=0;rec_tab_ = static_cast<RecTab>(id - 8500); }
        else if (id >= 8000) { rec_area_ = RecArea::Panel; panel_btn_ = 0; }
        else if(id>=0&&id<recording_count()) { rec_area_ = RecArea::List; rec_idx_ = id; }
        return;
    }
    if (tab_ == Tab::WhatsOn) { if (id < static_cast<int>(wo_rows_.size())) whats_on_.set_index(id); }
    else if (tab_ == Tab::Guide) {
        if(id>=kChannelHitBase&&id-kChannelHitBase<int(guide_rows_.size())){g_row_=id-kChannelHitBase;g_focus_time_=ctx_.now_epoch();return;}
        if(id<kGuideHitBase)return;
        const int row = (id-kGuideHitBase) / 1000, idx = (id-kGuideHitBase) % 1000;
        if (row < static_cast<int>(guide_rows_.size()) && idx < static_cast<int>(guide_rows_[row].progs.size())) {
            g_row_ = row;
            g_focus_time_ = guide_rows_[row].progs[idx].begins_at;
            if (g_row_ < g_first_row_) g_first_row_ = g_row_;
            if (g_row_ >= g_first_row_ + guide_row_count()) g_first_row_ = g_row_ - guide_row_count() + 1;
        }
    }
}

bool LiveTvScreen::on_pointer_click(int x, int y) {
    const int id = hit_at(x, y);
    if(sheet_!=Sheet::None&&(id<5000||id>=5000+int(sheet_buttons().size())))return true; // modal: dead space swallows the click
    if (sheet_ == Sheet::None && tab_ == Tab::Recordings && !tab_focus_ && id >= 8500 && id < 8505) {  // Recording chips switch on click
        rec_tab_ = static_cast<RecTab>(id - 8500);
        rec_area_ = RecArea::List;
        rec_idx_ = 0;
        return true;
    }
    return Screen::on_pointer_click(x, y);
}

// ------------------------------------------------------------------ drawing
void LiveTvScreen::draw(IRenderer& r) {
    if(preview_select_){
        const auto v=preview_rect;
        r.clear({0,0,0,static_cast<uint8_t>(preview_native_?0:255)});
        r.fill_rect({0,0,v.x,kScreenH},theme::kBg);r.fill_rect({v.x+v.w,0,kScreenW-v.x-v.w,kScreenH},theme::kBg);
        r.fill_rect({v.x,0,v.w,v.y},theme::kBg);r.fill_rect({v.x,v.y+v.h,v.w,kScreenH-v.y-v.h},theme::kBg);
        r.stroke_rect(v,theme::kPanelLight,2);
        r.draw_text("Guide",kMargin,44,48,theme::kText);
        r.draw_text("Now playing",kMargin,120,24,theme::kAccent);
        r.draw_text(preview_title_,kMargin,158,36,theme::kText,Align::Left,1200);
        r.draw_text("Back: playback · OK: watch / details · Green: filters · Yellow: options",kMargin,220,25,theme::kTextDim);
        if(!preview_visible_)r.draw_text("Preview unavailable",v.x+v.w/2,v.y+v.h/2-14,24,theme::kTextDim,Align::Center,v.w-24);
        if(!loaded_)r.draw_text("Loading the guide...",kScreenW/2,500,36,theme::kTextDim,Align::Center);
        else if(!error_.empty())r.draw_text(error_,kScreenW/2,500,30,theme::kTextDim,Align::Center,1500);
        else draw_guide(r);
        if(!status_.empty())r.draw_text(status_,kMargin,kScreenH-35,24,theme::kAccent);
        if(sheet_!=Sheet::None)draw_sheet(r);
        return;
    }
    draw_background(r);
    draw_header(r, "Live TV", live_->name());
    static const char* names[] = {"What's On", "Guide", "Recordings"};
    for (int i = 0; i < 3; ++i) {
        const Rect rc{kMargin + i * 280, kTabY, 260, 60};
        const bool active=static_cast<int>(tab_)==i, focused=tab_focus_&&tab_cursor_==i;
        r.fill_round_rect(rc,12,focused?theme::kText:active?theme::kPanelLight:theme::kPanel);
        r.draw_text(names[i],rc.x+rc.w/2,rc.y+12,30,focused?theme::kAccentText:theme::kText,Align::Center);
        if(active)r.fill_round_rect({rc.x+20,rc.y+rc.h-5,rc.w-40,4},2,theme::kAccent);
        add_hit(rc, 9000 + i);
    }
    if (!loaded_) r.draw_text("Loading the guide...", kScreenW / 2, 500, 38, theme::kTextDim, Align::Center);
    else if (!error_.empty() && tab_ != Tab::Recordings) {
        r.draw_text(error_, kScreenW / 2, 480, 36, theme::kTextDim, Align::Center, 1500);
        if(tab_==Tab::Guide&&(dvrs_.size()>1||other_available_)){Rect rc{700,560,520,70};draw_button(r,rc,"Filters / source",guide_filter_focus_);add_hit(rc,9101);}
    }
    else if (tab_ == Tab::WhatsOn) draw_whats_on(r);
    else if (tab_ == Tab::Guide) draw_guide(r);
    else draw_recordings(r);
    if (!status_.empty()) {
        r.fill_round_rect({kMargin, kScreenH - 90, std::min(1700, r.text_width(status_, 30) + 60), 56}, 28, theme::kPanelLight);
        r.draw_text(status_, kMargin + 30, kScreenH - 78, 30, theme::kText);
    }
    if (sheet_ != Sheet::None) draw_sheet(r);
}

void LiveTvScreen::draw_whats_on(IRenderer& r) {
    const int64_t now = ctx_.now_epoch();
    r.draw_text("On now  " + format_hhmm(now), kScreenW - kMargin, kTabY + 14, 30, theme::kTextDim, Align::Right);
    if (wo_rows_.empty()) { r.draw_text("Nothing is airing right now", kScreenW / 2, 480, 36, theme::kTextDim, Align::Center); return; }
    const int left = (kScreenW - (kWoCols * kWoW + (kWoCols - 1) * kWoGapX)) / 2;
    for (int i = wo_first_row_ * kWoCols; i < std::min(static_cast<int>(wo_rows_.size()), (wo_first_row_ + kWoRows) * kWoCols); ++i) {
        const Row& row = rows_[wo_rows_[i]];
        const plex::Program* p = current_program(row);
        if (!p) continue;
        const Rect rc{left + (i % kWoCols) * (kWoW + kWoGapX), kBodyY + 20 + (i / kWoCols - wo_first_row_) * kWoRowH, kWoW, kWoH};
        const int tex = live_artwork(p->art.empty()?p->thumb:p->art,kWoW*2,kWoH*2);
        const int mins_left = static_cast<int>((p->ends_at - now + 59) / 60);
        const std::string sub = (p->display_subtitle().empty() ? clock_range(*p) : p->display_subtitle()) + "  |  " + std::to_string(mins_left) + " min left";
        draw_wide_card(r, rc, tex, p->display_title(), sub, !tab_focus_ && i == whats_on_.index(), p->progress_at(now));
        const std::string label = (favorites_.contains(row.ch.key)?"* ":"") + row.ch.number + "  " + row.ch.title;
        r.fill_round_rect({rc.x + 10, rc.y + 10, std::min(kWoW - 20, r.text_width(label, 22) + 24), 34}, 17, theme::kOverlay);
        r.draw_text(label, rc.x + 22, rc.y + 14, 22, theme::kText,Align::Left,rc.w-(p->subscription_id.empty()?44:130));
        if (!p->subscription_id.empty()) {
            r.fill_round_rect({rc.x + rc.w - 106, rc.y + 10, 96, 34}, 10, theme::kOverlay);
            r.fill_round_rect({rc.x+rc.w-98,rc.y+22,10,10},5,theme::kRed);r.draw_text("REC", rc.x + rc.w - 48, rc.y + 14, 22, theme::kText, Align::Center);
        }
        add_hit(rc, i);
    }
    const int selected=whats_on_.index();
    if(selected>=0&&selected<int(wo_rows_.size())){
        const auto& row=rows_[wo_rows_[selected]];
        if(const auto* p=current_program(row)){
            const Rect panel{kMargin,785,kScreenW-2*kMargin,250};
            r.fill_round_rect(panel,20,theme::kPanel);r.fill_round_rect({panel.x+8,panel.y+28,5,panel.h-56},2,theme::kAccent);
            const int logo=live_artwork(row.ch.thumb,120,120,120);
            if(logo)r.draw_texture_cover(logo,{panel.x+28,panel.y+28,92,92});
            const int tx=panel.x+(logo?144:28);
            r.draw_text(row.ch.number+"  "+row.ch.title,tx,panel.y+18,25,theme::kTextDim,Align::Left,1200);
            r.draw_text(p->display_title(),tx,panel.y+54,40,theme::kText,Align::Left,1200);
            r.draw_text(clock_range(*p)+"  |  "+std::to_string(p->duration_minutes())+" min",tx,panel.y+109,26,theme::kAccent);
            int yy=panel.y+150;for(const auto& line:wrap_text(r,p->summary,26,panel.w-(tx-panel.x)-40,2)){r.draw_text(line,tx,yy,26,theme::kTextDim);yy+=34;}
        }
    }

}

void LiveTvScreen::draw_guide(IRenderer& r) {
    const int64_t now = ctx_.now_epoch(), view_end = view_start_ + kGuideMinutes * 60;
    const Rect filter_rect=preview_select_?Rect{900,44,460,60}:Rect{980,kTabY,560,60};
    draw_button(r,filter_rect,std::string("Filters: ")+guide_filter_label(guide_filter_),guide_filter_focus_);add_hit(filter_rect,9101);
    const int top = preview_select_?350:kBodyY + 14;
    const int header_y=preview_select_?290:kGuideHeaderY;
    r.draw_text(util::format_day(view_start_), kMargin, header_y + 2, 28, theme::kAccent);
    for (int t = 0; t < kGuideMinutes; t += 30) {
        const int x = kGuideX0 + t * kPxPerMin;
        r.draw_text(format_hhmm(view_start_ + t * 60), x + 6, header_y + 2, 26, theme::kTextDim);
        r.fill_rect({x, header_y + 36, 2, 12}, theme::kBar);
    }
    const plex::Program* sel = guide_selection();
    if(guide_rows_.empty())r.draw_text("No matching guide programs",kScreenW/2,top+130,34,theme::kTextDim,Align::Center);
    for (int row = g_first_row_; row < std::min(static_cast<int>(guide_rows_.size()), g_first_row_ + guide_row_count()); ++row) {
        const int y = top + (row - g_first_row_) * kGuideRowH;
        const Row& rw = guide_rows_[row];
        const bool row_focus = !tab_focus_ && !guide_filter_focus_ && row == g_row_;
        r.fill_round_rect({kMargin, y, kGuideX0 - kMargin - 8, kGuideRowH - 8}, 12, row_focus ? theme::kPanelLight : theme::kPanel);
        const int logo = rw.ch.thumb.empty() ? 0 : live_artwork(rw.ch.thumb,64,64);
        if (logo) r.draw_texture(logo, {kMargin + 10, y + 8, 56, 56});
        const int tx = kMargin + (logo ? 76 : 16);
        r.draw_text((favorites_.contains(rw.ch.key)?"* ":"")+rw.ch.number, tx, y + 6, 28, theme::kAccent, Align::Left, 110);
        r.draw_text(rw.ch.title, tx, y + 42, 22, theme::kTextDim, Align::Left, kGuideX0 - tx - 20);
        if(live_->is_emby()&&rw.progs.empty()){add_hit({kMargin,y,kScreenW-2*kMargin,kGuideRowH-8},kChannelHitBase+row);r.draw_text("No program information",kGuideX0+16,y+25,24,theme::kTextDim);}
        for (size_t i = 0; i < rw.progs.size(); ++i) {
            const plex::Program& p = rw.progs[i];
            if (p.ends_at <= view_start_ || p.begins_at >= view_end) continue;
            const int x1 = kGuideX0 + static_cast<int>((std::max(p.begins_at, view_start_) - view_start_) * kPxPerMin / 60);
            const int x2 = kGuideX0 + static_cast<int>((std::min(p.ends_at, view_end) - view_start_) * kPxPerMin / 60);
            const Rect rc{x1 + 3, y, std::max(14, x2 - x1 - 6), kGuideRowH - 8};
            const bool focused = !tab_focus_ && !guide_filter_focus_ && sel == &p && row == g_row_;
            const bool airing = p.airing_at(now);
            if (focused) r.fill_round_rect({rc.x - 2, rc.y - 2, rc.w + 4, rc.h + 4}, 10, theme::kText);
            r.fill_round_rect(rc, 8, focused ? theme::kPanelLight : (airing ? Color{33, 37, 43, 255} : theme::kPanel));
            const bool rec = !p.subscription_id.empty();
            if (rec) r.fill_round_rect({rc.x, rc.y + 8, 7, rc.h - 16}, 3, theme::kRed);
            if(airing&&rc.w>35){const int track=rc.w-24;r.fill_round_rect({rc.x+12,rc.y+rc.h-7,track,3},1,theme::kBar);const int progress=int(track*std::clamp(double(p.progress_at(now)),0.0,1.0));if(progress>0)r.fill_round_rect({rc.x+12,rc.y+rc.h-7,progress,3},1,theme::kAccent);}
            if(rc.w<55){add_hit(rc,kGuideHitBase+row*1000+static_cast<int>(i));continue;}
            const int pad = rec ? 22 : 14;
            r.draw_text(p.display_title(), rc.x + pad, rc.y + 8, 26, theme::kText, Align::Left, rc.w - pad - 10);
            const std::string line2 = p.display_subtitle().empty() ? format_hhmm(p.begins_at) : p.display_subtitle();
            r.draw_text(line2, rc.x + pad, rc.y + 44, 22, theme::kTextDim, Align::Left, rc.w - pad - 10);
            add_hit(rc, kGuideHitBase+row * 1000 + static_cast<int>(i));
        }
    }
    if (now >= view_start_ && now < view_end) {
        const int x = kGuideX0 + static_cast<int>((now - view_start_) * kPxPerMin / 60);
        r.fill_rect({x, top - 6, 3, guide_row_count() * kGuideRowH + 4}, theme::kAccent);
    }
    // Details of the highlighted airing.
    const int py = top + guide_row_count() * kGuideRowH + 14;
    r.fill_round_rect({kMargin, py, kScreenW - 2 * kMargin, kScreenH - py - 24}, 16, theme::kPanel);
    if (sel) {
        const std::string rec = sel->subscription_id.empty() ? "" : "   |   Recording scheduled";
        const auto art=sel->art.empty()?sel->thumb:sel->art;
        const int preview=live_artwork(art,360,202,360);
        if(preview)r.draw_texture_cover(preview,{kScreenW-kMargin-350,py+15,320,180});
        r.draw_text(sel->display_title(), kMargin + 28, py + 14, 38, theme::kText, Align::Left, 1250);
        std::string meta = (g_row_ < static_cast<int>(guide_rows_.size()) ? guide_rows_[g_row_].ch.number + " " + guide_rows_[g_row_].ch.title + "   |   " : std::string()) +
                           clock_range(*sel) + "   |   " + std::to_string(sel->duration_minutes()) + " min";
        if (!sel->display_subtitle().empty()) meta += "   |   " + sel->display_subtitle();
        r.draw_text(meta + rec, kMargin + 28, py + 62, 24, theme::kTextDim, Align::Left, 1300);
        int y = py + 96;
        for (const auto& l : wrap_text(r, sel->summary, 24, 1300, 3)) { r.draw_text(l, kMargin + 28, y, 24, theme::kText); y += 30; }
        if(!preview)r.draw_text("Program options", kScreenW - kMargin - 28, py + 20, 26, theme::kAccent, Align::Right);
    }
}

std::string LiveTvScreen::channel_label(const std::string& id,const std::string& name) const {
    for(const auto& row:rows_)if((!id.empty()&&(id==row.ch.key||id==row.ch.identifier||id==row.ch.number||id==row.ch.title))||(!name.empty()&&(name==row.ch.title||name==row.ch.number)))return row.ch.number+"  "+row.ch.title;
    return !name.empty()?name:!id.empty()?id:"Channel not specified";
}
std::string LiveTvScreen::rule_channels(const plex::RecordingRule& u) const {
    std::vector<std::string> names;
    auto add=[&](const std::string& id,const std::string& name){if(id.empty()&&name.empty())return;auto v=channel_label(id,name);if(std::find(names.begin(),names.end(),v)==names.end())names.push_back(v);};
    add(u.channel_id,u.channel_name);for(const auto& g:u.upcoming)add(g.channel_id,g.channel_name);
    auto rule_id=[](std::string_view key){constexpr std::string_view prefix="/media/subscriptions/";return key.starts_with(prefix)?key.substr(prefix.size()):key;};
    if(names.empty())for(const auto& row:rows_)for(const auto& p:row.progs)
        if((!p.subscription_id.empty()&&rule_id(p.subscription_id)==rule_id(u.key))||(!p.grandparent_subscription_id.empty()&&rule_id(p.grandparent_subscription_id)==rule_id(u.key)))add(row.ch.key,row.ch.title);
    if(names.empty())return "Channel unavailable";
    std::string out;for(const auto& n:names){if(!out.empty())out+=" · ";out+=n;}return out;
}
void LiveTvScreen::draw_recordings(IRenderer& r) {
    const int64_t now = ctx_.now_epoch();
    const bool up = rec_tab_ != RecTab::Rules && rec_tab_ != RecTab::Completed;
    // Sub-tabs
    const std::string labels[5] = {"Upcoming (" + std::to_string(grabs_.size()) + ")", "Rules (" + std::to_string(rules_.size()) + ")", "Completed ("+std::to_string(completed_.size())+")", "History ("+std::to_string(history_.size())+")", "Calendar"};
    for (int i = 0; i < 5; ++i) {
        const Rect rc{kMargin + i * 300, kBodyY - 6, 280, 54};
        draw_chip(r, rc, labels[i], !tab_focus_ && rec_area_ == RecArea::Chips && static_cast<int>(rec_tab_) == i, static_cast<int>(rec_tab_) == i);
        add_hit(rc, 8500 + i);
    }
    if(rec_tab_==RecTab::Completed){
        if(completed_.empty())r.draw_text("No completed recordings",kScreenW/2,470,34,theme::kTextDim,Align::Center);
        const int first=std::max(0,rec_idx_-5);
        for(int i=first;i<static_cast<int>(completed_.size())&&i<first+7;++i){
            Rect rc{kMargin,kBodyY+64+(i-first)*94, kScreenW-2*kMargin,84};
            const bool focus=!tab_focus_&&rec_area_==RecArea::List&&i==rec_idx_;r.fill_round_rect(rc,12,focus?theme::kPanelLight:theme::kPanel);if(focus)r.fill_round_rect({rc.x+8,rc.y+12,5,rc.h-24},2,theme::kAccent);r.draw_text(completed_[i].pretty_title(),rc.x+28,rc.y+23,32,theme::kText,Align::Left,rc.w-240);r.draw_text("Completed",rc.x+rc.w-28,rc.y+27,24,theme::kTextDim,Align::Right);add_hit(rc,i);
        }return;
    }
    const auto& entries=recording_rows();
    const int n = recording_count();
    if (n == 0) {
        r.draw_text(up ? (rec_tab_==RecTab::Upcoming?"Nothing is scheduled to record":"No recording events") : "No recording rules yet", kScreenW / 2, 470, 36, theme::kTextDim, Align::Center);
        r.draw_text(rec_tab_==RecTab::History||rec_tab_==RecTab::Calendar?"Only events still reported by the server are available.":"Choose a program in the Guide and press OK, then Record.", kScreenW / 2, 530, 28, theme::kTextDim, Align::Center);
        return;
    }
    const int listW = 1060, listX = kMargin, top = kBodyY + 64;
    // --- list (with day headers for upcoming)
    int y = top;
    const int first = std::max(0, rec_idx_ - 5);
    for (int i = first; i < n && y < kScreenH - 110; ++i) {
        if (up) {  // a day header above the first recording of each day
            const std::string day = util::day_label(entries[i].begins_at, now);
            if (i == first || day != util::day_label(entries[i - 1].begins_at, now)) {
                r.draw_text(day, listX + 8, y, 28, theme::kAccent);
                y += 44;
            }
        }
        const Rect rc{listX, y, listW, 82};
        const bool foc = !tab_focus_ && rec_area_ == RecArea::List && i == rec_idx_;
        const bool sel = i == rec_idx_;
        r.fill_round_rect(rc, 12, sel ? theme::kPanelLight : theme::kPanel);
        if(foc)r.fill_round_rect({rc.x+7,rc.y+12,5,rc.h-24},2,theme::kAccent);
        if (up) {
            const auto& g = entries[i];
            r.draw_text(format_hhmm(g.begins_at), rc.x + 22, rc.y + 12, 34, theme::kText);
            r.draw_text(format_hhmm(g.ends_at), rc.x + 22, rc.y + 50, 22, theme::kTextDim);
            r.draw_text(g.title, rc.x + 140, rc.y + 10, 32, theme::kText, Align::Left, 640);
            r.draw_text(g.subtitle, rc.x + 140, rc.y + 48, 24, theme::kTextDim, Align::Left, 640);
            if (g.recording_now()) {
                r.fill_round_rect({rc.x + rc.w - 250, rc.y + 22, 230, 38}, 10, theme::kOverlay);
                r.draw_text("RECORDING " + std::to_string(static_cast<int>(g.percent)) + "%", rc.x + rc.w - 135, rc.y + 27, 22, {255, 255, 255, 255}, Align::Center);
            } else r.draw_text(g.status_label(), rc.x + rc.w - 24, rc.y + 26, 24, theme::kTextDim, Align::Right);
        } else {
            const auto& u = rules_[i];
            r.draw_text(std::to_string(i+1)+". "+u.title, rc.x + 24, rc.y + 10, 32, theme::kText, Align::Left, 700);
            r.draw_text(rule_channels(u)+" · "+u.describe(), rc.x + 24, rc.y + 48, 24, theme::kTextDim, Align::Left, 700);
            const std::string next = u.upcoming.empty() ? "No upcoming" : std::to_string(u.upcoming.size()) + " upcoming";
            r.draw_text(next, rc.x + rc.w - 24, rc.y + 26, 24, u.upcoming.empty() ? theme::kTextDim : theme::kText, Align::Right);
        }
        add_hit(rc, i);
        y += 92;
    }
    // --- detail panel
    const Rect panel{listX + listW + 40, top, kScreenW - kMargin - (listX + listW + 40), kScreenH - top - 70};
    r.fill_round_rect(panel, 18, theme::kPanel);
    add_hit(panel, 8000);
    if (rec_idx_ < 0 || rec_idx_ >= n) return;
    const int px = panel.x + 30, pw = panel.w - 60;
    int py = panel.y + 26;
    std::string button;
    if (up) {
        const auto& g = entries[rec_idx_];
        r.draw_text(g.title, px, py, 38, theme::kText, Align::Left, pw); py += 52;
        if (!g.subtitle.empty()) { r.draw_text(g.subtitle, px, py, 26, theme::kTextDim, Align::Left, pw); py += 40; }
        r.draw_text(util::day_label(g.begins_at, now) + "  " + clock_range_g(g), px, py, 28, theme::kText); py += 44;
        r.draw_text(g.recording_now() ? "Recording now, " + std::to_string(static_cast<int>(g.percent)) + "% done" : g.status_label(), px, py, 26, g.recording_now() ? theme::kRed : theme::kTextDim); py += 44;
        if(!g.reason.empty()){for(const auto& line:wrap_text(r,g.reason,24,pw,3)){r.draw_text(line,px,py,24,theme::kTextDim);py+=32;}}
        if(g.conflicting())button="Resolve conflict";else if(g.can_cancel())button=g.recording_now()?"Stop and delete":"Cancel recording";else if(g.completed()&&std::any_of(completed_.begin(),completed_.end(),[&](const auto& m){return m.rating_key==g.rating_key;}))button="Play recording";
    } else {
        const auto& u = rules_[rec_idx_];
        r.draw_text(u.title, px, py, 38, theme::kText, Align::Left, pw); py += 52;
        r.draw_text(u.describe(), px, py, 26, theme::kTextDim, Align::Left, pw); py += 40;
        r.draw_text(rule_channels(u), px, py, 25, theme::kAccent, Align::Left, pw); py += 36;
        if (!u.library_title.empty()) { r.draw_text("Saved to: " + u.library_title, px, py, 24, theme::kText, Align::Left, pw); py += 36; }
        if (u.storage_total > 0) { r.draw_text("Storage used: " + util::format_bytes(u.storage_total), px, py, 24, theme::kText); py += 36; }
        if (u.created_at > 0) { r.draw_text("Created " + util::format_day(u.created_at), px, py, 24, theme::kTextDim); py += 44; }
        r.draw_text(u.upcoming.empty() ? "No upcoming recordings" : "Upcoming recordings", px, py, 26, theme::kAccent); py += 40;
        for (size_t i = 0; i < u.upcoming.size() && i < 4; ++i) {
            const auto& g = u.upcoming[i];
            r.draw_text(util::day_label(g.begins_at, now) + " " + format_hhmm(g.begins_at) + "   " + (g.subtitle.empty() ? g.title : g.subtitle)+" · "+channel_label(g.channel_id,g.channel_name), px, py, 24, theme::kText, Align::Left, pw);
            py += 34;
        }
        button = "Manage rule";
    }
    if(button.empty())return;
    const Rect bt{px, panel.y + panel.h - 100, std::min(pw, 380), 70};
    draw_button(r, bt, button, !tab_focus_ && rec_area_ == RecArea::Panel);
    add_hit(bt, 8001);
}

void LiveTvScreen::draw_sheet(IRenderer& r) {
    r.fill_rect({0, 0, kScreenW, kScreenH}, {0, 0, 0, 170});
    add_hit({0, 0, kScreenW, kScreenH}, 4999);  // modal backdrop: nothing underneath is clickable
    r.fill_round_rect({kSheetX, kSheetY, kSheetW, kSheetH}, 20, theme::kPanel);
    const int x = kSheetX + 50, w = kSheetW - 100;
    if (sheet_ == Sheet::Busy) {
        r.draw_text("Please wait...", kScreenW / 2, kSheetY + kSheetH / 2 - 24, 44, theme::kText, Align::Center);
        return;
    }
    if(sheet_==Sheet::GroupList||sheet_==Sheet::DvrList||sheet_==Sheet::SourceList){
        r.draw_text(sheet_==Sheet::GroupList?"Channel groups":sheet_==Sheet::SourceList?"TV source":"DVR source",x,kSheetY+28,40,theme::kText);
        r.draw_text(sheet_==Sheet::GroupList?sheet_chan_.number+"  "+sheet_chan_.title:sheet_==Sheet::SourceList?"Choose a media server":"Choose a DVR lineup",x,kSheetY+84,26,theme::kTextDim,Align::Left,w);
        auto btns=sheet_buttons();int first=std::max(0,sheet_btn_-4);for(int i=first;i<std::min(first+5,int(btns.size()));++i){Rect rc{x,kSheetY+140+(i-first)*74,w,64};draw_button(r,rc,btns[i].first,i==sheet_btn_);add_hit(rc,5000+i);}return;
    }
    if(sheet_==Sheet::GuideFilters||sheet_==Sheet::FavoriteList||sheet_==Sheet::FavoriteMove){
        r.draw_text(sheet_==Sheet::GuideFilters?"Guide filters":sheet_==Sheet::FavoriteList?"Reorder favorites":"Move favorite",x,kSheetY+28,40,theme::kText);
        r.draw_text(sheet_==Sheet::GuideFilters?"Choose a filter · Green opens filters":sheet_==Sheet::FavoriteList?(available_favorites().empty()?"No favorites in this guide. Add channels from program options.":"Choose a channel to move"):channel_label(favorite_edit_,""),x,kSheetY+84,26,theme::kTextDim,Align::Left,w);
        auto btns=sheet_buttons();int first=std::max(0,sheet_btn_-4);for(int i=first;i<std::min(first+5,int(btns.size()));++i){Rect rc{x,kSheetY+140+(i-first)*74,w,64};draw_button(r,rc,btns[i].first,i==sheet_btn_);add_hit(rc,5000+i);}
        if(btns.size()>5)r.draw_text(std::to_string(sheet_btn_+1)+" / "+std::to_string(btns.size()),x+w,kSheetY+kSheetH-40,22,theme::kTextDim,Align::Right);
        return;
    }
    if(sheet_==Sheet::Options||sheet_==Sheet::RuleActions||sheet_==Sheet::Conflict){
        r.draw_text(sheet_==Sheet::Options?"Recording options":sheet_==Sheet::Conflict?"Recording conflict":"Manage recording rule",x,kSheetY+28,40,theme::kText);
        r.draw_text(sheet_==Sheet::Options?"Left / Right or OK to change · Back to cancel":sheet_==Sheet::Conflict?action_grab_.title:action_rule_.title,x,kSheetY+84,26,theme::kTextDim,Align::Left,w);
        if(sheet_==Sheet::Options&&sheet_btn_>=0&&sheet_btn_<int(draft_record_.options.size()))r.draw_text(draft_record_.options[sheet_btn_].summary,x,kSheetY+115,20,theme::kTextDim,Align::Left,w);
        auto btns=sheet_buttons();int first=std::max(0,sheet_btn_-4);for(int i=first;i<std::min(first+5,int(btns.size()));++i){Rect rc{x,kSheetY+140+(i-first)*74,w,64};draw_button(r,rc,btns[i].first,i==sheet_btn_);add_hit(rc,5000+i);}return;
    }
    if (sheet_ == Sheet::Confirm) {
        int cy = kSheetY + 70;
        for (const auto& l : wrap_text(r, confirm_text_, 40, w, 3)) { r.draw_text(l, x, cy, 40, theme::kText); cy += 54; }
    } else {
        r.draw_text(sheet_prog_.display_title(), x, kSheetY + 36, 46, theme::kText, Align::Left, w);
        const std::string sub = sheet_prog_.display_subtitle();
        r.draw_text(sheet_chan_.number + " " + sheet_chan_.title + (sheet_prog_.ends_at>sheet_prog_.begins_at?"   "+clock_range(sheet_prog_):"") + (sub.empty() ? "" : "   " + sub), x, kSheetY + 100, 28, theme::kTextDim, Align::Left, w);
        int y = kSheetY + 156;
        for (const auto& l : wrap_text(r, sheet_prog_.summary, 28, w, 4)) { r.draw_text(l, x, y, 28, theme::kText); y += 38; }
        if (sheet_ == Sheet::StartChoice) r.draw_text("This channel has been buffering. Start from the beginning?", x, kSheetY + 330, 30, theme::kAccent, Align::Left, w);
        if (sheet_ == Sheet::Record) r.draw_text("How do you want to record this?", x, kSheetY + 330, 30, theme::kAccent, Align::Left, w);
    }
    const auto btns = sheet_buttons();
    if(sheet_==Sheet::Destination){
        r.fill_round_rect({kSheetX,kSheetY,kSheetW,kSheetH},20,theme::kPanel);
        r.draw_text("Recording destination",x,kSheetY+32,42,theme::kText);
        r.draw_text("Choose the Plex library to save this recording into",x,kSheetY+92,28,theme::kTextDim);
        const int first=std::max(0,sheet_btn_-4);
        for(int i=first;i<std::min<int>(first+5,btns.size());++i){Rect rc{x,kSheetY+145+(i-first)*74,w,64};draw_button(r,rc,btns[i].first,i==sheet_btn_);add_hit(rc,5000+i);}return;
    }
    if(sheet_==Sheet::Details){
        const int bw=(w-32)/3;
        for(size_t i=0;i<btns.size();++i){Rect rc{x+int(i%3)*(bw+16),kSheetY+kSheetH-160+int(i/3)*68,bw,60};draw_button(r,rc,btns[i].first,int(i)==sheet_btn_);add_hit(rc,5000+int(i));}return;
    }
    int bx = x;
    for (size_t i = 0; i < btns.size(); ++i) {
        const int bw = std::max(220, r.text_width(btns[i].first, 32) + 80);
        const Rect rc{bx, kSheetY + kSheetH - 120, bw, 76};
        draw_button(r, rc, btns[i].first, static_cast<int>(i) == sheet_btn_);
        add_hit(rc, 5000 + static_cast<int>(i));
        bx += bw + 24;
    }
}

}  // namespace screens
