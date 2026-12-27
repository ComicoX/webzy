#include "app/progress_sync.h"
#include "app/server_quality.h"
#include "app/quality_display.h"
#include <algorithm>
#include <random>
#include <thread>
#include <chrono>
#include <set>
#include <tuple>

#include "screens/screens.h"
#include "plex/media_versions.h"
#include "app/preferred_versions.h"
#include "plex/preplay_tracks.h"
#include "ui/widgets.h"
#include "ui/wall_clock.h"
#include "util/log.h"
#include "util/strutil.h"

namespace screens {
using namespace ui;

namespace {
constexpr int kBarX = vod_timeline.x, kBarW = vod_timeline.w, kBarY = vod_timeline.y;
constexpr int kPartyHit = 901, kPartyActionHit = 2000, kSkipHit = 902;
constexpr int kChapterHit=5000, kChapterShelf=4999;
std::string new_decision_id(){
    std::random_device rd;std::string id;
    for(int i=0;i<24;++i)id.push_back("0123456789abcdef"[rd()&15]);
    return id;
}
}  // namespace

// ------------------------------------------------------------------ start / restart
bool PlayerScreen::server_bitmap(const std::string& codec, bool external) const {
    // Desktop libmpv already handles embedded bitmap subtitles. External bitmap
    // files still require server rendering because the external loader is text-only.
    return webzy::native_bitmap_codec(codec) && (external || !ctx_.player.supports_client_subtitles());
}
bool PlayerScreen::server_bitmap_selected() const {
    for(auto* s:item_.subtitle_streams())if(s->id==sub_id_&&server_bitmap(s->codec,!s->key.empty()))return true;
    return false;
}
std::string PlayerScreen::playback_error(std::string reason) const {
    if(reason.empty())reason="Playback backend did not provide a reason";
    std::string audio=item_.audio_codec;
    for(auto* a:item_.audio_streams())if(a->id==audio_id_||(!audio_id_&&a->selected)){audio=a->codec+(a->channels>0?" / "+std::to_string(a->channels)+"ch":"");break;}
    return util::redact_secrets(reason)+" (Video: "+(item_.video_codec.empty()?"unknown":item_.video_codec)+", audio: "+(audio.empty()?"unknown":audio)+")";
}
bool PlayerScreen::select_server_bitmap(int id,int64_t at){
    const auto streams=item_.subtitle_streams();
    const auto it=std::find_if(streams.begin(),streams.end(),[&](auto* s){return s->id==id&&server_bitmap(s->codec,!s->key.empty());});
    if(it==streams.end())return false;
    if(party_playback_){subtitle_notice_="Bitmap subtitles require server rendering, unavailable in direct-only Watch Together";return true;}
    if(!ctx_.settings.allow_server_transcoding||!ctx_.player.supports_hls()){
        subtitle_notice_="Bitmap subtitles require Plex server rendering; enable server side transcoding";return true;
    }
    persist_stream(false,id);sub_id_=id;initial_external_sub_=0;external_sub_id_=0;preferred_subtitle_index_=-2;
    external_cues_.clear();external_ass_.reset();external_styled_=false;subtitle_notice_.clear();
    new_session();ctx_.player.stop();stream_started_=false;mode_=Mode::Transcode;start(at);return true;
}
void PlayerScreen::apply_initial_choices() {
    const auto& st = ctx_.settings;
    quality_ = std::clamp(app::effective_quality(ctx_.storage,item_.source.legacy_plex()?ctx_.auth.scope():item_.source,st), 0, static_cast<int>(app::quality_options().size()) - 1);
    if(!ctx_.player.supports_hls()||!st.allow_server_transcoding)quality_=0;
    mode_ = (ctx_.player.supports_hls() && st.allow_server_transcoding && (quality_>0||!st.allow_direct_play)) ? Mode::Transcode : Mode::Direct;
    // Embedded native formats are chosen by the demuxer. External text/ASS is loaded
    // separately, not a reason to change the server's video decision.
    if(st.subtitles_on){
        for(const auto* sbt:item_.subtitle_streams())if(sbt->language_code==st.subtitle_lang&&!sbt->key.empty()&&(sbt->codec=="srt"||sbt->codec=="subrip"||sbt->codec=="webvtt"||sbt->codec=="vtt"||sbt->codec=="ass"||sbt->codec=="ssa"||sbt->codec=="text")){initial_external_sub_=sbt->id;break;}
    }
    ctx_.player.set_picture_mode(ctx_.settings.picture_mode);
    ctx_.player.set_audio_processing(ctx_.settings.audio_delay_ms,ctx_.settings.night_mode);
    ctx_.player.set_allow_audio_downmix(ctx_.settings.allow_audio_downmix);
    ctx_.player.set_presentation_preferences(st.subtitle_size,(mode_==Mode::Direct||ctx_.player.handles_transcoded_audio_gain())?st.audio_boost:100);
    ctx_.player.set_subtitle_style(st.subtitle_style,st.subtitle_size);

    ctx_.player.set_preferences(st.audio_lang, st.subtitles_on, st.subtitle_lang);  // used when the engine picks tracks itself
    if (mode_ == Mode::Transcode) {  // the server picks streams, so choose by language here
        if (!st.audio_lang.empty())
            for (const auto* a : item_.audio_streams()) if (a->language_code == st.audio_lang) { audio_id_ = a->id; break; }
        if (st.subtitles_on) {
            const plex::MediaStream* pick = nullptr;
            for (const auto* sbt : item_.subtitle_streams())
                if (sbt->language_code == st.subtitle_lang && (!pick || (pick->forced && !sbt->forced))) pick = sbt;
            if (pick && !initial_external_sub_) sub_id_ = pick->id;
        }
    }
    if(st.subtitles_on&&!initial_external_sub_&&!sub_id_)for(auto* sb:item_.subtitle_streams())if(server_bitmap(sb->codec,!sb->key.empty())&&sb->language_code==st.subtitle_lang){sub_id_=sb->id;break;}
    ctx_.player.set_subtitle_delay_ms(0);
}

void PlayerScreen::apply_server_track_preferences(){
    if(item_.parts.empty()||item_.parts.front().id<=0)return;
    // A selected Plex audio stream signals server track preferences are available.
    bool selected_audio=false;
    for(const auto* a:item_.audio_streams())if(a->selected){audio_id_=a->id;preferred_audio_index_=a->index;selected_audio=true;break;}
    if(selected_audio||!item_.subtitle_streams().empty()){sub_id_=0;initial_external_sub_=0;preferred_subtitle_index_=-2;}
    for(const auto* sb:item_.subtitle_streams())if(sb->selected){
        if(server_bitmap(sb->codec,!sb->key.empty())){sub_id_=sb->id;preferred_subtitle_index_=-2;return;}
        if(!sb->key.empty()){initial_external_sub_=sb->id;preferred_subtitle_index_=-2;}
        else {sub_id_=sb->id;preferred_subtitle_index_=webzy::valid_stream_index(sb->index)?sb->index:-2;}
        return;
    }
    const auto& st=ctx_.settings;
    if(st.forced_subtitles&&!st.subtitles_on&&!st.subtitle_lang.empty()&&!(ctx_.watch&&ctx_.watch->active())&&!sub_id_&&!initial_external_sub_){
        for(const auto* sb:item_.subtitle_streams()){
            if(!sb->forced||sb->language_code!=st.subtitle_lang||sb->id<=0)continue;
            if(!sb->key.empty()&&plex::local_external_text(sb->codec)){initial_external_sub_=sb->id;return;}
            if(sb->key.empty()&&webzy::native_text_codec(sb->codec)&&webzy::valid_stream_index(sb->index)){sub_id_=sb->id;preferred_subtitle_index_=sb->index;return;}
        }
    }
}

bool PlayerScreen::apply_preplay_track_preferences(){
    const auto intent=item_.preplay_tracks;if(!intent.active())return true;
    auto fail=[this]{error_="Selected track is no longer available for this media version";return false;};
    if(!plex::preplay_part_available(item_)||item_.parts.front().id!=intent.part_id)return fail();
    const bool room=ctx_.watch&&ctx_.watch->active();
    if(intent.audio_id>0){const auto* a=plex::preplay_stream(item_,true,intent.audio_id);if(!a||((mode_==Mode::Direct||room)&&!webzy::valid_stream_index(a->index)))return fail();audio_id_=a->id;preferred_audio_index_=a->index;}
    if(intent.subtitle_id>=0){sub_id_=initial_external_sub_=0;preferred_subtitle_index_=-2;
        if(intent.subtitle_id>0){const auto* sb=plex::preplay_stream(item_,false,intent.subtitle_id);if(!sb)return fail();
            if(server_bitmap(sb->codec,!sb->key.empty())){if(room||!ctx_.settings.allow_server_transcoding||!ctx_.player.supports_hls()){error_="Selected subtitle requires Plex server rendering";return false;}sub_id_=sb->id;mode_=Mode::Transcode;}
            else if(!sb->key.empty()){if(!plex::local_external_text(sb->codec))return fail();initial_external_sub_=sb->id;}
            else{if((mode_==Mode::Direct||room)&&(!webzy::valid_stream_index(sb->index)||(!ctx_.player.supports_client_subtitles()&&!webzy::native_text_codec(sb->codec))))return fail();sub_id_=sb->id;preferred_subtitle_index_=sb->index;}
        }
    }
    return true;
}

void PlayerScreen::on_enter() {
    if(!server_||!server_->accepts(item_.source)||std::any_of(episode_queue_.begin(),episode_queue_.end(),[&](const auto& item){return !server_->accepts(item.source);})||std::any_of(cinema_remaining_.begin(),cinema_remaining_.end(),[&](const auto& item){return !server_->accepts(item.source); })){error_="Item belongs to another connection";return;}
    if(ctx_.sleep_timer.due(ctx_.sleep_now())){expire_sleep_timer();return;}
    if (!ctx_.player.available()) { error_ = "Playback backend unavailable. Check device compatibility and restart Webzy."; return; }
    // Queue/playlist launches may bypass details. Resolve saved identity against fresh metadata.
    if(!preferred_version_checked_){
        preferred_version_checked_=true;
        if(!item_.explicit_version&&server_==ctx_.server&&party_ref_.empty()&&(!ctx_.watch||!ctx_.watch->active())){
            auto wanted=app::PreferredVersions::choice(ctx_.storage,ctx_.auth,item_);
            if(!wanted.empty()){
                starting_=true;auto srv=server_;auto key=item_.rating_key;
                ctx_.exec.async<util::Result<plex::MediaItem>>([srv,key]{return srv->metadata(key);},[this,wanted](auto result){
                    starting_=false;if(finished_||server_stopped_||sleep_stop_.active())return;
                    if(!result||result->rating_key!=item_.rating_key||result->type!=item_.type||result->parts.empty()){
                        error_="Could not verify preferred media version. Return to details and retry.";return;
                    }
                    if(!ctx_.watch||!ctx_.watch->active())app::PreferredVersions::restore(*result,wanted);
                    item_=std::move(*result);
                    on_enter();
                },life_);return;
            }
        }
    }
    if(!cinema_checked_&&item_.type=="movie"&&start_ms_==0&&playlist_position_<0&&server_==ctx_.server&&party_ref_.empty()&&(!ctx_.watch||!ctx_.watch->active())&&ctx_.settings.cinema_trailers&&(ctx_.settings.cinema_trailer_count>0||ctx_.settings.cinema_prerolls)){
        cinema_checked_=true;starting_=true;auto srv=server_;auto key=item_.rating_key;auto sid=ctx_.auth.server_id;auto cancel=publish_cancel_;
        int count=ctx_.settings.cinema_trailer_count;bool prerolls=ctx_.settings.cinema_prerolls;
        ctx_.exec.async<util::Result<std::vector<plex::MediaItem>>>([srv,sid,key,count,prerolls,cancel]{return srv->cinema_prefix(sid,key,count,prerolls,[cancel]{return cancel->load();});},[this](auto result){
            starting_=false;if(finished_||server_stopped_||sleep_stop_.active())return;
            if(result&&!result->empty()&&(!ctx_.watch||!ctx_.watch->active())){
                auto clips=std::move(*result);auto first=std::move(clips.front());clips.erase(clips.begin());clips.push_back(std::move(item_));
                finished_=true;ctx_.nav.replace(std::make_unique<PlayerScreen>(ctx_,std::move(first),0,server_,std::string{},std::vector<plex::MediaItem>{},-1,std::string{},std::move(clips),true));return;
            }
            if(!result)WLOG_W("cinema: queue unavailable, starting movie");
            else WLOG_I("cinema: no eligible prefix clips, starting movie");
            on_enter(); // unavailable cinema extras must not prevent starting the movie
        },life_);return;
    }
    if(!item_.explicit_version&&plex::supports_version_selection(item_)&&item_.media_index<item_.versions.size()&&item_.versions[item_.media_index].parts.size()>1){
        auto selected=plex::select_media_version(item_,item_.media_index);
        if(!selected){error_="Multipart playback requires a duration for every file";return;}
        item_=std::move(*selected);
    }
    std::random_device rd;
    for (int i = 0; i < 16; ++i) session_.push_back("0123456789abcdef"[rd() & 15]);
    // Refresh the exact selected media part on open. Retain the caller's resume position.
    if(cinema_remaining_.empty()&&!item_.trailer()&&!item_.parts.empty()&&(item_.explicit_version||item_.parts.front().id>0)&&(!ctx_.watch||!ctx_.watch->active())){
        starting_=true;auto srv=server_;auto key=item_.rating_key;const int part_id=item_.parts.front().id;
        ctx_.exec.async<util::Result<plex::MediaItem>>([srv,key]{return srv->metadata(key);},[this,part_id](auto result){
            starting_=false;if(finished_||server_stopped_||sleep_stop_.active())return;
            if(item_.explicit_version){
                auto index=result?plex::find_media_version(*result,item_):std::optional<size_t>{};
                auto fresh=index?plex::select_media_version(*result,*index):std::optional<plex::MediaItem>{};
                if(!fresh){error_="Selected media version is unavailable. Return to details and select a version again.";return;}
                if(fresh->duration_ms>0&&start_ms_>=fresh->duration_ms){error_="Resume position is outside this version";return;}
                if(!plex::retain_preplay_tracks(*fresh,item_)){error_="Selected media part or track is no longer available";return;}
                if(item_.preplay_tracks.active()&&fresh->duration_ms<=0)fresh->duration_ms=item_.duration_ms;
                item_=std::move(*fresh);start_initial_playback();return;
            }
            if(result&&result->rating_key==item_.rating_key){
                item_.markers=std::move(result->markers);item_.chapters.clear();
                bool matched=false;
                for(size_t i=0;i<result->versions.size()&&!matched;++i)for(const auto& part:result->versions[i].parts)if(part.id==part_id){
                    item_.parts.front().streams=part.streams;item_.parts.front().indexes=part.indexes;item_.parts.front().chapters=part.chapters;item_.chapters=part.chapters;
                    if(result->versions.size()==1&&result->parts.size()==1&&item_.chapters.empty())item_.chapters=result->chapters;
                    item_.media_index=i;
                    for(auto& v:item_.versions)for(auto& p:v.parts)if(p.id==part_id)p.streams=part.streams;
                    matched=true;break;
                }
            }
            start_initial_playback();
        },life_);return;
    }
    start_initial_playback();
}
void PlayerScreen::start_initial_playback(){
    if(sleep_stop_.active())return;
    if(ctx_.sleep_timer.due(ctx_.sleep_now())){expire_sleep_timer();return;}
    if(item_.parts.size()>1 && (item_.explicit_version||item_.versions.size()<=1)){
        if(ctx_.watch&&ctx_.watch->active()){error_="Multipart playback is unavailable in Watch Together";return;}
        part_timeline_=plex::PartTimeline::make(item_.parts);
        if(!part_timeline_){error_="Multipart playback requires a duration for every file";return;}
        movie_parts_=item_.parts;item_.duration_ms=part_timeline_->total;
        use_part(part_timeline_->index(start_ms_));
    }
    apply_initial_choices();apply_server_track_preferences();
    if(!apply_preplay_track_preferences())return;
    if(ctx_.watch && ctx_.watch->active()&&!cinema_remaining_.empty()){finish();return;}
    if(ctx_.watch && ctx_.watch->active()) { episode_queue_.clear();playlist_position_=-1;if(server_bitmap_selected()){sub_id_=0;preferred_subtitle_index_=-2;} start_party(); return; }
    if(!part_timeline_&&cinema_remaining_.empty()&&!item_.trailer())if(auto other=ctx_.providers.get(provider::Kind::Emby))if(auto target=app::sync_target(ctx_.storage,item_.ref(),other->scope())){
        auto source=server_;auto ref=item_.ref();ctx_.exec.async<std::shared_ptr<app::SyncPlan>>([source,other,ref,target=*target]{return app::prepare_sync(source,other,ref,target);},[this,ref,other](auto plan){if(!finished_&&item_.ref()==ref&&ctx_.providers.current(other))progress_sync_=std::move(plan);},life_);
    }
    load_adjacent_episodes();
    if(server_bitmap_selected())mode_=Mode::Transcode;
    start(start_ms_);
}
PlayerScreen::~PlayerScreen(){
    *publish_cancel_=true;detach_party();
    if(!finished_&&(stream_started_||!server_decision_.transcode_session.empty()))report("stopped");
    if(!finished_&&(stream_started_||party_playback_))ctx_.player.stop();
}
void PlayerScreen::detach_party(){
    if(attached_&&ctx_.watch){auto& p=ctx_.watch->party();p.detach_player();adapter_.abort(p);attached_=false;}
}
void PlayerScreen::start_party(){
    ctx_.sleep_timer.reset(); // local timer must not advance or clear a room
    auto& p=ctx_.watch->party();party_playback_=true;mode_=Mode::Direct;quality_=0;
    if(p.connection()!=owp::ConnState::Connected){error_="Room is not connected";return;}
    if(!party_ref_.empty()){
        party_epoch_=p.epoch();
        if(!p.choice()||p.choice()->ref!=party_ref_){error_="Room media changed";return;}
        start(start_ms_);return;
    }
    if(!p.is_host()){error_="Only the host can select media; return to Watch Together";return;}
    publishing_=starting_=true;
    auto srv=server_;auto resolver=ctx_.watch->resolver();auto key=item_.rating_key;auto sid=ctx_.auth.server_id;auto at=start_ms_;auto cancel=publish_cancel_;auto selected=item_;auto room=p.code();auto peer=p.peer_id();
    using Result=std::optional<std::pair<watch_together::Copy,owp::Media>>;
    ctx_.exec.async<Result>([srv,resolver,key,sid,cancel,selected=std::move(selected)]()->Result{
        auto cancelled=[cancel]{return cancel->load();};
        auto item=srv->metadata(key,cancelled);if(!item)return {};
        auto version=item->versions.empty()?std::nullopt:std::optional<size_t>(0);
        if(selected.explicit_version){version=plex::find_media_version(*item,selected);if(!version)return {};}
        watch_together::Copy c{sid,*item,version};
        auto playable=c.playback_item();if(!playable||playable->parts.size()!=1)return {};
        auto media=resolver->describe_copy(c,{},cancelled);if(!media)return {};return std::make_pair(std::move(c),std::move(*media));
    },[this,at,room,peer](Result result){
        starting_=false;
        if(finished_||server_stopped_||sleep_stop_.active())return;
        if(!ctx_.watch||!result){publishing_=false;error_="Could not describe a supported single-part media file";return;}
        auto& p=ctx_.watch->party();if(!p.is_host()||p.connection()!=owp::ConnState::Connected||p.code()!=room||p.peer_id()!=peer){publishing_=false;error_="Room changed during media selection";return;}
        auto item=result->first.playback_item();
        if(!item||!plex::retain_preplay_tracks(*item,item_)){publishing_=false;error_="Selected media part is unavailable for Watch Together";return;}
        party_ref_=result->first.ref();item_=std::move(*item);party_epoch_=p.epoch();apply_server_track_preferences();
        if(!apply_preplay_track_preferences()){publishing_=false;return;}
        if(server_bitmap_selected()){sub_id_=0;preferred_subtitle_index_=-2;}
        auto e=p.set_media(result->second,party_ref_,at);if(!e.empty()){publishing_=false;error_=e;return;}
        ctx_.watch->remember_copy(std::move(result->first));
        start(at);
    },life_);
}

void PlayerScreen::use_part(size_t index){
    active_part_=index;item_.part_index=index;item_.parts={movie_parts_[index]};
    audio_id_=sub_id_=initial_external_sub_=external_sub_id_=0;
    preferred_audio_index_=preferred_subtitle_index_=-1;server_track_override_=false;
    external_cues_.clear();external_ass_.reset();external_styled_=false;subtitle_busy_=false;external_sub_pending_id_=0;subtitle_search_stage_=0;subtitle_results_.clear();subtitle_notice_.clear();
    preview_index_.reset();preview_index_requested_=false;++preview_index_generation_;last_seek_preview_key_.clear();
    convert_audio_=false;
    software_fallback_=false;software_probe_ms_=0;
}
void PlayerScreen::change_part(int64_t at){
    if(!part_timeline_||starting_||finished_||server_stopped_)return;
    const auto target=part_timeline_->index(at);
    if(target==active_part_)return;
    // Preserve in-memory selected tracks for backward seeks, without copying IDs to other parts.
    movie_parts_[active_part_]=item_.parts.front();
    resume_paused_=ctx_.player.state()==webzy::PlaybackState::Paused;
    auto srv=server_;auto gate=timeline_gate_;auto sess=session_;auto key=item_.rating_key;
    auto transcode=server_decision_.transcode_session;auto dur=duration();auto p=ctx_.player.progress_valid()&&!ctx_.player.seek_pending()?pos():last_report_pos_.value_or(start_ms_);
    auto ticket=ctx_.sleep_timer.track_cleanup();
    starting_=true;stream_started_=false;last_report_pos_=p;server_decision_.transcode_session.clear();ctx_.player.stop();
    menu_.close();subtitle_appearance_.close();subtitle_timing_open_=false;chapters_open_=false;skip_focus_=false;skip_remaining_ms_=0;
    ctx_.exec.async<plex::PlexServer::TimelineReply>([srv,gate,sess,key,transcode,dur,p,ticket]{
        std::lock_guard<std::mutex> lock(gate->mutex);
        if(gate->stopped)return plex::PlexServer::TimelineReply{};
        gate->stopped=true;auto reply=srv->report_timeline(key,p,"stopped",dur,sess);
        if(!transcode.empty())srv->stop_transcode(transcode);
        if(gate->terminated)return plex::PlexServer::TimelineReply{true,"Playback stopped by server"};
        return reply?*reply:plex::PlexServer::TimelineReply{};
    },[this,target,at,ticket](auto reply){
        starting_=false;if(finished_||server_stopped_||sleep_stop_.active())return;
        if(reply.terminated){server_stop(std::move(reply.reason));return;}
        new_session();use_part(target);apply_initial_choices();apply_server_track_preferences();
        if(server_bitmap_selected())mode_=Mode::Transcode;
        start(at);
    },life_);
}
void PlayerScreen::start(int64_t start_ms) {
    bookmarks_.close();
    if(server_stopped_||finished_||sleep_stop_.active()||up_next_||completion_pending_||completion_waiting_for_queue_)return;
    network_advisor_.reset();diagnostics_.reset();
    start_ms_=start_ms;stream_started_=false;last_timeline_state_.clear();
    if(external_sub_pending_id_){initial_external_sub_=external_sub_pending_id_;external_sub_pending_id_=0;subtitle_busy_=false;}
    offset_ms_ = 0;
    const auto local_start=std::max<int64_t>(0,start_ms-part_base());
    if(mode_==Mode::Transcode&&!ctx_.settings.allow_server_transcoding){error_=playback_error("Server side transcoding is disabled in Settings");return;}
    ctx_.player.set_picture_mode(ctx_.settings.picture_mode);
    ctx_.player.set_audio_processing(ctx_.settings.audio_delay_ms,ctx_.settings.night_mode);
    ctx_.player.set_allow_audio_downmix(ctx_.settings.allow_audio_downmix);
    ctx_.player.set_presentation_preferences(ctx_.settings.subtitle_size,(mode_==Mode::Direct||ctx_.player.handles_transcoded_audio_gain())?ctx_.settings.audio_boost:100);
    ctx_.player.set_subtitle_style(ctx_.settings.subtitle_style,ctx_.settings.subtitle_size);
    server_decision_={}; playback_request_.clear(); session_poll_ms_=0;
    if(ctx_.sleep_timer.due(ctx_.sleep_now())){expire_sleep_timer();return;}
    if (mode_ == Mode::Direct) {
        const std::string url = server_->direct_play_url(item_,session_);
        if (url.empty()) { error_ = "This item has no playable file"; WLOG_W("player: no url for %s", item_.rating_key.c_str()); return; }
        WLOG_I("player: direct play from %lldms", (long long)start_ms);
        server_decision_.mode="Direct Play";
        playback_request_="Original file requested; no server transcoder";
        // Register the known initial selection before the original file GET. PMS
        // otherwise creates an ad-hoc decision, which can retain initial subtitle
        // metadata even after a later selection is reported.
        const int subtitle=external_sub_id_>0?external_sub_id_:(initial_external_sub_>0?initial_external_sub_:(preferred_subtitle_index_==-2?0:sub_id_));
        if(!party_playback_&&audio_id_>0&&subtitle>=0&&(!item_.parts.empty()&&item_.parts.front().id>0)){
            starting_=true;auto srv=server_;auto item=item_;auto sid=session_;auto gate=timeline_gate_;auto audio=audio_id_;auto ticket=ctx_.sleep_timer.track_cleanup();
            ctx_.exec.async<util::Result<bool>>([srv,item,sid,audio,subtitle,local_start,ticket]{
                return srv->direct_play_decision(item,sid,audio,subtitle,local_start);
            },[this,sid,gate,url,local_start,audio,subtitle,ticket](auto decision){
                if(finished_||server_stopped_||sleep_stop_.active()||sid!=session_)return;
                starting_=false;
                gate->decision_tracks={audio,subtitle};gate->decision_id=sid;
                if(!decision)WLOG_W("Initial Direct Play metadata decision not confirmed");
                // Older servers can still admit the original file without MDE.
                begin_stream(url,local_start);
            },life_);
        }else begin_stream(url, local_start);
        return;
    }
    starting_ = true;
    auto srv = server_;
    const plex::MediaItem item = item_;
    plex::PlexServer::TranscodeOptions o;
    const auto& q = app::quality_options()[quality_];
    o.max_kbps = q.max_kbps;
    o.resolution = q.resolution;
    o.start_ms = local_start;
    o.audio_stream_id = audio_id_;
    o.convert_audio = convert_audio_;
    o.subtitle_stream_id = (external_sub_id_||initial_external_sub_)?0:sub_id_;
    o.allow_hevc = ctx_.settings.allow_hevc;
    if(software_fallback_&&(item_.video_codec=="hevc"||item_.video_codec=="h265"))o.allow_hevc=false;
    o.prefer_hevc_fmp4=software_fallback_&&o.allow_hevc;
    o.allow_direct_stream=ctx_.settings.allow_direct_stream&&!software_fallback_&&!server_bitmap_selected();
    o.subtitle_size=ctx_.settings.subtitle_size;
    o.audio_boost=ctx_.player.handles_transcoded_audio_gain()?100:ctx_.settings.audio_boost;
    o.session = session_;
    WLOG_I("player: transcoding at %s from %lldms (audio %d, subtitle %d)", q.label, (long long)start_ms, audio_id_, sub_id_);
    playback_request_=std::string("HLS requested: ")+q.label;
    if(software_fallback_)playback_request_+="; hardware decoder unavailable (server conversion requested)";
    if(audio_id_>0)playback_request_+="; server audio selection";
    if(sub_id_>0)playback_request_+="; subtitle burn-in requested";
    WLOG_I("player: %s",playback_request_.c_str());
    auto token=life_.token();auto* exec=&ctx_.exec;auto sid=session_;auto ticket=ctx_.sleep_timer.track_cleanup();
    exec->submit([this,exec,token,srv,item,o,start_ms,sid,ticket]{
        auto r=srv->transcode_decision(item,o);
        exec->post_main([this,exec,token,srv,start_ms,sid,ticket,r=std::move(r)]() mutable {
            if(!*token||finished_||server_stopped_||sleep_stop_.active()||sid!=session_){
                if(r&&!r->transcode_session.empty()){auto old=r->transcode_session;exec->submit([srv,old,ticket]{srv->stop_transcode(old);});}
                return;
            }
            starting_=false;
            if (!r) { error_ = playback_error("Could not start the stream: " + r.error); WLOG_E("player: %s", error_.c_str()); return; }
            offset_ms_ = (start_ms-part_base()) / 1000 * 1000;  // the server starts on a whole second
            server_decision_=std::move(*r);
            begin_stream(server_decision_.url, 0);
            server_decision_.url.clear();
        });
    });
}

void PlayerScreen::begin_stream(const std::string& url, int64_t engine_start_ms) {
    if(sleep_stop_.active())return;
    if(ctx_.sleep_timer.due(ctx_.sleep_now())){expire_sleep_timer();return;}
    WLOG_I("player: loading media source");
    const int64_t dur_hint = std::max<int64_t>(0, (part_timeline_?part_timeline_->length(active_part_):item_.duration_ms) - offset_ms_);
    webzy::PlaybackSource src{url, engine_start_ms, dur_hint, mode_==Mode::Transcode};src.low_latency=party_playback_;
    src.expect_audio=src.hls && (audio_id_>0 || !item_.audio_streams().empty() || !item_.audio_codec.empty());
    if(mode_==Mode::Direct){src.preferred_audio_index=preferred_audio_index_;src.preferred_subtitle_index=preferred_subtitle_index_;if(server_bitmap_selected())src.preferred_subtitle_index=-2;}
    ctx_.player.set_subtitle_delay_ms(subtitle_delay_ms_);
    if (!ctx_.player.load(src)) { error_ = playback_error(ctx_.player.error_message()); WLOG_E("player: load failed"); if(!server_decision_.transcode_session.empty())report("stopped"); return; }
    stream_started_=true;
    if(party_playback_ && ctx_.watch){ctx_.player.pause();ctx_.watch->party().attach_player(&adapter_,party_ref_);attached_=true;}
    else if(resume_paused_)ctx_.player.pause();
    else ctx_.player.play();
    resume_paused_=false;
    if(initial_external_sub_){auto id=initial_external_sub_;initial_external_sub_=0;activate_external_subtitle(id,false);}
    report_ms_ = 2000;  // report immediately once actual progress is valid
    last_report_pos_.reset();
    // Fetch an advertised preview index before the first scrub, without delaying playback.
    request_preview_index();
}

int64_t PlayerScreen::pos() const {
    if(part_timeline_){if(starting_||!stream_started_||!ctx_.player.progress_valid())return last_report_pos_.value_or(start_ms_);return part_base()+std::clamp<int64_t>(ctx_.player.position_ms()+offset_ms_,0,part_timeline_->length(active_part_));}
    return ctx_.player.position_ms()+offset_ms_;
}
int64_t PlayerScreen::duration() const {
    return item_.duration_ms > 0 ? item_.duration_ms : ctx_.player.duration_ms() + offset_ms_;
}

std::optional<size_t> PlayerScreen::active_skip_marker() const {
    if(party_playback_||starting_||finished_||!error_.empty()||!stream_started_||episode_switch_pending_||
       !ctx_.player.progress_valid()||ctx_.player.seek_pending()||ctx_.player.buffering()||committed_seek_||preview_.target()||
       (ctx_.player.state()!=webzy::PlaybackState::Playing&&ctx_.player.state()!=webzy::PlaybackState::Paused))return {};
    if(item_.type!="episode"&&item_.type!="movie")return {};
    const auto at=pos(), dur=duration();
    for(size_t i=0;i<item_.markers.size();++i){
        const auto& m=item_.markers[i];
        const bool enabled=m.kind==plex::PlaybackMarker::Kind::Intro?ctx_.settings.skip_intro:m.kind==plex::PlaybackMarker::Kind::Commercial?ctx_.settings.skip_commercials:ctx_.settings.skip_credits;
        if(enabled&&dur>0&&m.start_ms>=0&&m.end_ms>m.start_ms&&m.end_ms<=dur&&m.start_ms<=at&&at<m.end_ms)return i;
    }
    return {};
}
bool PlayerScreen::automatic_marker(size_t i) const {
    if(item_.markers[i].kind==plex::PlaybackMarker::Kind::Commercial)return ctx_.settings.skip_commercials==2;
    if(item_.markers[i].kind==plex::PlaybackMarker::Kind::Credits)return ctx_.settings.skip_credits==2;
    return ctx_.settings.skip_intro==2 || (ctx_.settings.skip_intro==3 && (item_.type!="episode" || (item_.index_known && item_.index!=1)));
}
bool PlayerScreen::skip_prompt_visible() const {
    return skip_remaining_ms_>0 && shown_marker_ && active_skip_marker()==shown_marker_;
}
void PlayerScreen::accept_skip_prompt(){
    if(!skip_prompt_visible())return;
    if(automatic_marker(*shown_marker_)){skip_remaining_ms_=0;skip_focus_=false;return;}
    skip_marker();
}
void PlayerScreen::skip_marker(){
    if(auto marker=active_skip_marker()){
        const auto& m=item_.markers[*marker];skip_focus_=false;skip_remaining_ms_=0;
        if(m.kind==plex::PlaybackMarker::Kind::Credits&&(m.final||m.end_ms==duration())&&(!part_timeline_||active_part_+1==movie_parts_.size())){complete_episode(true);return;}
        seek_to(m.end_ms);
    }
}
void PlayerScreen::seek_to(int64_t abs) {
    if(server_stopped_||finished_||sleep_stop_.active()||terminal_pending_||up_next_||completion_pending_||completion_waiting_for_queue_)return;
    if(ctx_.sleep_timer.due(ctx_.sleep_now())){expire_sleep_timer();return;}
    abs = std::max<int64_t>(0, abs);
    if (duration() > 0) abs = std::min(abs, duration());
    // A held remote key must not enqueue stale seeks while an asynchronous seek lands.
    if (starting_ || ctx_.player.seek_pending() || adapter_.command_pending()) return;
    if(party_playback_&&ctx_.watch){ctx_.watch->error=ctx_.watch->party().seek(abs);if(!ctx_.watch->error.empty())return;}
    else if(part_timeline_&&part_timeline_->index(abs)!=active_part_){if(starting_)return;change_part(abs);}
    else if (mode_ == Mode::Direct) {if(!ctx_.player.try_seek_ms(abs-part_base()))return;}
    else if(!starting_){resume_paused_=ctx_.player.state()==webzy::PlaybackState::Paused;new_session();ctx_.player.stop();start(abs);}
    else return;
    committed_seek_=abs;committed_seek_ms_=0;overlay_ms_=4000;  // a transcoded stream is restarted at the new position
}

// ------------------------------------------------------------------ reporting / lifecycle
// Report Plex stream IDs, not engine-local IDs or remembered language preferences.
std::pair<int,int> PlayerScreen::timeline_streams(){
    if(mode_==Mode::Transcode)return {audio_id_>0?audio_id_:-1,external_sub_id_?external_sub_id_:(external_sub_pending_id_?-1:sub_id_)};
    int audio=-1, subtitle=-1;
    bool audio_seen=false, subtitle_seen=false, subtitle_selected=false;
    for(const auto& t:ctx_.player.tracks()){
        if(t.type=="audio")audio_seen=true;
        if(t.type=="sub"){subtitle_seen=true;subtitle_selected|=t.selected;}
        if(!t.selected||t.stream_index<0||(t.type!="audio"&&t.type!="sub"))continue;
        for(const auto* s:item_.streams_of(t.type=="audio"?2:3))if(s->id>0&&s->key.empty()&&s->index==t.stream_index){
            (t.type=="audio"?audio:subtitle)=s->id;break;
        }
    }
    if(!audio_seen&&audio_id_>0)audio=audio_id_;
    if(external_sub_id_>0)subtitle=external_sub_id_;
    else if(external_sub_pending_id_)subtitle=-1;
    else if(subtitle_seen&&!subtitle_selected)subtitle=0;
    else if(!subtitle_seen&&preferred_subtitle_index_==-2)subtitle=0;
    else if(!subtitle_seen&&sub_id_>0)subtitle=sub_id_;
    return {audio,subtitle};
}
bool PlayerScreen::can_recover_audio() const {
    return mode_==Mode::Transcode && !convert_audio_ && ctx_.settings.allow_server_transcoding &&
           ctx_.player.missing_audio();
}

void PlayerScreen::report(const char* state, bool terminal) {
    if(stream_started_&&ctx_.player.progress_valid()&&!ctx_.player.seek_pending())last_report_pos_=pos();
    if(!stream_started_&&server_decision_.transcode_session.empty())return;
    auto srv = server_;
    auto gate=timeline_gate_;
    const std::string key = item_.rating_key, sess = session_, st = state;
    const int64_t p = last_report_pos_.value_or(start_ms_), dur = duration();
    if(st=="stopped") {
        auto transcode=server_decision_.transcode_session;auto ticket=ctx_.sleep_timer.track_cleanup();
        ctx_.exec.submit([srv,key,sess,st,p,dur,gate,transcode,ticket]{
            std::lock_guard<std::mutex> lock(gate->mutex);if(gate->stopped)return;gate->stopped=true;
            srv->report_timeline(key,p,st,dur,sess);
            if(!transcode.empty())srv->stop_transcode(transcode);
        });
        return;
    }
    if(gate->pending)return;
    const auto streams=timeline_streams();
    const auto direct_item=(mode_==Mode::Direct&&!terminal&&streams.first>0&&streams.second>=0)?std::optional<plex::MediaItem>(item_):std::nullopt;
    gate->pending=true;terminal_pending_=terminal;report_ms_=0;last_timeline_state_=st;
    auto ticket=ctx_.sleep_timer.track_cleanup();
    const auto local_p=std::max<int64_t>(0,p-part_base());
    ctx_.exec.async<util::Result<plex::PlexServer::TimelineReply>>(
        [srv,key,sess,st,p,dur,gate,streams,direct_item,ticket,local_p]{
            std::lock_guard<std::mutex> lock(gate->mutex);
            if(gate->stopped||gate->terminated)return util::Result<plex::PlexServer::TimelineReply>::ok({});
            // Check termination before a metadata refresh, keeping the existing
            // audio-reporting path. A changed subtitle gets a new decision ID,
            // not a new playback session or media request.
            auto reply=srv->report_timeline(key,p,st,dur,sess,streams.first,streams.second);
            if(reply&&reply->terminated)gate->terminated=true;
            if(reply&&!gate->terminated&&direct_item&&gate->decision_tracks!=streams){
                const bool changed_subtitle=gate->decision_tracks.second>=0&&gate->decision_tracks.second!=streams.second;
                if(gate->decision_id.empty())gate->decision_id=sess;
                if(changed_subtitle)gate->decision_id=new_decision_id();
                auto d=srv->direct_play_decision(*direct_item,sess,streams.first,streams.second,local_p,gate->decision_id);
                gate->decision_tracks=streams; // one metadata request per observed selection, never poll the Dashboard
                if(!d)WLOG_W("Direct Play metadata refresh not confirmed (audio=%d subtitle=%d)",streams.first,streams.second);
                // Publish the actual selected IDs after the decision. Even when
                // MDE is unavailable, the timeline remains the actual player state.
                auto refreshed=srv->report_timeline(key,p,st,dur,sess,streams.first,streams.second);
                if(refreshed&&refreshed->terminated){gate->terminated=true;return refreshed;}
            }
            return reply;
        },
        [this,sess,gate,terminal,ticket](auto result){
            gate->pending=false;
            if(finished_||server_stopped_||sess!=session_)return;
            terminal_pending_=false;
            if(result&&result->terminated){server_stop(std::move(result->reason));return;}
            if(sleep_stop_.active()||!terminal)return;
            if(ctx_.player.state()==webzy::PlaybackState::Error){
                completion_pending_=false;completion_waiting_for_queue_=false;queue_open_=false;
                const bool missing=can_recover_audio();
                const bool network=!network_recovery_attempted_&&ctx_.player.transient_network_failure();
                if(!party_playback_&&!(ctx_.watch&&ctx_.watch->active())&&(missing||network)){
                    if(missing)convert_audio_=true;
                    else network_recovery_attempted_=true;
                    const auto at=last_report_pos_.value_or(start_ms_);
                    resume_paused_=ctx_.player.recovery_paused();
                    preview_.cancel();hover_preview_.reset();released_preview_.reset();committed_seek_.reset();
                    if(missing)WLOG_W("player: expected audio absent from HLS, requesting AAC conversion");
                    else WLOG_I("player: recovering interrupted network stream");
                    // Retire the captured session before requesting a fresh one. An
                    // administrator can also stop the stream in the retirement reply.
                    auto srv=server_;auto old_gate=timeline_gate_;auto old_session=session_;auto key=item_.rating_key;
                    auto transcode=server_decision_.transcode_session;auto dur=duration();auto cleanup=ctx_.sleep_timer.track_cleanup();
                    starting_=true;stream_started_=false;server_decision_.transcode_session.clear();ctx_.player.stop();
                    ctx_.exec.async<plex::PlexServer::TimelineReply>([srv,old_gate,old_session,key,transcode,dur,at,cleanup]{
                        std::lock_guard lock(old_gate->mutex);
                        if(old_gate->stopped)return plex::PlexServer::TimelineReply{};
                        old_gate->stopped=true;auto reply=srv->report_timeline(key,at,"stopped",dur,old_session);
                        if(!transcode.empty())srv->stop_transcode(transcode);
                        if(reply&&reply->terminated){old_gate->terminated=true;return *reply;}
                        if(old_gate->terminated)return plex::PlexServer::TimelineReply{true,"Playback stopped by server"};
                        return plex::PlexServer::TimelineReply{};
                    },[this,at,cleanup](auto reply){
                        starting_=false;if(finished_||server_stopped_||sleep_stop_.active())return;
                        if(reply.terminated){server_stop(std::move(reply.reason));return;}
                        if(ctx_.watch&&ctx_.watch->active()){error_="Playback interrupted";return;}
                        if(!ctx_.player.available()){error_=playback_error("Playback backend unavailable after recovery");return;}
                        new_session();start(at);
                    },life_);return;
                }
                error_=playback_error(ctx_.player.error_message());WLOG_E("player: engine reported an error");
                detach_party();if(stream_started_){report("stopped");stream_started_=false;}ctx_.player.stop();
            }else if(completion_pending_){completion_pending_=false;begin_up_next(credits_completion_);}
            else if(ctx_.player.state()==webzy::PlaybackState::Ended){if(part_timeline_&&active_part_+1<movie_parts_.size())change_part(part_timeline_->starts[active_part_+1]);else complete_episode();}
        },life_);
}

void PlayerScreen::server_stop(std::string reason) {
    bookmarks_.close();
    ctx_.sleep_timer.reset();sleep_stop_.cancel();
    server_stopped_=true;
    up_next_=false;queue_open_=false;chapters_open_=false;completion_pending_=false;completion_waiting_for_queue_=false;
    *publish_cancel_=true;
    if(party_playback_&&ctx_.watch){
        auto& p=ctx_.watch->party();
        if(p.is_host()&&p.bound()&&p.connection()==owp::ConnState::Connected)p.clear_media();
        detach_party();
    }
    if(stream_started_)report("stopped");
    stream_started_=false;
    ctx_.player.stop();
    preview_.cancel();hover_preview_.reset();released_preview_.reset();committed_seek_.reset();menu_.close();subtitle_appearance_.close();party_panel_=false;subtitle_timing_open_=false;
    error_=std::move(reason);
}

void PlayerScreen::expire_sleep_timer(bool credits){
    bookmarks_.close();
    if(sleep_stop_.active()||server_stopped_||finished_)return;
    sleep_stop_.begin(ctx_);
    // Fence every continuation before retiring this stream. No post-play or Up Next.
    ++episode_switch_generation_;episode_switch_pending_=false;completion_pending_=false;completion_waiting_for_queue_=false;
    up_next_=false;post_play_=false;cinema_transition_=false;queue_open_=false;chapters_open_=false;
    preview_.cancel();hover_preview_.reset();released_preview_.reset();last_seek_preview_key_.clear();menu_.close();subtitle_appearance_.close();controls_.timeline();controls_.info=false;subtitle_timing_open_=false;
    finish({},credits,true);
}
void PlayerScreen::update(int dt_ms) {
    const bool bookmarks_enabled=!bookmark_key().empty();
    if(controls_.bookmarks&&!bookmarks_enabled){bookmarks_.close();controls_.timeline();}
    controls_.bookmarks=bookmarks_enabled;
    if (finished_ || server_stopped_) return;
    if(sleep_stop_.active()){if(sleep_stop_.update(ctx_,life_,up_next_cleanup_pending_))finish();return;}
    if(!sleep_timer_allowed(ctx_,party_playback_)&&sleep_menu_&&menu_.is_open())menu_.close();
    if(!sleep_timer_allowed(ctx_,party_playback_)||!error_.empty()||(stream_started_&&ctx_.player.state()==webzy::PlaybackState::Error&&(party_playback_||(!can_recover_audio()&&(!ctx_.player.transient_network_failure()||network_recovery_attempted_)))))ctx_.sleep_timer.reset();
    if(ctx_.sleep_timer.due(ctx_.sleep_now())){expire_sleep_timer();return;}
    released_preview_ms_=std::max(0,released_preview_ms_-std::max(0,dt_ms));
    if(!released_preview_ms_)released_preview_.reset();
    hover_preview_ms_=std::max(0,hover_preview_ms_-std::max(0,dt_ms));
    if(!hover_preview_ms_)hover_preview_.reset();
    if(!preview_.target()&&!hover_preview_&&!released_preview_)last_seek_preview_key_.clear();
    if(up_next_){
        if(ctx_.watch&&ctx_.watch->active()){finish();return;}
        if(post_play_){if(!post_play_loading_&&!up_next_cleanup_pending_&&recommendations_.empty())finish();return;}
        if(cinema_transition_){
            if(up_next_cleanup_pending_)return;
            if(cinema_remaining_.empty()){finish();return;}
            if(cinema_skip_all_&&cinema_remaining_.size()>1)cinema_remaining_.erase(cinema_remaining_.begin(),std::prev(cinema_remaining_.end()));
            auto next=std::move(cinema_remaining_.front());cinema_remaining_.erase(cinema_remaining_.begin());
            finished_=true;ctx_.nav.replace(std::make_unique<PlayerScreen>(ctx_,std::move(next),0,server_,std::string{},std::vector<plex::MediaItem>{},-1,std::string{},std::move(cinema_remaining_),true));return;
        }
        if(!up_next_cleanup_pending_&&!episode_switch_pending_){up_next_ms_=std::max(0,up_next_ms_-std::max(0,dt_ms));if(up_next_ms_==0)switch_episode(next_episode_);}
        return;
    }
    if(completion_waiting_for_queue_){if(!queue_loading_){completion_waiting_for_queue_=false;begin_up_next(credits_completion_);}return;}
    if(completion_pending_){if(!timeline_gate_->pending)report("playing",true);return;}
    // A room can end during metadata lookup, loading, or a playback error.
    if (party_playback_ && (!ctx_.watch || !ctx_.watch->active())) { finish(); return; }
    if(!cinema_remaining_.empty()&&ctx_.watch&&ctx_.watch->active()){finish();return;}
    if (!error_.empty() || starting_) return;
    ctx_.player.update(dt_ms);
    if(stream_started_&&ctx_.player.progress_valid()&&!ctx_.player.seek_pending())last_report_pos_=pos();
    // Never pop the player or close its timeline before the server can explain EOF/error.
    if(stream_started_&&(ctx_.player.state()==webzy::PlaybackState::Error||ctx_.player.state()==webzy::PlaybackState::Ended)){
        bookmarks_.close();
        if(!timeline_gate_->pending)report("playing",true);
        return;
    }
    network_advisor_.update(dt_ms,stream_started_&&ctx_.player.first_frame_shown()&&!party_playback_&&item_.type!="clip"&&ctx_.settings.allow_server_transcoding&&ctx_.player.supports_hls(),
        ctx_.player.buffering(),ctx_.player.state()==webzy::PlaybackState::Paused||ctx_.player.seek_pending()||committed_seek_.has_value()||preview_.target().has_value(),
        quality_,item_.bitrate_kbps,ctx_.connection_measurements.recent(server_));
    if(!party_playback_&&!software_fallback_&&mode_==Mode::Direct&&ctx_.settings.allow_server_transcoding&&ctx_.settings.transcode_software&&ctx_.settings.desktop_hwdec&&ctx_.player.supports_hls()&&stream_started_&&ctx_.player.state()==webzy::PlaybackState::Playing&&ctx_.player.first_frame_shown()&&ctx_.player.using_software_video_decode()){
        software_probe_ms_+=std::max(0,dt_ms);if(software_probe_ms_>=1500){auto at=pos();software_fallback_=true;new_session();ctx_.player.stop();stream_started_=false;mode_=Mode::Transcode;start(at);return;}
    }else software_probe_ms_=0;
    if(auto target=preview_.tick(dt_ms)) seek_to(*target);
    if(party_playback_&&ctx_.watch&&attached_){
        auto& p=ctx_.watch->party();adapter_.pump(p,dt_ms);
        if(p.connection()==owp::ConnState::Ended||p.connection()==owp::ConnState::Idle){finish();return;}
        if(p.bound()){publishing_=false;party_epoch_=p.epoch();}
        else if(p.epoch()!=party_epoch_){finish();return;}
        if(publishing_&&p.connection()==owp::ConnState::Connected){
            publish_wait_ms_+=dt_ms;
            if(publish_wait_ms_>=10000){detach_party();report("stopped");stream_started_=false;ctx_.player.stop();error_="Room did not accept the media selection";return;}
        }
        p.player_changed();
        party_diag_ms_+=std::max(0,dt_ms);
        if(party_diag_ms_>=5000){
            party_diag_ms_=0;
            if(auto room_pos=p.room_position_ms();p.bound()&&p.room()&&room_pos){
                const auto local=ctx_.player.position_ms();
                WLOG_I("Watch Together sync rev=%lld phase=%d readiness=%d local=%lldms target=%lldms drift=%lldms seeking=%d buffering=%d connection=%d rate_control=%d",
                    (long long)p.room()->rev,(int)p.room()->phase,(int)p.player_state(),(long long)local,(long long)(*room_pos+p.offset_ms()),(long long)(local-*room_pos-p.offset_ms()),ctx_.player.seek_pending(),ctx_.player.buffering(),(int)p.connection(),ctx_.player.can_set_rate());
            }
        }
    }
    if(committed_seek_){
        committed_seek_ms_+=std::max(0,dt_ms);
        if((!ctx_.player.seek_pending()&&!ctx_.player.buffering()&&!adapter_.command_pending()&&std::llabs(pos()-*committed_seek_)<=1000)||committed_seek_ms_>=15000)committed_seek_.reset();
        else overlay_ms_=4000;
    }
    const auto marker=active_skip_marker();
    if(marker && !bookmarks_.is_open() && !queue_open_ && !chapters_open_ && !menu_.is_open() && !subtitle_appearance_.is_open() && !subtitle_timing_open_ && !controls_.info){
        if(marker!=shown_marker_ && std::find(auto_skipped_markers_.begin(),auto_skipped_markers_.end(),*marker)==auto_skipped_markers_.end()){
            shown_marker_=marker;auto_skipped_markers_.push_back(*marker);skip_remaining_ms_=5000;skip_focus_=true;
        }else if(marker==shown_marker_ && skip_remaining_ms_>0 && ctx_.player.state()==webzy::PlaybackState::Playing){
            skip_remaining_ms_=std::max(0,skip_remaining_ms_-std::max(0,dt_ms));
            if(!skip_remaining_ms_){skip_focus_=false;if(automatic_marker(*marker)){skip_marker();return;}}
        }
    }else if(!marker && !ctx_.player.seek_pending() && !ctx_.player.buffering() && !committed_seek_ && !preview_.target()){
        shown_marker_.reset();skip_remaining_ms_=0;skip_focus_=false;
    }
    diagnostics_.tick(dt_ms);
    session_poll_ms_=std::max(0,session_poll_ms_-dt_ms);
    if(controls_.info && !session_poll_pending_ && session_poll_ms_==0 && stream_started_) {
        session_poll_pending_=true; session_poll_ms_=5000;
        auto srv=server_; auto key=item_.rating_key, sid=session_;const int part_id=part_timeline_?item_.parts.front().id:0;
        ctx_.exec.async<util::Result<plex::PlexServer::PlaybackDecision>>([srv,key,sid,part_id]{return srv->active_playback(key,sid,part_id);},
            [this,sid](auto result){session_poll_pending_=false;if(sid!=session_||finished_)return;
                if(!result)return;
                server_decision_.mode=result->mode;
                if(!result->video.empty())server_decision_.video=result->video;
                if(!result->audio.empty())server_decision_.audio=result->audio;
                if(!result->output.empty())server_decision_.output=result->output;
                if(!result->reason.empty())server_decision_.reason=result->reason;
            },life_);
    }
    if (overlay_ms_ > 0 && !menu_.is_open() && controls_.focus<0 && !preview_.target() && !hover_preview_) overlay_ms_ -= dt_ms;
    if(!cinema_skip_visible())cinema_skip_focus_=false;
    report_ms_=std::min(2000,report_ms_+std::max(0,dt_ms));
    const char* state=ctx_.player.buffering()||!ctx_.player.progress_valid()||ctx_.player.state()==webzy::PlaybackState::Loading?"buffering":ctx_.player.state()==webzy::PlaybackState::Paused?"paused":"playing";
    if(stream_started_&&!timeline_gate_->pending&&(report_ms_>=2000||last_timeline_state_!=state))report(state);
}

void PlayerScreen::load_adjacent_episodes(){
    if(playlist_position_>=0&&playlist_position_<int(episode_queue_.size())){
        queue_index_=playlist_position_;
        if(playlist_position_>0)previous_episode_=episode_queue_[playlist_position_-1];
        if(playlist_position_+1<int(episode_queue_.size()))next_episode_=episode_queue_[playlist_position_+1];
        return;
    }
    if(item_.type!="episode"||item_.grandparent_rating_key.empty())return;
    queue_loading_=true;
    auto srv=server_;auto show=item_.grandparent_rating_key;auto current=item_.rating_key;
    struct EpisodeList {util::Result<std::vector<plex::MediaItem>> result;bool complete=false;};
    ctx_.exec.async<EpisodeList>([srv,show]{bool complete=false;auto result=srv->episodes(show,&complete);return EpisodeList{std::move(result),complete};},[this,current,show](EpisodeList data){
        queue_loading_=false;
        if(finished_||server_stopped_||!data.result)return;
        auto& items=*data.result;
        auto invalid=std::erase_if(items,[&](const auto& e){return e.type!="episode"||e.rating_key.empty()||!e.index_known||!e.parent_index_known||(!e.grandparent_rating_key.empty()&&e.grandparent_rating_key!=show);});
        episode_catalog_complete_=data.complete&&invalid==0;
        std::stable_sort(items.begin(),items.end(),[](const auto& a,const auto& b){return std::tie(a.parent_index,a.index)<std::tie(b.parent_index,b.index);});
        std::set<std::string> seen;std::erase_if(items,[&](const auto& e){return !seen.insert(e.rating_key).second;});
        auto it=std::find_if(items.begin(),items.end(),[&](const auto& e){return e.rating_key==current;});
        if(it==items.end())return;
        queue_index_=int(it-items.begin());
        if(it!=items.begin())previous_episode_=*std::prev(it);
        if(std::next(it)!=items.end())next_episode_=*std::next(it);
        episode_queue_=std::move(items);
    },life_);
}
void PlayerScreen::switch_episode(const std::optional<plex::MediaItem>& target,int position){
    if(!target||!server_||!server_->accepts(target->source)||finished_||server_stopped_||sleep_stop_.active()||terminal_pending_||completion_pending_||completion_waiting_for_queue_||episode_switch_pending_||party_playback_||(ctx_.watch&&ctx_.watch->active()))return;
    if(up_next_cleanup_pending_){up_next_ms_=0;return;}
    if(playlist_position_>=0){if(position<0)position=playlist_position_+1;if(position<0||position>=int(episode_queue_.size())||episode_queue_[position].rating_key!=target->rating_key)return;}
    episode_switch_pending_=true;episode_notice_=playlist_position_>=0?"Loading item…":"Loading episode…";auto srv=server_;auto preview=*target;auto generation=++episode_switch_generation_;
    ctx_.exec.async<util::Result<plex::MediaItem>>([srv,preview]{return srv->metadata(preview.rating_key);},[this,preview,generation,position](auto result){
        if(generation!=episode_switch_generation_)return;
        episode_switch_pending_=false;
        if(finished_||server_stopped_||sleep_stop_.active()||terminal_pending_||completion_pending_||completion_waiting_for_queue_)return;
        if(ctx_.sleep_timer.due(ctx_.sleep_now())){expire_sleep_timer();return;}
        if(!up_next_&&(ctx_.player.state()==webzy::PlaybackState::Ended||ctx_.player.state()==webzy::PlaybackState::Error))return;
        if(!result||result->rating_key!=preview.rating_key||result->type!=preview.type||result->parts.empty()) {episode_notice_=playlist_position_>=0?"Could not load playlist item":"Could not load episode";overlay_ms_=4000;if(up_next_){up_next_=false;error_=episode_notice_;}return;}
        if(ctx_.watch&&ctx_.watch->active()){episode_notice_.clear();return;}
        if(playlist_position_>=0){playlist_destination_=position;finish(std::move(*result));return;}
        if(result->grandparent_rating_key.empty())result->grandparent_rating_key=item_.grandparent_rating_key;
        if(result->grandparent_title.empty())result->grandparent_title=preview.grandparent_title;
        if(!result->parent_index_known){result->parent_index=preview.parent_index;result->parent_index_known=preview.parent_index_known;}
        if(!result->index_known){result->index=preview.index;result->index_known=preview.index_known;}
        result->episode_numbers_known=result->index_known&&result->parent_index_known;
        if(result->grandparent_rating_key!=item_.grandparent_rating_key){episode_notice_="Episode belongs to another show";if(up_next_){up_next_=false;error_=episode_notice_;}return;}
        finish(std::move(*result));
    },life_);
}
bool PlayerScreen::series_finale() const {
    return item_.type=="episode"&&playlist_position_<0&&episode_catalog_complete_&&!episode_queue_.empty()&&episode_queue_.back().parent_index>0&&episode_queue_.back().rating_key==item_.rating_key;
}
void PlayerScreen::complete_episode(bool credits){
    if(credits&&stream_started_&&!party_playback_&&(ctx_.sleep_timer.active()||(ctx_.settings.autoplay_next&&(next_episode_||queue_loading_))||(ctx_.settings.post_play_recommendations&&playlist_position_<0&&(item_.type=="movie"||series_finale()||queue_loading_)))){
        completion_pending_=true;credits_completion_=true;
        if(!timeline_gate_->pending)report("playing",true);
        return;
    }
    begin_up_next(credits);
}
void PlayerScreen::begin_up_next(bool credits){
    if(sleep_stop_.active())return;
    if(party_playback_||(ctx_.watch&&ctx_.watch->active())){ctx_.sleep_timer.reset();finish({},credits);return;}
    if(ctx_.sleep_timer.due(ctx_.sleep_now())||(ctx_.sleep_timer.at_end()&&cinema_remaining_.empty()&&(item_.type=="movie"||item_.type=="episode"))){expire_sleep_timer(credits);return;}
    if(!cinema_remaining_.empty()){
        cinema_transition_=true;up_next_=true;finish({},false,true);return;
    }
    if(queue_loading_&&(ctx_.settings.autoplay_next||ctx_.settings.post_play_recommendations)){completion_waiting_for_queue_=true;credits_completion_=credits;return;}
    if(!next_episode_&&ctx_.settings.post_play_recommendations&&playlist_position_<0){
        if(item_.type=="movie"){begin_post_play(credits,item_.rating_key);return;}
        // A missing/unusable episode list is not evidence that the series ended.
        if(series_finale()){begin_post_play(credits,item_.grandparent_rating_key);return;}
    }
    if(!ctx_.settings.autoplay_next||!next_episode_){finish({},credits);return;}
    // Any manual switch in flight was requested for the outgoing stream; do not
    // let that hydration override the completion decision.
    ++episode_switch_generation_;episode_switch_pending_=false;
    up_next_=true;queue_open_=false;chapters_open_=false;up_next_focus_=0;
    preview_.cancel();hover_preview_.reset();released_preview_.reset();committed_seek_.reset();menu_.close();subtitle_appearance_.close();controls_.timeline();controls_.info=false;subtitle_timing_open_=false;
    up_next_ms_=up_next_total_=ctx_.settings.autoplay_countdown*1000;
    finish({},credits,true);
}
void PlayerScreen::begin_post_play(bool credits,const std::string& key){
    ctx_.sleep_timer.reset(); // browsing recommendations is not an active playback session
    if(key.empty()){finish({},credits);return;}
    ++episode_switch_generation_;episode_switch_pending_=false;
    post_play_=true;post_play_loading_=true;up_next_=true;recommendation_focus_=0;recommendation_done_focus_=false;
    queue_open_=false;chapters_open_=false;preview_.cancel();hover_preview_.reset();released_preview_.reset();menu_.close();subtitle_appearance_.close();controls_.timeline();controls_.info=false;subtitle_timing_open_=false;
    finish({},credits,true);
    auto srv=server_;auto type=item_.type=="episode"?std::string("show"):std::string("movie");
    ctx_.exec.async<util::Result<std::vector<plex::MediaItem>>>([srv,key]{return srv->related(key);},[this,key,type](auto result){
        if(finished_||server_stopped_||!post_play_)return;
        post_play_loading_=false;if(!result)return;
        std::erase_if(*result,[&](const auto& i){return i.type!=type||i.rating_key==key;});
        recommendations_=std::move(*result);
    },life_);
}
void PlayerScreen::open_recommendation(){
    if(up_next_cleanup_pending_||post_play_loading_||server_stopped_)return;
    if(recommendation_done_focus_||recommendation_focus_<0||recommendation_focus_>=int(recommendations_.size())){finish();return;}
    auto selected=recommendations_[recommendation_focus_];finish();ctx_.nav.push(std::make_unique<DetailScreen>(ctx_,std::move(selected)));
}
bool PlayerScreen::cinema_skip_visible() const {
    const auto state=ctx_.player.state();
    return !cinema_remaining_.empty()&&stream_started_&&!starting_&&!finished_&&!server_stopped_&&error_.empty()&&
        !terminal_pending_&&!completion_pending_&&!completion_waiting_for_queue_&&!up_next_&&
        state!=webzy::PlaybackState::Ended&&state!=webzy::PlaybackState::Error&&
        !controls_.hidden&&(overlay_ms_>0||controls_.focus>=0||state==webzy::PlaybackState::Paused)&&
        !menu_.is_open()&&!subtitle_appearance_.is_open()&&!subtitle_timing_open_&&!controls_.info&&!chapters_open_&&!queue_open_&&!party_panel_;
}
void PlayerScreen::skip_cinema(){
    if(cinema_remaining_.empty()||finished_||server_stopped_||starting_||!stream_started_||terminal_pending_||completion_pending_||up_next_)return;
    cinema_skip_all_=true;completion_pending_=true;credits_completion_=false;
    if(!timeline_gate_->pending)report("playing",true);
}
void PlayerScreen::finish(std::optional<plex::MediaItem> next, bool completed_credits, bool retain) {
    bookmarks_.close();
    if (finished_) return;
    finished_ = true;
    *publish_cancel_=true;
    if(party_playback_&&ctx_.watch){
        auto& p=ctx_.watch->party();
        if(p.is_host()&&p.bound()&&p.connection()==owp::ConnState::Connected)p.clear_media();
        detach_party();
    }
    if (stream_started_ || !server_decision_.transcode_session.empty()) {
        auto srv = server_;
        const std::string key = item_.rating_key, sess = session_;
        if(stream_started_&&ctx_.player.progress_valid()&&!ctx_.player.seek_pending())last_report_pos_=pos();
        const int64_t p = last_report_pos_.value_or(start_ms_), dur = duration();
        const bool valid=last_report_pos_.has_value();
        auto transcode=server_decision_.transcode_session;
        WLOG_I("player: stopping at %lldms of %lldms", (long long)p, (long long)dur);
        auto gate=timeline_gate_;auto ticket=ctx_.sleep_timer.track_cleanup();
        const bool mark_allowed=cinema_remaining_.empty()&&!item_.trailer()&&(!part_timeline_||active_part_+1==movie_parts_.size());
        auto sync=mark_allowed&&valid&&!party_playback_&&!server_stopped_&&error_.empty()&&!part_timeline_&&progress_sync_&&ctx_.providers.current(progress_sync_->target)&&ctx_.providers.current(progress_sync_->source)?progress_sync_:nullptr;
        auto retire=[srv, key, sess, p, dur, completed_credits,gate,valid,transcode,mark_allowed,ticket,sync]() -> plex::PlexServer::TimelineReply {
            std::lock_guard<std::mutex> lock(gate->mutex);
            if(gate->stopped)return {};
            gate->stopped=true;
            auto reply=srv->report_timeline(key, p, "stopped", dur, sess);
            if(!transcode.empty())srv->stop_transcode(transcode);
            if (mark_allowed&&valid&&!gate->terminated&&!(reply&&reply->terminated)&&(completed_credits || (dur > 0 && p >= dur * 9 / 10))) srv->mark_watched(key);  // watched to the end
            if(reply&&reply->terminated){gate->terminated=true;return *reply;}
            if(reply&&!gate->terminated&&sync)app::apply_sync(*sync,p,dur,completed_credits);
            return {};
        };
        if(retain){
            up_next_cleanup_pending_=true;
            ctx_.exec.async<plex::PlexServer::TimelineReply>(std::move(retire),[this,ticket](auto reply){
                up_next_cleanup_pending_=false;
                if(finished_||server_stopped_||(!up_next_&&!sleep_stop_.active()))return;
                if(reply.terminated)server_stop(std::move(reply.reason));
            },life_);
        }else ctx_.exec.submit([retire=std::move(retire)]{(void)retire();});
    }
    if(stream_started_||party_playback_)ctx_.player.stop();
    stream_started_=false;server_decision_.transcode_session.clear();
    if(retain){finished_=false;return;}
    up_next_=false;
    if(next)ctx_.nav.replace(std::make_unique<PlayerScreen>(ctx_,std::move(*next),0,server_,std::string{},playlist_position_>=0?std::move(episode_queue_):std::vector<plex::MediaItem>{},playlist_destination_,playlist_title_));
    else ctx_.nav.pop();
}

// ------------------------------------------------------------------ options menu
void PlayerScreen::new_session() {
    // The old session (a Direct Play timeline, or the previous transcode) is closed, and the new
    // stream gets its own id: the server tracks one stream per session identifier.
    report("stopped");
    std::random_device rd;
    timeline_gate_=std::make_shared<TimelineGate>();
    terminal_pending_=false;last_report_pos_.reset();last_timeline_state_.clear();
    session_.clear();
    for (int i = 0; i < 16; ++i) session_.push_back("0123456789abcdef"[rd() & 15]);
}

void PlayerScreen::open_menu(int column) {
    sleep_menu_=false;
    subtitle_timing_open_=false;menu_.set_titles({"Quality","Audio","Subtitles"});
    ui::OptionsMenu::Columns cols;
    const auto& qs = app::quality_options();
    for (int i : app::quality_display_order())
        if(i==0||(!party_playback_&&ctx_.player.supports_hls()&&ctx_.settings.allow_server_transcoding))cols[0].push_back({qs[i].label,i,i==quality_});
    if(!ctx_.player.supports_hls()){
        cols[1].push_back({"Default audio",0,true});cols[2].push_back({"Subtitles unavailable",0,true});
        engine_tracks_[1]=engine_tracks_[2]=false;menu_.open(cols,column);return;
    }
    // Audio and subtitles: the engine's own tracks while direct-playing, else the server's streams.
    std::vector<webzy::Track> et;
    if (mode_ == Mode::Direct) et = ctx_.player.tracks();
    auto show_sub = [this](const std::string& codec){return ctx_.player.supports_client_subtitles()||server_bitmap(codec)||webzy::native_text_codec(codec);};
    auto engine_label = [this](const webzy::Track& t) {
        if(t.stream_index>=0){
            const auto streams=item_.streams_of(t.type=="audio"?2:3);
            for(const auto* st:streams)if(st->index==t.stream_index&&!st->display_title.empty()&&!util::looks_like_media_filename(st->display_title)) {
                auto label=st->label();
                plex::MediaStream::append_track_title(label,t.title);
                if(t.forced)plex::MediaStream::append_track_title(label,"Forced");
                return label;
            }
        }
        const bool pretty=!t.title.empty()&&!util::looks_like_media_filename(t.title);
        std::string s = pretty ? t.title : (t.lang.empty() ? "Track " + std::to_string(t.id) : t.lang);
        if (pretty && !t.lang.empty()) s += " (" + t.lang + ")";
        if (!t.codec.empty()) s += "  " + (webzy::pgs_codec(t.codec)?std::string("PGS"):t.codec);
        if (t.channels > 0) s += " " + std::to_string(t.channels) + "ch";
        if (t.forced) s += "  forced";
        return s;
    };
    bool have_a = false, have_s = false;
    for (const auto& t : et) { if (t.type == "audio") have_a = true; if (t.type == "sub") have_s = true; }
    engine_tracks_[1] = have_a;
    engine_tracks_[2] = have_s;
    if (have_a) { for (const auto& t : et) if (t.type == "audio") cols[1].push_back({engine_label(t), t.id, t.selected}); }
    else for (const auto* a : item_.audio_streams()) cols[1].push_back({a->label(), a->id, audio_id_ == a->id || (audio_id_ == 0 && a->selected)});
    bool any_sub = false;
    cols[2].push_back({"Off", 0, false});
    if (have_s) { for (const auto& t : et) if (t.type == "sub" && show_sub(t.codec)&&!server_bitmap(t.codec)) { cols[2].push_back({engine_label(t), t.id, t.selected}); any_sub |= t.selected; } }
    else for (const auto* sbt : item_.subtitle_streams()) if(sbt->key.empty()&&show_sub(sbt->codec)&&!server_bitmap(sbt->codec,!sbt->key.empty())) {
        const bool absent=mode_==Mode::Direct&&!ctx_.player.supports_client_subtitles()&&have_a;
        cols[2].push_back({sbt->label()+(absent?" (not in active stream)":""), absent?-102:sbt->id, !absent&&sub_id_ == sbt->id});
        any_sub |= !absent&&sub_id_ == sbt->id;
    }
    for(const auto* sbt:item_.subtitle_streams())if(sbt->id>0&&server_bitmap(sbt->codec,!sbt->key.empty())){
        cols[2].push_back({sbt->label()+" (ServerRender)",-1000000-sbt->id,sub_id_==sbt->id&&mode_==Mode::Transcode});
        any_sub|=sub_id_==sbt->id&&mode_==Mode::Transcode;
    }
    for(const auto* sbt:item_.subtitle_streams())if(!sbt->key.empty()&&sbt->id>0&&show_sub(sbt->codec)&&!server_bitmap(sbt->codec,!sbt->key.empty())){cols[2].push_back({sbt->label()+" (external "+sbt->codec+")",-1000-sbt->id,external_sub_id_==sbt->id});any_sub|=external_sub_id_==sbt->id;}
    cols[2][0].current = !any_sub;
    subtitle_search_stage_=0;
    cols[2].insert(cols[2].begin()+1,{mode_==Mode::Direct||external_sub_id_?"Subtitle timing: "+std::to_string(subtitle_delay_ms_)+" ms":"Subtitle timing (server-rendered unavailable)",-110,false});
    cols[2].insert(cols[2].begin()+2,{"Subtitle appearance",-111,false});
    if(!party_playback_ && ctx_.player.supports_hls() && !subtitle_busy_)cols[2].insert(cols[2].begin(),{"Search subtitles online",-100,false});
    if(subtitle_busy_)cols[2].insert(cols[2].begin(),{"Subtitle request in progress",-101,false});
    menu_.open(cols,column);
    
}

void PlayerScreen::subtitle_search_menu(){
    subtitle_search_stage_=1;
    OptionsMenu::Columns c;
    static const char* names[]={"English","Romanian","Spanish","French","German","Italian","Portuguese","Hungarian","Polish","Russian","Japanese","Korean","Chinese","Arabic","Turkish"};
    for(int i=0;i<15;++i)c[2].push_back({names[i],i,false});
    menu_.open(c,2);
}
void PlayerScreen::subtitle_search_select(int value){
    if(subtitle_busy_||finished_||party_playback_)return;
    auto srv=server_; auto key=item_.rating_key;
    if(subtitle_search_stage_==1){
        static const char* codes[]={"en","ro","es","fr","de","it","pt","hu","pl","ru","ja","ko","zh","ar","tr"};
        if(value<0||value>=15)return;
        std::string lang=codes[value];subtitle_busy_=true;subtitle_notice_="Searching Plex for subtitles...";
        ctx_.exec.async<util::Result<std::vector<plex::PlexServer::SubtitleResult>>>([srv,key,lang]{return srv->search_subtitles(key,lang);},[this,sid=session_](auto r){
            if(part_timeline_&&(sid!=session_||starting_))return;
            subtitle_busy_=false;if(finished_||server_stopped_||sleep_stop_.active()||up_next_||completion_pending_||completion_waiting_for_queue_)return;
            if(!r||r->empty()){subtitle_search_stage_=0;subtitle_notice_=r?"No subtitles found":"Subtitle search failed: "+r.error;return;}
            subtitle_results_=std::move(*r);
            if(subtitle_results_.empty()){subtitle_search_stage_=0;subtitle_notice_="No supported subtitles found";return;}
            subtitle_search_stage_=2;subtitle_notice_.clear();OptionsMenu::Columns c;
            for(size_t i=0;i<subtitle_results_.size();++i){const auto& s=subtitle_results_[i];c[2].push_back({s.label+(s.provider.empty()?"":" · "+s.provider)+(s.forced?" · Forced":"")+(s.hearing_impaired?" · SDH":"")+(s.codec.empty()?"":"  ["+s.codec+"]"),static_cast<int>(i),false});}menu_.open(c,2);
        },life_);
    }else if(subtitle_search_stage_==2&&value>=0&&static_cast<size_t>(value)<subtitle_results_.size()){
        auto selected=subtitle_results_[value];subtitle_busy_=true;subtitle_notice_="Downloading subtitle on Plex...";
        std::set<int> known;for(const auto& v:item_.versions)for(const auto& p:v.parts)for(const auto& s:p.streams)if(s.type==3)known.insert(s.id);for(auto s:item_.subtitle_streams())known.insert(s->id);
        const auto part=item_.parts.empty()?std::string():item_.parts.front().key;
        using Download=util::Result<std::pair<plex::MediaItem,int>>;
        ctx_.exec.async<Download>([srv,key,selected,known,part]{
            auto r=srv->download_subtitle(key,selected);if(!r)return Download::fail(r.error,r.http_status);
            for(int i=0;i<8;++i){std::this_thread::sleep_for(std::chrono::milliseconds(750));auto m=srv->metadata(key);if(!m)continue;
                if(m->parts.empty()||m->parts.front().key!=part){
                    auto found=std::find_if(m->parts.begin(),m->parts.end(),[&](const auto& p){return p.key==part;});if(found==m->parts.end())continue;auto exact=*found;m->parts={std::move(exact)};
                }
                std::vector<int> candidates;for(auto s:m->subtitle_streams())if(s->id>0&&!known.count(s->id)&&s->codec==selected.codec)candidates.push_back(s->id);
                if(candidates.size()==1)return Download::ok({*m,candidates.front()});}
            return Download::fail("Downloaded; new stream not yet identified. Reopen the title to refresh tracks.");
        },[this,sid=session_](Download r){if(part_timeline_&&(sid!=session_||starting_))return;subtitle_busy_=false;subtitle_search_stage_=0;if(finished_||server_stopped_||sleep_stop_.active()||up_next_||completion_pending_||completion_waiting_for_queue_)return;
            if(!r){subtitle_notice_=r.error;return;}const auto at=pos();
            // Keep the selected media version intact; only refresh its subtitle metadata when the part matches.
            if(!item_.parts.empty()&&!r->first.parts.empty()&&item_.parts.front().key==r->first.parts.front().key)item_.parts.front().streams=r->first.parts.front().streams;
            else {subtitle_notice_="Subtitle downloaded; reopen this media version to activate it";return;}
            (void)at;activate_external_subtitle(r->second);
        },life_);
    }
}
void PlayerScreen::activate_external_subtitle(int id,bool persist){
    if(server_stopped_||finished_||sleep_stop_.active()||up_next_||completion_pending_||completion_waiting_for_queue_)return;
    if(ctx_.sleep_timer.due(ctx_.sleep_now())){expire_sleep_timer();return;}
    if(select_server_bitmap(id,pos()))return;
    for(auto* s:item_.subtitle_streams())if(s->id==id && !s->key.empty()){
        const auto codec=s->codec;
        const bool styled=webzy::native_ass_codec(codec);
        
        if(!styled&&codec!="srt"&&codec!="subrip"&&codec!="webvtt"&&codec!="vtt"&&codec!="text"){subtitle_notice_="External subtitle format not supported locally: "+codec;return;}
        auto srv=server_;auto path=s->key;subtitle_busy_=true;external_sub_pending_id_=id;subtitle_notice_="Loading subtitle...";
        struct Download {std::string script;std::vector<media::SrtCue> text;};
        ctx_.exec.async<util::Result<Download>>([srv,path,styled]{auto r=srv->subtitle_file(path,4*1024*1024);if(!r)return util::Result<Download>::fail(r.error);
            Download out;
            {out.text=styled?media::parse_ass_text(*r):media::parse_srt(*r);if(!styled&&out.text.empty())return util::Result<Download>::fail("No valid subtitle cues");if(styled)out.script=std::move(*r);}
            return util::Result<Download>::ok(std::move(out));
        },[this,id,styled,persist,part=active_part_,sid=session_](auto r){if(part!=active_part_||sid!=session_||starting_)return;subtitle_busy_=false;external_sub_pending_id_=0;report_ms_=2000;if(finished_||server_stopped_||sleep_stop_.active()||up_next_||completion_pending_||completion_waiting_for_queue_)return;if(!r){subtitle_notice_=r.error;return;}
            if(styled){if(!external_ass_.load(r->script,true)&&r->text.empty()){subtitle_notice_="No valid ASS subtitle cues";return;}}
            else external_ass_.reset();
            const bool restart=mode_==Mode::Transcode&&sub_id_>0;
            ctx_.player.select_track("sub",0);preferred_subtitle_index_=-2;if(persist)persist_stream(false,id);sub_id_=0;external_cues_=std::move(r->text);external_sub_id_=id;external_styled_=styled;report_ms_=2000;
            subtitle_notice_.clear();
            if(restart){auto at=pos();new_session();ctx_.player.stop();start(at);}
        },life_);return;
    }
    subtitle_notice_="Downloaded subtitle has no external file path";
}
void PlayerScreen::persist_stream(bool audio,int id){
    report_ms_=2000; // send the actual selected tracks on the next available timeline report
    if(item_.parts.empty()||item_.parts.front().id<=0)return;
    auto& part=item_.parts.front();
    if(id!=0&&!std::any_of(part.streams.begin(),part.streams.end(),[&](const auto& s){return s.id==id&&s.type==(audio?2:3);}))return;
    // Subtitle preference changes also carry the current Direct Play session
    // identity, so PMS can associate the selection with the active player.
    if(!server_->queue_stream_selection(part.id,audio,id,!audio&&mode_==Mode::Direct?session_:std::string{}))return;
    for(auto& s:part.streams)if(s.type==(audio?2:3))s.selected=s.id==id;
    for(auto& v:item_.versions)for(auto& p:v.parts)if(p.id==part.id)p.streams=part.streams;
    if(audio){audio_id_=id;for(const auto& s:part.streams)if(s.type==2&&s.id==id)preferred_audio_index_=s.index;}
    else {sub_id_=0;preferred_subtitle_index_=-2;for(const auto& s:part.streams)if(s.type==3&&s.id==id&&s.key.empty()){sub_id_=id;preferred_subtitle_index_=webzy::valid_stream_index(s.index)?s.index:-2;}}
    auto srv=server_;ctx_.exec.submit([srv]{srv->flush_stream_selections();});
}
void PlayerScreen::persist_engine_stream(bool audio,int id){
    report_ms_=2000;
    if(mode_!=Mode::Direct)return;
    if(!audio&&id==0){preferred_subtitle_index_=-2;persist_stream(false,0);return;}
    for(const auto& t:ctx_.player.tracks())if(t.type==(audio?"audio":"sub")&&t.id==id&&t.stream_index>=0){
        for(const auto* s:item_.streams_of(audio?2:3))if(s->key.empty()&&s->index==t.stream_index){
            (audio?preferred_audio_index_:preferred_subtitle_index_)=t.stream_index;
            persist_stream(audio,s->id);return;
        }
    }
}
void PlayerScreen::timing_menu(int focus){
    menu_.close();subtitle_timing_open_=true;subtitle_timing_focus_=mode_==Mode::Transcode&&!external_sub_id_?3:std::clamp(focus,0,3);preview_.cancel();controls_.info=false;
}
void PlayerScreen::menu_select(int col, int value) {
    const bool allow_end=item_.type=="movie"||item_.type=="episode"||!cinema_remaining_.empty();
    if(sleep_menu_){if(sleep_timer_allowed(ctx_,party_playback_))select_sleep_timer(menu_,ctx_,allow_end,col,value);return;}
    if(col==3)return;
    if(col==2&&!subtitle_search_stage_&&value==-111){menu_.close();preview_.cancel();subtitle_appearance_.open();controls_.info=false;skip_focus_=false;return;}
    if(col==2&&!subtitle_search_stage_&&value==-110){timing_menu();return;}
    if(col==2&&value==-100){subtitle_search_menu();return;}
    if(value==-101)return;
    if(value==-102){subtitle_notice_="Subtitle is listed by Plex but absent from the active container";return;}
    if(col==2&&subtitle_search_stage_){subtitle_search_select(value);return;}
    const int64_t at = pos();
    if (col == 0) {
        if(party_playback_||!ctx_.player.supports_hls()||!ctx_.settings.allow_server_transcoding)return;
        if (value == quality_) return;
        // Capture the actual local selection before switching to server IDs.
        // Language-based Direct Play can differ from the Plex default.
        if(mode_==Mode::Direct){
            const auto selected=timeline_streams().first;
            for(const auto* stream:item_.audio_streams()){
                if(selected>0 && stream->id==selected){
                    audio_id_=selected;
                    preferred_audio_index_=stream->index;
                    break;
                }
            }
        }
        resume_paused_=ctx_.player.state()==webzy::PlaybackState::Paused;
        quality_ = value;
        mode_ = (ctx_.settings.allow_direct_play && quality_ == 0 && !server_track_override_ && !server_bitmap_selected()) ? Mode::Direct : Mode::Transcode;
        if (ctx_.settings_admin()) {
            const auto scope = server_->scope();
            if (app::server_quality(ctx_.storage, scope) >= 0) {
                ctx_.settings_error_ms = app::save_server_quality(ctx_.storage, scope, quality_) ? 0 : 6000;
            } else {
                ctx_.settings.quality = quality_;
                ctx_.save_settings();
            }
        }
        WLOG_I("player: quality -> %s (restart at %lldms)", app::quality_options()[quality_].label, (long long)at);
        new_session();
        ctx_.player.stop();
        start(at);
        return;
    }
    const bool audio = col == 1;
    if(col==2&&subtitle_busy_)return;
    if(col==2&&value<=-1000000){select_server_bitmap(-value-1000000,at);return;}
    if(col==2&&value==0&&mode_==Mode::Transcode&&server_bitmap_selected()&&quality_==0&&ctx_.settings.allow_direct_play&&!server_track_override_){
        persist_stream(false,0);sub_id_=0;preferred_subtitle_index_=-2;new_session();ctx_.player.stop();stream_started_=false;mode_=Mode::Direct;start(at);return;
    }
    if(col==2&&value<=-1000){activate_external_subtitle(-value-1000);return;}
    if(col==2){subtitle_notice_.clear();external_cues_.clear();external_sub_id_=0;external_ass_.reset();external_styled_=false;}
    if(col==2&&value==0&&mode_==Mode::Direct){ctx_.player.select_track("sub",0);persist_engine_stream(false,0);return;}
    if(col==2&&mode_==Mode::Direct&&!ctx_.player.supports_client_subtitles())for(const auto& t:ctx_.player.tracks())if(t.type=="sub"&&t.id==value&&!webzy::native_text_codec(t.codec)){subtitle_notice_="Native rendering not supported: "+t.codec;return;}
    if (engine_tracks_[col]) {
        persist_engine_stream(audio,value);
        // Retire the old command lane before the native audio change reloads its source.
        // Rebind the same media identity so the current room snapshot drives the new session.
        if(audio && party_playback_ && ctx_.watch && attached_ && !ctx_.player.supports_client_subtitles()) {
            auto& party=ctx_.watch->party();
            party.detach_player();adapter_.abort(party);
            ctx_.player.select_track("audio",value);
            party.attach_player(&adapter_,party_ref_);
        } else ctx_.player.select_track(audio ? "audio" : "sub", value);
        return;
    }  // switched inside the file
    if(col==2&&mode_==Mode::Direct&&!ctx_.player.supports_client_subtitles()){subtitle_notice_="Wait for native subtitle tracks to load";return;}
    if(party_playback_||!ctx_.player.supports_hls())return;
    if(!ctx_.settings.allow_server_transcoding){subtitle_notice_="Server side transcoding is disabled in Settings";return;}
    persist_stream(audio,value);
    (audio ? audio_id_ : sub_id_) = value;                                                          // server-side choice: restart
    server_track_override_=true;
    mode_ = Mode::Transcode;
    WLOG_I("player: %s stream -> %d (restart at %lldms)", audio ? "audio" : "subtitle", value, (long long)at);
    new_session();
    ctx_.player.stop();
    start(at);
}

// Room controls are an overlay, not a new screen: the player and Party keep ticking.
std::vector<PlayerScreen::PartyAction> PlayerScreen::party_actions() {
    return room_actions(ctx_,[this]{party_panel_=false;},[this]{finish();});
}
void PlayerScreen::draw_party_panel(IRenderer& r){
    draw_room_panel(ctx_,r,party_focus_,party_actions(),[this](Rect rc,int id){add_hit(rc,id);});
}

// ------------------------------------------------------------------ input
void PlayerScreen::on_key_down(Key k, bool repeat) {
    if(bookmarks_.is_open()){if(!repeat||Screen::accepts_repeat(k))on_key(k);return;}
    if(sleep_stop_.active()){if(!repeat)on_key(k);return;}
    if(!ui::SeekPreview::is_seek(k)||(!preview_.target()&&!hover_preview_&&!released_preview_))last_seek_preview_key_.clear();
    hover_preview_.reset();released_preview_.reset();
    if(chapters_open_){if(!repeat||k==Key::Left||k==Key::Right)on_key(k);return;}
    if(server_stopped_||up_next_||queue_open_||completion_pending_||completion_waiting_for_queue_){if(!repeat||k==Key::Up||k==Key::Down)on_key(k);return;}
    if(subtitle_appearance_.is_open()){if(!repeat||Screen::accepts_repeat(k))on_key(k);return;}
    if(subtitle_timing_open_){if(!repeat||k==Key::Left||k==Key::Right)on_key(k);return;}
    if(!menu_.is_open()&&!party_panel_&&ui::SeekPreview::is_seek(k)&&(controls_.focus<0||k==Key::Forward||k==Key::Rewind)) {
        if(finished_||starting_||!error_.empty()||!stream_started_)return;
        if(party_playback_&&ctx_.watch&&(!ctx_.watch->party().bound()||!ctx_.watch->party().room()||(!ctx_.watch->party().is_host()&&!ctx_.watch->party().room()->everyone_controls)))return;
        if(repeat&&!preview_.target())return;
        skip_focus_=false;cinema_skip_focus_=false;controls_.hidden=false;preview_.press(k,committed_seek_.value_or(pos()),0,duration());overlay_ms_=4000;return;
    }
    if(k==Key::Up&&repeat&&!menu_.is_open())return;
    if(k==Key::Back&&preview_.target()){preview_.cancel();return;}
    if(!repeat)preview_.cancel();
    Screen::on_key_down(k,repeat);
}
void PlayerScreen::on_key_up(Key k) {
    if(bookmarks_.is_open())return;
    if(sleep_stop_.active())return;
    if(auto target=preview_.release(k)){
        seek_to(*target);
        // A tap may be shorter than even a single HTTP round trip. Retain the
        // image target independently of the actual seek/position reporting.
        if(committed_seek_&&*committed_seek_==*target){released_preview_=*target;released_preview_ms_=1000;}
    }
}
void PlayerScreen::on_key(Key k) {
    if(sleep_stop_.active()){if(sleep_stop_.failed()&&(k==Key::Ok||k==Key::Back))finish();return;}
    last_seek_preview_key_.clear();hover_preview_.reset();released_preview_.reset();
    if(server_stopped_){if(k==Key::Ok||k==Key::Back)finish();return;}
    if(up_next_&&post_play_){
        if(k==Key::Back){finish();return;}
        int count=int(recommendations_.size());
        if(k==Key::Up)recommendation_done_focus_=true;
        if(k==Key::Down&&count>0)recommendation_done_focus_=false;
        if(!recommendation_done_focus_&&count>0){
            if(k==Key::Left)recommendation_focus_=std::max(0,recommendation_focus_-1);
            if(k==Key::Right)recommendation_focus_=std::min(count-1,recommendation_focus_+1);
        }
        if(k==Key::Ok)open_recommendation();
        return;
    }
    if(up_next_&&cinema_transition_){if(k==Key::Back)finish();return;}
    if(up_next_){if(k==Key::Back){finish();return;}if(k==Key::Left||k==Key::Right)up_next_focus_=1-up_next_focus_;if(k==Key::Ok){if(up_next_focus_==1)finish();else switch_episode(next_episode_);}return;}
    if(bookmarks_.is_open()&&k==Key::Back){bookmark_keypress(k);return;}
    if(completion_pending_||completion_waiting_for_queue_||terminal_pending_)return;
    if(bookmarks_.is_open()){bookmark_keypress(k);return;}
    if(chapters_open_){
        if(!has_chapters()||starting_||!error_.empty()||ctx_.player.state()==webzy::PlaybackState::Ended||ctx_.player.state()==webzy::PlaybackState::Error){chapters_open_=false;return;}
        if(k==Key::Back||k==Key::Up){chapters_open_=false;overlay_ms_=4000;return;}
        if(k==Key::Left||k==Key::Right){chapter_focus_=std::clamp(chapter_focus_+(k==Key::Left?-1:1),0,int(item_.chapters.size())-1);return;}
        if(k==Key::Ok){chapters_open_=false;seek_to(item_.chapters[chapter_focus_].start_ms);return;}
        if(k!=Key::PlayPause)return;
        chapters_open_=false;
    }
    if(queue_open_){if(k==Key::Back){queue_open_=false;return;}if(k==Key::Up)queue_index_=std::max(0,queue_index_-1);if(k==Key::Down)queue_index_=std::min(int(episode_queue_.size())-1,queue_index_+1);if(k==Key::Ok&&queue_index_>=0&&queue_index_<int(episode_queue_.size())){auto target=episode_queue_[queue_index_];queue_open_=false;if(playlist_position_>=0?queue_index_!=playlist_position_:target.rating_key!=item_.rating_key)switch_episode(target,queue_index_);}return;}
    if(terminal_pending_||(stream_started_&&(ctx_.player.state()==webzy::PlaybackState::Ended||ctx_.player.state()==webzy::PlaybackState::Error)))return;
    if(subtitle_appearance_.is_open()){if(subtitle_appearance_.key(k,ctx_.settings)){ctx_.save_settings();ctx_.player.set_subtitle_style(ctx_.settings.subtitle_style,ctx_.settings.subtitle_size);}overlay_ms_=4000;return;}
    if(subtitle_timing_open_){
        const bool unavailable=mode_==Mode::Transcode&&!external_sub_id_;
        if(k==Key::Back){subtitle_timing_open_=false;overlay_ms_=0;return;}
        if(unavailable)subtitle_timing_focus_=3;
        if(k==Key::Left&&!unavailable){subtitle_timing_focus_=std::max(0,subtitle_timing_focus_-1);return;}
        if(k==Key::Right&&!unavailable){subtitle_timing_focus_=std::min(3,subtitle_timing_focus_+1);return;}
        if(k!=Key::Ok)return;
        if(subtitle_timing_focus_==3){subtitle_timing_open_=false;overlay_ms_=0;return;}
        if(subtitle_timing_focus_==0)subtitle_delay_ms_=std::max(-10000,subtitle_delay_ms_-250);
        else if(subtitle_timing_focus_==1)subtitle_delay_ms_=std::min(10000,subtitle_delay_ms_+250);
        else if(subtitle_timing_focus_==2)subtitle_delay_ms_=0;
        else return;
        ctx_.player.set_subtitle_delay_ms(subtitle_delay_ms_);return;
    }
    if(party_panel_){
        if(k==Key::Back||k==Key::Blue){party_panel_=false;return;}
        auto a=party_actions();party_focus_=std::clamp(party_focus_,0,static_cast<int>(a.size())-1);
        if(k==Key::Up)party_focus_=std::max(0,party_focus_-1);
        else if(k==Key::Down)party_focus_=std::min(static_cast<int>(a.size())-1,party_focus_+1);
        else if(k==Key::Ok)a[party_focus_].run();
        return;
    }
    if(k==Key::Blue&&party_playback_&&ctx_.watch&&!starting_&&error_.empty()&&!menu_.is_open()){party_panel_=true;party_focus_=0;return;}
    if (menu_.is_open()) {
        int col = 0, value = 0;
        if (menu_.on_key(k, &col, &value)) menu_select(col, value);
        return;
    }
    if(!cinema_skip_visible())cinema_skip_focus_=false;
    if(cinema_skip_visible()){
        if(cinema_skip_focus_){
            if(k==Key::Ok){skip_cinema();return;}
            if(k==Key::Down||k==Key::Back||k==Key::Up){
                cinema_skip_focus_=false;controls_.timeline();
                if(k==Key::Up){controls_.hidden=true;overlay_ms_=0;}else overlay_ms_=4000;
                return;
            }
            cinema_skip_focus_=false;
        }
        if(k==Key::Up&&controls_.focus<0){cinema_skip_focus_=true;overlay_ms_=4000;return;}
    }
    if(skip_focus_&&skip_prompt_visible()&&!controls_.info){
        if(k==Key::Ok){accept_skip_prompt();return;}
        if(k==Key::Back){skip_focus_=false;skip_remaining_ms_=0;return;}
        if(k==Key::Down){skip_focus_=false;controls_.down();controls_.hidden=false;overlay_ms_=4000;return;}
        if(k==Key::Up){skip_focus_=false;controls_.timeline();controls_.hidden=false;overlay_ms_=4000;return;}
    }
    if(k==Key::Up&&controls_.focus<0&&skip_prompt_visible()&&!controls_.info){skip_focus_=true;return;}
    if (k == Key::Back) { if(controls_.info){controls_.info=false;return;} if(controls_.focus>=0){controls_.timeline();overlay_ms_=0;return;} finish(); return; }
    if (!error_.empty() || starting_) return;
    const bool was_visible = !controls_.hidden && (overlay_ms_>0 || controls_.focus>=0 || ctx_.player.state()==webzy::PlaybackState::Paused);
    if(k==Key::Up && was_visible && controls_.focus<0){controls_.hidden=true;overlay_ms_=0;return;}
    controls_.hidden=false;
    overlay_ms_ = 4000;
    switch (k) {
        case Key::Ok: if(controls_.focus>=0){activate_control();break;} [[fallthrough]];
        case Key::PlayPause:
            if(party_playback_&&ctx_.watch){auto& p=ctx_.watch->party();ctx_.watch->error=!ctx_.player.paused_for_sync()?p.pause():p.play();break;}
            if (ctx_.player.state() == webzy::PlaybackState::Playing) { ctx_.player.pause(); }
            else { ctx_.player.play(); }
            break;
        case Key::Left: if(controls_.focus>=0){controls_.move(-1,party_playback_,false,previous_episode_.has_value(),next_episode_.has_value(),!party_playback_&&!episode_queue_.empty(),false,sleep_timer_allowed(ctx_,party_playback_));break;} [[fallthrough]];
        case Key::Rewind: seek_to(pos() - 10000); break;
        case Key::Right: if(controls_.focus>=0){controls_.move(1,party_playback_,false,previous_episode_.has_value(),next_episode_.has_value(),!party_playback_&&!episode_queue_.empty(),false,sleep_timer_allowed(ctx_,party_playback_));break;} [[fallthrough]];
        case Key::Forward: seek_to(pos() + 30000); break;
        case Key::Up: controls_.timeline(); break;
        case Key::Down: if(controls_.focus>=0&&has_chapters()&&!controls_.info)open_chapters();else controls_.down(); break;
        case Key::Green: controls_.info=!controls_.info; diagnostics_.reset(); break;
        case Key::Yellow: open_menu(); break;
        default: break;
    }
}

std::string PlayerScreen::bookmark_key() const {
    if(!ctx_.settings.playback_bookmarks||party_playback_||(ctx_.watch&&ctx_.watch->active())||!server_||!ctx_.providers.current(server_)||!server_->accepts(item_.source)||item_.trailer()||!cinema_remaining_.empty())return {};
    return app::Bookmarks::key({server_->scope(),provider::Resource::Item,item_.rating_key},item_.type);
}
std::optional<int64_t> PlayerScreen::bookmark_position() const {
    if(bookmark_key().empty()||finished_||server_stopped_||starting_||!stream_started_||!error_.empty()||episode_switch_pending_||terminal_pending_||completion_pending_||completion_waiting_for_queue_||up_next_||sleep_stop_.active()||!ctx_.player.progress_valid()||ctx_.player.seek_pending()||ctx_.player.buffering()||committed_seek_||preview_.target())return {};
    auto state=ctx_.player.state();if(state!=webzy::PlaybackState::Playing&&state!=webzy::PlaybackState::Paused)return {};
    auto at=pos();if(at<0||at>=duration())return {};return at;
}
void PlayerScreen::bookmark_keypress(Key k){
    bookmarks_.key(k,ctx_.storage,bookmark_key(),bookmark_position(),duration(),[this](int64_t at){seek_to(at);});overlay_ms_=4000;
}

void PlayerScreen::activate_control() {
    controls_.bookmarks=!bookmark_key().empty();
    switch(controls_.vod_action(party_playback_,previous_episode_.has_value(),next_episode_.has_value(),!party_playback_&&!episode_queue_.empty(),false,sleep_timer_allowed(ctx_,party_playback_))){
        case PlayerControls::Bookmark: preview_.cancel();controls_.info=false;skip_focus_=false;bookmarks_.open(ctx_.storage,bookmark_key(),!ctx_.set_desktop_fullscreen||ctx_.settings.desktop_onscreen_keyboard);break;
        case PlayerControls::Play: on_key(Key::PlayPause);break;
        case PlayerControls::Subtitles: open_menu(2);break;
        case PlayerControls::Audio: open_menu(1);break;
        case PlayerControls::Quality: open_menu(0);break;
        case PlayerControls::Timer: if(sleep_timer_allowed(ctx_,party_playback_)){sleep_menu_=true;controls_.info=false;open_sleep_timer(menu_,ctx_,item_.type=="movie"||item_.type=="episode"||!cinema_remaining_.empty());}break;
        case PlayerControls::Info: controls_.info=!controls_.info;diagnostics_.reset();break;
        case PlayerControls::Room: on_key(Key::Blue);break;
        case PlayerControls::Previous: switch_episode(previous_episode_,playlist_position_-1);break;
        case PlayerControls::Next: switch_episode(next_episode_);break;
        case PlayerControls::Queue: skip_focus_=false;preview_.cancel();controls_.info=false;queue_open_=true;queue_index_=playlist_position_>=0?playlist_position_:int(std::find_if(episode_queue_.begin(),episode_queue_.end(),[&](const auto& e){return e.rating_key==item_.rating_key;})-episode_queue_.begin());break;
        default:break;
    }
}

void PlayerScreen::focus_hit(int id) {
    if(server_stopped_||sleep_stop_.active())return;
    if(bookmarks_.is_open()){bookmarks_.hover(id);return;}
    if(up_next_&&post_play_){if(id==6099)recommendation_done_focus_=true;else if(id>=6100&&id<6100+int(recommendations_.size())){recommendation_focus_=id-6100;recommendation_done_focus_=false;}return;}
    if(up_next_){if(id==4100||id==4101)up_next_focus_=id-4100;return;}
    if(chapters_open_){if(id>=kChapterHit&&id<kChapterHit+int(item_.chapters.size()))chapter_focus_=id-kChapterHit;return;}
    if(id==kChapterShelf&&has_chapters()){controls_.down();controls_.hidden=false;overlay_ms_=4000;return;}
    if(queue_open_){if(id>=4200&&id<4200+int(episode_queue_.size()))queue_index_=id-4200;return;}
    if(subtitle_appearance_.is_open()){subtitle_appearance_.hover(id);return;}
    if(subtitle_timing_open_){if(id>=2110&&id<=2113)subtitle_timing_focus_=id-2110;return;}
    if(party_panel_){if(id>=kPartyActionHit)party_focus_=id-kPartyActionHit;return;}
    if (menu_.is_open()) { menu_.hover(id); return; }
    if(id==904&&cinema_skip_visible()){cinema_skip_focus_=true;controls_.timeline();overlay_ms_=4000;return;}
    cinema_skip_focus_=false;
    if(id==kSkipHit&&skip_prompt_visible()){skip_focus_=true;controls_.timeline();return;}
    skip_focus_=false;controls_.hidden=false;controls_.hit(id,party_playback_,false,previous_episode_.has_value(),next_episode_.has_value(),!party_playback_&&!episode_queue_.empty(),false,sleep_timer_allowed(ctx_,party_playback_)); overlay_ms_ = 4000;  // pointer movement reveals the controls
}

void PlayerScreen::on_pointer_move(int x,int y){
    if(sleep_stop_.active())return;
    if(bookmarks_.is_open()||subtitle_appearance_.is_open()){Screen::on_pointer_move(x,y);return;}
    if(!preview_.target()&&!hover_preview_&&!released_preview_)last_seek_preview_key_.clear();
    hover_preview_.reset();
    if(!server_stopped_&&!finished_&&!starting_&&!up_next_&&!queue_open_&&!chapters_open_&&!menu_.is_open()&&!party_panel_&&!subtitle_timing_open_&&!controls_.info&&!terminal_pending_&&!completion_pending_&&!completion_waiting_for_queue_&&error_.empty()&&stream_started_&&duration()>0&&x>=kBarX&&x<=kBarX+kBarW&&y>=kBarY-chapter_lift()-18&&y<=kBarY-chapter_lift()+18){
        released_preview_.reset();hover_preview_=int64_t(double(duration())*(x-kBarX)/kBarW);hover_preview_ms_=1000;
        controls_.timeline();controls_.hidden=false;skip_focus_=false;overlay_ms_=4000;return;
    }
    if(!preview_.target()&&!released_preview_)last_seek_preview_key_.clear();
    Screen::on_pointer_move(x,y);
}
void PlayerScreen::on_scroll(int dy){
    if(bookmarks_.is_open()){if(dy)on_key(dy>0?Key::Up:Key::Down);return;}
    if(chapters_open_){if(dy)on_key(dy>0?Key::Left:Key::Right);return;}
    Screen::on_scroll(dy);
}
bool PlayerScreen::on_pointer_click(int x, int y) {
    if(sleep_stop_.active()){if(sleep_stop_.failed()&&hit_at(x,y)==SleepStop::DismissHit)finish();return true;}
    hover_preview_.reset();released_preview_.reset();
    if(server_stopped_){if(hit_at(x,y)==903)finish();return true;}
    if(bookmarks_.is_open()){if(bookmarks_.hover(hit_at(x,y)))on_key(Key::Ok);return true;}
    if(chapters_open_){
        if(terminal_pending_||completion_pending_||completion_waiting_for_queue_||starting_||!error_.empty()||ctx_.player.state()==webzy::PlaybackState::Ended||ctx_.player.state()==webzy::PlaybackState::Error)return true;
        int id=hit_at(x,y);if(id>=kChapterHit&&id<kChapterHit+int(item_.chapters.size())){focus_hit(id);on_key(Key::Ok);return true;}
        const int bar=kBarY-chapter_lift();chapters_open_=false;overlay_ms_=4000;
        if(controls_.hit(id,party_playback_,false,previous_episode_.has_value(),next_episode_.has_value(),!party_playback_&&!episode_queue_.empty(),false,sleep_timer_allowed(ctx_,party_playback_))){activate_control();return true;}
        if(duration()>0&&x>=kBarX&&x<=kBarX+kBarW&&y>=bar-24&&y<=bar+40){controls_.timeline();seek_to(duration()*(x-kBarX)/kBarW);}
        return true;
    }
    if(up_next_&&post_play_){int id=hit_at(x,y);if(id==6099||(id>=6100&&id<6100+int(recommendations_.size()))){focus_hit(id);open_recommendation();}return true;}
    if(up_next_||queue_open_){const int hit=hit_at(x,y);if((up_next_&&(hit==4100||hit==4101))||(queue_open_&&hit>=4200&&hit<4200+int(episode_queue_.size()))){focus_hit(hit);on_key(Key::Ok);}return true;}
    if(completion_pending_||completion_waiting_for_queue_||terminal_pending_)return true;
    if(terminal_pending_||(stream_started_&&(ctx_.player.state()==webzy::PlaybackState::Ended||ctx_.player.state()==webzy::PlaybackState::Error)))return true;
    preview_.cancel();
    const int id = hit_at(x, y);
    if(subtitle_appearance_.is_open()){if(subtitle_appearance_.click(id,ctx_.settings)){ctx_.save_settings();ctx_.player.set_subtitle_style(ctx_.settings.subtitle_style,ctx_.settings.subtitle_size);}overlay_ms_=4000;return true;}
    if(subtitle_timing_open_){if(id>=2110&&id<=2113){subtitle_timing_focus_=id-2110;on_key(Key::Ok);}return true;}
    if(party_panel_){if(id>=kPartyActionHit){party_focus_=id-kPartyActionHit;on_key(Key::Ok);}return true;}
    if(id==kPartyHit){on_key(Key::Blue);return true;}
    if (menu_.is_open()) {
        int col = 0, value = 0;
        if (menu_.choose_hit(id, &col, &value)) menu_select(col, value);
        else if (!menu_.inside(x, y)) menu_.close();  // click outside closes
        return true;
    }
    if (!error_.empty() || starting_) return false;
    if(id==904){if(cinema_skip_visible())skip_cinema();return true;}
    if(id==kSkipHit){accept_skip_prompt();return true;}
    if(id==kChapterShelf&&has_chapters()){open_chapters();return true;}
    skip_focus_=false;
    if (controls_.hit(id,party_playback_,false,previous_episode_.has_value(),next_episode_.has_value(),!party_playback_&&!episode_queue_.empty(),false,sleep_timer_allowed(ctx_,party_playback_))) { activate_control(); return true; }
    const int64_t dur = duration();
    if (overlay_ms_ > 0 && dur > 0 && y >= kBarY - chapter_lift() - 24 && y <= kBarY - chapter_lift() + 40 && x >= kBarX && x <= kBarX + kBarW) {
        controls_.timeline();
        const auto target=dur * (x - kBarX) / kBarW;
        seek_to(target);  // click on the progress bar seeks
        if(committed_seek_&&*committed_seek_==target){released_preview_=target;released_preview_ms_=1000;}
        overlay_ms_ = 4000;
        return true;
    }
    on_key(Key::PlayPause);  // anywhere else toggles play/pause
    return true;
}

// ------------------------------------------------------------------ drawing
void PlayerScreen::open_chapters(){
    if(!has_chapters())return;
    skip_focus_=false;preview_.cancel();hover_preview_.reset();released_preview_.reset();controls_.info=false;controls_.hidden=false;controls_.down();
    chapters_open_=true;chapter_focus_=0;overlay_ms_=4000;
    for(size_t i=0;i<item_.chapters.size();++i)if(item_.chapters[i].start_ms<=pos())chapter_focus_=int(i);
}
void PlayerScreen::request_preview_index(){
    if(preview_index_requested_||preview_probes_[active_part_].index_unavailable||!server_||server_->preview_index_url(item_).empty())return;
    preview_index_requested_=true;auto srv=server_;auto item=item_;
    ctx_.exec.async<std::optional<plex::BifIndex>>([srv,item=std::move(item)]{return srv->fetch_preview_index(item);},[this,generation=preview_index_generation_,part=active_part_](auto result){if(finished_||server_stopped_)return;if(!result)preview_probes_[part].index_unavailable=true;if(generation==preview_index_generation_)preview_index_=std::move(result);},life_);
}
int PlayerScreen::preview_texture(int64_t ms, std::string* ready_key){
    auto ready=[ready_key](int tex,const std::string& key){if(tex&&ready_key)*ready_key=key;return tex;};
    if(!server_)return 0;
    constexpr int size=320;
    const size_t target=part_timeline_?part_timeline_->index(ms):0;
    if(ready_key&&target!=last_seek_preview_part_){ready_key->clear();last_seek_preview_part_=target;}
    auto& probe=preview_probes_[target];
    const plex::MediaItem* source=&item_;
    plex::MediaItem local;
    if(part_timeline_){local.parts={movie_parts_[target]};local.duration_ms=part_timeline_->length(target);source=&local;ms=std::clamp<int64_t>(ms-part_timeline_->starts[target],0,local.duration_ms-1);}
    const auto url=server_->seek_thumbnail_url(*source,ms);if(url.empty())return 0;
    // Keep at most one full BIF in memory, for the active file. Other parts use
    // direct image URLs and independent probe state.
    if(target==active_part_)request_preview_index();
    if(target==active_part_&&preview_index_){
        if(auto* f=preview_index_->frame(ms)){
            auto key=server_->preview_index_url(*source)+"#frame-"+std::to_string(f->offset);
            if(auto tex=ctx_.images.get_encoded(key,preview_index_->jpeg(*f),size))return ready(tex,key);
            if(!ctx_.images.failed(key,size))return 0;
            // A valid BIF container can still contain an undecodable image.
        }
    }
    // Already-cached frames (including chapter cards) remain visible while
    // a different target is being fetched; this never starts a request.
    if(auto tex=ctx_.images.cached_texture(url,size))return ready(tex,url);
    if(probe.direct_unavailable)return 0;
    // Serialize direct-image probes for this player. In particular, do not
    // queue dozens of new URLs while waiting to learn whether the first exists.
    if(!probe.url.empty()){
        const auto status=ctx_.images.response_status(probe.url,size);
        // An evicted or deferred probe is not in flight. Do not fetch an old
        // target again just to discover its status; prefer the current target.
        if(!status&&ctx_.images.loading(probe.url,size))return 0;
        if(status&&*status==404){
            probe.direct_unavailable=true;
            WLOG_I("seek preview image: unavailable for this playback; no further direct requests");
            return 0;
        }
    }
    if(probe.url!=url){
        // Negative cache entries from an earlier player must not make a new
        // playback miss an index that has since been generated on the server.
        ctx_.images.forget_missing(url,size);
        probe.url=url;
    }
    // Network failures and other HTTP errors do not permanently disable
    // previews. The shared cache provides bounded retries for a target.
    return ready(ctx_.images.get(url,size),url);
}
int PlayerScreen::chapter_texture(const plex::Chapter& chapter){
    if(!server_)return 0;
    const auto url=server_->chapter_thumbnail_url(chapter.thumb);
    if(!url.empty()&&!ctx_.images.failed(url,320))return ctx_.images.get(url,320);
    return preview_texture(chapter.start_ms);
}
void PlayerScreen::draw_chapters(IRenderer& r){
    constexpr int visible=6,gap=16,w=(kScreenW-2*kMargin-(visible-1)*gap)/visible,h=w*9/16;
    r.draw_text("Chapters",kMargin,790,30,theme::kText);
    r.draw_text(std::to_string(chapter_focus_+1)+" / "+std::to_string(item_.chapters.size()),kScreenW-kMargin,794,23,theme::kTextDim,Align::Right);
    const int first=std::clamp(chapter_focus_-visible+2,0,std::max(0,int(item_.chapters.size())-visible));
    for(int i=first;i<int(item_.chapters.size())&&i<first+visible;++i){
        const auto& c=item_.chapters[i];const bool focused=i==chapter_focus_;
        Rect art{kMargin+(i-first)*(w+gap),834,w,h};
        r.fill_round_rect({art.x-4,art.y-4,art.w+8,art.h+8},12,focused?theme::kAccent:Color{35,40,47,215});
        r.fill_round_rect(art,8,{25,29,35,230});
        if(auto tex=chapter_texture(c))r.draw_texture_rounded(tex,art,8);
        else r.draw_text(std::to_string(i+1),art.x+art.w/2,art.y+art.h/2-19,32,theme::kTextDim,Align::Center);
        // Keep timestamps legible over bright chapter images.
        const auto time=util::format_clock(c.start_ms);const int tw=r.text_width(time,20)+20;
        r.fill_round_rect({art.x+art.w-tw-8,art.y+art.h-36,tw,28},6,{10,12,16,215});
        r.draw_text(time,art.x+art.w-18,art.y+art.h-33,20,theme::kText,Align::Right);
        r.draw_text(c.title,art.x,art.y+art.h+9,24,focused?theme::kAccent:theme::kText,Align::Left,art.w);
        add_hit({art.x-4,art.y-4,art.w+8,art.h+43},kChapterHit+i);
    }
}
void PlayerScreen::draw(IRenderer& r) {
    if(sleep_stop_.active()){sleep_stop_.draw(r,[this](Rect rc,int id){add_hit(rc,id);});return;}
    if(up_next_&&post_play_){draw_post_play(r);return;}
    if(up_next_&&cinema_transition_){r.clear({0,0,0,255});r.draw_text("Starting next video…",kScreenW/2,500,40,theme::kText,Align::Center);return;}
    if(up_next_){draw_up_next(r);return;}
    r.clear({0, 0, 0, static_cast<uint8_t>(!server_stopped_&&ctx_.player.hardware_video_plane()?0:255)});
    if(!menu_.is_open()) add_hit({0, 0, kScreenW, kScreenH}, 999);
    if (!error_.empty()) {
        r.draw_text(server_stopped_?"Playback stopped by Plex":"Playback failed", kScreenW / 2, 370, 46, theme::kText, Align::Center);
        int y=450;for(const auto& line:(server_stopped_?wrap_server_notice(r,error_,32,1400,7):wrap_text(r,error_,32,1400,4))){r.draw_text(line,kScreenW/2,y,32,theme::kText,Align::Center,1400);y+=45;}
        if(server_stopped_){Rect b{760,790,400,76};draw_button(r,b,"OK",true);add_hit(b,903);}
        else r.draw_text("Back: return", kScreenW / 2, 680, 30, theme::kTextDim, Align::Center);
        return;
    }
    if (starting_) { r.draw_text("Starting playback...", kScreenW / 2, 500, 40, theme::kText, Align::Center); return; }
    webzy::VideoFrame frame;
    if (ctx_.player.video_frame(frame)) r.draw_video(frame.rgba, frame.w, frame.h, frame.stride, {0, 0, kScreenW, kScreenH});
    if(bookmarks_.is_open()){bookmarks_.draw(r,[this](Rect rc,int id){add_hit(rc,id);},bookmark_position(),duration());return;}
    std::shared_ptr<const webzy::SubtitleBitmap> bitmap;
    const auto subtitle_position=external_sub_id_?ctx_.player.subtitle_position_ms():std::optional<int64_t>{};
    const auto cue_time=subtitle_position?*subtitle_position+offset_ms_-subtitle_delay_ms_:0;
    if(!external_sub_id_)bitmap=ctx_.player.subtitle_bitmap();
    else if(subtitle_position){
        if(ctx_.settings.subtitle_style.respect_ass&&external_ass_.loaded())bitmap=external_ass_.render(cue_time,item_.width>0?item_.width:1920,item_.height>0?item_.height:1080);
    }
    if(bitmap&&bitmap->canvas_w>0&&bitmap->canvas_h>0){
        Rect fit{0,0,kScreenW,kScreenH};
        int vw=item_.width>0?item_.width:bitmap->canvas_w,vh=item_.height>0?item_.height:bitmap->canvas_h;
        if(int64_t(vw)*kScreenH>int64_t(vh)*kScreenW){fit.h=int64_t(kScreenW)*vh/vw;fit.y=(kScreenH-fit.h)/2;}else{fit.w=int64_t(kScreenH)*vw/vh;fit.x=(kScreenW-fit.w)/2;}
        for(const auto& rect:bitmap->rects)r.draw_bitmap_overlay(rect.rgba.data(),rect.w,rect.h,{fit.x+int(int64_t(rect.x)*fit.w/bitmap->canvas_w),fit.y+int(int64_t(rect.y)*fit.h/bitmap->canvas_h),int(int64_t(rect.w)*fit.w/bitmap->canvas_w),int(int64_t(rect.h)*fit.h/bitmap->canvas_h)});
    }
    auto subtitle_text=ctx_.player.subtitle_text();
    if(external_sub_id_){subtitle_text.clear();if((!ctx_.settings.subtitle_style.respect_ass||!external_ass_.loaded())&&subtitle_position){for(const auto& cue:external_cues_)if(cue.start<=cue_time&&cue_time<cue.end){if(!subtitle_text.empty())subtitle_text+='\n';subtitle_text+=cue.text;}}}
    if(!subtitle_text.empty()){
        const int bottom=(!controls_.hidden&&(overlay_ms_>0||controls_.focus>=0||ctx_.player.state()==webzy::PlaybackState::Paused))?std::max(350,730-chapter_lift()):980;
        draw_styled_subtitle(r,subtitle_text,ctx_.settings.subtitle_style,ctx_.settings.subtitle_size,{80,100,1760,bottom-100});
    }
    if(subtitle_appearance_.is_open()){subtitle_appearance_.draw(r,ctx_.settings,[this](Rect rc,int id){add_hit(rc,id);});return;}
    if(!subtitle_notice_.empty()){r.fill_round_rect({160,65,1600,72},18,{13,15,19,235});r.draw_text(subtitle_notice_,kScreenW/2,82,30,theme::kText,Align::Center,1540);}
    if(party_playback_&&ctx_.watch){
        auto& p=ctx_.watch->party();
        r.fill_rect({0,0,kScreenW,100},{0,0,0,155});
        r.draw_text("Watch Together "+p.code()+(p.is_host()?"  Host":"  Guest")+(p.connection()==owp::ConnState::Reconnecting?"  Reconnecting":"")+(!ctx_.watch->error.empty()?"  "+ctx_.watch->error:""),kMargin,35,30,theme::kText,Align::Left,1380);
        Rect button{1550,20,285,65};draw_button(r,button,"Room (Blue)",false);add_hit(button,kPartyHit);
        if(party_panel_){draw_party_panel(r);return;}
    }
    if(!party_playback_&&!menu_.is_open()&&!subtitle_appearance_.is_open()&&!subtitle_timing_open_&&!controls_.info&&!chapters_open_&&!queue_open_){
        draw_network_advice(r,network_advisor_);
    }
    if(!menu_.is_open()&&!subtitle_appearance_.is_open()&&!subtitle_timing_open_&&!controls_.info&&!chapters_open_&&!queue_open_){
        if(skip_prompt_visible()){
            auto marker=shown_marker_;
            Rect rc{kScreenW-kMargin-330,kScreenH-535,330,72};
            std::string label=automatic_marker(*marker)?"Watch ":"Skip ";
            label+=item_.markers[*marker].kind==plex::PlaybackMarker::Kind::Intro?"intro":item_.markers[*marker].kind==plex::PlaybackMarker::Kind::Commercial?"commercials":"credits";
            const Color ink=skip_focus_?theme::kAccent:theme::kText;
            // Same neutral slate as the player action row, with lower opacity
            // so the video remains visible even while the prompt has focus.
            r.fill_round_rect(rc,14,skip_focus_?Color{34,40,48,195}:Color{34,40,48,155});
            // Shared, small vector icon and one integrated countdown strip.
            const int ix=rc.x+20,iy=rc.y+22;
            if(automatic_marker(*marker)){for(int j=0;j<20;++j)r.fill_rect({ix+j,iy+j/2,1,20-j},ink);}
            else {for(int j=0;j<17;++j)r.fill_rect({ix+j,iy+j/2,1,18-j},ink);r.fill_rect({ix+20,iy,3,20},ink);}
            const int label_size=28;
            r.draw_text(label,rc.x+55,rc.y+17,label_size,ink,Align::Left,rc.w-110);
            r.draw_text(std::to_string((skip_remaining_ms_+999)/1000),rc.x+rc.w-22,rc.y+19,28,ink,Align::Right);
            r.fill_round_rect({rc.x+18,rc.y+rc.h-12,rc.w-36,4},2,Color{255,255,255,65});
            r.fill_round_rect({rc.x+18,rc.y+rc.h-12,std::max(1,(rc.w-36)*skip_remaining_ms_/5000),4},2,theme::kAccent);
            add_hit(rc,kSkipHit);
        }
    }
    const bool paused = ctx_.player.state() == webzy::PlaybackState::Paused;
    const int lift=chapter_lift(),bar_y=kBarY-lift;
    const auto thumb_at=preview_.target()?preview_.target():hover_preview_?hover_preview_:released_preview_;
    const bool show_preview=thumb_at&&!chapters_open_&&!menu_.is_open()&&!subtitle_appearance_.is_open()&&!subtitle_timing_open_&&!controls_.info&&!party_panel_&&!queue_open_&&!terminal_pending_&&!completion_pending_&&!completion_waiting_for_queue_&&server_;
    if(!show_preview)last_seek_preview_key_.clear();
    if (menu_.is_open() || (!controls_.hidden && (paused || overlay_ms_ > 0 || controls_.focus>=0))) {
        const std::string mode = mode_ == Mode::Direct ? "Direct Play" : (server_decision_.mode.empty()||server_decision_.mode=="Server decision unavailable"?std::string("HLS  "):server_decision_.mode+"  ") + app::quality_options()[quality_].label;
        if(!menu_.is_open()&&!subtitle_timing_open_&&!queue_open_&&!chapters_open_&&(!controls_.info||(!party_playback_&&subtitle_notice_.empty())))
            draw_playback_wall_clock(r,ctx_.now_epoch(),ctx_.settings.clock_format,!subtitle_notice_.empty()?150:party_playback_?115:48);
        draw_vod_header(r,item_title(item_),item_subtitle(item_),preview_.target()?"SEEK PREVIEW":(committed_seek_||ctx_.player.buffering())?"BUFFERING":paused?"PAUSED":"PLAYING",mode,lift);
        const int64_t p = preview_.target().value_or(committed_seek_.value_or(pos())), dur = std::max<int64_t>(duration(), 1);
        draw_vod_bar(r,p,dur,lift);
        if(has_chapters())for(const auto& c:item_.chapters)if(c.start_ms>0&&c.start_ms<dur)r.fill_rect({kBarX+int(kBarW*double(c.start_ms)/dur),bar_y-2,2,14},theme::kTextDim);
        if(show_preview){
            const int seek_x=kBarX+int(kBarW*double(std::clamp<int64_t>(*thumb_at,0,dur))/dur);
            const int x=std::clamp(seek_x-160,kMargin,kScreenW-kMargin-320);
            // Reuse a cache key, never a raw texture handle (the cache may evict it).
            // A pending replacement must not collapse the preview layout.
            int tex=preview_texture(*thumb_at,&last_seek_preview_key_);
            if(!tex&&!last_seek_preview_key_.empty()&&(!preview_probes_[last_seek_preview_part_].direct_unavailable||(last_seek_preview_part_==active_part_&&preview_index_)))tex=ctx_.images.cached_texture(last_seek_preview_key_,320);
            if(tex){
                r.fill_round_rect({x-6,bar_y-234,332,222},12,{13,15,19,235});
                r.draw_texture_rounded(tex,{x,bar_y-228,320,180},8);
                r.draw_text(util::format_clock(*thumb_at),x+160,bar_y-44,24,theme::kText,Align::Center);
            }else{
                // No image: keep only a compact time bubble above the scrub
                // point, rather than reserving a blank thumbnail's space.
                draw_vod_seek_time(r,*thumb_at,dur,lift);
            }
        }
        draw_vod_clock(r,p,dur,controls_.focus<0,lift);
        draw_sleep_remaining(r,ctx_,bar_y+27);
    }
    if(!subtitle_timing_open_&&(menu_.is_open() || (!controls_.hidden && (paused || overlay_ms_>0 || controls_.focus>=0)))){
        auto row=controls_;if(chapters_open_)row.focus=-1;
        row.draw(r,paused,party_playback_,[this](Rect rc,int id){add_hit(rc,id);},false,previous_episode_.has_value(),next_episode_.has_value(),!party_playback_&&!episode_queue_.empty(),playlist_position_>=0,false,985-lift,sleep_timer_allowed(ctx_,party_playback_));
        if(has_chapters()&&!chapters_open_&&!menu_.is_open()&&!controls_.info&&!queue_open_){
            Rect affordance{kScreenW/2-130,1014,260,36};
            r.draw_text("Chapters",kScreenW/2-8,1020,22,theme::kTextDim,Align::Center);
            r.fill_rect({kScreenW/2+74,1028,9,2},theme::kTextDim);
            for(int j=0;j<5;++j){r.fill_rect({kScreenW/2+74+j,1028+j,2,2},theme::kTextDim);r.fill_rect({kScreenW/2+82-j,1028+j,2,2},theme::kTextDim);}
            add_hit(affordance,kChapterShelf);
        }
    }
    if(cinema_skip_visible()){
        const Rect rc{kScreenW-kMargin-330,kScreenH-535,330,72};
        const Color ink=cinema_skip_focus_?theme::kAccent:theme::kText;
        r.fill_round_rect(rc,14,cinema_skip_focus_?Color{34,40,48,195}:Color{34,40,48,155});
        const int ix=rc.x+20,iy=rc.y+26;
        for(int j=0;j<17;++j)r.fill_rect({ix+j,iy+j/2,1,18-j},ink);
        r.fill_rect({ix+20,iy,3,20},ink);
        r.draw_text("Skip to movie",rc.x+55,rc.y+21,28,ink,Align::Left,rc.w-75);
        add_hit(rc,904);
    }
    if(!episode_notice_.empty()&&overlay_ms_>0)r.draw_text(episode_notice_,kScreenW/2,850-lift,28,theme::kText,Align::Center);
    if(controls_.info&&!menu_.is_open()) {
        diagnostics_.refresh(ctx_.player,stream_started_,ctx_.settings.advanced_playback_statistics);
        const bool original=mode_==Mode::Direct;
        const auto method=original?std::string("Direct Play"):(server_decision_.mode=="Transcoding"||server_decision_.mode=="Direct Stream"?server_decision_.mode:"HLS");
        std::vector<std::string> lines{"Playback: "+method,"Server: Plex"};
        append_playing_media(lines,diagnostics_.details,&item_,original,audio_id_);
        std::string sub=selected_subtitle(diagnostics_.tracks);
        if(external_sub_id_){for(auto* t:item_.subtitle_streams())if(t->id==external_sub_id_){sub=util::media_codec(t->codec);util::append_media_field(sub,t->language);util::append_media_field(sub,"External");}}
        else if(!original&&sub_id_){for(auto* t:item_.subtitle_streams())if(t->id==sub_id_){sub=util::media_codec(t->codec);util::append_media_field(sub,t->language);util::append_media_field(sub,"Server-rendered");}}
        info_field(lines,"Subtitles",sub);
        const bool local_sub=sub!="Off"&&(original||external_sub_id_);
        const auto sub_method=sub=="Off"?std::string("Off"):external_sub_id_?std::string("Local external"):!original?std::string("Server-rendered"):diagnostics_.subtitle_method.empty()?std::string("Local playback"):diagnostics_.subtitle_method;
        if(!original){
            info_field(lines,"Quality limit",app::quality_options()[quality_].label);
            info_field(lines,"Video conversion",stream_conversion(server_decision_.video));
            info_field(lines,"Audio conversion",stream_conversion(server_decision_.audio));
            info_field(lines,"Reason",util::redact_secrets(server_decision_.reason));
        }
        draw_playback_info(r,lines);
        if(ctx_.settings.advanced_playback_statistics)draw_live_statistics(r,diagnostics_,ctx_.player.backend_name(),sub_method,local_sub?std::optional<int>{subtitle_delay_ms_}:std::nullopt);
    }
    if(subtitle_timing_open_){
        draw_subtitle_timing(r,subtitle_delay_ms_,subtitle_timing_focus_,mode_==Mode::Transcode&&!external_sub_id_,[this](Rect rc,int id){add_hit(rc,id);});return;
    }
    menu_.draw(r, [this](Rect rc, int id) { add_hit(rc, id); });
    if(queue_open_)draw_episode_queue(r);
    if(chapters_open_)draw_chapters(r);
}

void PlayerScreen::draw_post_play(IRenderer& r){
    r.clear({10,13,18,255});
    if(auto tex=ctx_.plex_artwork(item_.landscape_image(),1280,720,1280,server_)){r.draw_texture_cover(tex,{0,0,kScreenW,kScreenH});r.fill_rect({0,0,kScreenW,kScreenH},{8,10,14,220});}
    r.draw_text(item_.type=="episode"?"SERIES COMPLETE":"MOVIE COMPLETE",kMargin,90,27,theme::kAccent);
    r.draw_text(item_.type=="episode"?item_.grandparent_title:item_.pretty_title(),kMargin,145,54,theme::kText,Align::Left,1450);
    Rect done{kScreenW-kMargin-200,90,200,70};draw_button(r,done,"Done",recommendation_done_focus_);add_hit(done,6099);
    r.draw_text("You might also like",kMargin,300,38,theme::kText);
    if(post_play_loading_||up_next_cleanup_pending_){r.draw_text("Loading recommendations…",kMargin,390,30,theme::kTextDim);return;}
    const int count=int(recommendations_.size()),first=std::clamp(recommendation_focus_-4,0,std::max(0,count-5));
    for(int i=first;i<std::min(first+5,count);++i){
        const auto& e=recommendations_[i];Rect rc{kMargin+(i-first)*350,380,300,450};
        draw_card(r,rc,ctx_.plex_artwork(e.thumb,480,720,1600,server_),e.pretty_title(),item_subtitle(e),!recommendation_done_focus_&&i==recommendation_focus_,item_progress(e),{e.watched(),e.unwatched_count()},12);add_hit({rc.x,rc.y,rc.w,rc.h+90},6100+i);
    }
}
void PlayerScreen::draw_up_next(IRenderer& r){
    r.clear({0,0,0,255});
    if(!next_episode_)return;
    if(up_next_total_==0){r.draw_text(playlist_position_>=0?"Starting next item…":"Starting next episode…",kScreenW/2,500,40,theme::kText,Align::Center);return;}
    const auto& e=*next_episode_;
    if(auto tex=ctx_.plex_artwork(e.landscape_image(),1280,720,1280,server_))r.draw_texture_cover(tex,{850,110,980,550});
    r.fill_rect({0,0,850,1080},{10,13,18,255});
    r.draw_text("UP NEXT",100,170,32,theme::kAccent);
    r.draw_text(playlist_position_>=0?playlist_title_:e.grandparent_title,100,235,38,theme::kTextDim,Align::Left,740);
    draw_title_block(r,e.pretty_title(),{100,300,760,76},52);
    r.draw_text(e.type=="episode"?(playlist_position_>=0&&!e.grandparent_title.empty()?e.grandparent_title+" · ":std::string{})+"Season "+std::to_string(e.parent_index)+" · Episode "+std::to_string(e.index):item_subtitle(e),100,380,30,theme::kTextDim,Align::Left,740);
    int y=440;for(const auto& line:wrap_text(r,e.summary,30,720,5)){r.draw_text(line,100,y,30,theme::kText);y+=40;}
    r.draw_text((episode_switch_pending_||up_next_ms_==0)?(playlist_position_>=0?"Loading item…":"Loading episode…"):up_next_cleanup_pending_?(playlist_position_>=0?"Preparing next item…":"Preparing next episode…"):"Playing in "+std::to_string((up_next_ms_+999)/1000)+" seconds",100,720,34,theme::kText);
    r.fill_round_rect({100,790,720,8},4,theme::kPanelLight);
    if(up_next_total_>0&&up_next_ms_>0)r.fill_round_rect({100,790,std::max(1,720*up_next_ms_/up_next_total_),8},4,theme::kAccent);
    Rect play{100,850,340,80},cancel{460,850,340,80};
    draw_button(r,play,"Play now",up_next_focus_==0);add_hit(play,4100);
    draw_button(r,cancel,"Cancel",up_next_focus_==1);add_hit(cancel,4101);
}
void PlayerScreen::draw_episode_queue(IRenderer& r){
    r.fill_rect({0,0,kScreenW,kScreenH},{0,0,0,180});
    draw_panel(r,{860,75,980,930});
    r.draw_text("Play queue",900,105,44,theme::kText);
    r.draw_text(playlist_position_>=0?playlist_title_:item_.grandparent_title,900,165,27,theme::kTextDim,Align::Left,850);
    int first=std::max(0,std::min(queue_index_-3,int(episode_queue_.size())-6));
    for(int i=first;i<std::min(first+6,int(episode_queue_.size()));++i){
        const auto& e=episode_queue_[i];Rect row{890,215+(i-first)*120,920,108};
        const bool current=playlist_position_>=0?i==playlist_position_:e.rating_key==item_.rating_key;
        const bool focused=i==queue_index_;
        draw_list_surface(r,row,focused,current);
        if(auto tex=ctx_.plex_artwork(e.landscape_image(),320,180,320,server_))r.draw_texture_cover(tex,{row.x+12,row.y+9,160,90});
        r.draw_text(e.pretty_title(),row.x+190,row.y+12,30,focused?theme::kAccentText:theme::kText,Align::Left,710);
        r.draw_text((e.type=="episode"?std::string("S") + std::to_string(e.parent_index)+" E"+std::to_string(e.index):item_subtitle(e))+(current?" · Now playing":""),row.x+190,row.y+56,25,focused?theme::kAccentText:theme::kTextDim,Align::Left,710);
        add_hit(row,4200+i);
    }
    draw_scrollbar(r,{1820,215,5,6*120-12},int(episode_queue_.size()),6,first);
    r.draw_text("Back: close",900,955,25,theme::kTextDim);
}

}  // namespace screens
