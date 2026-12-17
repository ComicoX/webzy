#include "app/progress_sync.h"
#include "app/server_quality.h"
#include "app/quality_display.h"
#include "emby/playback_choices.h"
// SPDX-License-Identifier: GPL-3.0-or-later
#include "screens/screens.h"
#include "util/strutil.h"
#include "ui/wall_clock.h"
#include "watch_together/emby_resolver.h"

namespace screens {
using namespace ui;
namespace {
constexpr Rect timeline=vod_timeline;
constexpr int timeline_hit=2999, background_hit=2998, chapter_hit=7000, chapter_shelf=6999;
class EmbyPlayerScreen final : public Screen {
public:
    EmbyPlayerScreen(AppContext& c,provider::Ref ref,bool resume,std::string party_ref,int64_t room_start_ms,std::string media_source_id,int audio_index,int subtitle_index,std::vector<provider::MediaItem> playlist,int playlist_index,std::string playlist_title,int64_t start_ms):Screen(c),ref_(std::move(ref)),resume_(resume),party_ref_(std::move(party_ref)),adapter_(c.player),room_start_ms_(room_start_ms){options_.media_source_id=std::move(media_source_id);options_.audio_index=audio_index;options_.subtitle_index=subtitle_index;options_.position_ms=start_ms;if(playlist_index>=0&&playlist_index<int(playlist.size())&&playlist[playlist_index].ref()==ref_){episodes_=std::move(playlist);episode_index_=playlist_index;playlist_title_=std::move(playlist_title);playlist_queue_=true;}}
    ~EmbyPlayerScreen() override {cancel_->store(true);stop();}
    void on_enter() override {
        catalog_=ctx_.providers.find(ref_.scope);
        if(!ctx_.player.available()){fail("Playback backend unavailable");return;}
        if(!catalog_||ref_.scope.kind!=provider::Kind::Emby||!catalog_->owns(ref_,provider::Resource::Item)){fail("Emby connection unavailable");return;}
        party_playback_=ctx_.watch&&ctx_.watch->active();
        if(party_playback_&&playlist_queue_){fail("Leave Watch Together before playing a playlist");return;}
        if(party_playback_){options_.media_source_id.clear();options_.audio_index=options_.subtitle_index=-1;}
        if(party_playback_){
            if(ctx_.watch->emby_catalog()!=catalog_){fail("Emby connection changed. Reopen Watch Together.");return;}
            room_controller_=ctx_.watch.get();auto& party=ctx_.watch->party();room_=party.code();peer_=party.peer_id();party_epoch_=party.epoch();
            if(party.connection()!=owp::ConnState::Connected){fail("Room is not connected");return;}
            if(!party_ref_.empty()){
                auto copy=ctx_.watch->copy(party_ref_);
                if(!copy||!copy->is_emby()||!copy->duration()||copy->item.ref()!=ref_||!party.choice()||party.choice()->ref!=party_ref_){fail("Room media changed");return;}
                options_.media_source_id=copy->emby_source_id;room_duration_=*copy->duration();room_size_=copy->emby_size;
                options_.position_ms=party.room_position_ms().value_or(room_start_ms_);
            }else if(!party.is_host()){fail("Only the host can select room media");return;}
        }else if(!party_ref_.empty()){fail("Room ended");return;}
        const auto& s=ctx_.settings;
        quality_=std::clamp(app::effective_quality(ctx_.storage,ref_.scope,s),0,int(app::quality_options().size())-1);
        options_.direct_play=s.allow_direct_play;options_.direct_stream=s.allow_direct_stream;options_.transcode=s.allow_server_transcoding;
        options_.hls=ctx_.player.supports_hls();options_.native=ctx_.player.hardware_video_plane();options_.downmix=s.allow_audio_downmix;
        options_.account_preferences=s.emby_account_preferences;options_.subtitles_on=s.subtitles_on;options_.forced_subtitles=s.forced_subtitles;options_.audio_lang=s.audio_lang;options_.subtitle_lang=s.subtitle_lang;
        if(party_playback_){
            if(!s.allow_direct_play){fail("Watch Together requires Direct Play");return;}
            ctx_.sleep_timer.reset();
            quality_=0;options_.room=true;options_.transcode=false;options_.direct_stream=false;options_.hls=false;
        }
        if(!party_playback_&&options_.media_source_id.empty())if(auto choice=emby::load_choice(ctx_.storage,ref_)){options_.media_source_id=choice->source;options_.audio_index=choice->audio;options_.subtitle_index=choice->subtitle;}
        set_quality(options_,quality_);
        if(!party_playback_&&!playlist_queue_&&s.cinema_trailers&&options_.position_ms<0){
            auto c=catalog_;auto ref=ref_;auto cancel=cancel_;auto resume=resume_;auto trailers=s.cinema_trailer_count;auto prerolls=s.cinema_prerolls;
            ctx_.exec.async<std::vector<provider::Ref>>([c,ref,cancel,resume,trailers,prerolls]{return emby::cinema_prefix(*c,ref,resume,trailers,prerolls,[cancel]{return cancel->load();});},[this,c,ref](auto prefix){
                if(closing_||!ctx_.providers.current(c))return;
                if(prefix.empty()){launch(options_,quality_,false);return;}
                cinema_main_=ref;cinema_options_=options_;cinema_refs_=std::move(prefix);cinema_active_=true;start_cinema_next();
            },life_);return;
        }
        launch(options_,quality_,false);
    }
    bool emby_remote(const util::Json& message) override {
        if(party_playback_||(ctx_.watch&&ctx_.watch->active())||closing_||!ctx_.providers.current(catalog_))return false;
        const auto& d=message.get("Data");const auto& type=message.get("MessageType").as_string();
        if(type=="Playstate"){
            const auto& command=d.get("Command").as_string();
            if(command=="Stop"){close();return true;}
            if(!ready())return false;
            if(command=="Pause"){ctx_.player.pause();report_tick(0);reveal();return true;}
            if(command=="Unpause"){ctx_.player.play();report_tick(0);reveal();return true;}
            if(command=="PlayPause"){toggle();return true;}
            if(command=="Seek"){auto ticks=emby::command_integer(d.get("SeekPositionTicks"));if(ticks&&*ticks>=0&&duration()>0){seek(*ticks/10000);return true;}return false;}
            if(command=="NextTrack"&&has_next()){switch_episode(episode_index_+1);return true;}
            if(command=="PreviousTrack"&&has_previous()){switch_episode(episode_index_-1);return true;}
        }else if(type=="GeneralCommand"&&ready()){
            const auto& name=d.get("Name").as_string();const auto& args=d.get("Arguments");
            bool sub=name=="SetSubtitleStreamIndex";if(!sub&&name!="SetAudioStreamIndex")return false;
            auto index=emby::command_integer(args.get("Index"));if(!index||*index>=65536||*index<-1)return false;
            if(sub&&*index==-1){menu_.close();cancel_subtitle_search();sleep_menu_=false;choose(2,-2);return true;}
            if(*index>=0&&std::any_of(playback_.tracks.begin(),playback_.tracks.end(),[&](const auto& t){return t.index==*index&&t.type==(sub?"sub":"audio");})){menu_.close();cancel_subtitle_search();sleep_menu_=false;choose(sub?2:1,int(*index));return true;}
        }
        return false;
    }
    bool wants_text_input() const override{return bookmarks_.editing();}
    Key text_enter_key() const override{return bookmarks_.enter_key();}
    void on_text(const std::string& text) override{bookmarks_.text(text);}
    void on_key(Key k) override {
        if(sleep_stop_.active()){if(sleep_stop_.failed()&&(k==Key::Ok||k==Key::Back))ctx_.nav.pop();return;}
        if(closing_)return;
        if(bookmarks_.is_open()){bookmark_keypress(k);return;}
        if(party_panel_){
            if(k==Key::Back||k==Key::Blue){party_panel_=false;return;}
            auto a=party_actions();if(a.empty()){party_panel_=false;return;}
            party_focus_=std::clamp(party_focus_+(k==Key::Up?-1:k==Key::Down?1:0),0,int(a.size())-1);
            if(k==Key::Ok)a[party_focus_].run();
            return;
        }
        if(post_play_){
            if(k==Key::Back){close();return;}
            if(k==Key::Up)recommendation_done_=true;
            if(k==Key::Down&&!recommendations_.empty())recommendation_done_=false;
            if((k==Key::Left||k==Key::Right)&&!recommendations_.empty()){recommendation_done_=false;recommendation_focus_=std::clamp(recommendation_focus_+(k==Key::Left?-1:1),0,int(recommendations_.size())-1);}
            if(k==Key::Ok)open_recommendation();
            return;
        }
        if(cinema_skip_visible()&&!menu_.is_open()&&!controls_.info){
            if(cinema_focus_&&k==Key::Ok){skip_cinema();return;}
            if(k==Key::Up&&controls_.focus<0){cinema_focus_=true;return;}
            cinema_focus_=false;
        }
        if(up_next_){if(k==Key::Back){close();return;}if(k==Key::Left||k==Key::Right)up_focus_=1-up_focus_;if(k==Key::Ok){if(up_focus_)close();else start_next();}return;}
        if(queue_open_){if(k==Key::Back){queue_open_=false;return;}if(k==Key::Up||k==Key::Down)queue_focus_=std::clamp(queue_focus_+(k==Key::Up?-1:1),0,int(episodes_.size())-1);if(k==Key::Ok){queue_open_=false;switch_episode(queue_focus_);}return;}
        if(chapters_open_){if(k==Key::Back||k==Key::Up){chapters_open_=false;reveal();return;}if(k==Key::Left||k==Key::Right)chapter_focus_=std::clamp(chapter_focus_+(k==Key::Left?-1:1),0,int(item_.chapters.size())-1);if(k==Key::Ok){chapters_open_=false;seek(item_.chapters[chapter_focus_].start_ms);}return;}
        if(appearance_.is_open()){if(appearance_.key(k,ctx_.settings))apply_appearance();reveal();return;}
        if(timing_open_){timing_key(k);return;}
        if(SeekPreview::is_seek(k)&&(controls_.focus<0||k==Key::Forward||k==Key::Rewind)&&!controls_.info&&!menu_.is_open()){on_key_down(k,false);on_key_up(k);return;}
        if(menu_.is_open()){int col=0,value=0;if(menu_.on_key(k,&col,&value))choose(col,value);else if(!menu_.is_open())cancel_subtitle_search();return;}
        if(subtitle_busy_&&k==Key::Back){cancel_subtitle_search();return;}
        if(skip_focus_&&marker_visible()){
            if(k==Key::Ok){accept_marker();return;}
            if(k==Key::Back){skip_focus_=false;skip_remaining_=0;return;}
            if(k==Key::Down){skip_focus_=false;controls_.down();reveal();return;}
            if(k==Key::Up){skip_focus_=false;controls_.timeline();reveal();return;}
        }
        if(k==Key::Up&&controls_.focus<0&&marker_visible()){skip_focus_=true;return;}
        if(k==Key::Back){if(controls_.info){controls_.info=false;return;}if(preview_.target()){preview_.cancel();return;}if(controls_.focus>=0&&ready()){controls_.timeline();overlay_ms_=0;return;}close();return;}
        if(starting_||part_transition_||!error_.empty()||closing_)return;
        if(k==Key::Blue&&party_playback_){preview_.cancel();party_panel_=true;party_focus_=0;return;}
        if(k==Key::Green){controls_.info=!controls_.info;diagnostics_.reset();return;}
        if(k==Key::Yellow&&!controls_.info){open_menu(-1);return;}
        if(controls_.info)return;
        if(k==Key::PlayPause){toggle();return;}
        const bool was_hidden=controls_.hidden||(overlay_ms_<=0&&controls_.focus<0&&ctx_.player.state()!=webzy::PlaybackState::Paused);
        reveal();
        if(k==Key::Down){preview_.cancel();if(controls_.focus>=0&&has_chapters())open_chapters();else controls_.down();}
        else if(k==Key::Up){if(controls_.focus>=0)controls_.timeline();else if(!was_hidden){overlay_ms_=0;controls_.hidden=true;}}
        else if(k==Key::Left||k==Key::Right){if(controls_.focus>=0)controls_.move(k==Key::Left?-1:1,party_playback_,false,has_previous(),has_next(),!episodes_.empty(),false,timer_allowed());}
        else if(k==Key::Ok){switch(controls_.vod_action(party_playback_,has_previous(),has_next(),!episodes_.empty(),false,timer_allowed())){case PlayerControls::Bookmark:preview_.cancel();controls_.info=false;skip_focus_=false;bookmarks_.open(ctx_.storage,bookmark_key(),!ctx_.set_desktop_fullscreen||ctx_.settings.desktop_onscreen_keyboard);break;case PlayerControls::Info:controls_.info=true;diagnostics_.reset();break;case PlayerControls::Room:party_panel_=true;party_focus_=0;break;case PlayerControls::Timer:preview_.cancel();sleep_menu_=true;open_sleep_timer(menu_,ctx_,true);break;case PlayerControls::Previous:switch_episode(episode_index_-1);break;case PlayerControls::Next:switch_episode(episode_index_+1);break;case PlayerControls::Queue:queue_open_=true;queue_focus_=episode_index_;preview_.cancel();break;case PlayerControls::Audio:open_menu(1);break;case PlayerControls::Subtitles:open_menu(2);break;case PlayerControls::Quality:open_menu(0);break;default:toggle();break;}}
    }
    void on_key_down(Key k,bool repeat) override {
        hover_preview_.reset();released_preview_.reset();
        if(bookmarks_.is_open()||sleep_stop_.active()||party_panel_||appearance_.is_open()||timing_open_||chapters_open_||queue_open_||up_next_||post_play_||closing_){if(!repeat||accepts_repeat(k))on_key(k);return;}
        if(SeekPreview::is_seek(k)&&(controls_.focus<0||k==Key::Forward||k==Key::Rewind)&&!controls_.info&&!menu_.is_open()){
            if(repeat&&!preview_.target())return;
            if(ready()&&room_can_control()&&duration()>0){skip_focus_=false;reveal();preview_.press(k,position(),0,duration());request_bif();}return;
        }
        if(k==Key::Up&&repeat&&!menu_.is_open())return;
        if(!repeat&&k!=Key::Back)preview_.cancel();
        if(!repeat||accepts_repeat(k))on_key(k);
    }
    void on_key_up(Key k) override {if(bookmarks_.is_open())return;if(auto target=preview_.release(k);target&&ready()){seek(*target);released_preview_=*target;released_ms_=1000;}}
    void cancel_input() override {preview_.cancel();hover_preview_.reset();released_preview_.reset();}
    void update(int dt) override {
        const bool bookmarks_enabled=!bookmark_key().empty();
        if(controls_.bookmarks&&!bookmarks_enabled){bookmarks_.close();controls_.timeline();}
        controls_.bookmarks=bookmarks_enabled;
        if(sleep_stop_.active()){if(sleep_stop_.update(ctx_,life_))ctx_.nav.pop();return;}
        if(!timer_allowed()){ctx_.sleep_timer.reset();if(sleep_menu_&&menu_.is_open())menu_.close();}
        if(ctx_.sleep_timer.due(ctx_.sleep_now())){expire_timer();return;}
        if(closing_){if(!retirement_||retirement_->load())ctx_.nav.pop();return;}
        if(!error_.empty())return;
        if(!ctx_.providers.current(catalog_)){cancel_->store(true);fail("Emby connection unavailable");return;}
        if(party_playback_&&!room_current()){close(false);return;}
        if(post_play_)return;
        if(cinema_transition_){if(!retirement_||retirement_->load())start_cinema_next();return;}
        if(up_next_){if(!retirement_||retirement_->load()){up_ms_=std::max(0,up_ms_-std::max(0,dt));if(!up_ms_)start_next();}return;}
        if(part_transition_){if(!retirement_||retirement_->load())start_part();return;}
        if(completion_waiting_){if(!queue_loading_)complete();return;}
        if(starting_)return;
        ctx_.player.update(dt);preview_.tick(dt);diagnostics_.tick(dt);
        overlay_ms_=std::max(0,overlay_ms_-std::max(0,dt));
        hover_ms_=std::max(0,hover_ms_-std::max(0,dt));if(!hover_ms_)hover_preview_.reset();
        released_ms_=std::max(0,released_ms_-std::max(0,dt));if(!released_ms_)released_preview_.reset();
        if(party_playback_&&attached_){
            auto& p=ctx_.watch->party();adapter_.pump(p,dt);
            if(p.bound()&&p.choice()&&p.choice()->ref==party_ref_){publishing_=false;party_epoch_=p.epoch();}
            else if(p.epoch()!=party_epoch_){close(false);return;}
            if(publishing_&&p.connection()==owp::ConnState::Connected){publish_wait_ms_+=std::max(0,dt);if(publish_wait_ms_>=10000){fail("Room did not accept the media selection");return;}}
            p.player_changed();
        }
        const auto state=ctx_.player.state();
        network_advisor_.update(dt,owns_engine_&&ctx_.player.first_frame_shown()&&!party_playback_&&options_.transcode&&options_.hls&&state!=webzy::PlaybackState::Error&&state!=webzy::PlaybackState::Ended,
            ctx_.player.buffering(),state==webzy::PlaybackState::Paused||ctx_.player.seek_pending()||preview_.target().has_value(),quality_,item_.bitrate_kbps,ctx_.connection_measurements.recent(catalog_));
        if(state!=webzy::PlaybackState::Error&&state!=webzy::PlaybackState::Ended)report_tick(dt);
        if(state==webzy::PlaybackState::Error){
            bookmarks_.close();
            if(cinema_active_){stop(true);cinema_transition_=true;return;}
            if(ctx_.player.transient_network_failure()){
                if(!party_playback_&&!(ctx_.watch&&ctx_.watch->active())&&!network_recovery_attempted_){
                    network_recovery_attempted_=true;auto o=reload_options();
                    o.position_ms=confirmed_.value_or(playback_.offset_ms+playback_.source.start_ms);
                    o.force_hls=playback_.source.hls;launch(o,quality_,true,false,{},ctx_.player.recovery_paused());return;
                }
                fail("Emby connection interrupted. Reopen playback to retry.");return;
            }
            if(retry_compatible_stream(confirmed_.value_or(position()),ctx_.player.recovery_paused()))return;
            fail("Emby playback failed. The stream may not be supported by this device.");return;
        }
        if(state==webzy::PlaybackState::Ended){bookmarks_.close();capture_position();if(!cinema_active_&&ctx_.sleep_timer.at_end()&&remaining_parts_.empty()){expire_timer();return;}complete();return;}
        update_marker(dt);
    }
    void focus_hit(int id) override {
        if(sleep_stop_.active())return;
        if(bookmarks_.is_open()){bookmarks_.hover(id);return;}
        if(party_panel_){if(id>=room_hit&&id<room_hit+int(party_actions().size()))party_focus_=id-room_hit;return;}
        if(id==room_button){return;}
        if(post_play_){if(id==6099)recommendation_done_=true;else if(id>=6100&&id<6100+int(recommendations_.size())){recommendation_focus_=id-6100;recommendation_done_=false;}return;}
        if(id==904&&cinema_skip_visible()){cinema_focus_=true;return;}
        if(up_next_){if(id==4100||id==4101)up_focus_=id-4100;return;}
        if(queue_open_){if(id>=4200&&id<4200+int(episodes_.size()))queue_focus_=id-4200;return;}
        if(chapters_open_){if(id>=chapter_hit&&id<chapter_hit+int(item_.chapters.size()))chapter_focus_=id-chapter_hit;return;}
        if(id==skip_hit&&marker_visible()){skip_focus_=true;return;}
        if(id==chapter_shelf){controls_.down();reveal();return;}
        if(appearance_.is_open()){appearance_.hover(id);return;}
        if(timing_open_){if(id>=2110&&id<=2113)timing_focus_=id-2110;return;}
        if(menu_.is_open()){menu_.hover(id);return;}
        if(controls_.hit(id,party_playback_,false,has_previous(),has_next(),!episodes_.empty(),false,timer_allowed())){reveal();}
        else if(id==timeline_hit){controls_.timeline();reveal();}
    }
    void on_pointer_move(int x,int y) override {
        hover_preview_.reset();released_preview_.reset();if(bookmarks_.is_open()||party_panel_||post_play_||up_next_||queue_open_||chapters_open_){Screen::on_pointer_move(x,y);return;}if(!ready()||controls_.info)return;
        if(!menu_.is_open()&&!appearance_.is_open()&&!timing_open_&&duration()>0&&x>=timeline.x&&x<=timeline.x+timeline.w&&y>=bar_y()-18&&y<=bar_y()+18){
            hover_preview_=duration()*(x-timeline.x)/timeline.w;hover_ms_=1000;controls_.timeline();reveal();return;
        }
        reveal();Screen::on_pointer_move(x,y);
    }
    void on_scroll(int dy) override {if(bookmarks_.is_open()){if(dy)on_key(dy>0?Key::Up:Key::Down);return;}if(chapters_open_){if(dy)on_key(dy>0?Key::Left:Key::Right);return;}if(queue_open_){if(dy)on_key(dy>0?Key::Up:Key::Down);return;}Screen::on_scroll(dy);}
    bool on_pointer_click(int x,int y) override {
        hover_preview_.reset();released_preview_.reset();preview_.cancel();
        if(sleep_stop_.active()){if(sleep_stop_.failed()&&hit_at(x,y)==SleepStop::DismissHit)ctx_.nav.pop();return true;}
        if(bookmarks_.is_open()){if(bookmarks_.hover(hit_at(x,y)))on_key(Key::Ok);return true;}
        if(party_panel_){int id=hit_at(x,y);if(id>=room_hit&&id<room_hit+int(party_actions().size())){focus_hit(id);on_key(Key::Ok);}return true;}
        if(hit_at(x,y)==room_button&&room_current()&&!menu_.is_open()&&!appearance_.is_open()&&!timing_open_){on_key(Key::Blue);return true;}
        if(post_play_){int id=hit_at(x,y);if(id==6099||(id>=6100&&id<6100+int(recommendations_.size()))){focus_hit(id);open_recommendation();}return true;}
        if(hit_at(x,y)==904&&cinema_skip_visible()){skip_cinema();return true;}
        if(up_next_||queue_open_||chapters_open_){int id=hit_at(x,y);if((up_next_&&(id==4100||id==4101))||(queue_open_&&id>=4200&&id<4200+int(episodes_.size()))||(chapters_open_&&id>=chapter_hit&&id<chapter_hit+int(item_.chapters.size()))){focus_hit(id);on_key(Key::Ok);}return true;}
        if(appearance_.is_open()){if(appearance_.click(hit_at(x,y),ctx_.settings))apply_appearance();reveal();return true;}
        if(timing_open_){int id=hit_at(x,y);if(id>=2110&&id<=2113){timing_focus_=id-2110;timing_key(Key::Ok);}return true;}
        if(menu_.is_open()){int col=0,value=0;if(menu_.choose_hit(hit_at(x,y),&col,&value))choose(col,value);else if(!menu_.inside(x,y)){menu_.close();cancel_subtitle_search();}return true;}
        if(!ready()||controls_.info)return false;
        const int id=hit_at(x,y);if(id==skip_hit&&marker_visible()){accept_marker();return true;}if(id==chapter_shelf){open_chapters();return true;}if(id==timeline_hit&&duration()>0){if(!room_can_control())return true;controls_.timeline();auto at=int64_t(double(std::clamp(x-timeline.x,0,timeline.w))/timeline.w*duration());seek(at);released_preview_=at;released_ms_=1000;return true;}
        if(id==background_hit){toggle();return true;}
        return Screen::on_pointer_click(x,y);
    }
    void draw(IRenderer& r) override {
        if(sleep_stop_.active()){sleep_stop_.draw(r,[this](Rect rc,int id){add_hit(rc,id);});return;}
        if(post_play_){draw_recommendations(r);return;}
        if(up_next_){draw_up_next(r);return;}
        r.clear({0,0,0,static_cast<uint8_t>(owns_engine_&&ctx_.player.hardware_video_plane()?0:255)});
        if(!error_.empty()){
            r.draw_text("Playback failed",kScreenW/2,370,46,theme::kText,Align::Center);
            int y=450;for(const auto& line:wrap_text(r,error_,32,1400,4)){r.draw_text(line,kScreenW/2,y,32,theme::kText,Align::Center);y+=45;}
            r.draw_text("Back: return",kScreenW/2,680,30,theme::kTextDim,Align::Center);return;
        }
        if(starting_||closing_||completion_waiting_||part_transition_){r.draw_text(owns_engine_?"Changing stream...":"Starting playback...",kScreenW/2,500,40,theme::kText,Align::Center);return;}
        webzy::VideoFrame frame;if(ctx_.player.video_frame(frame))r.draw_video(frame.rgba,frame.w,frame.h,frame.stride,{0,0,kScreenW,kScreenH});
        if(bookmarks_.is_open()){bookmarks_.draw(r,[this](Rect rc,int id){add_hit(rc,id);},bookmark_position(),duration());return;}
        add_hit({0,0,kScreenW,kScreenH},background_hit);
        const bool paused=ctx_.player.state()==webzy::PlaybackState::Paused;
        if(party_playback_&&room_current()){
            auto& p=ctx_.watch->party();
            r.draw_text("Watch Together "+p.code()+(p.is_host()?"  Host":"  Guest")+(p.connection()==owp::ConnState::Reconnecting?"  Reconnecting":"")+(ctx_.watch->error.empty()?"":"  "+ctx_.watch->error),kMargin,35,30,theme::kText,Align::Left,1380);
            Rect button{1550,20,285,65};draw_button(r,button,"Room (Blue)",false);add_hit(button,room_button);
            if(party_panel_){draw_room_panel(ctx_,r,party_focus_,party_actions(),[this](Rect rc,int id){add_hit(rc,id);});return;}
        }
        const bool show=menu_.is_open()||(!controls_.hidden&&(paused||overlay_ms_>0||controls_.focus>=0));
        if(auto bitmap=ctx_.player.subtitle_bitmap();playback_.external_cues.empty()&&bitmap&&bitmap->canvas_w>0&&bitmap->canvas_h>0){
            Rect fit{0,0,kScreenW,kScreenH};if(int64_t(bitmap->canvas_w)*kScreenH>int64_t(bitmap->canvas_h)*kScreenW){fit.h=int64_t(kScreenW)*bitmap->canvas_h/bitmap->canvas_w;fit.y=(kScreenH-fit.h)/2;}else{fit.w=int64_t(kScreenH)*bitmap->canvas_w/bitmap->canvas_h;fit.x=(kScreenW-fit.w)/2;}
            for(const auto& rect:bitmap->rects)r.draw_bitmap_overlay(rect.rgba.data(),rect.w,rect.h,{fit.x+int(int64_t(rect.x)*fit.w/bitmap->canvas_w),fit.y+int(int64_t(rect.y)*fit.h/bitmap->canvas_h),int(int64_t(rect.w)*fit.w/bitmap->canvas_w),int(int64_t(rect.h)*fit.h/bitmap->canvas_h)});
        }
        auto subtitle_text=ctx_.player.subtitle_text();
        if(!playback_.external_cues.empty()){
            subtitle_text.clear();if(auto presented=ctx_.player.subtitle_position_ms()){
                const auto at=*presented+playback_.offset_ms-subtitle_delay_;
                for(const auto& cue:playback_.external_cues){if(cue.start>at)break;if(at<cue.end){if(!subtitle_text.empty())subtitle_text+='\n';subtitle_text+=cue.text;}}
            }
        }
        draw_styled_subtitle(r,subtitle_text,ctx_.settings.subtitle_style,ctx_.settings.subtitle_size,{80,100,1760,show?std::max(350,630-lift()):880});
        if(appearance_.is_open()){appearance_.draw(r,ctx_.settings,[this](Rect rc,int id){add_hit(rc,id);});return;}
        if(show&&!timing_open_){
            const std::string mode=playback_.source.hls?(playback_.remux_requested?"HLS (stream copy allowed)":quality_?std::string("HLS  ")+app::quality_options()[quality_].label:std::string("HLS (transcode)")):"Direct Play";
            if(!menu_.is_open()&&!queue_open_&&!chapters_open_&&(!controls_.info||!party_playback_))
                draw_playback_wall_clock(r,ctx_.now_epoch(),ctx_.settings.clock_format,party_playback_?115:48);
            draw_vod_header(r,item_title(item_),part_total_>1?"Part "+std::to_string(part_number_)+" / "+std::to_string(part_total_):item_subtitle(item_),preview_.target()?"SEEK PREVIEW":ctx_.player.buffering()?"BUFFERING":paused?"PAUSED":"PLAYING",mode,lift());
            auto at=preview_.target().value_or(position()),dur=duration();
            draw_vod_bar(r,at,dur,lift());
            if(has_chapters()&&dur>0)for(const auto& ch:item_.chapters)if(ch.start_ms>0&&ch.start_ms<dur)r.fill_rect({vod_seek_x(ch.start_ms,dur),bar_y()-2,2,14},theme::kTextDim);
            if(!menu_.is_open()&&!controls_.info&&!chapters_open_&&!queue_open_){auto target=preview_.target()?preview_.target():hover_preview_?hover_preview_:released_preview_;if(target)draw_preview(r,*target,dur);}
            draw_vod_clock(r,at,dur,controls_.focus<0,lift());
            if(dur>0)add_hit({timeline.x,bar_y()-24,timeline.w,64},timeline_hit);
            draw_sleep_remaining(r,ctx_,bar_y()+27);
            auto row=controls_;if(chapters_open_)row.focus=-1;
            row.draw(r,paused,party_playback_,[this](Rect rc,int id){add_hit(rc,id);},false,has_previous(),has_next(),!episodes_.empty(),playlist_queue_,false,985-lift(),timer_allowed());
            if(has_chapters()&&!chapters_open_&&!menu_.is_open()&&!controls_.info&&!queue_open_){r.draw_text("Chapters",kScreenW/2,1020,22,theme::kTextDim,Align::Center);add_hit({kScreenW/2-130,1014,260,36},chapter_shelf);}
            if(chapters_open_)draw_chapters(r);
        }
        if(timing_open_){draw_subtitle_timing(r,subtitle_delay_,timing_focus_,playback_.source.hls,[this](Rect rc,int id){add_hit(rc,id);});return;}
        if(controls_.info){
            diagnostics_.refresh(ctx_.player,owns_engine_,ctx_.settings.advanced_playback_statistics);
            const bool original=!playback_.source.hls;
            std::vector<std::string> lines{original?"Playback: Direct Play":playback_.remux_requested?"Playback: HLS":"Playback: Transcoding","Server: Emby"};
            append_playing_media(lines,diagnostics_.details,&playback_.item,original);
            auto sub=selected_subtitle(diagnostics_.tracks);
            if((!original||!playback_.external_cues.empty())&&playback_.subtitle_index>=0)for(const auto& track:playback_.tracks)if(track.type=="sub"&&track.index==playback_.subtitle_index){sub=util::media_codec(track.codec);util::append_media_field(sub,track.language);util::append_media_field(sub,original?"External":"Server-rendered");break;}
            info_field(lines,"Subtitles",sub);
            if(!original)info_field(lines,"Quality limit",app::quality_options()[quality_].label);
            draw_playback_info(r,lines);
            const bool local_sub=sub!="Off"&&original;
            const auto sub_method=sub=="Off"?std::string("Off"):!original?std::string("Server-rendered"):!playback_.external_cues.empty()?std::string("Local external"):diagnostics_.subtitle_method.empty()?std::string("Local playback"):diagnostics_.subtitle_method;
            if(ctx_.settings.advanced_playback_statistics)draw_live_statistics(r,diagnostics_,ctx_.player.backend_name(),sub_method,local_sub?std::optional<int>{subtitle_delay_}:std::nullopt);
        }
        if(!party_playback_&&!menu_.is_open()&&!controls_.info&&!queue_open_&&!chapters_open_)draw_network_advice(r,network_advisor_);
        if(!notice_.empty())r.draw_text(notice_,kScreenW/2,670,30,theme::kText,Align::Center,1600);
        if(menu_.is_open())menu_.draw(r,[this](Rect rc,int id){add_hit(rc,id);});
        if(queue_open_)draw_queue(r);
        if(marker_visible())draw_marker(r);
        if(cinema_skip_visible()&&!queue_open_&&!chapters_open_){Rect rc{kScreenW-kMargin-330,650,330,70};draw_button(r,rc,"Skip trailers",cinema_focus_);add_hit(rc,904);}
    }
private:
    std::shared_ptr<app::SyncPlan> progress_sync_;
    provider::Ref ref_;bool resume_;std::shared_ptr<provider::Catalog> catalog_;
    std::string party_ref_,room_,peer_;watch_together::PlayerAdapter adapter_;
    watch_together::Controller* room_controller_=nullptr;
    bool party_playback_=false,attached_=false,publishing_=false,party_panel_=false;
    int64_t party_epoch_=-1,room_duration_=0,room_start_ms_=0;
    std::optional<int64_t> room_size_;
    int publish_wait_ms_=0,party_focus_=0;
    static constexpr int room_hit=room_action_hit,room_button=7999;
    bool room_current()const{return ctx_.watch&&ctx_.watch.get()==room_controller_&&ctx_.watch->active()&&ctx_.watch->emby_catalog()==catalog_&&ctx_.watch->party().code()==room_&&ctx_.watch->party().peer_id()==peer_;}
    bool room_can_control()const{if(!party_playback_)return true;if(!room_current())return false;auto& p=ctx_.watch->party();return p.connection()==owp::ConnState::Connected&&p.bound()&&p.room()&&(p.is_host()||p.room()->everyone_controls);}
    void detach_room(){if(attached_){if(ctx_.watch&&ctx_.watch.get()==room_controller_){auto& p=ctx_.watch->party();if(!ctx_.watch->active()||(p.code()==room_&&p.peer_id()==peer_))p.detach_player();adapter_.abort(p);}attached_=false;}}
    std::vector<RoomAction> party_actions(){
        if(!room_current())return {{"Close panel",[this]{party_panel_=false;}}};
        return room_actions(ctx_,[this]{party_panel_=false;},[this]{close(false);});
    }
    std::shared_ptr<std::atomic_bool> cancel_=std::make_shared<std::atomic_bool>(false);
    provider::MediaItem item_;bool starting_=true,owns_engine_=false,closing_=false;
    std::string error_,notice_;PlayerControls controls_;SeekPreview preview_;OptionsMenu menu_;int overlay_ms_=4000,hover_ms_=0,released_ms_=0;std::optional<int64_t> hover_preview_,released_preview_;
    BookmarkPanel bookmarks_;
    PlaybackInfoSample diagnostics_;
    std::string bookmark_key()const{
        if(!ctx_.settings.playback_bookmarks||party_playback_||(ctx_.watch&&ctx_.watch->active())||cinema_active_||part_total_!=1||!catalog_||!ctx_.providers.current(catalog_)||!catalog_->owns(ref_,provider::Resource::Item)||item_.ref()!=ref_)return {};
        return app::Bookmarks::key(ref_,item_.type);
    }
    std::optional<int64_t> bookmark_position()const{
        if(bookmark_key().empty()||!ready()||completion_waiting_||post_play_||cinema_transition_||sleep_stop_.active()||!ctx_.player.progress_valid()||ctx_.player.seek_pending()||ctx_.player.buffering()||preview_.target())return {};
        auto state=ctx_.player.state();if(state!=webzy::PlaybackState::Playing&&state!=webzy::PlaybackState::Paused)return {};
        auto at=position();if(at<0||at>=duration())return {};return at;
    }
    void bookmark_keypress(Key k){bookmarks_.key(k,ctx_.storage,bookmark_key(),bookmark_position(),duration(),[this](int64_t at){seek(at);});reveal();}
    app::NetworkAdvisor network_advisor_;
    bool network_recovery_attempted_=false;
    static constexpr int skip_hit=7998;
    std::optional<size_t> shown_marker_;
    std::vector<size_t> attempted_markers_;
    int skip_remaining_=0;bool skip_focus_=false;
    std::optional<size_t> active_marker()const{
        if(!ready()||party_playback_||!ctx_.player.progress_valid()||ctx_.player.seek_pending()||ctx_.player.buffering()||preview_.target()||released_preview_||duration()<=0)return {};
        auto state=ctx_.player.state();if(state!=webzy::PlaybackState::Playing&&state!=webzy::PlaybackState::Paused)return {};
        if(bookmarks_.is_open()||menu_.is_open()||controls_.info||appearance_.is_open()||timing_open_||queue_open_||chapters_open_)return {};
        for(size_t i=0;i<item_.markers.size();++i){const auto& m=item_.markers[i];
            int mode=m.kind==provider::PlaybackMarker::Kind::Intro?ctx_.settings.skip_intro:m.kind==provider::PlaybackMarker::Kind::Commercial?ctx_.settings.skip_commercials:ctx_.settings.skip_credits;
            if(mode&&m.start_ms>=0&&m.end_ms>m.start_ms&&m.end_ms<=duration()&&position()>=m.start_ms&&position()<m.end_ms)return i;}
        return {};
    }
    bool automatic_marker(size_t i)const{
        if(item_.markers[i].kind==provider::PlaybackMarker::Kind::Credits)return ctx_.settings.skip_credits==2;
        if(item_.markers[i].kind==provider::PlaybackMarker::Kind::Commercial)return ctx_.settings.skip_commercials==2;
        return ctx_.settings.skip_intro==2||(ctx_.settings.skip_intro==3&&(item_.type!="episode"||(item_.index_known&&item_.index!=1)));
    }
    bool marker_visible()const{return skip_remaining_>0&&shown_marker_&&active_marker()==shown_marker_;}
    void skip_marker(){
        auto index=active_marker();skip_remaining_=0;skip_focus_=false;if(!index)return;
        const auto m=item_.markers[*index];
        if(m.kind==provider::PlaybackMarker::Kind::Credits&&m.final){capture_position();if(ctx_.sleep_timer.at_end()&&remaining_parts_.empty()){expire_timer();return;}complete(true);return;}
        seek(m.end_ms);
    }
    void accept_marker(){if(!marker_visible())return;if(automatic_marker(*shown_marker_)){skip_remaining_=0;skip_focus_=false;}else skip_marker();}
    void update_marker(int dt){
        auto m=active_marker();if(!m){if(!ctx_.player.seek_pending()&&!ctx_.player.buffering()&&!preview_.target()&&!released_preview_){shown_marker_.reset();skip_remaining_=0;skip_focus_=false;}return;}
        if(m!=shown_marker_){shown_marker_=m;skip_remaining_=0;skip_focus_=false;
            if(!automatic_marker(*m)||std::find(attempted_markers_.begin(),attempted_markers_.end(),*m)==attempted_markers_.end()){
                if(automatic_marker(*m))attempted_markers_.push_back(*m);
                skip_remaining_=5000;skip_focus_=true;}
        }else if(skip_remaining_>0&&ctx_.player.state()==webzy::PlaybackState::Playing){skip_remaining_=std::max(0,skip_remaining_-std::max(0,dt));if(!skip_remaining_){skip_focus_=false;if(automatic_marker(*m))skip_marker();}}
    }
    void draw_marker(IRenderer& r){
        Rect rc{kScreenW-kMargin-330,kScreenH-535,330,72};
        const bool automatic=automatic_marker(*shown_marker_);std::string label=automatic?"Watch ":"Skip ";label+=item_.markers[*shown_marker_].kind==provider::PlaybackMarker::Kind::Intro?"intro":item_.markers[*shown_marker_].kind==provider::PlaybackMarker::Kind::Commercial?"commercial":"credits";
        const Color ink=skip_focus_?theme::kAccent:theme::kText;r.fill_round_rect(rc,14,skip_focus_?Color{34,40,48,195}:Color{34,40,48,155});
        const int ix=rc.x+20,iy=rc.y+22;for(int j=0;j<17;++j)r.fill_rect({ix+j,iy+j/2,1,18-j},ink);if(!automatic)r.fill_rect({ix+20,iy,3,20},ink);
        r.draw_text(label,rc.x+55,rc.y+17,28,ink,Align::Left,rc.w-110);r.draw_text(std::to_string((skip_remaining_+999)/1000),rc.x+rc.w-22,rc.y+19,28,ink,Align::Right);
        r.fill_round_rect({rc.x+18,rc.y+rc.h-12,rc.w-36,4},2,Color{255,255,255,65});r.fill_round_rect({rc.x+18,rc.y+rc.h-12,std::max(1,(rc.w-36)*skip_remaining_/5000),4},2,theme::kAccent);add_hit(rc,skip_hit);
    }
    SleepStop sleep_stop_;bool sleep_menu_=false,timing_open_=false;int timing_focus_=0,subtitle_delay_=0;SubtitleAppearance appearance_;
    bool reported_=false;std::optional<int64_t> confirmed_;int report_ms_=0;bool report_paused_=false,report_seek_=false;
    std::shared_ptr<std::atomic_bool> retirement_;
    bool playlist_queue_=false;std::string playlist_title_;
    std::vector<provider::MediaItem> episodes_;int episode_index_=-1,queue_focus_=0;bool queue_loading_=false,queue_open_=false,completion_waiting_=false,up_next_=false;int up_ms_=0,up_total_=0,up_focus_=0;
    std::vector<provider::Ref> remaining_parts_;bool part_transition_=false,playing_additional_part_=false;
    int part_number_=1,part_total_=1;
    int subtitle_search_stage_=0;bool subtitle_busy_=false;unsigned subtitle_generation_=0;
    std::vector<emby::RemoteSubtitle> subtitle_results_;
    bool chapters_open_=false,bif_requested_=false;int chapter_focus_=0;std::optional<plex::BifIndex> bif_;unsigned bif_generation_=0;
    bool has_previous()const{return !party_playback_&&episode_index_>0;}
    bool has_next()const{return !party_playback_&&episode_index_>=0&&episode_index_+1<int(episodes_.size());}
    bool has_chapters()const{return !party_playback_&&!item_.chapters.empty();}
    int lift()const{return chapters_open_?260:has_chapters()?44:0;}
    int bar_y()const{return timeline.y-lift();}
    void capture_position(){if(owns_engine_&&ctx_.player.progress_valid()&&!ctx_.player.seek_pending())confirmed_=position();}
    emby::PlaybackReport report_data(const std::string& event="TimeUpdate")const{
        emby::PlaybackReport r;r.item=ref_;r.media_source_id=playback_.media_source_id;r.play_session_id=playback_.play_session_id;r.audio_index=playback_.audio_index;r.subtitle_index=playback_.subtitle_index;r.position_ms=confirmed_;r.paused=ctx_.player.paused_for_sync();r.hls=playback_.source.hls;r.remux_requested=playback_.remux_requested;r.event=event;r.subtitle_delay_ms=subtitle_delay_;return r;
    }
    void report_tick(int dt){
        if(!owns_engine_||!catalog_)return;
        if(!reported_){if(!ctx_.player.first_frame_shown()||!ctx_.player.progress_valid())return;capture_position();if(!confirmed_)return;reported_=true;report_paused_=ctx_.player.paused_for_sync();emby::queue_checkin(catalog_,ctx_.exec,emby::CheckIn::Started,report_data());report_ms_=0;return;}
        capture_position();report_ms_=std::min(10000,report_ms_+std::max(0,dt));const bool paused=ctx_.player.paused_for_sync();
        if(paused!=report_paused_||report_ms_>=10000||(report_seek_&&!ctx_.player.seek_pending()&&ctx_.player.progress_valid())){
            auto event=paused!=report_paused_?(paused?"Pause":"Unpause"):"TimeUpdate";report_paused_=paused;report_seek_=false;report_ms_=0;emby::queue_checkin(catalog_,ctx_.exec,emby::CheckIn::Progress,report_data(event));
        }
    }
    void close(bool clear=true){bookmarks_.close();closing_=true;cancel_->store(true);if(clear&&party_playback_&&room_current()&&attached_){auto& p=ctx_.watch->party();if(p.is_host()&&p.bound()&&p.connection()==owp::ConnState::Connected)p.clear_media();}stop(false,false,true);if(!retirement_||retirement_->load())ctx_.nav.pop();}
    void load_queue(){
        if(playlist_queue_||party_playback_||part_total_>1)return;
        if(item_.type!="episode"||item_.grandparent_rating_key.empty())return;
        if(!episodes_.empty()){locate_episode();return;}if(queue_loading_)return;queue_loading_=true;
        auto c=catalog_;provider::Ref series{ref_.scope,provider::Resource::Item,item_.grandparent_rating_key};auto cancel=cancel_;
        ctx_.exec.async<util::Result<std::vector<provider::MediaItem>>>([c,series,cancel]{return emby::episode_queue(*c,series,[cancel]{return cancel->load();});},[this,c,series](auto r){queue_loading_=false;if(!ctx_.providers.current(c)||closing_||item_.grandparent_rating_key!=series.id||!r)return;episodes_=std::move(*r);locate_episode();},life_);
    }
    void locate_episode(){episode_index_=-1;for(int i=0;i<int(episodes_.size());++i)if(episodes_[i].ref()==ref_){episode_index_=i;break;}if(episode_index_<0)episodes_.clear();}
    void switch_episode(int i){if(i<0||i>=int(episodes_.size())||i==episode_index_||!ready())return;auto opt=options_;opt.position_ms=0;opt.media_source_id.clear();opt.previous_session=playback_.play_session_id;opt.audio_index=opt.subtitle_index=-1;opt.force_hls=opt.force_encode=false;launch(opt,quality_,true,true,episodes_[i].ref(),{},false,false,playlist_queue_?i:-1);}
    void start_part(){
        part_transition_=false;if(remaining_parts_.empty()){close();return;}
        auto next=remaining_parts_.front();remaining_parts_.erase(remaining_parts_.begin());++part_number_;
        auto opt=options_;opt.position_ms=0;opt.media_source_id.clear();opt.previous_session=playback_.play_session_id;opt.audio_index=opt.subtitle_index=-1;opt.force_hls=opt.force_encode=false;
        launch(opt,quality_,false,false,next,{},false,true);
    }
    void complete(bool credits=false){
        if(party_playback_){close();return;}
        if(cinema_active_){stop();cinema_transition_=true;return;}
        stop(false,credits,true);if(!remaining_parts_.empty()){part_transition_=true;return;}
        if(queue_loading_){completion_waiting_=true;return;}completion_waiting_=false;
        if((playlist_queue_?ctx_.settings.autoplay_next:playback_.account_autoplay.value_or(ctx_.settings.autoplay_next))&&has_next()){up_next_=true;up_focus_=0;up_ms_=up_total_=ctx_.settings.autoplay_countdown*1000;controls_.timeline();return;}
        if(!playlist_queue_&&ctx_.settings.post_play_recommendations&&(item_.type=="movie"||(item_.type=="episode"&&episode_index_>=0&&!has_next()))){begin_recommendations();return;}
        close();
    }
    bool cinema_active_=false,cinema_transition_=false,cinema_focus_=false;
    provider::Ref cinema_main_;emby::PlaybackOptions cinema_options_;std::vector<provider::Ref> cinema_refs_;
    bool cinema_skip_visible()const{return cinema_active_&&ready()&&!cinema_transition_&&!menu_.is_open()&&!controls_.info&&!appearance_.is_open()&&!timing_open_;}
    void skip_cinema(){cinema_refs_.clear();cinema_focus_=false;stop();cinema_transition_=true;}
    void start_cinema_next(){
        cinema_transition_=false;cinema_focus_=false;remaining_parts_.clear();part_total_=part_number_=1;playing_additional_part_=false;
        auto opt=cinema_options_;opt.position_ms=0;opt.previous_session=playback_.play_session_id;
        if(cinema_refs_.empty()){cinema_active_=false;launch(opt,quality_,false,false,cinema_main_);return;}
        auto target=cinema_refs_.front();cinema_refs_.erase(cinema_refs_.begin());opt.media_source_id.clear();opt.audio_index=opt.subtitle_index=-1;
        launch(opt,quality_,false,false,target);
    }
    bool post_play_=false,recommendation_loading_=false,recommendation_done_=true;
    int recommendation_focus_=0;std::vector<provider::MediaItem> recommendations_;
    void begin_recommendations(){
        post_play_=recommendation_loading_=true;recommendation_done_=true;ctx_.sleep_timer.reset();auto c=catalog_;auto target=ref_;
        if(item_.type=="episode")target.id=item_.grandparent_rating_key;
        ctx_.exec.async<util::Result<std::vector<provider::MediaItem>>>([c,target]{return emby::similar(*c,target);},[this,c](auto result){
            if(closing_||!ctx_.providers.current(c))return;
            recommendation_loading_=false;if(result)recommendations_=std::move(*result);
        },life_);
    }
    void open_recommendation(){if(recommendation_done_||recommendations_.empty()){close();return;}if(retirement_&&!retirement_->load())return;ctx_.nav.replace(std::make_unique<DetailScreen>(ctx_,recommendations_[recommendation_focus_]));}
    void draw_recommendations(IRenderer& r){
        r.clear({10,13,18,255});if(auto tex=ctx_.artwork(item_,item_.landscape_image(),1280,720,1280)){r.draw_texture_cover(tex,{0,0,kScreenW,kScreenH});r.fill_rect({0,0,kScreenW,kScreenH},{8,10,14,220});}
        r.draw_text(item_.type=="episode"?"SERIES COMPLETE":"MOVIE COMPLETE",kMargin,90,27,theme::kAccent);r.draw_text(item_.type=="episode"?item_.grandparent_title:item_.pretty_title(),kMargin,145,54,theme::kText,Align::Left,1450);
        Rect done{kScreenW-kMargin-200,90,200,70};draw_button(r,done,"Done",recommendation_done_);add_hit(done,6099);
        if(recommendation_loading_){r.draw_text("Loading recommendations…",kMargin,390,30,theme::kTextDim);return;}
        if(recommendations_.empty())return;
        r.draw_text("You might also like",kMargin,300,38,theme::kText);int first=std::clamp(recommendation_focus_-4,0,std::max(0,int(recommendations_.size())-5));
        for(int i=first;i<std::min(first+5,int(recommendations_.size()));++i){const auto& e=recommendations_[i];Rect rc{kMargin+(i-first)*350,380,300,450};draw_card(r,rc,ctx_.artwork(e,e.thumb,480,720,1600),e.pretty_title(),item_subtitle(e),!recommendation_done_&&i==recommendation_focus_,item_progress(e),{e.watched(),e.unwatched_count()},12);add_hit({rc.x,rc.y,rc.w,rc.h+90},6100+i);}
    }
    void start_next(){if(!up_next_||!has_next())return;if(retirement_&&!retirement_->load()){up_ms_=0;return;}up_next_=false;auto opt=options_;opt.position_ms=0;opt.media_source_id.clear();opt.previous_session=playback_.play_session_id;opt.audio_index=opt.subtitle_index=-1;opt.force_hls=opt.force_encode=false;launch(opt,quality_,false,false,episodes_[episode_index_+1].ref(),{},false,false,playlist_queue_?episode_index_+1:-1);}
    void open_chapters(){if(!has_chapters())return;chapters_open_=true;chapter_focus_=0;for(int i=0;i<int(item_.chapters.size());++i)if(item_.chapters[i].start_ms<=position())chapter_focus_=i;preview_.cancel();hover_preview_.reset();reveal();}
    void request_bif(){if(bif_requested_||!playback_.preview_allowed)return;bif_requested_=true;auto c=catalog_;auto ref=ref_;auto source=playback_.media_source_id;auto cancel=cancel_;auto gen=bif_generation_;
        ctx_.exec.async<std::optional<plex::BifIndex>>([c,ref,source,cancel]{return emby::preview_index(*c,ref,source,[cancel]{return cancel->load();});},[this,c,gen](auto result){if(gen==bif_generation_&&ctx_.providers.current(c)&&!closing_)bif_=std::move(result);},life_);
    }
    int preview_texture(int64_t at){request_bif();if(!bif_)return 0;if(auto* frame=bif_->frame(at)){auto key="emby-bif:"+ref_.scope.key()+":"+ref_.id+":"+playback_.media_source_id+":"+std::to_string(frame->offset);return ctx_.images.get_encoded(key,bif_->jpeg(*frame),320);}return 0;}
    void draw_preview(IRenderer& r,int64_t at,int64_t dur){if(auto tex=preview_texture(at)){int x=std::clamp(vod_seek_x(at,dur)-160,kMargin,kScreenW-kMargin-320);r.fill_round_rect({x-6,bar_y()-234,332,222},12,{13,15,19,235});r.draw_texture_rounded(tex,{x,bar_y()-228,320,180},8);r.draw_text(util::format_clock(at),x+160,bar_y()-44,24,theme::kText,Align::Center);}else draw_vod_seek_time(r,at,dur,lift());}
    void draw_chapters(IRenderer& r){constexpr int visible=6,gap=16,w=(kScreenW-2*kMargin-(visible-1)*gap)/visible,h=w*9/16;r.draw_text("Chapters",kMargin,790,30,theme::kText);r.draw_text(std::to_string(chapter_focus_+1)+" / "+std::to_string(item_.chapters.size()),kScreenW-kMargin,794,23,theme::kTextDim,Align::Right);
        int first=std::clamp(chapter_focus_-visible+2,0,std::max(0,int(item_.chapters.size())-visible));for(int i=first;i<int(item_.chapters.size())&&i<first+visible;++i){const auto& ch=item_.chapters[i];bool focused=i==chapter_focus_;Rect art{kMargin+(i-first)*(w+gap),834,w,h};r.fill_round_rect({art.x-4,art.y-4,art.w+8,art.h+8},12,focused?theme::kAccent:Color{35,40,47,215});r.fill_round_rect(art,8,{25,29,35,230});auto tex=ch.thumb.empty()?0:ctx_.artwork(item_,ch.thumb,320,180,320);if(!tex)tex=preview_texture(ch.start_ms);if(tex)r.draw_texture_rounded(tex,art,8);else r.draw_text(std::to_string(i+1),art.x+art.w/2,art.y+art.h/2-19,32,theme::kTextDim,Align::Center);auto time=util::format_clock(ch.start_ms);int tw=r.text_width(time,20)+20;r.fill_round_rect({art.x+art.w-tw-8,art.y+art.h-36,tw,28},6,{10,12,16,215});r.draw_text(time,art.x+art.w-18,art.y+art.h-33,20,theme::kText,Align::Right);r.draw_text(ch.title,art.x,art.y+art.h+9,24,focused?theme::kAccent:theme::kText,Align::Left,art.w);add_hit({art.x-4,art.y-4,art.w+8,art.h+43},chapter_hit+i);}}
    void draw_up_next(IRenderer& r){r.clear({0,0,0,255});if(!has_next())return;const auto& e=episodes_[episode_index_+1];if(auto tex=ctx_.artwork(e,e.landscape_image(),1280,720,1280))r.draw_texture_cover(tex,{850,110,980,550});r.fill_rect({0,0,850,1080},{10,13,18,255});r.draw_text("UP NEXT",100,170,32,theme::kAccent);r.draw_text(playlist_queue_?playlist_title_:e.grandparent_title,100,235,38,theme::kTextDim,Align::Left,740);draw_title_block(r,e.pretty_title(),{100,300,760,76},52);r.draw_text(playlist_queue_?"Item "+std::to_string(episode_index_+2):"Season "+std::to_string(e.parent_index)+" · Episode "+std::to_string(e.index),100,380,30,theme::kTextDim,Align::Left,740);int y=440;for(const auto& line:wrap_text(r,e.summary,30,720,5)){r.draw_text(line,100,y,30,theme::kText);y+=40;}r.draw_text("Playing in "+std::to_string((up_ms_+999)/1000)+" seconds",100,720,34,theme::kText);r.fill_round_rect({100,790,720,8},4,theme::kPanelLight);if(up_total_>0&&up_ms_>0)r.fill_round_rect({100,790,std::max(1,720*up_ms_/up_total_),8},4,theme::kAccent);Rect play{100,850,340,80},cancel{460,850,340,80};draw_button(r,play,"Play now",up_focus_==0);add_hit(play,4100);draw_button(r,cancel,"Cancel",up_focus_==1);add_hit(cancel,4101);}
    void draw_queue(IRenderer& r){r.fill_rect({0,0,kScreenW,kScreenH},{0,0,0,180});draw_panel(r,{860,75,980,930});r.draw_text("Play queue",900,105,44,theme::kText);r.draw_text(playlist_queue_?playlist_title_:item_.grandparent_title,900,165,27,theme::kTextDim,Align::Left,850);int first=std::max(0,std::min(queue_focus_-3,int(episodes_.size())-6));for(int i=first;i<std::min(first+6,int(episodes_.size()));++i){const auto& e=episodes_[i];Rect row{890,215+(i-first)*120,920,108};const bool focused=i==queue_focus_;draw_list_surface(r,row,focused,i==episode_index_);if(auto tex=ctx_.artwork(e,e.landscape_image(),320,180,320))r.draw_texture_cover(tex,{row.x+12,row.y+9,160,90});r.draw_text(e.pretty_title(),row.x+190,row.y+12,30,focused?theme::kAccentText:theme::kText,Align::Left,710);r.draw_text((playlist_queue_?"Item "+std::to_string(i+1):std::string("S") + std::to_string(e.parent_index)+" E"+std::to_string(e.index))+(i==episode_index_?" · Now playing":""),row.x+190,row.y+56,25,focused?theme::kAccentText:theme::kTextDim,Align::Left,710);add_hit(row,4200+i);}draw_scrollbar(r,{1820,215,5,6*120-12},int(episodes_.size()),6,first);r.draw_text("Back: close",900,955,25,theme::kTextDim);}

    bool timer_allowed()const{return sleep_timer_allowed(ctx_,party_playback_);}
    void expire_timer(){bookmarks_.close();sleep_stop_.begin(ctx_);closing_=true;cancel_->store(true);menu_.close();appearance_.close();timing_open_=false;preview_.cancel();stop();}
    void apply_appearance(){ctx_.save_settings();ctx_.player.set_subtitle_style(ctx_.settings.subtitle_style,ctx_.settings.subtitle_size);}
    void timing_key(Key k){
        if(k==Key::Back){timing_open_=false;return;}
        if(playback_.source.hls)timing_focus_=3;
        else if(k==Key::Left)timing_focus_=std::max(0,timing_focus_-1);
        else if(k==Key::Right)timing_focus_=std::min(3,timing_focus_+1);
        if(k!=Key::Ok)return;
        if(timing_focus_==3){timing_open_=false;return;}
        subtitle_delay_=timing_focus_==2?0:std::clamp(subtitle_delay_+(timing_focus_==0?-250:250),-10000,10000);
        ctx_.player.set_subtitle_delay_ms(subtitle_delay_);if(reported_)emby::queue_checkin(catalog_,ctx_.exec,emby::CheckIn::Progress,report_data("SubtitleOffsetChange"));
    }
    emby::PlaybackOptions options_;emby::DirectPlayback playback_;int quality_=0;bool fallback_attempted_=false,encode_fallback_attempted_=false;
    static void set_quality(emby::PlaybackOptions& opt,int quality){
        const auto& q=app::quality_options()[quality];opt.quality_kbps=q.max_kbps;opt.max_width=opt.max_height=0;
        if(quality){std::string res=q.resolution;auto x=res.find('x');if(x!=res.npos){opt.max_width=std::stoi(res.substr(0,x));opt.max_height=std::stoi(res.substr(x+1));}}
    }
    emby::PlaybackOptions reload_options()const{
        auto o=options_;o.position_ms=position();o.media_source_id=playback_.media_source_id;o.previous_session=playback_.play_session_id;
        o.audio_index=playback_.audio_index;o.subtitle_index=playback_.subtitle_index;return o;
    }
    void launch(emby::PlaybackOptions opt,int quality,bool reload,bool preserve=true,std::optional<provider::Ref> target={},std::optional<bool> recovery_paused={},bool save_tracks=false,bool additional_part=false,int playlist_target=-1){
        bookmarks_.close();
        if(starting_&&reload)return;
        cancel_subtitle_search();network_advisor_.reset();notice_.clear();starting_=true;preview_.cancel();hover_preview_.reset();menu_.close();
        const bool paused=recovery_paused.value_or(reload&&ctx_.player.state()==webzy::PlaybackState::Paused);
        if(reload&&owns_engine_)ctx_.player.pause();
        auto catalog=catalog_;auto ref=target.value_or(ref_);auto resume=target?false:resume_;auto cancel=cancel_;
        if(target&&!party_playback_&&opt.media_source_id.empty())if(auto choice=emby::load_choice(ctx_.storage,ref)){opt.media_source_id=choice->source;opt.audio_index=choice->audio;opt.subtitle_index=choice->subtitle;}
        using Prepared=util::Result<emby::DirectPlayback>;
        struct RoomPrepared {Prepared playback;std::optional<owp::Media> descriptor;};
        const bool publish=party_playback_&&party_ref_.empty();
        ctx_.exec.async<RoomPrepared>([catalog,ref,resume,cancel,opt,publish]{
            auto cancelled=[cancel]{return cancel->load();};auto result=emby::prepare_playback(*catalog,ref,resume,opt,cancelled);
            std::optional<owp::Media> descriptor;
            if(publish&&result&&!result->source.hls)descriptor=watch_together::describe_emby(*catalog,watch_together::emby_copy(*result),cancelled);
            return RoomPrepared{std::move(result),std::move(descriptor)};
        },[this,catalog,opt,quality,reload,paused,preserve,ref,publish,save_tracks,additional_part,playlist_target](RoomPrepared prepared){
            auto& result=prepared.playback;
            if(closing_)return;
            if(!ctx_.providers.current(catalog)){fail("Emby connection unavailable");return;}
            if(party_playback_&&(!room_current()||ctx_.watch->party().epoch()!=party_epoch_||ctx_.watch->party().connection()!=owp::ConnState::Connected)){fail("Room changed during media selection");return;}
            if(party_playback_&&result&&(result->source.hls||(!publish&&(result->media_source_id!=opt.media_source_id||result->duration_ms!=room_duration_||(room_size_&&result->size_bytes!=room_size_))))){fail("Matched Emby source changed");return;}
            if(publish&&result&&(!ctx_.watch->party().is_host()||!prepared.descriptor)){fail("Could not describe an original Emby file for Watch Together");return;}
            if(!result){if(cinema_active_){starting_=false;stop(true);cinema_transition_=true;return;}if(reload&&preserve&&owns_engine_){starting_=false;notice_=result.error;if(!paused)ctx_.player.play();reveal();return;}fail(result.error);return;}
            const bool new_item=ref_!=ref||!owns_engine_;
            if(!additional_part&&!playing_additional_part_&&part_total_==1&&new_item){remaining_parts_=result->additional_parts;part_number_=1;part_total_=1+int(remaining_parts_.size());}
            if(!additional_part&&(ref_!=ref||playlist_target>=0)){remaining_parts_=result->additional_parts;part_number_=1;part_total_=1+int(remaining_parts_.size());playing_additional_part_=false;}
            if(additional_part)playing_additional_part_=true;
            if(playlist_target>=0)episode_index_=playlist_target;
            stop(false,false,ref_!=ref);if(ref_!=ref)progress_sync_.reset();if(playlist_target>=0||ref_!=ref||playback_.media_source_id!=result->media_source_id){attempted_markers_.clear();shown_marker_.reset();skip_remaining_=0;skip_focus_=false;bif_.reset();bif_requested_=false;++bif_generation_;}if(playlist_target>=0||ref_!=ref){fallback_attempted_=false;encode_fallback_attempted_=false;network_recovery_attempted_=false;}
            ref_=ref;playback_=std::move(*result);item_=playback_.item;options_=opt;quality_=quality;reported_=false;confirmed_.reset();report_seek_=false;chapters_open_=false;
            if(new_item&&!progress_sync_&&!party_playback_&&!cinema_active_&&part_total_==1)if(auto other=ctx_.providers.get(provider::Kind::Plex))if(auto target=app::sync_target(ctx_.storage,ref,other->scope())){
                ctx_.exec.async<std::shared_ptr<app::SyncPlan>>([catalog,other,ref,target=*target]{return app::prepare_sync(catalog,other,ref,target);},[this,ref,other](auto plan){if(!closing_&&ref_==ref&&ctx_.providers.current(other))progress_sync_=std::move(plan);},life_);
            }
            auto& p=ctx_.player;const auto& s=ctx_.settings;
            p.set_picture_mode(s.picture_mode);p.set_audio_processing(s.audio_delay_ms,s.night_mode);
            p.set_allow_audio_downmix(s.allow_audio_downmix);p.set_presentation_preferences(s.subtitle_size,s.audio_boost);
            p.set_subtitle_style(s.subtitle_style,s.subtitle_size);p.set_subtitle_delay_ms(playback_.source.hls?0:subtitle_delay_);p.set_preferences(s.audio_lang,!playback_.source.hls&&playback_.external_cues.empty()&&playback_.subtitle_index!=-2,s.subtitle_lang);
            diagnostics_.reset();owns_engine_=true;starting_=false;playback_.source.low_latency=party_playback_;
            if(!p.load(playback_.source)||(!party_playback_&&!paused&&!p.try_play())){if(cinema_active_){stop(true);cinema_transition_=true;return;}if(retry_compatible_stream(playback_.offset_ms+playback_.source.start_ms,paused,save_tracks))return;fail("Could not start Emby playback");return;}
            if(party_playback_){
                auto& party=ctx_.watch->party();
                p.pause();
                if(publish){
                    auto copy=watch_together::emby_copy(playback_);party_ref_=copy.ref();
                    auto error=party.set_media(*prepared.descriptor,party_ref_,playback_.source.start_ms);
                    if(!error.empty()){fail(error);return;}
                    ctx_.watch->remember_copy(std::move(copy));publishing_=true;publish_wait_ms_=0;
                }else if(!party.choice()||party.choice()->ref!=party_ref_){fail("Room media changed");return;}
                party.attach_player(&adapter_,party_ref_);attached_=true;
            }
            if(save_tracks&&!party_playback_&&!emby::save_choice(ctx_.storage,ref_,{playback_.media_source_id,playback_.audio_index,playback_.subtitle_index}))notice_="Could not save playback preference";
            report_tick(0);load_queue();reveal();
        },life_);
    }
    bool retry_compatible_stream(int64_t at,bool paused,bool save_tracks=false){
        if(party_playback_||!options_.transcode||!options_.hls)return false;
        auto opt=reload_options();opt.position_ms=at;opt.force_hls=true;
        if(!playback_.source.hls&&!fallback_attempted_){fallback_attempted_=true;opt.force_encode=!options_.direct_stream;}
        else if(playback_.source.hls&&playback_.remux_requested&&!encode_fallback_attempted_){encode_fallback_attempted_=true;opt.force_encode=true;}
        else return false;
        launch(opt,quality_,true,false,{},paused,save_tracks);return true;
    }
    void cancel_subtitle_search(){
        if(subtitle_busy_||subtitle_search_stage_){++subtitle_generation_;subtitle_busy_=false;subtitle_search_stage_=0;subtitle_results_.clear();notice_.clear();}
    }
    void open_subtitle_search(){
        cancel_subtitle_search();subtitle_search_stage_=1;notice_.clear();
        static const char* names[]={"English","Romanian","Spanish","French","German","Italian","Portuguese","Hungarian","Polish","Russian","Japanese","Korean","Chinese","Arabic","Turkish"};
        OptionsMenu::Columns cols;for(int i=0;i<15;++i)cols[2].push_back({names[i],i,false});
        menu_.set_titles({"Quality","Audio","Subtitle language"});menu_.open(cols,2);reveal();
    }
    void select_subtitle_search(int value){
        if(subtitle_busy_||party_playback_||!ready())return;
        auto c=catalog_;auto ref=ref_;auto source=playback_.media_source_id;auto session=playback_.play_session_id;auto cancel=cancel_;auto gen=++subtitle_generation_;
        if(subtitle_search_stage_==1){
            static const char* codes[]={"en","ro","es","fr","de","it","pt","hu","pl","ru","ja","ko","zh","ar","tr"};
            if(value<0||value>=15){cancel_subtitle_search();return;}
            subtitle_busy_=true;notice_="Searching subtitles...";std::string lang=codes[value];
            ctx_.exec.async<util::Result<std::vector<emby::RemoteSubtitle>>>([c,ref,source,lang,cancel]{return emby::search_subtitles(*c,ref,source,lang,[cancel]{return cancel->load();});},[this,c,ref,source,session,gen](auto result){
                if(gen!=subtitle_generation_)return;
                subtitle_busy_=false;subtitle_search_stage_=0;
                if(!ready()||!ctx_.providers.current(c)||ref_!=ref||playback_.media_source_id!=source||playback_.play_session_id!=session)return;
                if(!result||result->empty()){notice_=result?"No subtitles found":result.error;return;}
                subtitle_results_=std::move(*result);subtitle_search_stage_=2;notice_.clear();
                OptionsMenu::Columns cols;for(int i=0;i<int(subtitle_results_.size());++i)cols[2].push_back({subtitle_results_[i].label,i,false});
                menu_.set_titles({"Quality","Audio","Subtitle results"});menu_.open(cols,2);reveal();
            },life_);
        }else if(subtitle_search_stage_==2){
            if(value<0||value>=int(subtitle_results_.size())){cancel_subtitle_search();return;}
            auto id=subtitle_results_[value].id;subtitle_busy_=true;notice_="Downloading subtitle...";
            ctx_.exec.async<util::Result<int>>([c,ref,source,id,cancel]{return emby::download_subtitle(*c,ref,source,id,[cancel]{return cancel->load();});},[this,c,ref,source,session,gen](auto result){
                if(gen!=subtitle_generation_)return;
                subtitle_busy_=false;subtitle_search_stage_=0;subtitle_results_.clear();
                if(!ready()||!ctx_.providers.current(c)||ref_!=ref||playback_.media_source_id!=source||playback_.play_session_id!=session)return;
                if(!result){notice_=result.error;return;}
                auto opt=reload_options();opt.subtitle_index=*result;if(!fallback_attempted_)opt.force_hls=false;
                launch(opt,quality_,true,true,{}, {},true);
            },life_);
        }
    }
    void open_menu(int column){
        if(!ready())return;
        cancel_subtitle_search();sleep_menu_=false;preview_.cancel();menu_.set_titles({"Quality","Audio","Subtitles"});OptionsMenu::Columns cols;
        const auto& qualities=app::quality_options();for(int i:app::quality_display_order())if(i==0||(options_.transcode&&options_.hls&&!party_playback_))cols[0].push_back({qualities[i].label,i,quality_==i});
        if(!party_playback_)cols[2].push_back({"Search subtitles",-100,false});
        cols[2].push_back({"Off",-2,playback_.subtitle_index==-2});
        cols[2].push_back({playback_.source.hls?"Subtitle timing (server-rendered unavailable)":"Subtitle timing: "+std::to_string(subtitle_delay_)+" ms",-110,false});
        cols[2].push_back({"Subtitle appearance",-111,false});
        const auto engine_tracks=party_playback_?ctx_.player.tracks():std::vector<webzy::Track>{};
        for(const auto& track:playback_.tracks){
            if(party_playback_&&(track.external||std::none_of(engine_tracks.begin(),engine_tracks.end(),[&](const auto& t){return t.type==track.type&&t.stream_index==track.index&&(t.type=="audio"||ctx_.player.supports_client_subtitles()||webzy::native_text_codec(t.codec));})))continue;
            const bool audio=track.type=="audio";auto label=track.label;if(!audio&&(playback_.source.hls||(track.external&&!track.local_text)||(options_.native&&!webzy::native_text_codec(track.codec))))label+=" (Server-rendered)";if(cols[audio?1:2].size()<100)cols[audio?1:2].push_back({label,track.index,track.index==(audio?playback_.audio_index:playback_.subtitle_index)});}
        if(cols[1].empty())cols[1].push_back({"Default audio",-1,true});
        menu_.open(cols,column);reveal();
    }
    void choose(int col,int value){
        if(!ready())return;
        if(sleep_menu_){select_sleep_timer(menu_,ctx_,true,col,value);return;}
        if(col==2&&subtitle_search_stage_){select_subtitle_search(value);return;}
        if(col==2&&value==-100&&!party_playback_){open_subtitle_search();return;}
        if(col==2&&value==-110){timing_open_=true;timing_focus_=playback_.source.hls?3:0;preview_.cancel();return;}
        if(col==2&&value==-111){appearance_.open();preview_.cancel();return;}
        if(party_playback_){
            // Local track selection never renegotiates an Emby stream or publishes media.
            if(!room_current()||!attached_||col==0||value==-1)return;
            auto& engine=ctx_.player;auto& party=ctx_.watch->party();
            if(col==2&&value==-2){engine.select_track("sub",0);playback_.subtitle_index=-2;}
            else {
                const std::string type=col==1?"audio":"sub";
                const auto tracks=engine.tracks();
                auto t=std::find_if(tracks.begin(),tracks.end(),[&](const auto& tr){return tr.type==type&&tr.stream_index==value;});
                if(t==tracks.end()||(col==2&&!engine.supports_client_subtitles()&&!webzy::native_text_codec(t->codec)))return;
                if(col==1&&engine.hardware_video_plane()){
                    if(adapter_.command_pending()||engine.seek_pending())return;
                    party.detach_player();adapter_.abort(party);
                    engine.select_track(type,t->id);
                    party.attach_player(&adapter_,party_ref_);
                }else engine.select_track(type,t->id);
                if(col==1)playback_.audio_index=value;else playback_.subtitle_index=value;
            }
            if(reported_&&engine.progress_valid()&&!engine.seek_pending()){
                capture_position();emby::queue_checkin(catalog_,ctx_.exec,emby::CheckIn::Progress,report_data("TrackChange"));
            }
            return;
        }
        auto opt=reload_options();int quality=quality_;
        if(col==0){if(party_playback_||value==quality_)return;quality=value;set_quality(opt,quality);opt.force_hls=false;opt.force_encode=false;}
        else if(col==1){if(value==playback_.audio_index)return;opt.audio_index=value;if(!fallback_attempted_)opt.force_hls=false;}
        else if(col==2){if(value==playback_.subtitle_index)return;opt.subtitle_index=value;if(!fallback_attempted_)opt.force_hls=false;}
        else return;
        launch(opt,quality,true,true,{}, {},col==1||col==2);
    }
    bool ready()const{return owns_engine_&&!starting_&&!closing_&&!up_next_&&!part_transition_&&error_.empty()&&ctx_.providers.current(catalog_);}
    int64_t duration()const{return playback_.duration_ms>0?playback_.duration_ms:std::max<int64_t>(0,ctx_.player.duration_ms()+playback_.offset_ms); }
    int64_t position()const{auto p=std::max<int64_t>(0,ctx_.player.position_ms())+playback_.offset_ms;return duration()>0?std::min(p,duration()):p;}
    void reveal(){overlay_ms_=4000;controls_.hidden=false;}
    void toggle(){if(!ready())return;if(party_playback_){if(room_current()&&room_can_control()){auto& p=ctx_.watch->party();ctx_.watch->error=ctx_.player.paused_for_sync()?p.play():p.pause();}reveal();return;}if(ctx_.player.state()==webzy::PlaybackState::Paused)ctx_.player.play();else ctx_.player.pause();report_tick(0);reveal();}
    void seek(int64_t at){if(ready()&&duration()>0){at=std::clamp<int64_t>(at,0,duration());if(party_playback_){if(room_current()&&room_can_control())ctx_.watch->error=ctx_.watch->party().seek(at);reveal();return;}if(playback_.source.hls){auto opt=reload_options();opt.position_ms=at;opt.force_hls=true;launch(opt,quality_,true);}else if(ctx_.player.try_seek_ms(at)){report_seek_=true;report_tick(0);}}reveal();}
    void stop(bool failed=false,bool credits=false,bool final=false){detach_room();if(!owns_engine_)return;capture_position();auto data=report_data();data.failed=failed;const auto at=confirmed_.value_or(0),dur=duration();auto sync=final&&!failed&&!party_playback_&&!cinema_active_&&part_total_==1&&progress_sync_&&ctx_.providers.current(progress_sync_->target)&&ctx_.providers.current(progress_sync_->source)?progress_sync_:nullptr;ctx_.player.stop();owns_engine_=false;
        if(catalog_&&(reported_||playback_.source.hls||credits)){auto c=catalog_;auto sid=playback_.play_session_id;auto ticket=ctx_.sleep_timer.track_cleanup();retirement_=std::make_shared<std::atomic_bool>(false);auto done=retirement_;
            if(reported_)emby::queue_checkin(c,ctx_.exec,emby::CheckIn::Stopped,std::move(data),playback_.source.hls,[ticket,done]{done->store(true);},[c,ref=ref_,credits,sync,at,dur](bool ok){if(credits)emby::set_watched(*c,ref,true);if(ok&&sync)app::apply_sync(*sync,at,dur,credits);});
            else ctx_.exec.submit([c,sid,ticket,done,ref=ref_,credits]{emby::stop_encoding(*c,sid);if(credits)emby::set_watched(*c,ref,true);done->store(true);});}
        reported_=false;
    }
    void fail(std::string error){bookmarks_.close();up_next_=completion_waiting_=queue_open_=chapters_open_=false;ctx_.sleep_timer.reset();stop(true);starting_=false;error_=std::move(error);}
};
}
std::unique_ptr<ui::Screen> emby_player(AppContext& c,provider::Ref ref,bool resume,std::string party_ref,int64_t room_start_ms,std::string media_source_id,int audio_index,int subtitle_index,std::vector<provider::MediaItem> playlist,int playlist_index,std::string playlist_title,int64_t start_ms){return std::make_unique<EmbyPlayerScreen>(c,std::move(ref),resume,std::move(party_ref),room_start_ms,std::move(media_source_id),audio_index,subtitle_index,std::move(playlist),playlist_index,std::move(playlist_title),start_ms);}
} // namespace screens
