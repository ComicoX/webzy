// SPDX-License-Identifier: GPL-3.0-or-later
#include "screens/screens.h"
#include "util/strutil.h"

namespace screens {
using namespace ui;
namespace {
constexpr Rect timeline=vod_timeline;
constexpr int timeline_hit=2999, background_hit=2998;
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
        if(appearance_.is_open()){if(appearance_.key(k,ctx_.settings))apply_appearance();reveal();return;}
        if(timing_open_){timing_key(k);return;}
        if(SeekPreview::is_seek(k)&&(controls_.focus<0||k==Key::Forward||k==Key::Rewind)&&!controls_.info&&!menu_.is_open()){on_key_down(k,false);on_key_up(k);return;}
        if(menu_.is_open()){int col=0,value=0;if(menu_.on_key(k,&col,&value))choose(col,value);return;}
        if(k==Key::Back){if(controls_.info){controls_.info=false;return;}if(preview_.target()){preview_.cancel();return;}if(controls_.focus>=0&&ready()){controls_.timeline();overlay_ms_=0;return;}closing_=true;cancel_->store(true);stop();ctx_.nav.pop();return;}
        if(starting_||!error_.empty()||closing_)return;
        if(k==Key::Green){controls_.info=!controls_.info;return;}
        if(k==Key::Yellow&&!controls_.info){open_menu(-1);return;}
        if(controls_.info)return;
        if(k==Key::PlayPause){toggle();return;}
        const bool was_hidden=controls_.hidden||(overlay_ms_<=0&&controls_.focus<0&&ctx_.player.state()!=webzy::PlaybackState::Paused);
        reveal();
        if(k==Key::Down){preview_.cancel();controls_.down();}
        else if(k==Key::Up){if(controls_.focus>=0)controls_.timeline();else if(!was_hidden){overlay_ms_=0;controls_.hidden=true;}}
        else if(k==Key::Left||k==Key::Right){if(controls_.focus>=0)controls_.move(k==Key::Left?-1:1,false,false,false,false,false,false,timer_allowed());}
        else if(k==Key::Ok){switch(controls_.selected_action(false,timer_allowed())){case PlayerControls::Info:controls_.info=true;break;case PlayerControls::Timer:preview_.cancel();sleep_menu_=true;open_sleep_timer(menu_,ctx_,true);break;case PlayerControls::Audio:open_menu(1);break;case PlayerControls::Subtitles:open_menu(2);break;case PlayerControls::Quality:open_menu(0);break;default:toggle();break;}}
    }
    void on_key_down(Key k,bool repeat) override {
        hover_preview_.reset();
        if(sleep_stop_.active()||appearance_.is_open()||timing_open_){if(!repeat||accepts_repeat(k))on_key(k);return;}
        if(SeekPreview::is_seek(k)&&(controls_.focus<0||k==Key::Forward||k==Key::Rewind)&&!controls_.info&&!menu_.is_open()){
            if(repeat&&!preview_.target())return;
            if(ready()&&duration()>0){reveal();preview_.press(k,position(),0,duration());}return;
        }
        if(k==Key::Up&&repeat&&!menu_.is_open())return;
        if(!repeat&&k!=Key::Back)preview_.cancel();
        if(!repeat||accepts_repeat(k))on_key(k);
    }
    void on_key_up(Key k) override {if(auto target=preview_.release(k);target&&ready())seek(*target);}
    void cancel_input() override {preview_.cancel();hover_preview_.reset();}
    void update(int dt) override {
        if(sleep_stop_.active()){if(sleep_stop_.update(ctx_,life_))ctx_.nav.pop();return;}
        if(!timer_allowed()){ctx_.sleep_timer.reset();if(sleep_menu_&&menu_.is_open())menu_.close();}
        if(ctx_.sleep_timer.due(ctx_.sleep_now())){expire_timer();return;}
        if(closing_||!error_.empty())return;
        if(!ctx_.providers.current(catalog_)){cancel_->store(true);fail("Emby connection unavailable");return;}
        if(starting_)return;
        ctx_.player.update(dt);preview_.tick(dt);
        overlay_ms_=std::max(0,overlay_ms_-std::max(0,dt));
        hover_ms_=std::max(0,hover_ms_-std::max(0,dt));if(!hover_ms_)hover_preview_.reset();
        const auto state=ctx_.player.state();
        if(state==webzy::PlaybackState::Error){if(!playback_.source.hls&&!fallback_attempted_&&options_.transcode&&options_.hls){fallback_attempted_=true;auto o=reload_options();o.force_hls=true;o.force_encode=true;launch(o,quality_,true,false);return;}fail("Emby playback failed. The stream may not be supported by this device.");return;}
        if(state==webzy::PlaybackState::Ended){if(ctx_.sleep_timer.at_end()){expire_timer();return;}closing_=true;stop();ctx_.nav.pop();}
    }
    void focus_hit(int id) override {
        if(sleep_stop_.active())return;
        if(appearance_.is_open()){appearance_.hover(id);return;}
        if(timing_open_){if(id>=2110&&id<=2113)timing_focus_=id-2110;return;}
        if(menu_.is_open()){menu_.hover(id);return;}
        if(controls_.hit(id,false,false,false,false,false,false,timer_allowed())){reveal();}
        else if(id==timeline_hit){controls_.timeline();reveal();}
    }
    void on_pointer_move(int x,int y) override {
        hover_preview_.reset();if(!ready()||controls_.info)return;
        if(!menu_.is_open()&&!appearance_.is_open()&&!timing_open_&&duration()>0&&x>=timeline.x&&x<=timeline.x+timeline.w&&y>=timeline.y-18&&y<=timeline.y+18){
            hover_preview_=duration()*(x-timeline.x)/timeline.w;hover_ms_=1000;controls_.timeline();reveal();return;
        }
        reveal();Screen::on_pointer_move(x,y);
    }
    bool on_pointer_click(int x,int y) override {
        hover_preview_.reset();preview_.cancel();
        if(sleep_stop_.active()){if(sleep_stop_.failed()&&hit_at(x,y)==SleepStop::DismissHit)ctx_.nav.pop();return true;}
        if(appearance_.is_open()){if(appearance_.click(hit_at(x,y),ctx_.settings))apply_appearance();reveal();return true;}
        if(timing_open_){int id=hit_at(x,y);if(id>=2110&&id<=2113){timing_focus_=id-2110;timing_key(Key::Ok);}return true;}
        if(menu_.is_open()){int col=0,value=0;if(menu_.choose_hit(hit_at(x,y),&col,&value))choose(col,value);else if(!menu_.inside(x,y))menu_.close();return true;}
        if(!ready()||controls_.info)return false;
        const int id=hit_at(x,y);if(id==timeline_hit&&duration()>0){controls_.timeline();seek(int64_t(double(std::clamp(x-timeline.x,0,timeline.w))/timeline.w*duration()));return true;}
        if(id==background_hit){toggle();return true;}
        return Screen::on_pointer_click(x,y);
    }
    void draw(IRenderer& r) override {
        if(sleep_stop_.active()){sleep_stop_.draw(r,[this](Rect rc,int id){add_hit(rc,id);});return;}
        r.clear({0,0,0,static_cast<uint8_t>(owns_engine_&&ctx_.player.hardware_video_plane()?0:255)});
        if(!error_.empty()){
            r.draw_text("Playback failed",kScreenW/2,370,46,theme::kText,Align::Center);
            int y=450;for(const auto& line:wrap_text(r,error_,32,1400,4)){r.draw_text(line,kScreenW/2,y,32,theme::kText,Align::Center);y+=45;}
            r.draw_text("Back: return",kScreenW/2,680,30,theme::kTextDim,Align::Center);return;
        }
        if(starting_){r.draw_text(owns_engine_?"Changing stream...":"Starting playback...",kScreenW/2,500,40,theme::kText,Align::Center);return;}
        webzy::VideoFrame frame;if(ctx_.player.video_frame(frame))r.draw_video(frame.rgba,frame.w,frame.h,frame.stride,{0,0,kScreenW,kScreenH});
        const bool paused=ctx_.player.state()==webzy::PlaybackState::Paused;
        const bool show=menu_.is_open()||(!controls_.hidden&&(paused||overlay_ms_>0||controls_.focus>=0));
        if(auto bitmap=ctx_.player.subtitle_bitmap();bitmap&&bitmap->canvas_w>0&&bitmap->canvas_h>0){
            Rect fit{0,0,kScreenW,kScreenH};if(int64_t(bitmap->canvas_w)*kScreenH>int64_t(bitmap->canvas_h)*kScreenW){fit.h=int64_t(kScreenW)*bitmap->canvas_h/bitmap->canvas_w;fit.y=(kScreenH-fit.h)/2;}else{fit.w=int64_t(kScreenH)*bitmap->canvas_w/bitmap->canvas_h;fit.x=(kScreenW-fit.w)/2;}
            for(const auto& rect:bitmap->rects)r.draw_bitmap_overlay(rect.rgba.data(),rect.w,rect.h,{fit.x+int(int64_t(rect.x)*fit.w/bitmap->canvas_w),fit.y+int(int64_t(rect.y)*fit.h/bitmap->canvas_h),int(int64_t(rect.w)*fit.w/bitmap->canvas_w),int(int64_t(rect.h)*fit.h/bitmap->canvas_h)});
        }
        draw_styled_subtitle(r,ctx_.player.subtitle_text(),ctx_.settings.subtitle_style,ctx_.settings.subtitle_size,{80,100,1760,show?630:880});
        if(appearance_.is_open()){appearance_.draw(r,ctx_.settings,[this](Rect rc,int id){add_hit(rc,id);});return;}
        add_hit({0,0,kScreenW,kScreenH},background_hit);
        if(show&&!timing_open_){
            const std::string mode=playback_.source.hls?(playback_.remux_requested?"HLS (stream copy allowed)":quality_?std::string("HLS  ")+app::quality_options()[quality_].label:std::string("HLS (transcode)")):"Direct Play";
            draw_vod_header(r,item_title(item_),item_subtitle(item_),preview_.target()?"SEEK PREVIEW":ctx_.player.buffering()?"BUFFERING":paused?"PAUSED":"PLAYING",mode);
            auto at=preview_.target().value_or(position()),dur=duration();
            draw_vod_bar(r,at,dur);
            if(!menu_.is_open()&&!controls_.info){auto target=preview_.target()?preview_.target():hover_preview_;if(target)draw_vod_seek_time(r,*target,dur);}
            draw_vod_clock(r,at,dur,controls_.focus<0);
            if(dur>0)add_hit({timeline.x,timeline.y-24,timeline.w,64},timeline_hit);
            draw_sleep_remaining(r,ctx_,timeline.y+27);
            controls_.draw(r,paused,false,[this](Rect rc,int id){add_hit(rc,id);},false,false,false,false,false,false,985,timer_allowed());
        }
        if(timing_open_){draw_subtitle_timing(r,subtitle_delay_,timing_focus_,playback_.source.hls,[this](Rect rc,int id){add_hit(rc,id);});return;}
        if(controls_.info){auto lines=ctx_.player.playback_details();lines.insert(lines.begin(),{"Provider: Emby",playback_.source.hls?(playback_.remux_requested?"Playback: HLS (stream copy allowed)":"Playback: HLS transcode requested"):"Playback: Original file"});draw_playback_info(r,lines);}
        if(!notice_.empty())r.draw_text(notice_,kScreenW/2,670,30,theme::kText,Align::Center,1600);
        if(menu_.is_open())menu_.draw(r,[this](Rect rc,int id){add_hit(rc,id);});
    }
private:
    provider::Ref ref_;bool resume_;std::shared_ptr<provider::Catalog> catalog_;
    std::shared_ptr<std::atomic_bool> cancel_=std::make_shared<std::atomic_bool>(false);
    provider::MediaItem item_;bool starting_=true,owns_engine_=false,closing_=false;
    std::string error_,notice_;PlayerControls controls_;SeekPreview preview_;OptionsMenu menu_;int overlay_ms_=4000,hover_ms_=0;std::optional<int64_t> hover_preview_;
    SleepStop sleep_stop_;bool sleep_menu_=false,timing_open_=false;int timing_focus_=0,subtitle_delay_=0;SubtitleAppearance appearance_;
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
        ctx_.player.set_subtitle_delay_ms(subtitle_delay_);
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
    void launch(emby::PlaybackOptions opt,int quality,bool reload,bool preserve=true){
        if(starting_&&reload)return;
        notice_.clear();starting_=true;preview_.cancel();hover_preview_.reset();menu_.close();
        const bool paused=reload&&ctx_.player.state()==webzy::PlaybackState::Paused;
        if(reload&&owns_engine_)ctx_.player.pause();
        auto catalog=catalog_;auto ref=ref_;auto resume=resume_;auto cancel=cancel_;
        ctx_.exec.async<util::Result<emby::DirectPlayback>>([catalog,ref,resume,cancel,opt]{return emby::prepare_playback(*catalog,ref,resume,opt,[cancel]{return cancel->load();});},[this,catalog,opt,quality,reload,paused,preserve](auto result){
            if(closing_)return;
            if(!ctx_.providers.current(catalog)){fail("Emby connection unavailable");return;}
            if(!result){if(reload&&preserve&&owns_engine_){starting_=false;notice_=result.error;if(!paused)ctx_.player.play();reveal();return;}fail(result.error);return;}
            stop();playback_=std::move(*result);item_=playback_.item;options_=opt;quality_=quality;
            auto& p=ctx_.player;const auto& s=ctx_.settings;
            p.set_allow_audio_downmix(s.allow_audio_downmix);p.set_presentation_preferences(s.subtitle_size,s.audio_boost);
            p.set_subtitle_style(s.subtitle_style,s.subtitle_size);p.set_subtitle_delay_ms(playback_.source.hls?0:subtitle_delay_);p.set_preferences(s.audio_lang,!playback_.source.hls&&playback_.subtitle_index!=-2,s.subtitle_lang);
            owns_engine_=true;starting_=false;
            if(!p.load(playback_.source)||(!paused&&!p.try_play())){if(!playback_.source.hls&&!fallback_attempted_&&options_.transcode&&options_.hls){fallback_attempted_=true;auto next=reload_options();next.position_ms=playback_.source.start_ms;next.force_hls=true;next.force_encode=true;launch(next,quality_,true,false);return;}fail("Could not start Emby playback");return;}
            reveal();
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
    bool ready()const{return owns_engine_&&!starting_&&!closing_&&error_.empty()&&ctx_.providers.current(catalog_);}
    int64_t duration()const{return playback_.duration_ms>0?playback_.duration_ms:std::max<int64_t>(0,ctx_.player.duration_ms()+playback_.offset_ms); }
    int64_t position()const{auto p=std::max<int64_t>(0,ctx_.player.position_ms())+playback_.offset_ms;return duration()>0?std::min(p,duration()):p;}
    void reveal(){overlay_ms_=4000;controls_.hidden=false;}
    void toggle(){if(!ready())return;if(ctx_.player.state()==webzy::PlaybackState::Paused)ctx_.player.play();else ctx_.player.pause();reveal();}
    void seek(int64_t at){if(ready()&&duration()>0){at=std::clamp<int64_t>(at,0,duration());if(playback_.source.hls){auto opt=reload_options();opt.position_ms=at;opt.force_hls=true;launch(opt,quality_,true);}else ctx_.player.try_seek_ms(at);}reveal();}
    void stop(){if(owns_engine_){ctx_.player.stop();owns_engine_=false;if(playback_.source.hls&&catalog_){auto c=catalog_;auto sid=playback_.play_session_id;auto ticket=ctx_.sleep_timer.track_cleanup();ctx_.exec.submit([c,sid,ticket]{emby::stop_encoding(*c,sid);});}}}
    void fail(std::string error){ctx_.sleep_timer.reset();stop();starting_=false;error_=std::move(error);}
};
}
std::unique_ptr<ui::Screen> emby_player(AppContext& c,provider::Ref ref,bool resume){return std::make_unique<EmbyPlayerScreen>(c,std::move(ref),resume);}
} // namespace screens
