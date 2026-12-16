#include "app/server_quality.h"
#include "app/quality_display.h"
#include <algorithm>
#include <cmath>
#include <utility>

#include "screens/screens.h"
#ifdef WEBZY_TV_LAUNCHER
#include "app/launcher_bridge.h"
#endif
#include "ui/widgets.h"
#include "ui/wall_clock.h"
#include "util/log.h"
#include "util/strutil.h"

namespace screens {
using namespace ui;

namespace {
constexpr int kBarX = kMargin, kBarW = kScreenW - 2 * kMargin, kBarY = kScreenH - 165;
constexpr int kTimelineHit=904;

std::optional<int> capture_offset(const plex::CaptureBuffer& b,int64_t epoch){
    const auto lo=static_cast<int64_t>(std::ceil(b.seek_start_s)),hi=static_cast<int64_t>(std::floor(b.seek_end_s));
    if(hi<lo)return {};
    return static_cast<int>(std::clamp(epoch-static_cast<int64_t>(std::llround(b.started_at)),lo,hi));
}

}

LivePlayerScreen::~LivePlayerScreen(){close_guide();if(!finished_){release_tuner();ctx_.player.stop();}}

void LivePlayerScreen::on_enter() {
    quality_ = std::clamp(app::effective_quality(ctx_.storage,live_->catalog()->scope(),ctx_.settings,true), 0, static_cast<int>(app::quality_options().size()) - 1);
    ctx_.player.set_picture_mode(ctx_.settings.picture_mode);
    ctx_.player.set_audio_processing(ctx_.settings.audio_delay_ms,ctx_.settings.night_mode);
    ctx_.player.set_allow_audio_downmix(ctx_.settings.allow_audio_downmix);
    ctx_.player.set_presentation_preferences(ctx_.settings.subtitle_size,ctx_.player.handles_transcoded_audio_gain()?ctx_.settings.audio_boost:100);
    ctx_.player.set_subtitle_style(ctx_.settings.subtitle_style,ctx_.settings.subtitle_size);
    ctx_.player.set_preferences(ctx_.settings.audio_lang, ctx_.settings.subtitles_on, ctx_.settings.subtitle_lang);
    request_stream(offset_);
}

// Where the stream's own clock starts, so the overlay can show the wall-clock time being watched.
void LivePlayerScreen::request_stream(std::optional<int> off, bool paused, bool seek_reload) {
    network_advisor_.reset();diagnostics_.reset();
    const auto generation=++stream_generation_;
    const auto session=seek_reload?server_decision_.transcode_session:std::string{};
    seek_request_pending_=seek_reload;
    seek_heartbeat_grace_ms_=0;
    pause_intent_=paused;
    if(live_->is_emby()&&!seek_reload)tune_.buffer.reset();
    if(!ctx_.settings.allow_server_transcoding){seek_request_pending_=false;committed_seek_.reset();error_="Live TV requires server streaming; enable server side transcoding";release_tuner();return;}
    const double origin=off&&tune_.buffer?tune_.buffer->started_at+*off:
        tune_.buffer?tune_.buffer->started_at+tune_.buffer->seek_end_s:static_cast<double>(ctx_.now_epoch());
    // Keep the old decoder and its clock alive while negotiating a replacement.
    if(!seek_reload){
        offset_=off;stream_start_epoch_=origin;stream_clock_base_ms_.reset();stream_origin_confirmed_=false;
        started_=false;last_timeline_state_.clear();timeline_buffer_ms_=0;server_decision_={};error_.clear();
    }
    auto srv = live_;
    const plex::TuneResult t = tune_;
    const auto& q = app::quality_options()[quality_];
    const int kbps = q.max_kbps;
    const std::string res = q.resolution;
    const bool hevc = ctx_.settings.allow_hevc;
    const bool native_ts = !ctx_.player.supports_hls_seek();
    const int server_boost=ctx_.player.handles_transcoded_audio_gain()?100:ctx_.settings.audio_boost;
    WLOG_I("live player: starting %s at %s%s", chan_.title.c_str(), q.label, off ? " (time-shifted)" : " (live edge)");
    // The result can arrive after a sleep expiry or after the player was closed.
    // Never start a late stream, and keep the cleanup ticket through its retirement.
    auto token=life_.token();auto* exec=&ctx_.exec;auto ticket=ctx_.sleep_timer.track_cleanup();auto gate=tuner_gate_;
    exec->submit([this,exec,token,srv,t,off,hevc,kbps,res,native_ts,server_boost,ticket,generation,gate,off_origin=origin,seek_reload,session]{
        auto r=[&]{std::lock_guard<std::mutex> lock(gate->mutex);
            if(gate->stopped||gate->terminated)return util::Result<plex::PlexServer::PlaybackDecision>::fail("Playback session ended");
            return srv->live_stream_decision(t,off,hevc,kbps,res,native_ts,server_boost,session);
        }();
        exec->post_main([this,exec,token,srv,ticket,generation,off,off_origin,seek_reload,session,r=std::move(r)]() mutable {
            if(!*token||finished_||server_stopped_||sleep_stop_.active()||generation!=stream_generation_){
                if(r&&!r->transcode_session.empty()&&r->transcode_session!=session){auto old=r->transcode_session;exec->submit([srv,old,ticket]{srv->stop_transcode(old);});}
                return;
            }
            seek_request_pending_=false;
            if(!r&&seek_reload){committed_seek_.reset();channel_notice("Could not seek. Try again.");WLOG_W("Live TV seek decision failed: %s",r.error.c_str());return;}
            if(r&&seek_reload){
                ctx_.player.stop();
                offset_=off;stream_start_epoch_=r->live_origin_epoch.value_or(off_origin);stream_clock_base_ms_.reset();stream_origin_confirmed_=false;
                started_=false;last_timeline_state_.clear();timeline_buffer_ms_=0;committed_seek_ms_=0;seek_heartbeat_grace_ms_=3000;
            }
            if(r&&ctx_.sleep_timer.due(ctx_.sleep_now())){server_decision_=std::move(*r);expire_sleep_timer();return;}
            if(!r){committed_seek_.reset();error_="Could not start the stream: "+r.error;WLOG_E("live player: %s",error_.c_str());release_tuner();return;}
            server_decision_=std::move(*r);
            if(live_->is_emby()&&server_decision_.live_origin_epoch){stream_start_epoch_=*server_decision_.live_origin_epoch;stream_origin_confirmed_=true;tune_.buffer=server_decision_.live_window;if(seek_reload)committed_seek_=static_cast<int64_t>(stream_start_epoch_*1000);}
            webzy::PlaybackSource src{std::move(server_decision_.url),0,0,true};src.low_latency=true;src.live_offset=offset_.has_value()&&!live_->is_emby();src.hls_sequence=server_decision_.hls_sequence;
            diagnostics_.reset();
            if(!ctx_.player.load(src)){committed_seek_.reset();error_=ctx_.player.error_message();if(error_.empty())error_="Playback failed (backend supplied no reason)";release_tuner();return;}
            if(pause_intent_)ctx_.player.pause();else ctx_.player.play();
            started_=true;beat_ms_=2000;update_live_clock();
        });
    });
}

void LivePlayerScreen::open_menu(int column) {
    sleep_menu_=false;menu_.set_titles({"Quality","Audio","Subtitles"});
    OptionsMenu::Columns cols;
    const auto& qs = app::quality_options();
    for (int i : app::quality_display_order()) cols[0].push_back({qs[i].label,i,i==quality_});
    // A broadcast usually carries a single audio track; when the stream has several (or subtitles) the engine lists them.
    cols[2].push_back({"Off", 0, true});
    for (const auto& t : ctx_.player.tracks()) {
        std::string label = !t.title.empty() ? t.title : (t.lang.empty() ? "Track " + std::to_string(t.id) : t.lang);
        if (t.type == "audio") cols[1].push_back({label, t.id, t.selected});
        else if (t.type == "sub") { cols[2].push_back({label, t.id, t.selected}); if (t.selected) cols[2][0].current = false; }
    }
    cols[2].push_back({"Subtitle appearance",-111,false});
    menu_.open(cols,column);
}

void LivePlayerScreen::menu_select(int col, int value) {
    if(sleep_menu_){select_sleep_timer(menu_,ctx_,false,col,value);return;}
    if(col==2&&value==-111){menu_.close();preview_.cancel();subtitle_appearance_.open();controls_.info=false;return;}
    if (col == 0) {
        if (value == quality_) return;
        quality_ = value;
        if(ctx_.settings_admin()){ctx_.settings.live_quality=quality_;ctx_.save_settings();}
        // Keep the viewing position: stay time-shifted if we are behind live, else rejoin the live edge.
        std::optional<int> off;
        if (tune_.buffer&&!live_->is_emby()) {
            off=capture_offset(*tune_.buffer,watching_epoch());
        }
        ctx_.player.stop();
        request_stream(off,pause_intent_);
        return;
    }
    ctx_.player.select_track(col == 1 ? "audio" : "sub", value);
}

void LivePlayerScreen::heartbeat(const char* state, bool terminal) {
    auto srv = live_;
    const plex::TuneResult t = tune_;
    update_live_clock();
    const int64_t pos = last_live_pos_;
    const std::string st = state;
    auto gate=tuner_gate_;
    if(gate->pending)return;
    gate->pending=true;terminal_pending_=terminal;beat_ms_=0;last_timeline_state_=st;
    auto ticket=ctx_.sleep_timer.track_cleanup();
    const auto generation=stream_generation_;const bool clock_ready=stream_clock_base_ms_.has_value();
    ctx_.exec.async<util::Result<plex::PlexServer::TimelineReply>>(
        [srv,t,st,pos,gate,ticket]{std::lock_guard<std::mutex> lock(gate->mutex);if(gate->stopped||gate->terminated)return util::Result<plex::PlexServer::TimelineReply>::ok({});auto result=srv->live_timeline(t,st,pos,pos);if(result&&result->terminated)gate->terminated=true;return result;},
        [this,gate,terminal,ticket,generation,clock_ready](auto result){
            gate->pending=false;if(finished_||server_stopped_||switching_||gate!=tuner_gate_)return;
            terminal_pending_=false;
            if(result&&result->terminated){server_stop(std::move(result->reason));return;}
            if(result){
                // The capture window belongs to the tuner, not to the playback transcode.
                if(!live_->is_emby()){if(result->capture_buffer)tune_.buffer=result->capture_buffer;}
                else if(!ctx_.player.supports_hls_seek()&&generation==stream_generation_&&!seek_request_pending_)tune_.buffer=result->capture_buffer;
                if(clock_ready&&generation==stream_generation_&&!stream_origin_confirmed_&&result->playback_stream&&tune_.buffer){
                    const double origin=result->playback_stream->started_at;
                    if(origin>=tune_.buffer->started_at&&origin<=ctx_.now_epoch()+5){
                        stream_start_epoch_=origin;stream_origin_confirmed_=true;
                        last_watching_epoch_=watching_epoch();
                    }
                }
            }
            if(!result&&live_->is_emby()&&!ctx_.player.supports_hls_seek()&&generation==stream_generation_&&!seek_request_pending_)tune_.buffer.reset();
            if(sleep_stop_.active()||!terminal)return;
            if(ctx_.player.state()==webzy::PlaybackState::Error){error_=ctx_.player.error_message();if(error_.empty())error_="Playback failed (backend supplied no reason)";close_guide();release_tuner();ctx_.player.stop();}
            else if(ctx_.player.state()==webzy::PlaybackState::Ended)finish();
        },life_);
}

void LivePlayerScreen::server_stop(std::string reason) {
    ctx_.sleep_timer.reset();sleep_stop_.cancel();
    server_stopped_=true;
    close_guide();release_tuner();
    if(!server_decision_.transcode_session.empty()){auto srv=live_;auto sess=server_decision_.transcode_session;ctx_.exec.submit([srv,sess]{srv->stop_transcode(sess);});}
    ctx_.player.stop();started_=false;
    preview_.cancel();committed_seek_.reset();menu_.close();
    error_=std::move(reason);
}

void LivePlayerScreen::expire_sleep_timer(){
    if(sleep_stop_.active()||server_stopped_||finished_)return;
    sleep_stop_.begin(ctx_);
    close_guide();preview_.cancel();committed_seek_.reset();menu_.close();subtitle_appearance_.close();controls_.timeline();controls_.info=false;
    release_tuner(true);ctx_.player.stop();started_=false;
}
void LivePlayerScreen::update(int dt_ms) {
    if(finished_||server_stopped_)return;
    if(live_->is_emby()&&!ctx_.providers.current(live_->catalog())){server_stop("Live TV connection unavailable");return;}
    if(sleep_stop_.active()){if(sleep_stop_.update(ctx_,life_))finish();return;}
    if(!sleep_timer_allowed(ctx_)&&sleep_menu_&&menu_.is_open())menu_.close();
    if(!sleep_timer_allowed(ctx_)||!error_.empty()||(started_&&ctx_.player.state()==webzy::PlaybackState::Error))ctx_.sleep_timer.reset();
    if(ctx_.sleep_timer.due(ctx_.sleep_now())){expire_sleep_timer();return;}
    if (switching_ || !error_.empty()) return;
    if(channel_notice_ms_>0)channel_notice_ms_=std::max(0,channel_notice_ms_-dt_ms);
    
    if(started_){ctx_.player.update(dt_ms);update_live_clock();}
    if(live_->is_emby()&&started_&&ctx_.player.supports_hls_seek()&&stream_clock_base_ms_){
        emby_cache_ms_-=dt_ms;
        if(emby_cache_ms_<=0){emby_cache_ms_=1000;auto range=ctx_.player.cached_seek_window_ms();if(range)tune_.buffer=plex::CaptureBuffer{stream_start_epoch_-*stream_clock_base_ms_/1000.0,range->first/1000.0,range->second/1000.0};else tune_.buffer.reset();}
    }
    if(started_&&!seek_request_pending_&&(ctx_.player.state()==webzy::PlaybackState::Error||ctx_.player.state()==webzy::PlaybackState::Ended)){
        if(!tuner_gate_->pending)heartbeat("playing",true);
        return;
    }
    if(channel_digits_ms_>0&&!terminal_pending_){channel_digits_ms_-=dt_ms;if(channel_digits_ms_<=0)submit_channel_number();if(switching_)return;}
    if(started_&&ctx_.player.progress_valid()&&!prog_.airing_at(watching_epoch()))if(const auto* p=scheduled_program(chan_,watching_epoch()))prog_=*p;
    network_advisor_.update(dt_ms,started_&&ctx_.player.first_frame_shown()&&!guide_&&ctx_.settings.allow_server_transcoding&&ctx_.player.supports_hls(),
        ctx_.player.buffering(),pause_intent_||ctx_.player.seek_pending()||committed_seek_.has_value()||preview_.target().has_value(),quality_,0,ctx_.connection_measurements.recent(live_->catalog()));
#ifdef WEBZY_TV_LAUNCHER
    if(started_&&!remembered_channel_&&ctx_.player.first_frame_shown()){if(!live_->is_emby())app::remember_live_channel(ctx_.storage,ctx_.auth,chan_.key);remembered_channel_=true;}
#endif
    if(guide_){
        if(!guide_plane_attempted_&&ctx_.player.hardware_video_plane()){
            guide_plane_attempted_=true;const auto v=LiveTvScreen::preview_rect;guide_plane_=ctx_.player.set_video_viewport(v.x,v.y,v.w,v.h);
        }
        guide_->update(dt_ms);
    }
    if(auto target=preview_.tick(dt_ms)) { if(started_)seek_to_epoch(*target/1000); }
    if(committed_seek_){
        if(!seek_request_pending_&&started_&&stream_clock_base_ms_&&!ctx_.player.buffering()&&!ctx_.player.seek_pending()){
            committed_seek_.reset();
        }else{committed_seek_ms_=std::min(60000,committed_seek_ms_+std::max(0,dt_ms));overlay_ms_=5000;}
    }
    diagnostics_.tick(dt_ms);
    if (overlay_ms_ > 0 && !menu_.is_open() && controls_.focus<0) overlay_ms_ -= dt_ms;
    beat_ms_=std::min(2000,beat_ms_+std::max(0,dt_ms));
    seek_heartbeat_grace_ms_=std::max(0,seek_heartbeat_grace_ms_-std::max(0,dt_ms));
    const bool loading=!started_||!ctx_.player.progress_valid();
    const bool buffering=loading||ctx_.player.buffering();
    // Debounce brief live-edge underruns for reporting only. Keep the actual
    // playback clock, decoder state and two-second heartbeat unchanged.
    timeline_buffer_ms_=buffering?std::min(1250,timeline_buffer_ms_+std::max(0,dt_ms)):0;
    const bool report_buffering=buffering&&(loading||last_timeline_state_!="playing"||timeline_buffer_ms_>=1250);
    const char* state=report_buffering?"buffering":pause_intent_?"paused":"playing";
    // A replacement is not a new tuner. Do not send a zero-clock buffering
    // report while Plex is starting the new HLS stream.
    if(!seek_request_pending_&&seek_heartbeat_grace_ms_==0&&(!committed_seek_||stream_clock_base_ms_||committed_seek_ms_>=5000)&&!tuner_gate_->pending&&(beat_ms_>=2000||last_timeline_state_!=state))heartbeat(state);
}

void LivePlayerScreen::release_tuner(bool sleep) {
    if(tuner_released_)return;
    tuner_released_=true;
    auto srv=live_;const auto t=tune_;
    update_live_clock();
    const auto pos=last_live_pos_;auto gate=tuner_gate_;auto ticket=ctx_.sleep_timer.track_cleanup();
    // On sleep expiration retire the current transcoder explicitly, after the
    // stopped tuner timeline. Normal channel/quality changes retain their policy.
    auto transcode=sleep?std::exchange(server_decision_.transcode_session,std::string{}):std::string{};
    auto retire=[srv,t,pos,gate,transcode,ticket]{
        std::lock_guard<std::mutex> lock(gate->mutex);gate->stopped=true;
        auto reply=srv->live_timeline(t,"stopped",pos,pos);
        if(!transcode.empty())srv->stop_transcode(transcode);
        return reply;
    };
    if(sleep)ctx_.exec.async<util::Result<plex::PlexServer::TimelineReply>>(std::move(retire),[this,ticket](auto reply){
        if(sleep_stop_.active()&&reply&&reply->terminated)server_stop(std::move(reply->reason));
    },life_);
    else ctx_.exec.submit([retire=std::move(retire)]{(void)retire();});
}

void LivePlayerScreen::finish() {
    if (finished_) return;
    finished_ = true;
    close_guide();
    release_tuner();
    ctx_.player.stop();
    WLOG_I("live player: stopped");
    ctx_.nav.pop();
}

void LivePlayerScreen::seek_relative(int64_t delta_ms){
    seek_to_epoch(watching_epoch()+delta_ms/1000);
}

void LivePlayerScreen::seek_to_epoch(int64_t target){
    if(server_stopped_||terminal_pending_||committed_seek_||!started_||!stream_clock_base_ms_||!tune_.buffer)return;
    const auto& b=*tune_.buffer;
    const auto off=capture_offset(b,target);
    if(!off)return;
    const auto actual_target=static_cast<int64_t>(std::llround(b.started_at))+*off;
    if(actual_target==watching_epoch())return;
    committed_seek_=actual_target*1000;committed_seek_ms_=0;controls_.timeline();overlay_ms_=5000;
    // Plex owns the entire DVR window. The local HLS playlist/cache is only a
    // small part of it, even on a backend which supports ordinary HLS seeking.
    if(live_->is_emby()&&ctx_.player.supports_hls_seek()){
        auto range=ctx_.player.cached_seek_window_ms();if(!range||!ctx_.player.try_seek_ms(std::clamp(static_cast<int64_t>(*off)*1000,range->first,range->second))){committed_seek_.reset();channel_notice("Could not seek. Try again.");return;}
        if(pause_intent_)ctx_.player.pause();else ctx_.player.play();
    }else request_stream(off,pause_intent_,true);
}

void LivePlayerScreen::on_key_down(Key k, bool repeat) {
    if(sleep_stop_.active()){if(!repeat)on_key(k);return;}
    if(server_stopped_){if(!repeat)on_key(k);return;}
    if(subtitle_appearance_.is_open()){if(!repeat||Screen::accepts_repeat(k))on_key(k);return;}
    if(guide_){if(!repeat||guide_->accepts_repeat(k))on_key(k);return;}
    if(channel_digits_.empty()&&!menu_.is_open()&&ui::SeekPreview::is_seek(k)&&(controls_.focus<0||k==Key::Forward||k==Key::Rewind)) {
        if(committed_seek_||!started_||!stream_clock_base_ms_||finished_||!error_.empty()||!tune_.buffer)return;
        const auto lower=tune_.buffer->seekable_start_epoch()*1000;
        if(repeat&&!preview_.target())return;
        controls_.hidden=false;preview_.press(k,watching_epoch()*1000,lower,tune_.buffer->seekable_end_epoch()*1000);overlay_ms_=5000;return;
    }
    if(k==Key::Up&&repeat&&!menu_.is_open())return;
    if(k==Key::Back&&preview_.target()){preview_.cancel();return;}
    if(!repeat)preview_.cancel();
    Screen::on_key_down(k,repeat);
}
void LivePlayerScreen::on_key_up(Key k) { if(sleep_stop_.active())return;if(auto target=preview_.release(k)) { if(started_)seek_to_epoch(*target/1000); } }
const plex::Program* LivePlayerScreen::scheduled_program(const plex::Channel& channel,int64_t time,bool next) const {
    const plex::Program* found=nullptr;
    for(const auto& p:schedule_){
        if(p.channel_id.empty()||(p.channel_id!=channel.key&&p.channel_id!=channel.identifier))continue;
        if(next){if(p.begins_at>=time&&(!found||p.begins_at<found->begins_at))found=&p;}
        else if(p.airing_at(time)&&(!found||p.begins_at>found->begins_at))found=&p;
    }
    return found;
}
void LivePlayerScreen::refresh_channel_programs(){
    const auto now=ctx_.now_epoch();
    for(auto& c:channels_)if(!c.second.airing_at(now))if(const auto* p=scheduled_program(c.first,now))c.second=*p;
}
void LivePlayerScreen::channel_notice(std::string text){channel_notice_=std::move(text);channel_notice_ms_=4000;}
void LivePlayerScreen::submit_channel_number(){
    auto number=std::exchange(channel_digits_,std::string{});channel_digits_ms_=0;
    if(number.empty())return;
    refresh_channel_programs();
    auto match=channels_.end();
    for(auto it=channels_.begin();it!=channels_.end();++it)if(it->first.number==number){
        if(match!=channels_.end()){channel_notice("More than one channel uses "+number);return;}match=it;
    }
    if(match==channels_.end()){channel_notice("Channel "+number+" not found");return;}
    if(match->first.key!=chan_.key)switch_to(*match);
}
void LivePlayerScreen::last_channel(){
    if(!previous_channel_){channel_notice("No previous channel");return;}
    refresh_channel_programs();
    auto it=std::find_if(channels_.begin(),channels_.end(),[this](const auto& c){return c.first.key==previous_channel_->first.key;});
    if(it!=channels_.end())switch_to(*it);else channel_notice("Previous channel is no longer available");
}
void LivePlayerScreen::switch_channel(int direction){
    refresh_channel_programs();
    if(sleep_stop_.active()||switching_||!started_||dvr_.empty()||channels_.size()<2)return;
    auto it=std::find_if(channels_.begin(),channels_.end(),[this](const auto& c){return c.first.key==chan_.key;});
    if(it==channels_.end())return;
    auto next=(static_cast<int>(it-channels_.begin())+direction+static_cast<int>(channels_.size()))%static_cast<int>(channels_.size());
    switch_to(channels_[next]);
}
void LivePlayerScreen::switch_to(std::pair<plex::Channel,plex::Program> target){
    if(sleep_stop_.active()||server_stopped_||terminal_pending_||committed_seek_||switching_||!started_||!error_.empty()||dvr_.empty()||target.first.key==chan_.key)return;
    auto srv=live_;auto dvr=dvr_;auto old=tune_;auto pos=ctx_.player.progress_valid()?ctx_.player.position_ms():last_live_pos_;
    channel_digits_.clear();channel_digits_ms_=0;channel_notice_ms_=0;controls_.info=false;
    switching_title_=target.first.title;switching_=true;started_=false;tuner_released_=true;preview_.cancel();committed_seek_.reset();ctx_.player.stop();
    auto token=life_.token();auto* exec=&ctx_.exec;auto gate=tuner_gate_;auto ticket=ctx_.sleep_timer.track_cleanup();server_decision_={};
    exec->submit([this,exec,token,srv,dvr,old,pos,target,gate,ticket]{
        {std::lock_guard<std::mutex> lock(gate->mutex);gate->stopped=true;srv->live_timeline(old,"stopped",pos,pos); }
        auto result=srv->tune(dvr,target.first.identifier.empty()?target.second.channel_id:target.first.identifier);
        exec->post_main([this,exec,token,srv,target,ticket,result=std::move(result)]() mutable {
            if(!*token||finished_||server_stopped_||sleep_stop_.active()){if(result){auto t=*result;exec->submit([srv,t,ticket]{srv->live_timeline(t,"stopped",0,0);});}return;}
            switching_=false;remembered_channel_=false;last_live_pos_=0;last_watching_epoch_=0;if(!result){error_="Could not switch channel: "+result.error;return;}
            previous_channel_=std::make_pair(chan_,prog_);tune_=std::move(*result);chan_=target.first;prog_=target.second;tuner_released_=false;tuner_gate_=std::make_shared<TunerGate>();overlay_ms_=5000;
            if(ctx_.sleep_timer.due(ctx_.sleep_now()))expire_sleep_timer();else request_stream(std::nullopt);
        });
    });
}
void LivePlayerScreen::open_guide(bool record){
    if(committed_seek_||!started_||finished_||switching_||!error_.empty()||guide_)return;
    preview_.cancel();menu_.close();controls_.info=false;
    guide_=std::make_unique<LiveTvScreen>(ctx_,false,true,false,live_);
    guide_->use_dvr(dvr_);channel_digits_.clear();channel_digits_ms_=0;
    guide_->set_preview(chan_.key,chan_.number+"  "+chan_.title,[this](const plex::Channel& c,const plex::Program& p){guide_selection_=std::make_pair(c,p);});
    const auto v=LiveTvScreen::preview_rect;
    guide_plane_attempted_=ctx_.player.hardware_video_plane();
    guide_plane_=guide_plane_attempted_&&ctx_.player.set_video_viewport(v.x,v.y,v.w,v.h);
    if(record)guide_->record_current_on_load();
    guide_->on_enter();
}
void LivePlayerScreen::close_guide(){
    if(!guide_)return;
    auto roster=guide_->current_channels();if(!roster.empty()){channels_=std::move(roster);schedule_=guide_->channel_schedule();}
    guide_.reset();
    if(guide_plane_&&!ctx_.player.set_video_viewport(0,0,kScreenW,kScreenH)){
        error_="Could not restore full-screen playback. Press Back to return.";
        release_tuner();ctx_.player.stop();started_=false;
    }
    guide_plane_=guide_plane_attempted_=false;controls_.timeline();overlay_ms_=5000;
}
void LivePlayerScreen::apply_guide_selection(){
    if(!guide_selection_)return;
    auto target=std::move(*guide_selection_);guide_selection_.reset();close_guide();switch_to(std::move(target));
}
void LivePlayerScreen::on_key(Key k) {
    if(sleep_stop_.active()){if(sleep_stop_.failed()&&(k==Key::Ok||k==Key::Back))finish();return;}
    if(server_stopped_){if(k==Key::Ok||k==Key::Back)finish();return;}
    if(terminal_pending_||(started_&&!seek_request_pending_&&(ctx_.player.state()==webzy::PlaybackState::Ended||ctx_.player.state()==webzy::PlaybackState::Error)))return;
    if(subtitle_appearance_.is_open()){if(subtitle_appearance_.key(k,ctx_.settings)){ctx_.save_settings();ctx_.player.set_subtitle_style(ctx_.settings.subtitle_style,ctx_.settings.subtitle_size);}overlay_ms_=5000;return;}
    if(k==Key::LastChannel&&!guide_&&!menu_.is_open()&&started_&&!switching_&&error_.empty()){channel_digits_.clear();channel_digits_ms_=0;last_channel();return;}
    if(k==Key::ChannelUp||k==Key::ChannelDown){channel_digits_.clear();channel_digits_ms_=0;if(!menu_.is_open()&&(!guide_||!guide_->has_sheet()))launcher_channel(k==Key::ChannelUp?1:-1);return;}
    if(guide_){if((k==Key::Back||k==Key::Guide)&&!guide_->has_sheet()){close_guide();return;}guide_->on_key(k);apply_guide_selection();return;}
    if(k==Key::Guide){open_guide();return;}
    if (menu_.is_open()) {
        int col = 0, value = 0;
        if (menu_.on_key(k, &col, &value)) menu_select(col, value);
        return;
    }
    if(started_&&!switching_&&error_.empty()){
        const int digit=digit_value(k);
        if(digit>=0){if(channel_digits_.size()>=8)channel_digits_.clear();channel_digits_+=static_cast<char>('0'+digit);channel_digits_ms_=1800;return;}
        if(!channel_digits_.empty()){
            if(k==Key::Ok){submit_channel_number();return;}
            if(k==Key::Back){channel_digits_.clear();channel_digits_ms_=0;return;}
            if(k==Key::Forward&&channel_digits_.find('.')==std::string::npos){channel_digits_+='.';channel_digits_ms_=1800;return;}
            channel_digits_.clear();channel_digits_ms_=0;
        }
    }
    if (k == Key::Back) {
        if(!error_.empty()){finish();return;}
        if(!started_||switching_){if(!service_mode_)finish();return;}
        if(controls_.info){controls_.info=false;return;}
        if(controls_.focus>=0){controls_.timeline();overlay_ms_=0;return;}
        if(service_mode_){controls_.hidden=true;overlay_ms_=0;return;}
        finish();return;
    }
    if (!error_.empty() || !started_) return;
    if(committed_seek_&&k!=Key::PlayPause&&k!=Key::Ok&&k!=Key::Up&&k!=Key::Down)return;
    const bool was_visible = !controls_.hidden && (overlay_ms_>0 || controls_.focus>=0 || pause_intent_);
    if(k==Key::Up && was_visible && controls_.focus<0){controls_.hidden=true;overlay_ms_=0;return;}
    controls_.hidden=false;
    overlay_ms_ = 5000;
    switch (k) {
        case Key::Ok: if(controls_.focus>=0){activate_control();break;} [[fallthrough]];
        case Key::PlayPause:
            pause_intent_=!pause_intent_;
            if(pause_intent_)ctx_.player.pause();
            else if(!committed_seek_&&tune_.buffer&&stream_clock_base_ms_&&watching_epoch()<tune_.buffer->seekable_start_epoch())seek_to_epoch(tune_.buffer->seekable_start_epoch());
            else ctx_.player.play();
            break;
        case Key::Left: if(controls_.focus>=0){controls_.move(-1,false,true,false,false,false,false,sleep_timer_allowed(ctx_));break;} [[fallthrough]];
        case Key::Rewind: seek_relative(-10000); break;
        case Key::Right: if(controls_.focus>=0){controls_.move(1,false,true,false,false,false,false,sleep_timer_allowed(ctx_));break;} [[fallthrough]];
        case Key::Forward: seek_relative(30000); break;
        case Key::Up: controls_.timeline(); break;
        case Key::Down: controls_.down(); break;
        case Key::Green: controls_.info=!controls_.info; diagnostics_.reset(); break;
        case Key::Yellow: open_menu(); break;
        case Key::Red: switch_channel(-1); break;
        case Key::Blue: switch_channel(1); break;
        default: break;
    }
}

void LivePlayerScreen::activate_control() {
    if(committed_seek_&&controls_.selected_action(true,sleep_timer_allowed(ctx_))!=PlayerControls::Play)return;
    switch(controls_.selected_action(true,sleep_timer_allowed(ctx_))){
        case PlayerControls::Play: on_key(Key::PlayPause);break;
        case PlayerControls::Subtitles: open_menu(2);break;
        case PlayerControls::Audio: open_menu(1);break;
        case PlayerControls::Quality: open_menu(0);break;
        case PlayerControls::Guide: open_guide();break;
        case PlayerControls::Record: open_guide(true);break;
        case PlayerControls::LastChannel: last_channel();break;
        case PlayerControls::Timer: if(sleep_timer_allowed(ctx_)){sleep_menu_=true;controls_.info=false;open_sleep_timer(menu_,ctx_,false);}break;
        case PlayerControls::Info: controls_.info=!controls_.info;diagnostics_.reset();break;
        default:break;
    }
}

void LivePlayerScreen::focus_hit(int id) {
    if(server_stopped_||sleep_stop_.active())return;
    if(subtitle_appearance_.is_open()){subtitle_appearance_.hover(id);return;}
    if (menu_.is_open()) { menu_.hover(id); return; }
    controls_.hidden=false;controls_.hit(id,false,true,false,false,false,false,sleep_timer_allowed(ctx_)); overlay_ms_ = 5000;
}

bool LivePlayerScreen::on_pointer_click(int x, int y) {
    if(sleep_stop_.active()){if(sleep_stop_.failed()&&hit_at(x,y)==SleepStop::DismissHit)finish();return true;}
    if(server_stopped_){if(hit_at(x,y)==903)finish();return true;}
    if(terminal_pending_||(started_&&!seek_request_pending_&&(ctx_.player.state()==webzy::PlaybackState::Ended||ctx_.player.state()==webzy::PlaybackState::Error)))return true;
    if(guide_){guide_->on_pointer_click(x,y);apply_guide_selection();return true;}
    preview_.cancel();
    const int id = hit_at(x, y);
    if(subtitle_appearance_.is_open()){if(subtitle_appearance_.click(id,ctx_.settings)){ctx_.save_settings();ctx_.player.set_subtitle_style(ctx_.settings.subtitle_style,ctx_.settings.subtitle_size);}overlay_ms_=5000;return true;}
    if (menu_.is_open()) {
        int col = 0, value = 0;
        if (menu_.choose_hit(id, &col, &value)) menu_select(col, value);
        else if (!menu_.inside(x, y)) menu_.close();
        return true;
    }
    if (!error_.empty() || !started_) return false;
    if(id==kTimelineHit&&tune_.buffer){
        const auto lo=tune_.buffer->seekable_start_epoch(),hi=tune_.buffer->seekable_end_epoch();
        const auto fraction=std::clamp(double(x-kBarX)/kBarW,0.0,1.0);
        seek_to_epoch(lo+static_cast<int64_t>(std::llround(fraction*(hi-lo))));return true;
    }
    if (controls_.hit(id,false,true,false,false,false,false,sleep_timer_allowed(ctx_))) { activate_control(); return true; }
    on_key(Key::PlayPause);
    return true;
}

void LivePlayerScreen::update_live_clock(){
    if(!started_||!ctx_.player.progress_valid())return;
    last_live_pos_=ctx_.player.position_ms();
    if(!stream_clock_base_ms_)stream_clock_base_ms_=last_live_pos_;
    last_watching_epoch_=watching_epoch();
}

int64_t LivePlayerScreen::watching_epoch() const {
    if(!stream_clock_base_ms_)return last_watching_epoch_?last_watching_epoch_:static_cast<int64_t>(stream_start_epoch_);
    return static_cast<int64_t>(stream_start_epoch_+(live_->is_emby()?last_live_pos_-*stream_clock_base_ms_:std::max<int64_t>(0,last_live_pos_-*stream_clock_base_ms_))/1000.0);
}

void LivePlayerScreen::draw(IRenderer& r) {
    if(sleep_stop_.active()){sleep_stop_.draw(r,[this](Rect rc,int id){add_hit(rc,id);});return;}
    if(guide_){
        webzy::VideoFrame frame;const bool software=ctx_.player.video_frame(frame);
        const bool visible=guide_plane_&&ctx_.player.hardware_video_plane();
        guide_->set_preview_visible(visible||software,visible);guide_->begin_frame();guide_->draw(r);
        if(software&&frame.w>0&&frame.h>0){auto dst=LiveTvScreen::preview_rect;const auto v=dst;if(int64_t(frame.w)*v.h>int64_t(frame.h)*v.w){dst.h=int(int64_t(v.w)*frame.h/frame.w);dst.y+=(v.h-dst.h)/2;}else{dst.w=int(int64_t(v.h)*frame.w/frame.h);dst.x+=(v.w-dst.w)/2;}r.draw_video(frame.rgba,frame.w,frame.h,frame.stride,dst);}
        return;
    }
    r.clear({0, 0, 0, static_cast<uint8_t>(error_.empty()&&ctx_.player.hardware_video_plane()?0:255)});
    if(!menu_.is_open()) add_hit({0, 0, kScreenW, kScreenH}, 999);
    if (!error_.empty()) {
        if(server_stopped_){
            r.draw_text(live_->is_emby()?"Playback stopped by Emby":"Playback stopped by Plex",kScreenW/2,370,46,theme::kText,Align::Center);
            int y=450;for(const auto& line:wrap_server_notice(r,error_,32,1400,7)){r.draw_text(line,kScreenW/2,y,32,theme::kText,Align::Center,1400);y+=45;}
            Rect b{760,790,400,76};draw_button(r,b,"OK",true);add_hit(b,903);
        }else{
            r.draw_text(error_, kScreenW / 2, 480, 38, theme::kText, Align::Center, 1600);
            r.draw_text("Back: return", kScreenW / 2, 560, 30, theme::kTextDim, Align::Center);
        }
        return;
    }
    if (!started_&&!committed_seek_) { r.draw_text("Starting " + (switching_ ? switching_title_ : chan_.title) + "...", kScreenW / 2, 500, 40, theme::kText, Align::Center, 1600); return; }
    webzy::VideoFrame frame;
    if (ctx_.player.video_frame(frame)) r.draw_video(frame.rgba, frame.w, frame.h, frame.stride, {0, 0, kScreenW, kScreenH});
    const bool paused = pause_intent_;
    if(subtitle_appearance_.is_open()){subtitle_appearance_.draw(r,ctx_.settings,[this](Rect rc,int id){add_hit(rc,id);});return;}
    if(auto bitmap=ctx_.player.subtitle_bitmap();bitmap&&bitmap->canvas_w>0&&bitmap->canvas_h>0){
        Rect fit{0,0,kScreenW,kScreenH};const int w=bitmap->canvas_w,h=bitmap->canvas_h;
        if(int64_t(w)*fit.h>int64_t(h)*fit.w){fit.h=int(int64_t(fit.w)*h/w);fit.y=(kScreenH-fit.h)/2;}else{fit.w=int(int64_t(fit.h)*w/h);fit.x=(kScreenW-fit.w)/2;}
        for(const auto& rect:bitmap->rects)r.draw_bitmap_overlay(rect.rgba.data(),rect.w,rect.h,{fit.x+int(int64_t(rect.x)*fit.w/w),fit.y+int(int64_t(rect.y)*fit.h/h),int(int64_t(rect.w)*fit.w/w),int(int64_t(rect.h)*fit.h/h)});
    }
    if(auto text=ctx_.player.subtitle_text();!text.empty())draw_styled_subtitle(r,text,ctx_.settings.subtitle_style,ctx_.settings.subtitle_size,{80,100,1760,(!controls_.hidden&&(paused||overlay_ms_>0||controls_.focus>=0))?610:880});
    if (committed_seek_ || menu_.is_open() || (!controls_.hidden && (paused || overlay_ms_ > 0 || controls_.focus>=0))) {
        if(!menu_.is_open()&&(!controls_.info||(channel_digits_.empty()&&channel_notice_ms_<=0)))draw_playback_wall_clock(r,ctx_.now_epoch(),ctx_.settings.clock_format,(!channel_digits_.empty()||channel_notice_ms_>0)?190:48);
        r.fill_gradient({0, kScreenH - 440, kScreenW, 440}, {0, 0, 0, 0}, {0, 0, 0, 220});
        r.draw_text(chan_.number + "  " + chan_.title, kMargin, kScreenH - 360, 30, theme::kAccent);
        r.draw_text(prog_.display_title(), kMargin, kScreenH - 310, 50, theme::kText, Align::Left, 1300);
        const std::string sub = prog_.display_subtitle();
        if (!sub.empty()) r.draw_text(sub, kMargin, kScreenH - 250, 28, theme::kTextDim, Align::Left, 1250);
        if(prog_.ends_at>0)if(const auto* next=scheduled_program(chan_,prog_.ends_at,true))
            r.draw_text("Next · "+util::format_hhmm(next->begins_at)+"  "+next->display_title(),kMargin,kScreenH-211,25,theme::kTextDim,Align::Left,1250);

        const int64_t now = ctx_.now_epoch(), watching = preview_.target().value_or(committed_seek_.value_or(watching_epoch()*1000))/1000, lag = std::max<int64_t>(0, now - watching);
        const bool live = lag < 15;
        const std::string badge = committed_seek_?"BUFFERING":preview_.target()?"SEEK":paused ? "PAUSED" : (live ? "LIVE" : "-" + util::format_clock(lag * 1000));
        r.fill_round_rect({kScreenW - kMargin - (committed_seek_?220:170), kScreenH - 360, committed_seek_?220:170, 48}, 24, Color{34,40,48,238});
        if(live&&!paused&&!preview_.target()&&!committed_seek_)r.fill_round_rect({kScreenW-kMargin-150,kScreenH-342,12,12},6,theme::kAccent);
        r.draw_text(badge, kScreenW - kMargin - (committed_seek_?110:80), kScreenH - 350, 25, theme::kText, Align::Center);
        r.draw_text(quality_ == 0 ? "Original" : app::quality_options()[quality_].label, kScreenW - kMargin, kScreenH - 310, 26, theme::kTextDim, Align::Right);


        const int64_t lo=tune_.buffer?tune_.buffer->seekable_start_epoch():prog_.begins_at;
        const int64_t hi=tune_.buffer?tune_.buffer->seekable_end_epoch():prog_.ends_at;
        double p = 0;
        if (hi>lo) p=std::clamp(static_cast<double>(watching-lo)/static_cast<double>(hi-lo),0.0,1.0);
        if(tune_.buffer&&hi>lo&&stream_clock_base_ms_&&!committed_seek_)add_hit({kBarX,kBarY-22,kBarW,54},kTimelineHit);
        if(hi>lo){
        r.fill_rect({kBarX, kBarY, kBarW, 10}, theme::kBar);
        r.fill_rect({kBarX, kBarY, static_cast<int>(kBarW * p), 10}, theme::kAccent);
        if(controls_.focus<0)r.fill_round_rect({kBarX+static_cast<int>(kBarW*p)-10,kBarY-6,22,22},11,theme::kText);
        r.draw_text(util::format_hhmm(lo), kBarX, kBarY + 24, 28, theme::kTextDim);
        r.draw_text(util::format_hhmm(watching), kBarX + kBarW / 2, kBarY + 24, 28, theme::kText, Align::Center);
        r.draw_text(util::format_hhmm(hi), kBarX + kBarW, kBarY + 24, 28, theme::kTextDim, Align::Right);
        }
        draw_sleep_remaining(r,ctx_,kBarY-36);
    }
    if(committed_seek_ || menu_.is_open() || (!controls_.hidden && (paused || overlay_ms_>0 || controls_.focus>=0))) controls_.draw(r,paused,false,[this](Rect rc,int id){add_hit(rc,id);},true,false,false,false,false,false,985,sleep_timer_allowed(ctx_));
    if(controls_.info&&!menu_.is_open()) {
        diagnostics_.refresh(ctx_.player,started_,ctx_.settings.advanced_playback_statistics);
        const auto method=server_decision_.mode=="Transcoding"||server_decision_.mode=="Direct Stream"?server_decision_.mode:std::string("HLS");
        std::vector<std::string> lines{"Playback: "+method,live_->is_emby()?"Server: Emby":"Server: Plex","Channel: "+chan_.title};
        append_playing_media(lines,diagnostics_.details);
        info_field(lines,"Quality limit",app::quality_options()[quality_].label);
        info_field(lines,"Video conversion",stream_conversion(server_decision_.video));
        info_field(lines,"Audio conversion",stream_conversion(server_decision_.audio));
        info_field(lines,"Reason",util::redact_secrets(server_decision_.reason));
        const auto sub=selected_subtitle(diagnostics_.tracks);
        info_field(lines,"Local subtitles",sub);
        draw_playback_info(r,lines);
        const auto sub_method=sub=="Off"?std::string("Off"):diagnostics_.subtitle_method.empty()?std::string("Local playback"):diagnostics_.subtitle_method;
        if(ctx_.settings.advanced_playback_statistics)draw_live_statistics(r,diagnostics_,ctx_.player.backend_name(),sub_method,std::nullopt);
    }
    if(!menu_.is_open()&&!controls_.info)draw_network_advice(r,network_advisor_);
    if(!channel_digits_.empty()||channel_notice_ms_>0){
        r.fill_round_rect({kScreenW-kMargin-500,68,500,104},16,Color{13,15,19,235});
        r.draw_text(channel_digits_.empty()?channel_notice_:"Channel "+channel_digits_,kScreenW-kMargin-250,101,32,theme::kText,Align::Center,460);
    }
    menu_.draw(r, [this](Rect rc, int id) { add_hit(rc, id); });
}

}  // namespace screens
