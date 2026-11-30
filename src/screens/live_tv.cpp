#include <algorithm>

#include "screens/screens.h"
#include "app/glasshouse.h"
#include "ui/widgets.h"
#include "util/log.h"
#include "util/strutil.h"

namespace screens {
using namespace ui;
using util::format_hhmm;

namespace {
constexpr int kTabY = 120, kBodyY = 230;
constexpr int kGuideHitBase=20000;
constexpr int kGuideX0 = 360, kGuideRowH = 90, kPxPerMin = 8, kGuideMinutes = 180, kGuideHeaderY = 184;
constexpr int kWoW = 400, kWoH = 225, kWoGapX = 40, kWoRowH = 260, kWoRows = 2;
constexpr int kSheetX = 330, kSheetY = 260, kSheetW = 1260, kSheetH = 560;

struct LiveLoad {
    bool ok = false;
    std::string error, dvr_key;
    std::vector<plex::EpgProvider> providers;
    std::vector<plex::Channel> channels;
    std::vector<plex::Program> programs;
};

int64_t floor30(int64_t t) { return t - (t % 1800); }
std::string clock_range(const plex::Program& p) { return format_hhmm(p.begins_at) + " - " + format_hhmm(p.ends_at); }
std::string clock_range_g(const plex::Grab& g) { return format_hhmm(g.begins_at) + " - " + format_hhmm(g.ends_at); }
}  // namespace

// ------------------------------------------------------------------ loading
void LiveTvScreen::load() {
    favorites_.load(ctx_.storage, ctx_.auth.server_id, ctx_.auth.profile_uuid);
    auto srv = ctx_.server;
    const int64_t now = ctx_.now_epoch();
    ctx_.exec.async<LiveLoad>(
        [srv, now] {
            LiveLoad r;
            auto dvrs = srv->dvrs();
            if (!dvrs) { r.error = dvrs.error; return r; }
            if (dvrs->empty()) { r.error = "No DVR is set up on this Plex server"; return r; }
            const plex::Dvr dvr = dvrs->front();
            r.dvr_key = dvr.key;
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
        [this](LiveLoad r) {
            loaded_ = true;
            if (!r.ok) { auto_live_=false;error_ = r.error; WLOG_W("live tv: %s", r.error.c_str()); return; }
            error_.clear();
            dvr_key_ = r.dvr_key;
            providers_ = r.providers;
            rows_.clear();
            for (const auto& c : r.channels) {
                Row row{c, {}};
                for (const auto& p : r.programs)
                    if (p.channel_id == c.identifier || p.channel_id == c.key) row.progs.push_back(p);
                if (row.progs.empty()) continue;
                std::sort(row.progs.begin(), row.progs.end(), [](const plex::Program& a, const plex::Program& b) { return a.begins_at < b.begins_at; });
                rows_.push_back(std::move(row));
            }
            std::stable_partition(rows_.begin(), rows_.end(), [this](const Row& row){ return favorites_.contains(row.ch.key); });
            g_row_ = std::clamp(g_row_, 0, std::max(0, static_cast<int>(rows_.size()) - 1));
            g_first_row_ = std::clamp(g_first_row_, 0, g_row_);
            if(preview_select_){auto it=std::find_if(rows_.begin(),rows_.end(),[this](const Row& row){return row.ch.key==preview_channel_;});if(it!=rows_.end()){g_row_=int(it-rows_.begin());g_first_row_=std::max(0,g_row_-1);}}
            const int64_t now = ctx_.now_epoch();
            if (view_start_ == 0) { view_start_ = floor30(now); g_focus_time_ = now; }
            WLOG_I("live tv: %d channels with guide data", static_cast<int>(rows_.size()));
            if(auto_live_)glasshouse_live();
        },
        life_);
}

void LiveTvScreen::load_recordings() {
    auto srv = ctx_.server;
    struct Rec { std::vector<plex::Grab> grabs; std::vector<plex::RecordingRule> rules; std::vector<plex::MediaItem> completed; };
    ctx_.exec.async<Rec>(
        [srv] {
            Rec r;
            if (auto g = srv->scheduled_recordings()) r.grabs = *g;
            if (auto u = srv->recording_rules()) r.rules = *u;
            if(auto c=srv->completed_recordings(r.rules,r.grabs))r.completed=std::move(*c);
            return r;
        },
        [this](Rec r) {
            completed_=std::move(r.completed);
            grabs_ = std::move(r.grabs);
            rules_ = std::move(r.rules);
            rec_idx_ = std::min(rec_idx_, std::max(0, static_cast<int>(rec_tab_==RecTab::Completed?completed_.size():rec_tab_==RecTab::Upcoming?grabs_.size():rules_.size()) - 1));
        },
        life_);
}

const plex::Program* LiveTvScreen::current_program(const Row& r) const {
    const int64_t now = ctx_.now_epoch();
    for (const auto& p : r.progs) if (p.airing_at(now)) return &p;
    return nullptr;
}

const plex::Program* LiveTvScreen::guide_selection() const {
    if (g_row_ < 0 || g_row_ >= static_cast<int>(rows_.size())) return nullptr;
    const auto& progs = rows_[g_row_].progs;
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
    if (dy) { g_row_ = std::clamp(g_row_ + dy, 0, std::max(0, static_cast<int>(rows_.size()) - 1)); }
    if (dx) {
        const plex::Program* sel = guide_selection();
        if (sel) {
            const auto& progs = rows_[g_row_].progs;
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
void LiveTvScreen::open_sheet(const plex::Program& p, const plex::Channel& c) {
    if(preview_select_){if(p.airing_at(ctx_.now_epoch()))preview_select_(c,p);else{status_="This program is not airing now";status_ms_=4000;}return;}
    sheet_prog_ = p;
    sheet_chan_ = c;
    sheet_ = Sheet::Details;
    sheet_btn_ = 0;
    status_.clear();
}

std::vector<std::pair<std::string, int>> LiveTvScreen::sheet_buttons() const {
    std::vector<std::pair<std::string, int>> b;
    if (sheet_ == Sheet::Details) {
        if (sheet_prog_.airing_at(ctx_.now_epoch())) b.push_back({"Watch live", 1});
        if (sheet_prog_.subscription_id.empty()) b.push_back({"Record", 2});
        else b.push_back({"Remove recording", 3});
        if(favorites_.enabled() && !sheet_chan_.key.empty()) b.push_back({favorites_.contains(sheet_chan_.key)?"Unfavorite":"Favorite", 4});
    } else if (sheet_ == Sheet::StartChoice) {
        b.push_back({"Watch from start (" + std::to_string(start_.minutes_ago) + " min ago)", 10});
        b.push_back({"Watch live", 11});
    } else if (sheet_ == Sheet::Record) {
        for (size_t i = 0; i < templates_.size(); ++i)
            b.push_back({templates_[i].title.empty() ? (templates_[i].type == 2 ? "Record series" : "Record this airing") : templates_[i].title, 20 + static_cast<int>(i)});
    } else if (sheet_ == Sheet::Destination) {
        for(size_t i=0;i<record_targets_.size();++i)b.push_back({record_targets_[i].second,100+static_cast<int>(i)});
    } else if (sheet_ == Sheet::Confirm) {
        b.push_back({"Yes", 30});
        b.push_back({"No", 31});
    }
    return b;
}

void LiveTvScreen::release_tune() {
    if (!tune_) return;  // a tuned session left unused must be released, or the tuner stays busy
    auto srv = ctx_.server;
    const plex::TuneResult t = *tune_;
    ctx_.exec.submit([srv, t] { srv->live_timeline(t, "stopped", 0, 0); });
    tune_.reset();
}

void LiveTvScreen::open_player(std::optional<int> offset) {
    if (!tune_) return;
    plex::TuneResult t = *tune_;
    tune_.reset();  // the player owns the session from here on
    sheet_ = Sheet::None;
    std::vector<std::pair<plex::Channel,plex::Program>> channels;
    for(const auto& row:rows_)if(auto p=current_program(row))channels.emplace_back(row.ch,*p);
    ctx_.nav.push(std::make_unique<LivePlayerScreen>(ctx_, std::move(t), sheet_prog_, sheet_chan_, offset,dvr_key_,std::move(channels)));
}

bool LiveTvScreen::glasshouse_live(){
    if(sheet_!=Sheet::None)return false;
    if(!loaded_){auto_live_=true;return true;}
    auto_live_=false;
    auto saved=app::last_live_channel(ctx_.storage,ctx_.auth);
    auto it=std::find_if(rows_.begin(),rows_.end(),[&](const Row& row){return row.ch.key==saved&&current_program(row);});
    if(it==rows_.end()){status_="No last-watched channel is available";status_ms_=6000;return false;}
    if(!ctx_.player.available()||!ctx_.player.supports_hls()){status_="Live playback is unavailable";status_ms_=6000;return false;}
    sheet_chan_=it->ch;sheet_prog_=*current_program(*it);auto_live_=true;tune_and_watch();return true;
}
void LiveTvScreen::tune_and_watch() {
    if(!ctx_.settings.allow_server_transcoding){status_="Live TV requires server streaming; enable server side transcoding";status_ms_=6000;return;}
    if (!ctx_.player.available()) { status_ = "Native video playback is not available in this build"; status_ms_ = 6000; return; }
    if(!ctx_.player.supports_hls()){status_="Live TV/HLS is not supported by this native playback build";status_ms_=6000;return;}
    sheet_ = Sheet::Busy;
    status_.clear();
    auto srv = ctx_.server;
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
    auto srv = ctx_.server;
    const std::string guid = sheet_prog_.guid;
    using Options=std::pair<util::Result<std::vector<plex::RuleTemplate>>,util::Result<std::vector<plex::Library>>>;
    ctx_.exec.async<Options>(
        [srv, guid] { auto t=srv->recording_templates(guid); auto l=srv->libraries(); return Options{std::move(t),std::move(l)}; },
        [this](Options options) {
            if(sheet_!=Sheet::Busy)return;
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
    if(record_targets_.empty()){submit_record(t);return;}
    sheet_=Sheet::Destination;sheet_btn_=0;
}
void LiveTvScreen::submit_record(plex::RuleTemplate t) {
    sheet_ = Sheet::Busy;
    auto srv = ctx_.server;
    ctx_.exec.async<util::Result<bool>>(
        [srv, t] { return srv->create_recording(t); },
        [this](util::Result<bool> r) {
            sheet_ = Sheet::None;
            status_ = r ? "Recording scheduled" : "Could not schedule: " + r.error;
            status_ms_ = 5000;
            if (r) { load(); load_recordings(); }
        },
        life_);
}

void LiveTvScreen::remove_recording() {
    sheet_ = Sheet::Busy;
    auto srv = ctx_.server;
    const std::string key = sheet_prog_.subscription_id;
    ctx_.exec.async<util::Result<bool>>(
        [srv, key] { return srv->delete_recording_rule(key); },
        [this](util::Result<bool> r) {
            sheet_ = Sheet::None;
            status_ = r ? "Recording removed" : "Could not remove: " + r.error;
            status_ms_ = 5000;
            if (r) { load(); load_recordings(); }
        },
        life_);
}

void LiveTvScreen::sheet_key(Key k) {
    if (sheet_ == Sheet::Busy) {
        if (k == Key::Back) {sheet_ = Sheet::None;++tune_generation_;auto_live_=false;}  // abandon; a tune that completes later is released
        return;
    }
    const auto btns = sheet_buttons();
    if (k == Key::Back) {
        if (sheet_ == Sheet::StartChoice) release_tune();
        if(sheet_==Sheet::Destination){sheet_=Sheet::Record;sheet_btn_=record_template_;return;}
        sheet_ = (sheet_ == Sheet::Record || sheet_ == Sheet::StartChoice) ? Sheet::Details : Sheet::None;
        sheet_btn_ = 0;
        return;
    }
    if(sheet_==Sheet::Destination && (k==Key::Up||k==Key::Down))k=k==Key::Up?Key::Left:Key::Right;
    if (k == Key::Left) sheet_btn_ = std::max(0, sheet_btn_ - 1);
    else if (k == Key::Right) sheet_btn_ = std::min(static_cast<int>(btns.size()) - 1, sheet_btn_ + 1);
    else if (k == Key::Ok && sheet_btn_ < static_cast<int>(btns.size())) {
        switch (btns[sheet_btn_].second) {
            case 1: tune_and_watch(); break;
            case 2: begin_record(); break;
            case 3: remove_recording(); break;
            case 4: {
                const bool ok=favorites_.toggle(ctx_.storage,sheet_chan_.key);
                status_=!ok?"Could not save favorite":favorites_.contains(sheet_chan_.key)?"Channel added to favorites":"Channel removed from favorites";
                status_ms_=5000; break;
            }
            case 10: open_player(start_.offset_seconds); break;
            case 11: open_player(std::nullopt); break;
            case 30: { auto f = confirm_yes_; sheet_ = Sheet::None; if (f) f(); break; }
            case 31: sheet_ = Sheet::None; break;
            default: if(sheet_==Sheet::Destination){auto t=templates_[record_template_];int target=record_targets_[sheet_btn_].first;if(target!=t.target_section)t.target_location=0;t.target_section=target;submit_record(std::move(t));break;} if (btns[sheet_btn_].second >= 20 && btns[sheet_btn_].second < 30) do_record(btns[sheet_btn_].second - 20); break;
        }
    }
}

// ------------------------------------------------------------------ input
void LiveTvScreen::ask_cancel_grab(const plex::Grab& g) {
    auto srv = ctx_.server;
    confirm_text_ = (g.recording_now() ? "Stop and delete the recording of " : "Cancel the recording of ") + g.title + "?";
    confirm_yes_ = [this, srv, g] {
        ctx_.exec.async<util::Result<bool>>([srv, g] { return srv->cancel_grab(g.id); },
            [this](util::Result<bool> r) { status_ = r ? "Recording cancelled" : "Could not cancel: " + r.error; status_ms_ = 5000; load_recordings(); }, life_);
    };
    sheet_ = Sheet::Confirm;
    sheet_btn_ = 1;  // default to "No"
}

void LiveTvScreen::ask_delete_rule(const plex::RecordingRule& u) {
    auto srv = ctx_.server;
    confirm_text_ = "Delete the recording rule for " + u.title + "? Its scheduled recordings will be removed too.";
    confirm_yes_ = [this, srv, u] {
        ctx_.exec.async<util::Result<bool>>([srv, u] { return srv->delete_recording_rule(u.key); },
            [this](util::Result<bool> r) { status_ = r ? "Rule deleted" : "Could not delete: " + r.error; status_ms_ = 5000; load_recordings(); load(); }, life_);
    };
    sheet_ = Sheet::Confirm;
    sheet_btn_ = 1;
}

void LiveTvScreen::recordings_key(Key k) {
    const bool up = rec_tab_ == RecTab::Upcoming;
    const bool done=rec_tab_==RecTab::Completed;
    const int n = done?static_cast<int>(completed_.size()):up ? static_cast<int>(grabs_.size()) : static_cast<int>(rules_.size());
    if (rec_area_ == RecArea::Chips) {
        if (k == Key::Left) {rec_tab_=static_cast<RecTab>(std::max(0,static_cast<int>(rec_tab_)-1));rec_idx_=0;}
        else if (k == Key::Right) {rec_tab_=static_cast<RecTab>(std::min(2,static_cast<int>(rec_tab_)+1));rec_idx_=0;}
        else if (k == Key::Up) tab_focus_ = true, tab_cursor_ = static_cast<int>(tab_);
        else if (k == Key::Down || k == Key::Ok) { rec_area_ = RecArea::List; rec_idx_ = 0; }
        return;
    }
    if(done){
        if(k==Key::Up){if(rec_idx_==0)rec_area_=RecArea::Chips;else --rec_idx_;}
        else if(k==Key::Down)rec_idx_=std::min(rec_idx_+1,std::max(0,n-1));
        else if(k==Key::Ok&&rec_idx_>=0&&rec_idx_<n)ctx_.nav.push(std::make_unique<PlayerScreen>(ctx_,completed_[rec_idx_],completed_[rec_idx_].view_offset_ms));
        else if(k==Key::Left)rec_area_=RecArea::Chips;
        return;
    }
    if (rec_area_ == RecArea::Panel) {
        if (k == Key::Left || k == Key::Back) { rec_area_ = RecArea::List; return; }
        if (k == Key::Ok && n > 0 && rec_idx_ < n) {
            if (up) ask_cancel_grab(grabs_[rec_idx_]); else ask_delete_rule(rules_[rec_idx_]);
        }
        return;
    }
    if (k == Key::Up) { if (rec_idx_ == 0) rec_area_ = RecArea::Chips; else --rec_idx_; }
    else if (k == Key::Down) rec_idx_ = std::min(rec_idx_ + 1, std::max(0, n - 1));
    else if (k == Key::Right || k == Key::Ok) { if (n > 0) { rec_area_ = RecArea::Panel; panel_btn_ = 0; } }
    else if (k == Key::Left) { rec_tab_ = RecTab::Upcoming; rec_idx_ = 0; }
}

void LiveTvScreen::on_key(Key k) {
    if(preview_select_&&(k==Key::Back||k==Key::Guide))return;
    if (sheet_ != Sheet::None) { sheet_key(k); return; }
    if (k == Key::Back) {
        auto_live_=false;
        if (tab_ == Tab::Recordings && !tab_focus_ && rec_area_ == RecArea::Panel) { rec_area_ = RecArea::List; return; }
        ctx_.nav.pop();
        return;
    }
    if (tab_focus_) {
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
            else if (k == Key::Up) guide_move(0, -1);
            else if (k == Key::Down) guide_move(0, 1);
            else if (k == Key::Left) guide_move(-1, 0);
            else if (k == Key::Right) guide_move(1, 0);
            else if (k == Key::Forward) { view_start_ += 5400; g_focus_time_ += 5400; }   // page by 90 minutes
            else if (k == Key::Rewind) { view_start_ -= 5400; g_focus_time_ -= 5400; }
            else if (k == Key::Ok) { if (const plex::Program* p = guide_selection()) open_sheet(*p, rows_[g_row_].ch); }
            break;
        case Tab::Recordings: recordings_key(k); break;
    }
}

void LiveTvScreen::focus_hit(int id) {
    if (sheet_ != Sheet::None) { if (id >= 5000) sheet_btn_ = id - 5000; return; }
    if(preview_select_&&id<0)return;
    if (id >= 9000 && id < 9100) { tab_focus_ = true; tab_cursor_ = id - 9000; return; }  // hover only highlights; click (OK) switches
    tab_focus_ = false;
    if (tab_ == Tab::Recordings) {
        if (id >= 8500 && id < 8503) { rec_area_ = RecArea::Chips; rec_tab_ = static_cast<RecTab>(id - 8500); }
        else if (id >= 8000) { rec_area_ = RecArea::Panel; panel_btn_ = 0; }
        else { rec_area_ = RecArea::List; rec_idx_ = id; }
        return;
    }
    if (tab_ == Tab::WhatsOn) { if (id < static_cast<int>(wo_rows_.size())) whats_on_.set_index(id); }
    else if (tab_ == Tab::Guide) {
        if(id<kGuideHitBase)return;
        const int row = (id-kGuideHitBase) / 1000, idx = (id-kGuideHitBase) % 1000;
        if (row < static_cast<int>(rows_.size()) && idx < static_cast<int>(rows_[row].progs.size())) {
            g_row_ = row;
            g_focus_time_ = rows_[row].progs[idx].begins_at;
            if (g_row_ < g_first_row_) g_first_row_ = g_row_;
            if (g_row_ >= g_first_row_ + guide_row_count()) g_first_row_ = g_row_ - guide_row_count() + 1;
        }
    }
}

bool LiveTvScreen::on_pointer_click(int x, int y) {
    if (sheet_ != Sheet::None && hit_at(x, y) < 5000) return true;  // modal: dead space swallows the click
    const int id = hit_at(x, y);
    if (sheet_ == Sheet::None && tab_ == Tab::Recordings && !tab_focus_ && id >= 8500 && id < 8503) {  // Recording chips switch on click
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
        r.draw_text("Back: return to playback   ·   OK: watch channel",kMargin,220,25,theme::kTextDim);
        if(!preview_visible_)r.draw_text("Preview unavailable",v.x+v.w/2,v.y+v.h/2-14,24,theme::kTextDim,Align::Center,v.w-24);
        if(!loaded_)r.draw_text("Loading the guide...",kScreenW/2,500,36,theme::kTextDim,Align::Center);
        else if(!error_.empty())r.draw_text(error_,kScreenW/2,500,30,theme::kTextDim,Align::Center,1500);
        else draw_guide(r);
        if(!status_.empty())r.draw_text(status_,kMargin,kScreenH-35,24,theme::kAccent);
        return;
    }
    draw_background(r);
    draw_header(r, "Live TV", ctx_.server ? ctx_.server->name() : std::string());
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
    else if (!error_.empty() && tab_ != Tab::Recordings) r.draw_text(error_, kScreenW / 2, 480, 36, theme::kTextDim, Align::Center, 1500);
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
        const int tex = ctx_.images.get(ctx_.server->image_url(p->art.empty() ? p->thumb : p->art, kWoW*2, kWoH*2));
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
            const int logo=ctx_.images.get(ctx_.server->image_url(row.ch.thumb,120,120),120);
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
    const int top = preview_select_?350:kBodyY + 14;
    const int header_y=preview_select_?290:kGuideHeaderY;
    r.draw_text(util::format_day(view_start_), kMargin, header_y + 2, 28, theme::kAccent);
    for (int t = 0; t < kGuideMinutes; t += 30) {
        const int x = kGuideX0 + t * kPxPerMin;
        r.draw_text(format_hhmm(view_start_ + t * 60), x + 6, header_y + 2, 26, theme::kTextDim);
        r.fill_rect({x, header_y + 36, 2, 12}, theme::kBar);
    }
    const plex::Program* sel = guide_selection();
    for (int row = g_first_row_; row < std::min(static_cast<int>(rows_.size()), g_first_row_ + guide_row_count()); ++row) {
        const int y = top + (row - g_first_row_) * kGuideRowH;
        const Row& rw = rows_[row];
        const bool row_focus = !tab_focus_ && row == g_row_;
        r.fill_round_rect({kMargin, y, kGuideX0 - kMargin - 8, kGuideRowH - 8}, 12, row_focus ? theme::kPanelLight : theme::kPanel);
        const int logo = rw.ch.thumb.empty() ? 0 : ctx_.images.get(ctx_.server->image_url(rw.ch.thumb, 64, 64));
        if (logo) r.draw_texture(logo, {kMargin + 10, y + 8, 56, 56});
        const int tx = kMargin + (logo ? 76 : 16);
        r.draw_text((favorites_.contains(rw.ch.key)?"* ":"")+rw.ch.number, tx, y + 6, 28, theme::kAccent, Align::Left, 110);
        r.draw_text(rw.ch.title, tx, y + 42, 22, theme::kTextDim, Align::Left, kGuideX0 - tx - 20);
        for (size_t i = 0; i < rw.progs.size(); ++i) {
            const plex::Program& p = rw.progs[i];
            if (p.ends_at <= view_start_ || p.begins_at >= view_end) continue;
            const int x1 = kGuideX0 + static_cast<int>((std::max(p.begins_at, view_start_) - view_start_) * kPxPerMin / 60);
            const int x2 = kGuideX0 + static_cast<int>((std::min(p.ends_at, view_end) - view_start_) * kPxPerMin / 60);
            const Rect rc{x1 + 3, y, std::max(14, x2 - x1 - 6), kGuideRowH - 8};
            const bool focused = !tab_focus_ && sel == &p && row == g_row_;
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
        const int preview=ctx_.images.get(ctx_.server->image_url(art,360,202),360);
        if(preview)r.draw_texture_cover(preview,{kScreenW-kMargin-350,py+15,320,180});
        r.draw_text(sel->display_title(), kMargin + 28, py + 14, 38, theme::kText, Align::Left, 1250);
        std::string meta = (g_row_ < static_cast<int>(rows_.size()) ? rows_[g_row_].ch.number + " " + rows_[g_row_].ch.title + "   |   " : std::string()) +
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
    const bool up = rec_tab_ == RecTab::Upcoming;
    // Sub-tabs
    const std::string labels[3] = {"Upcoming (" + std::to_string(grabs_.size()) + ")", "Rules (" + std::to_string(rules_.size()) + ")", "Completed ("+std::to_string(completed_.size())+")"};
    for (int i = 0; i < 3; ++i) {
        const Rect rc{kMargin + i * 300, kBodyY - 6, 280, 54};
        draw_chip(r, rc, labels[i], !tab_focus_ && rec_area_ == RecArea::Chips && static_cast<int>(rec_tab_) == i, static_cast<int>(rec_tab_) == i);
        add_hit(rc, 8500 + i);
    }
    if(rec_tab_==RecTab::Completed){
        if(completed_.empty())r.draw_text("No completed recordings reported by Plex",kScreenW/2,470,34,theme::kTextDim,Align::Center);
        const int first=std::max(0,rec_idx_-5);
        for(int i=first;i<static_cast<int>(completed_.size())&&i<first+7;++i){
            Rect rc{kMargin,kBodyY+64+(i-first)*94, kScreenW-2*kMargin,84};
            const bool focus=!tab_focus_&&rec_area_==RecArea::List&&i==rec_idx_;r.fill_round_rect(rc,12,focus?theme::kPanelLight:theme::kPanel);if(focus)r.fill_round_rect({rc.x+8,rc.y+12,5,rc.h-24},2,theme::kAccent);r.draw_text(completed_[i].pretty_title(),rc.x+28,rc.y+23,32,theme::kText,Align::Left,rc.w-240);r.draw_text("Completed",rc.x+rc.w-28,rc.y+27,24,theme::kTextDim,Align::Right);add_hit(rc,i);
        }return;
    }
    const int n = up ? static_cast<int>(grabs_.size()) : static_cast<int>(rules_.size());
    if (n == 0) {
        r.draw_text(up ? "Nothing is scheduled to record" : "No recording rules yet", kScreenW / 2, 470, 36, theme::kTextDim, Align::Center);
        r.draw_text("Choose a program in the Guide and press OK, then Record.", kScreenW / 2, 530, 28, theme::kTextDim, Align::Center);
        return;
    }
    const int listW = 1060, listX = kMargin, top = kBodyY + 64;
    // --- list (with day headers for upcoming)
    int y = top;
    const int first = std::max(0, rec_idx_ - 5);
    for (int i = first; i < n && y < kScreenH - 110; ++i) {
        if (up) {  // a day header above the first recording of each day
            const std::string day = util::day_label(grabs_[i].begins_at, now);
            if (i == first || day != util::day_label(grabs_[i - 1].begins_at, now)) {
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
            const auto& g = grabs_[i];
            r.draw_text(format_hhmm(g.begins_at), rc.x + 22, rc.y + 12, 34, theme::kText);
            r.draw_text(format_hhmm(g.ends_at), rc.x + 22, rc.y + 50, 22, theme::kTextDim);
            r.draw_text(g.title, rc.x + 140, rc.y + 10, 32, theme::kText, Align::Left, 640);
            r.draw_text(g.subtitle, rc.x + 140, rc.y + 48, 24, theme::kTextDim, Align::Left, 640);
            if (g.recording_now()) {
                r.fill_round_rect({rc.x + rc.w - 250, rc.y + 22, 230, 38}, 10, theme::kOverlay);
                r.draw_text("RECORDING " + std::to_string(static_cast<int>(g.percent)) + "%", rc.x + rc.w - 135, rc.y + 27, 22, {255, 255, 255, 255}, Align::Center);
            } else r.draw_text("Scheduled", rc.x + rc.w - 24, rc.y + 26, 24, theme::kTextDim, Align::Right);
        } else {
            const auto& u = rules_[i];
            r.draw_text(u.title, rc.x + 24, rc.y + 10, 32, theme::kText, Align::Left, 700);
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
    if (rec_idx_ >= n) return;
    const int px = panel.x + 30, pw = panel.w - 60;
    int py = panel.y + 26;
    std::string button;
    if (up) {
        const auto& g = grabs_[rec_idx_];
        r.draw_text(g.title, px, py, 38, theme::kText, Align::Left, pw); py += 52;
        if (!g.subtitle.empty()) { r.draw_text(g.subtitle, px, py, 26, theme::kTextDim, Align::Left, pw); py += 40; }
        r.draw_text(util::day_label(g.begins_at, now) + "  " + clock_range_g(g), px, py, 28, theme::kText); py += 44;
        r.draw_text(g.recording_now() ? "Recording now, " + std::to_string(static_cast<int>(g.percent)) + "% done" : "Scheduled", px, py, 26, g.recording_now() ? theme::kRed : theme::kTextDim); py += 44;
        button = g.recording_now() ? "Stop and delete" : "Cancel recording";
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
        button = "Delete rule";
    }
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
    if (sheet_ == Sheet::Confirm) {
        int cy = kSheetY + 70;
        for (const auto& l : wrap_text(r, confirm_text_, 40, w, 3)) { r.draw_text(l, x, cy, 40, theme::kText); cy += 54; }
    } else {
        r.draw_text(sheet_prog_.display_title(), x, kSheetY + 36, 46, theme::kText, Align::Left, w);
        const std::string sub = sheet_prog_.display_subtitle();
        r.draw_text(sheet_chan_.number + " " + sheet_chan_.title + "   " + clock_range(sheet_prog_) + (sub.empty() ? "" : "   " + sub), x, kSheetY + 100, 28, theme::kTextDim, Align::Left, w);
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
