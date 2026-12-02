// SPDX-License-Identifier: GPL-3.0-or-later
#include "screens/screens.h"
#include "util/strutil.h"

namespace screens {
using namespace ui;
namespace {
constexpr Rect timeline=vod_timeline;
constexpr int timeline_hit=2999, background_hit=2998, chapter_hit=7000, chapter_shelf=6999;
class EmbyPlayerScreen final : public Screen {
public:
    EmbyPlayerScreen(AppContext& c,provider::Ref ref,bool resume):Screen(c),ref_(std::move(ref)),resume_(resume){}
    ~EmbyPlayerScreen() override {cancel_->store(true);stop();}
    void on_enter() override {
        catalog_=ctx_.providers.find(ref_.scope);
        if(!ctx_.player.available()){fail("Playback backend unavailable");return;}
        if(!catalog_||ref_.scope.kind!=provider::Kind::Emby||!catalog_->owns(ref_,provider::Resource::Item)){fail("Emby connection unavailable");return;}
        if(ctx_.watch&&ctx_.watch->active()){fail("Watch Together requires Plex playback");return;}
        const auto& s=ctx_.settings;
        quality_=std::clamp(s.quality,0,int(app::quality_options().size())-1);
        options_.direct_play=s.allow_direct_play;options_.direct_stream=s.allow_direct_stream;options_.transcode=s.allow_server_transcoding;
        options_.hls=ctx_.player.supports_hls();options_.native=ctx_.player.hardware_video_plane();options_.downmix=s.allow_audio_downmix;
        options_.subtitles_on=s.subtitles_on;options_.audio_lang=s.audio_lang;options_.subtitle_lang=s.subtitle_lang;
        set_quality(options_,quality_);launch(options_,quality_,false);
    }
    void on_key(Key k) override {
        if(sleep_stop_.active()){if(sleep_stop_.failed()&&(k==Key::Ok||k==Key::Back))ctx_.nav.pop();return;}
        if(closing_)return;
        if(up_next_){if(k==Key::Back){close();return;}if(k==Key::Left||k==Key::Right)up_focus_=1-up_focus_;if(k==Key::Ok){if(up_focus_)close();else start_next();}return;}
        if(queue_open_){if(k==Key::Back){queue_open_=false;return;}if(k==Key::Up||k==Key::Down)queue_focus_=std::clamp(queue_focus_+(k==Key::Up?-1:1),0,int(episodes_.size())-1);if(k==Key::Ok){queue_open_=false;switch_episode(queue_focus_);}return;}
        if(chapters_open_){if(k==Key::Back||k==Key::Up){chapters_open_=false;reveal();return;}if(k==Key::Left||k==Key::Right)chapter_focus_=std::clamp(chapter_focus_+(k==Key::Left?-1:1),0,int(item_.chapters.size())-1);if(k==Key::Ok){chapters_open_=false;seek(item_.chapters[chapter_focus_].start_ms);}return;}
        if(appearance_.is_open()){if(appearance_.key(k,ctx_.settings))apply_appearance();reveal();return;}
        if(timing_open_){timing_key(k);return;}
        if(SeekPreview::is_seek(k)&&(controls_.focus<0||k==Key::Forward||k==Key::Rewind)&&!controls_.info&&!menu_.is_open()){on_key_down(k,false);on_key_up(k);return;}
        if(menu_.is_open()){int col=0,value=0;if(menu_.on_key(k,&col,&value))choose(col,value);return;}
        if(k==Key::Back){if(controls_.info){controls_.info=false;return;}if(preview_.target()){preview_.cancel();return;}if(controls_.focus>=0&&ready()){controls_.timeline();overlay_ms_=0;return;}close();return;}
        if(starting_||!error_.empty()||closing_)return;
        if(k==Key::Green){controls_.info=!controls_.info;return;}
        if(k==Key::Yellow&&!controls_.info){open_menu(-1);return;}
        if(controls_.info)return;
        if(k==Key::PlayPause){toggle();return;}
        const bool was_hidden=controls_.hidden||(overlay_ms_<=0&&controls_.focus<0&&ctx_.player.state()!=webzy::PlaybackState::Paused);
        reveal();
        if(k==Key::Down){preview_.cancel();if(controls_.focus>=0&&has_chapters())open_chapters();else controls_.down();}
        else if(k==Key::Up){if(controls_.focus>=0)controls_.timeline();else if(!was_hidden){overlay_ms_=0;controls_.hidden=true;}}
        else if(k==Key::Left||k==Key::Right){if(controls_.focus>=0)controls_.move(k==Key::Left?-1:1,false,false,has_previous(),has_next(),!episodes_.empty(),false,timer_allowed());}
        else if(k==Key::Ok){switch(controls_.vod_action(false,has_previous(),has_next(),!episodes_.empty(),false,timer_allowed())){case PlayerControls::Info:controls_.info=true;break;case PlayerControls::Timer:preview_.cancel();sleep_menu_=true;open_sleep_timer(menu_,ctx_,true);break;case PlayerControls::Previous:switch_episode(episode_index_-1);break;case PlayerControls::Next:switch_episode(episode_index_+1);break;case PlayerControls::Queue:queue_open_=true;queue_focus_=episode_index_;preview_.cancel();break;case PlayerControls::Audio:open_menu(1);break;case PlayerControls::Subtitles:open_menu(2);break;case PlayerControls::Quality:open_menu(0);break;default:toggle();break;}}
    }
    void on_key_down(Key k,bool repeat) override {
        hover_preview_.reset();released_preview_.reset();
        if(sleep_stop_.active()||appearance_.is_open()||timing_open_||chapters_open_||queue_open_||up_next_||closing_){if(!repeat||accepts_repeat(k))on_key(k);return;}
        if(SeekPreview::is_seek(k)&&(controls_.focus<0||k==Key::Forward||k==Key::Rewind)&&!controls_.info&&!menu_.is_open()){
            if(repeat&&!preview_.target())return;
            if(ready()&&duration()>0){reveal();preview_.press(k,position(),0,duration());request_bif();}return;
        }
        if(k==Key::Up&&repeat&&!menu_.is_open())return;
        if(!repeat&&k!=Key::Back)preview_.cancel();
        if(!repeat||accepts_repeat(k))on_key(k);
    }
    void on_key_up(Key k) override {if(auto target=preview_.release(k);target&&ready()){seek(*target);released_preview_=*target;released_ms_=1000;}}
    void cancel_input() override {preview_.cancel();hover_preview_.reset();released_preview_.reset();}
    void update(int dt) override {
        if(sleep_stop_.active()){if(sleep_stop_.update(ctx_,life_))ctx_.nav.pop();return;}
        if(!timer_allowed()){ctx_.sleep_timer.reset();if(sleep_menu_&&menu_.is_open())menu_.close();}
        if(ctx_.sleep_timer.due(ctx_.sleep_now())){expire_timer();return;}
        if(closing_){if(!retirement_||retirement_->load())ctx_.nav.pop();return;}
        if(!error_.empty())return;
        if(!ctx_.providers.current(catalog_)){cancel_->store(true);fail("Emby connection unavailable");return;}
        if(up_next_){if(!retirement_||retirement_->load()){up_ms_=std::max(0,up_ms_-std::max(0,dt));if(!up_ms_)start_next();}return;}
        if(completion_waiting_){if(!queue_loading_)complete();return;}
        if(starting_)return;
        ctx_.player.update(dt);preview_.tick(dt);
        overlay_ms_=std::max(0,overlay_ms_-std::max(0,dt));
        hover_ms_=std::max(0,hover_ms_-std::max(0,dt));if(!hover_ms_)hover_preview_.reset();
        released_ms_=std::max(0,released_ms_-std::max(0,dt));if(!released_ms_)released_preview_.reset();
        const auto state=ctx_.player.state();
        if(state!=webzy::PlaybackState::Error&&state!=webzy::PlaybackState::Ended)report_tick(dt);
        if(state==webzy::PlaybackState::Error){if(!playback_.source.hls&&!fallback_attempted_&&options_.transcode&&options_.hls){fallback_attempted_=true;auto o=reload_options();o.force_hls=true;o.force_encode=true;launch(o,quality_,true,false);return;}fail("Emby playback failed. The stream may not be supported by this device.");return;}
        if(state==webzy::PlaybackState::Ended){capture_position();if(ctx_.sleep_timer.at_end()){expire_timer();return;}complete();}
    }
    void focus_hit(int id) override {
        if(sleep_stop_.active())return;
        if(up_next_){if(id==4100||id==4101)up_focus_=id-4100;return;}
        if(queue_open_){if(id>=4200&&id<4200+int(episodes_.size()))queue_focus_=id-4200;return;}
        if(chapters_open_){if(id>=chapter_hit&&id<chapter_hit+int(item_.chapters.size()))chapter_focus_=id-chapter_hit;return;}
        if(id==chapter_shelf){controls_.down();reveal();return;}
        if(appearance_.is_open()){appearance_.hover(id);return;}
        if(timing_open_){if(id>=2110&&id<=2113)timing_focus_=id-2110;return;}
        if(menu_.is_open()){menu_.hover(id);return;}
        if(controls_.hit(id,false,false,has_previous(),has_next(),!episodes_.empty(),false,timer_allowed())){reveal();}
        else if(id==timeline_hit){controls_.timeline();reveal();}
    }
    void on_pointer_move(int x,int y) override {
        hover_preview_.reset();released_preview_.reset();if(up_next_||queue_open_||chapters_open_){Screen::on_pointer_move(x,y);return;}if(!ready()||controls_.info)return;
        if(!menu_.is_open()&&!appearance_.is_open()&&!timing_open_&&duration()>0&&x>=timeline.x&&x<=timeline.x+timeline.w&&y>=bar_y()-18&&y<=bar_y()+18){
            hover_preview_=duration()*(x-timeline.x)/timeline.w;hover_ms_=1000;controls_.timeline();reveal();return;
        }
        reveal();Screen::on_pointer_move(x,y);
    }
    void on_scroll(int dy) override {if(chapters_open_){if(dy)on_key(dy>0?Key::Left:Key::Right);return;}if(queue_open_){if(dy)on_key(dy>0?Key::Up:Key::Down);return;}Screen::on_scroll(dy);}
    bool on_pointer_click(int x,int y) override {
        hover_preview_.reset();released_preview_.reset();preview_.cancel();
        if(sleep_stop_.active()){if(sleep_stop_.failed()&&hit_at(x,y)==SleepStop::DismissHit)ctx_.nav.pop();return true;}
        if(up_next_||queue_open_||chapters_open_){int id=hit_at(x,y);if((up_next_&&(id==4100||id==4101))||(queue_open_&&id>=4200&&id<4200+int(episodes_.size()))||(chapters_open_&&id>=chapter_hit&&id<chapter_hit+int(item_.chapters.size()))){focus_hit(id);on_key(Key::Ok);}return true;}
        if(appearance_.is_open()){if(appearance_.click(hit_at(x,y),ctx_.settings))apply_appearance();reveal();return true;}
        if(timing_open_){int id=hit_at(x,y);if(id>=2110&&id<=2113){timing_focus_=id-2110;timing_key(Key::Ok);}return true;}
        if(menu_.is_open()){int col=0,value=0;if(menu_.choose_hit(hit_at(x,y),&col,&value))choose(col,value);else if(!menu_.inside(x,y))menu_.close();return true;}
        if(!ready()||controls_.info)return false;
        const int id=hit_at(x,y);if(id==chapter_shelf){open_chapters();return true;}if(id==timeline_hit&&duration()>0){controls_.timeline();auto at=int64_t(double(std::clamp(x-timeline.x,0,timeline.w))/timeline.w*duration());seek(at);released_preview_=at;released_ms_=1000;return true;}
        if(id==background_hit){toggle();return true;}
        return Screen::on_pointer_click(x,y);
    }
    void draw(IRenderer& r) override {
        if(sleep_stop_.active()){sleep_stop_.draw(r,[this](Rect rc,int id){add_hit(rc,id);});return;}
        if(up_next_){draw_up_next(r);return;}
        r.clear({0,0,0,static_cast<uint8_t>(owns_engine_&&ctx_.player.hardware_video_plane()?0:255)});
        if(!error_.empty()){
            r.draw_text("Playback failed",kScreenW/2,370,46,theme::kText,Align::Center);
            int y=450;for(const auto& line:wrap_text(r,error_,32,1400,4)){r.draw_text(line,kScreenW/2,y,32,theme::kText,Align::Center);y+=45;}
            r.draw_text("Back: return",kScreenW/2,680,30,theme::kTextDim,Align::Center);return;
        }
        if(starting_||closing_||completion_waiting_){r.draw_text(owns_engine_?"Changing stream...":"Starting playback...",kScreenW/2,500,40,theme::kText,Align::Center);return;}
        webzy::VideoFrame frame;if(ctx_.player.video_frame(frame))r.draw_video(frame.rgba,frame.w,frame.h,frame.stride,{0,0,kScreenW,kScreenH});
        const bool paused=ctx_.player.state()==webzy::PlaybackState::Paused;
        const bool show=menu_.is_open()||(!controls_.hidden&&(paused||overlay_ms_>0||controls_.focus>=0));
        if(auto bitmap=ctx_.player.subtitle_bitmap();bitmap&&bitmap->canvas_w>0&&bitmap->canvas_h>0){
            Rect fit{0,0,kScreenW,kScreenH};if(int64_t(bitmap->canvas_w)*kScreenH>int64_t(bitmap->canvas_h)*kScreenW){fit.h=int64_t(kScreenW)*bitmap->canvas_h/bitmap->canvas_w;fit.y=(kScreenH-fit.h)/2;}else{fit.w=int64_t(kScreenH)*bitmap->canvas_w/bitmap->canvas_h;fit.x=(kScreenW-fit.w)/2;}
            for(const auto& rect:bitmap->rects)r.draw_bitmap_overlay(rect.rgba.data(),rect.w,rect.h,{fit.x+int(int64_t(rect.x)*fit.w/bitmap->canvas_w),fit.y+int(int64_t(rect.y)*fit.h/bitmap->canvas_h),int(int64_t(rect.w)*fit.w/bitmap->canvas_w),int(int64_t(rect.h)*fit.h/bitmap->canvas_h)});
        }
        draw_styled_subtitle(r,ctx_.player.subtitle_text(),ctx_.settings.subtitle_style,ctx_.settings.subtitle_size,{80,100,1760,show?std::max(350,630-lift()):880});
        if(appearance_.is_open()){appearance_.draw(r,ctx_.settings,[this](Rect rc,int id){add_hit(rc,id);});return;}
        add_hit({0,0,kScreenW,kScreenH},background_hit);
        if(show&&!timing_open_){
            const std::string mode=playback_.source.hls?(playback_.remux_requested?"HLS (stream copy allowed)":quality_?std::string("HLS  ")+app::quality_options()[quality_].label:std::string("HLS (transcode)")):"Direct Play";
            draw_vod_header(r,item_title(item_),item_subtitle(item_),preview_.target()?"SEEK PREVIEW":ctx_.player.buffering()?"BUFFERING":paused?"PAUSED":"PLAYING",mode,lift());
            auto at=preview_.target().value_or(position()),dur=duration();
            draw_vod_bar(r,at,dur,lift());
            if(dur>0)for(const auto& ch:item_.chapters)if(ch.start_ms>0&&ch.start_ms<dur)r.fill_rect({vod_seek_x(ch.start_ms,dur),bar_y()-2,2,14},theme::kTextDim);
            if(!menu_.is_open()&&!controls_.info&&!chapters_open_&&!queue_open_){auto target=preview_.target()?preview_.target():hover_preview_?hover_preview_:released_preview_;if(target)draw_preview(r,*target,dur);}
            draw_vod_clock(r,at,dur,controls_.focus<0,lift());
            if(dur>0)add_hit({timeline.x,bar_y()-24,timeline.w,64},timeline_hit);
            draw_sleep_remaining(r,ctx_,bar_y()+27);
            auto row=controls_;if(chapters_open_)row.focus=-1;
            row.draw(r,paused,false,[this](Rect rc,int id){add_hit(rc,id);},false,has_previous(),has_next(),!episodes_.empty(),false,false,985-lift(),timer_allowed());
            if(has_chapters()&&!chapters_open_&&!menu_.is_open()&&!controls_.info&&!queue_open_){r.draw_text("Chapters",kScreenW/2,1020,22,theme::kTextDim,Align::Center);add_hit({kScreenW/2-130,1014,260,36},chapter_shelf);}
            if(chapters_open_)draw_chapters(r);
        }
        if(timing_open_){draw_subtitle_timing(r,subtitle_delay_,timing_focus_,playback_.source.hls,[this](Rect rc,int id){add_hit(rc,id);});return;}
        if(controls_.info){auto lines=ctx_.player.playback_details();lines.insert(lines.begin(),{"Provider: Emby",playback_.source.hls?(playback_.remux_requested?"Playback: HLS (stream copy allowed)":"Playback: HLS transcode requested"):"Playback: Original file"});draw_playback_info(r,lines);}
        if(!notice_.empty())r.draw_text(notice_,kScreenW/2,670,30,theme::kText,Align::Center,1600);
        if(menu_.is_open())menu_.draw(r,[this](Rect rc,int id){add_hit(rc,id);});
        if(queue_open_)draw_queue(r);
    }
private:
    provider::Ref ref_;bool resume_;std::shared_ptr<provider::Catalog> catalog_;
    std::shared_ptr<std::atomic_bool> cancel_=std::make_shared<std::atomic_bool>(false);
    provider::MediaItem item_;bool starting_=true,owns_engine_=false,closing_=false;
    std::string error_,notice_;PlayerControls controls_;SeekPreview preview_;OptionsMenu menu_;int overlay_ms_=4000,hover_ms_=0,released_ms_=0;std::optional<int64_t> hover_preview_,released_preview_;
    SleepStop sleep_stop_;bool sleep_menu_=false,timing_open_=false;int timing_focus_=0,subtitle_delay_=0;SubtitleAppearance appearance_;
    bool reported_=false;std::optional<int64_t> confirmed_;int report_ms_=0;bool report_paused_=false,report_seek_=false;
    std::shared_ptr<std::atomic_bool> retirement_;
    std::vector<provider::MediaItem> episodes_;int episode_index_=-1,queue_focus_=0;bool queue_loading_=false,queue_open_=false,completion_waiting_=false,up_next_=false;int up_ms_=0,up_total_=0,up_focus_=0;
    bool chapters_open_=false,bif_requested_=false;int chapter_focus_=0;std::optional<plex::BifIndex> bif_;unsigned bif_generation_=0;
    bool has_previous()const{return episode_index_>0;}
    bool has_next()const{return episode_index_>=0&&episode_index_+1<int(episodes_.size());}
    bool has_chapters()const{return !item_.chapters.empty();}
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
    void close(){closing_=true;cancel_->store(true);stop();if(!retirement_||retirement_->load())ctx_.nav.pop();}
    void load_queue(){
        if(item_.type!="episode"||item_.grandparent_rating_key.empty())return;
        if(!episodes_.empty()){locate_episode();return;}if(queue_loading_)return;queue_loading_=true;
        auto c=catalog_;provider::Ref series{ref_.scope,provider::Resource::Item,item_.grandparent_rating_key};auto cancel=cancel_;
        ctx_.exec.async<util::Result<std::vector<provider::MediaItem>>>([c,series,cancel]{return emby::episode_queue(*c,series,[cancel]{return cancel->load();});},[this,c,series](auto r){queue_loading_=false;if(!ctx_.providers.current(c)||closing_||item_.grandparent_rating_key!=series.id||!r)return;episodes_=std::move(*r);locate_episode();},life_);
    }
    void locate_episode(){episode_index_=-1;for(int i=0;i<int(episodes_.size());++i)if(episodes_[i].ref()==ref_){episode_index_=i;break;}if(episode_index_<0)episodes_.clear();}
    void switch_episode(int i){if(i<0||i>=int(episodes_.size())||i==episode_index_||!ready())return;auto opt=options_;opt.position_ms=0;opt.media_source_id.clear();opt.previous_session=playback_.play_session_id;opt.audio_index=opt.subtitle_index=-1;opt.force_hls=opt.force_encode=false;launch(opt,quality_,true,true,episodes_[i].ref());}
    void complete(){stop();if(!ctx_.settings.autoplay_next){close();return;}if(queue_loading_){completion_waiting_=true;return;}completion_waiting_=false;if(!has_next()){close();return;}up_next_=true;up_focus_=0;up_ms_=up_total_=ctx_.settings.autoplay_countdown*1000;controls_.timeline();}
    void start_next(){if(!up_next_||!has_next())return;if(retirement_&&!retirement_->load()){up_ms_=0;return;}up_next_=false;auto opt=options_;opt.position_ms=0;opt.media_source_id.clear();opt.previous_session=playback_.play_session_id;opt.audio_index=opt.subtitle_index=-1;opt.force_hls=opt.force_encode=false;launch(opt,quality_,false,false,episodes_[episode_index_+1].ref());}
    void open_chapters(){if(!has_chapters())return;chapters_open_=true;chapter_focus_=0;for(int i=0;i<int(item_.chapters.size());++i)if(item_.chapters[i].start_ms<=position())chapter_focus_=i;preview_.cancel();hover_preview_.reset();reveal();}
    void request_bif(){if(bif_requested_||!playback_.preview_allowed)return;bif_requested_=true;auto c=catalog_;auto ref=ref_;auto source=playback_.media_source_id;auto cancel=cancel_;auto gen=bif_generation_;
        ctx_.exec.async<std::optional<plex::BifIndex>>([c,ref,source,cancel]{return emby::preview_index(*c,ref,source,[cancel]{return cancel->load();});},[this,c,gen](auto result){if(gen==bif_generation_&&ctx_.providers.current(c)&&!closing_)bif_=std::move(result);},life_);
    }
    int preview_texture(int64_t at){request_bif();if(!bif_)return 0;if(auto* frame=bif_->frame(at)){auto key="emby-bif:"+ref_.scope.key()+":"+ref_.id+":"+playback_.media_source_id+":"+std::to_string(frame->offset);return ctx_.images.get_encoded(key,bif_->jpeg(*frame),320);}return 0;}
    void draw_preview(IRenderer& r,int64_t at,int64_t dur){if(auto tex=preview_texture(at)){int x=std::clamp(vod_seek_x(at,dur)-160,kMargin,kScreenW-kMargin-320);r.fill_round_rect({x-6,bar_y()-234,332,222},12,{13,15,19,235});r.draw_texture_rounded(tex,{x,bar_y()-228,320,180},8);r.draw_text(util::format_clock(at),x+160,bar_y()-44,24,theme::kText,Align::Center);}else draw_vod_seek_time(r,at,dur,lift());}
    void draw_chapters(IRenderer& r){constexpr int visible=6,gap=16,w=(kScreenW-2*kMargin-(visible-1)*gap)/visible,h=w*9/16;r.draw_text("Chapters",kMargin,790,30,theme::kText);r.draw_text(std::to_string(chapter_focus_+1)+" / "+std::to_string(item_.chapters.size()),kScreenW-kMargin,794,23,theme::kTextDim,Align::Right);
        int first=std::clamp(chapter_focus_-visible+2,0,std::max(0,int(item_.chapters.size())-visible));for(int i=first;i<int(item_.chapters.size())&&i<first+visible;++i){const auto& ch=item_.chapters[i];bool focused=i==chapter_focus_;Rect art{kMargin+(i-first)*(w+gap),834,w,h};r.fill_round_rect({art.x-4,art.y-4,art.w+8,art.h+8},12,focused?theme::kAccent:Color{35,40,47,215});r.fill_round_rect(art,8,{25,29,35,230});auto tex=ch.thumb.empty()?0:ctx_.artwork(item_,ch.thumb,320,180,320);if(!tex)tex=preview_texture(ch.start_ms);if(tex)r.draw_texture_rounded(tex,art,8);else r.draw_text(std::to_string(i+1),art.x+art.w/2,art.y+art.h/2-19,32,theme::kTextDim,Align::Center);auto time=util::format_clock(ch.start_ms);int tw=r.text_width(time,20)+20;r.fill_round_rect({art.x+art.w-tw-8,art.y+art.h-36,tw,28},6,{10,12,16,215});r.draw_text(time,art.x+art.w-18,art.y+art.h-33,20,theme::kText,Align::Right);r.draw_text(ch.title,art.x,art.y+art.h+9,24,focused?theme::kAccent:theme::kText,Align::Left,art.w);add_hit({art.x-4,art.y-4,art.w+8,art.h+43},chapter_hit+i);}}
    void draw_up_next(IRenderer& r){r.clear({0,0,0,255});if(!has_next())return;const auto& e=episodes_[episode_index_+1];if(auto tex=ctx_.artwork(e,e.landscape_image(),1280,720,1280))r.draw_texture_cover(tex,{850,110,980,550});r.fill_rect({0,0,850,1080},{10,13,18,255});r.draw_text("UP NEXT",100,170,32,theme::kAccent);r.draw_text(e.grandparent_title,100,235,38,theme::kTextDim,Align::Left,740);r.draw_text(e.pretty_title(),100,300,52,theme::kText,Align::Left,760);r.draw_text("Season "+std::to_string(e.parent_index)+" · Episode "+std::to_string(e.index),100,380,30,theme::kTextDim,Align::Left,740);int y=440;for(const auto& line:wrap_text(r,e.summary,30,720,5)){r.draw_text(line,100,y,30,theme::kText);y+=40;}r.draw_text("Playing in "+std::to_string((up_ms_+999)/1000)+" seconds",100,720,34,theme::kText);r.fill_round_rect({100,790,720,8},4,theme::kPanelLight);if(up_total_>0&&up_ms_>0)r.fill_round_rect({100,790,std::max(1,720*up_ms_/up_total_),8},4,theme::kAccent);Rect play{100,850,340,80},cancel{460,850,340,80};draw_button(r,play,"Play now",up_focus_==0);add_hit(play,4100);draw_button(r,cancel,"Cancel",up_focus_==1);add_hit(cancel,4101);}
    void draw_queue(IRenderer& r){r.fill_rect({0,0,kScreenW,kScreenH},{0,0,0,180});r.fill_round_rect({860,75,980,930},22,theme::kPanel);r.draw_text("Play queue",900,105,44,theme::kText);r.draw_text(item_.grandparent_title,900,165,27,theme::kTextDim,Align::Left,850);int first=std::max(0,std::min(queue_focus_-3,int(episodes_.size())-6));for(int i=first;i<std::min(first+6,int(episodes_.size()));++i){const auto& e=episodes_[i];Rect row{890,215+(i-first)*120,920,108};r.fill_round_rect(row,12,i==queue_focus_?theme::kPanelLight:theme::kPanel);if(i==queue_focus_)r.fill_round_rect({row.x,row.y+10,5,88},2,theme::kAccent);if(auto tex=ctx_.artwork(e,e.landscape_image(),320,180,320))r.draw_texture_cover(tex,{row.x+12,row.y+9,160,90});r.draw_text(e.pretty_title(),row.x+190,row.y+12,30,theme::kText,Align::Left,710);r.draw_text("S"+std::to_string(e.parent_index)+" E"+std::to_string(e.index)+(i==episode_index_?" · Now playing":""),row.x+190,row.y+56,25,theme::kTextDim);add_hit(row,4200+i);}r.draw_text("Back: close",900,955,25,theme::kTextDim);}

    bool timer_allowed()const{return sleep_timer_allowed(ctx_);}
    void expire_timer(){sleep_stop_.begin(ctx_);closing_=true;cancel_->store(true);menu_.close();appearance_.close();timing_open_=false;preview_.cancel();stop();}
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
    emby::PlaybackOptions options_;emby::DirectPlayback playback_;int quality_=0;bool fallback_attempted_=false;
    static void set_quality(emby::PlaybackOptions& opt,int quality){
        const auto& q=app::quality_options()[quality];opt.quality_kbps=q.max_kbps;opt.max_width=opt.max_height=0;
        if(quality){std::string res=q.resolution;auto x=res.find('x');if(x!=res.npos){opt.max_width=std::stoi(res.substr(0,x));opt.max_height=std::stoi(res.substr(x+1));}}
    }
    emby::PlaybackOptions reload_options()const{
        auto o=options_;o.position_ms=position();o.media_source_id=playback_.media_source_id;o.previous_session=playback_.play_session_id;
        o.audio_index=playback_.audio_index;o.subtitle_index=playback_.subtitle_index;return o;
    }
    void launch(emby::PlaybackOptions opt,int quality,bool reload,bool preserve=true,std::optional<provider::Ref> target={}){
        if(starting_&&reload)return;
        notice_.clear();starting_=true;preview_.cancel();hover_preview_.reset();menu_.close();
        const bool paused=reload&&ctx_.player.state()==webzy::PlaybackState::Paused;
        if(reload&&owns_engine_)ctx_.player.pause();
        auto catalog=catalog_;auto ref=target.value_or(ref_);auto resume=target?false:resume_;auto cancel=cancel_;
        ctx_.exec.async<util::Result<emby::DirectPlayback>>([catalog,ref,resume,cancel,opt]{return emby::prepare_playback(*catalog,ref,resume,opt,[cancel]{return cancel->load();});},[this,catalog,opt,quality,reload,paused,preserve,ref](auto result){
            if(closing_)return;
            if(!ctx_.providers.current(catalog)){fail("Emby connection unavailable");return;}
            if(!result){if(reload&&preserve&&owns_engine_){starting_=false;notice_=result.error;if(!paused)ctx_.player.play();reveal();return;}fail(result.error);return;}
            stop();if(ref_!=ref||playback_.media_source_id!=result->media_source_id){bif_.reset();bif_requested_=false;++bif_generation_;}if(ref_!=ref)fallback_attempted_=false;
            ref_=ref;playback_=std::move(*result);item_=playback_.item;options_=opt;quality_=quality;reported_=false;confirmed_.reset();report_seek_=false;chapters_open_=false;
            auto& p=ctx_.player;const auto& s=ctx_.settings;
            p.set_allow_audio_downmix(s.allow_audio_downmix);p.set_presentation_preferences(s.subtitle_size,s.audio_boost);
            p.set_subtitle_style(s.subtitle_style,s.subtitle_size);p.set_subtitle_delay_ms(playback_.source.hls?0:subtitle_delay_);p.set_preferences(s.audio_lang,!playback_.source.hls&&playback_.subtitle_index!=-2,s.subtitle_lang);
            owns_engine_=true;starting_=false;
            if(!p.load(playback_.source)||(!paused&&!p.try_play())){if(!playback_.source.hls&&!fallback_attempted_&&options_.transcode&&options_.hls){fallback_attempted_=true;auto next=reload_options();next.position_ms=playback_.source.start_ms;next.force_hls=true;next.force_encode=true;launch(next,quality_,true,false);return;}fail("Could not start Emby playback");return;}
            report_tick(0);load_queue();reveal();
        },life_);
    }
    void open_menu(int column){
        if(!ready())return;sleep_menu_=false;preview_.cancel();menu_.set_titles({"Quality","Audio","Subtitles"});OptionsMenu::Columns cols;
        const auto& qualities=app::quality_options();for(int i=0;i<int(qualities.size());++i)if(i==0||(options_.transcode&&options_.hls))cols[0].push_back({qualities[i].label,i,quality_==i});
        cols[2].push_back({"Off",-2,playback_.subtitle_index==-2});
        cols[2].push_back({playback_.source.hls?"Subtitle timing (server-rendered unavailable)":"Subtitle timing: "+std::to_string(subtitle_delay_)+" ms",-110,false});
        cols[2].push_back({"Subtitle appearance",-111,false});
        for(const auto& track:playback_.tracks){const bool audio=track.type=="audio";auto label=track.label;if(!audio&&(playback_.source.hls||track.external||(options_.native&&!webzy::native_text_codec(track.codec))))label+=" (ServerRender)";cols[audio?1:2].push_back({label,track.index,track.index==(audio?playback_.audio_index:playback_.subtitle_index)});}
        menu_.open(cols,column);reveal();
    }
    void choose(int col,int value){
        if(!ready())return;
        if(sleep_menu_){select_sleep_timer(menu_,ctx_,true,col,value);return;}
        if(col==2&&value==-110){timing_open_=true;timing_focus_=playback_.source.hls?3:0;preview_.cancel();return;}
        if(col==2&&value==-111){appearance_.open();preview_.cancel();return;}
        auto opt=reload_options();int quality=quality_;
        if(col==0){if(value==quality_)return;quality=value;set_quality(opt,quality);opt.force_hls=false;opt.force_encode=false;}
        else if(col==1){if(value==playback_.audio_index)return;opt.audio_index=value;if(!fallback_attempted_)opt.force_hls=false;}
        else if(col==2){if(value==playback_.subtitle_index)return;opt.subtitle_index=value;if(!fallback_attempted_)opt.force_hls=false;}
        else return;
        launch(opt,quality,true);
    }
    bool ready()const{return owns_engine_&&!starting_&&!closing_&&!up_next_&&error_.empty()&&ctx_.providers.current(catalog_);}
    int64_t duration()const{return playback_.duration_ms>0?playback_.duration_ms:std::max<int64_t>(0,ctx_.player.duration_ms()+playback_.offset_ms); }
    int64_t position()const{auto p=std::max<int64_t>(0,ctx_.player.position_ms())+playback_.offset_ms;return duration()>0?std::min(p,duration()):p;}
    void reveal(){overlay_ms_=4000;controls_.hidden=false;}
    void toggle(){if(!ready())return;if(ctx_.player.state()==webzy::PlaybackState::Paused)ctx_.player.play();else ctx_.player.pause();report_tick(0);reveal();}
    void seek(int64_t at){if(ready()&&duration()>0){at=std::clamp<int64_t>(at,0,duration());if(playback_.source.hls){auto opt=reload_options();opt.position_ms=at;opt.force_hls=true;launch(opt,quality_,true);}else if(ctx_.player.try_seek_ms(at)){report_seek_=true;report_tick(0);}}reveal();}
    void stop(bool failed=false){if(!owns_engine_)return;capture_position();auto data=report_data();data.failed=failed;ctx_.player.stop();owns_engine_=false;
        if(catalog_&&(reported_||playback_.source.hls)){auto c=catalog_;auto sid=playback_.play_session_id;auto ticket=ctx_.sleep_timer.track_cleanup();retirement_=std::make_shared<std::atomic_bool>(false);auto done=retirement_;
            if(reported_)emby::queue_checkin(c,ctx_.exec,emby::CheckIn::Stopped,std::move(data),playback_.source.hls,[ticket,done]{done->store(true);});
            else ctx_.exec.submit([c,sid,ticket,done]{emby::stop_encoding(*c,sid);done->store(true);});}
        reported_=false;
    }
    void fail(std::string error){up_next_=completion_waiting_=queue_open_=chapters_open_=false;ctx_.sleep_timer.reset();stop(true);starting_=false;error_=std::move(error);}
};
}
std::unique_ptr<ui::Screen> emby_player(AppContext& c,provider::Ref ref,bool resume){return std::make_unique<EmbyPlayerScreen>(c,std::move(ref),resume);}
} // namespace screens
