// SPDX-License-Identifier: GPL-3.0-or-later
#include "screens/screens.h"
#include "util/strutil.h"

namespace screens {
using namespace ui;
namespace {
constexpr Rect timeline{100,900,1720,12};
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
        if(!ctx_.settings.allow_direct_play||ctx_.settings.quality!=0){fail("Emby transcoding is not available yet. Enable Direct Play and select Original quality in Settings.");return;}
        auto catalog=catalog_;auto ref=ref_;auto resume=resume_;auto cancel=cancel_;
        ctx_.exec.async<util::Result<emby::DirectPlayback>>([catalog,ref,resume,cancel]{return emby::prepare_direct(*catalog,ref,resume,[cancel]{return cancel->load();});},[this,catalog](auto result){
            if(closing_)return;
            if(!ctx_.providers.current(catalog)){fail("Emby connection unavailable");return;}
            if(!result){fail(result.error);return;}
            item_=std::move(result->item);
            auto& p=ctx_.player;const auto& s=ctx_.settings;
            p.set_allow_audio_downmix(s.allow_audio_downmix);p.set_presentation_preferences(s.subtitle_size,s.audio_boost);
            p.set_subtitle_style(s.subtitle_style,s.subtitle_size);p.set_subtitle_delay_ms(0);p.set_preferences(s.audio_lang,s.subtitles_on,s.subtitle_lang);
            if(!s.subtitles_on)result->source.preferred_subtitle_index=-2;
            owns_engine_=true;
            if(!p.load(result->source)||!p.try_play()){fail("Could not start Emby playback");return;}
            starting_=false;
        },life_);
    }
    void on_key(Key k) override {
        if(SeekPreview::is_seek(k)&&controls_.focus<0&&!controls_.info){on_key_down(k,false);on_key_up(k);return;}
        if(k==Key::Back){if(controls_.info){controls_.info=false;return;}if(preview_.target()){preview_.cancel();return;}closing_=true;cancel_->store(true);stop();ctx_.nav.pop();return;}
        if(starting_||!error_.empty()||closing_)return;
        if(k==Key::Green){controls_.info=!controls_.info;return;}
        if(controls_.info)return;
        if(k==Key::PlayPause){toggle();return;}
        const bool was_hidden=controls_.hidden||overlay_ms_<=0;
        reveal();
        if(k==Key::Down){preview_.cancel();controls_.down();}
        else if(k==Key::Up){if(controls_.focus>=0)controls_.timeline();else if(!was_hidden){overlay_ms_=0;controls_.hidden=true;}}
        else if(k==Key::Left||k==Key::Right){if(controls_.focus>=0)controls_.focus=std::clamp(controls_.focus+(k==Key::Left?-1:1),0,1);}
        else if(k==Key::Ok){if(controls_.focus==1)controls_.info=true;else toggle();}
    }
    void on_key_down(Key k,bool repeat) override {
        if(SeekPreview::is_seek(k)&&controls_.focus<0&&!controls_.info){
            if(repeat&&!preview_.target())return;
            if(ready()&&duration()>0){reveal();preview_.press(k,position(),0,duration());}return;
        }
        if(!repeat||accepts_repeat(k))on_key(k);
    }
    void on_key_up(Key k) override {if(auto target=preview_.release(k);target&&ready())seek(*target);}
    void cancel_input() override {preview_.cancel();}
    void update(int dt) override {
        if(closing_||!error_.empty())return;
        if(!ctx_.providers.current(catalog_)){cancel_->store(true);fail("Emby connection unavailable");return;}
        if(starting_)return;
        ctx_.player.update(dt);preview_.tick(dt);
        overlay_ms_=std::max(0,overlay_ms_-std::max(0,dt));
        const auto state=ctx_.player.state();
        if(state==webzy::PlaybackState::Error){fail("Emby playback failed. The original file may not be supported by this device.");return;}
        if(state==webzy::PlaybackState::Ended){closing_=true;stop();ctx_.nav.pop();}
    }
    void focus_hit(int id) override {
        if(id==PlayerControls::HitBase||id==PlayerControls::HitBase+1){controls_.focus=id-PlayerControls::HitBase;reveal();}
        else if(id==timeline_hit){controls_.timeline();reveal();}
    }
    void on_pointer_move(int x,int y) override {if(ready()&&!controls_.info){reveal();Screen::on_pointer_move(x,y);}}
    bool on_pointer_click(int x,int y) override {
        if(!ready()||controls_.info)return false;
        const int id=hit_at(x,y);if(id==timeline_hit&&duration()>0){preview_.cancel();seek(int64_t(double(std::clamp(x-timeline.x,0,timeline.w))/timeline.w*duration()));return true;}
        if(id==background_hit){reveal();return true;}
        return Screen::on_pointer_click(x,y);
    }
    void draw(IRenderer& r) override {
        r.clear({0,0,0,static_cast<uint8_t>(owns_engine_&&ctx_.player.hardware_video_plane()?0:255)});
        if(!error_.empty()){
            r.draw_text("Playback failed",kScreenW/2,375,46,theme::kText,Align::Center);
            int y=460;for(const auto& line:wrap_text(r,error_,32,1400,4)){r.draw_text(line,kScreenW/2,y,32,theme::kText,Align::Center);y+=45;}
            r.draw_text("Back: return",kScreenW/2,690,30,theme::kTextDim,Align::Center);return;
        }
        if(starting_){r.draw_text("Starting playback...",kScreenW/2,500,40,theme::kText,Align::Center);return;}
        webzy::VideoFrame frame;if(ctx_.player.video_frame(frame))r.draw_video(frame.rgba,frame.w,frame.h,frame.stride,{0,0,kScreenW,kScreenH});
        const bool paused=ctx_.player.state()==webzy::PlaybackState::Paused;
        const bool show=!controls_.hidden&&(paused||overlay_ms_>0||controls_.focus>=0);
        if(auto bitmap=ctx_.player.subtitle_bitmap();bitmap&&bitmap->canvas_w>0&&bitmap->canvas_h>0){
            Rect fit{0,0,kScreenW,kScreenH};if(int64_t(bitmap->canvas_w)*kScreenH>int64_t(bitmap->canvas_h)*kScreenW){fit.h=int64_t(kScreenW)*bitmap->canvas_h/bitmap->canvas_w;fit.y=(kScreenH-fit.h)/2;}else{fit.w=int64_t(kScreenH)*bitmap->canvas_w/bitmap->canvas_h;fit.x=(kScreenW-fit.w)/2;}
            for(const auto& rect:bitmap->rects)r.draw_bitmap_overlay(rect.rgba.data(),rect.w,rect.h,{fit.x+int(int64_t(rect.x)*fit.w/bitmap->canvas_w),fit.y+int(int64_t(rect.y)*fit.h/bitmap->canvas_h),int(int64_t(rect.w)*fit.w/bitmap->canvas_w),int(int64_t(rect.h)*fit.h/bitmap->canvas_h)});
        }
        draw_styled_subtitle(r,ctx_.player.subtitle_text(),ctx_.settings.subtitle_style,ctx_.settings.subtitle_size,{80,100,1760,show?630:880});
        if(ctx_.player.buffering())r.draw_text("Buffering...",kScreenW/2,500,36,theme::kText,Align::Center);
        add_hit({0,0,kScreenW,kScreenH},background_hit);
        if(show){
            r.fill_gradient({0,kScreenH-440,kScreenW,440},{0,0,0,0},{0,0,0,235});
            r.draw_text(item_title(item_),kMargin,770,46,theme::kText,Align::Left,1500);
            r.draw_text(item_subtitle(item_),kMargin,825,30,theme::kTextDim,Align::Left,1500);
            auto at=preview_.target().value_or(position()),dur=duration();
            r.fill_rect(timeline,theme::kBar);
            if(dur>0)r.fill_rect({timeline.x,timeline.y,int(timeline.w*std::clamp(double(at)/dur,0.,1.)),timeline.h},theme::kAccent);
            if(dur>0){const int x=timeline.x+int(timeline.w*std::clamp(double(at)/dur,0.,1.));r.fill_round_rect({x-10,timeline.y-5,22,22},11,theme::kText);add_hit({timeline.x,timeline.y-22,timeline.w,56},timeline_hit);}
            r.draw_text(util::format_clock(at),timeline.x,930,30,theme::kText);
            r.draw_text(util::format_clock(dur),timeline.x+timeline.w,930,30,theme::kTextDim,Align::Right);
            controls_.draw(r,paused,false,[this](Rect rc,int id){add_hit(rc,id);},false,false,false,false,false,false,985,false,true);
        }
        if(controls_.info){auto lines=ctx_.player.playback_details();lines.insert(lines.begin(),{"Provider: Emby","Playback: Original file"});draw_playback_info(r,lines);}
    }
private:
    provider::Ref ref_;bool resume_;std::shared_ptr<provider::Catalog> catalog_;
    std::shared_ptr<std::atomic_bool> cancel_=std::make_shared<std::atomic_bool>(false);
    provider::MediaItem item_;bool starting_=true,owns_engine_=false,closing_=false;
    std::string error_;PlayerControls controls_;SeekPreview preview_;int overlay_ms_=5000;
    bool ready()const{return owns_engine_&&!starting_&&!closing_&&error_.empty()&&ctx_.providers.current(catalog_);}
    int64_t duration()const{return std::max<int64_t>(0,ctx_.player.duration_ms());}
    int64_t position()const{return std::max<int64_t>(0,ctx_.player.position_ms());}
    void reveal(){overlay_ms_=5000;controls_.hidden=false;}
    void toggle(){if(!ready())return;if(ctx_.player.state()==webzy::PlaybackState::Paused)ctx_.player.play();else ctx_.player.pause();reveal();}
    void seek(int64_t at){if(ready()&&duration()>0)ctx_.player.try_seek_ms(std::clamp<int64_t>(at,0,duration()));reveal();}
    void stop(){if(owns_engine_){ctx_.player.stop();owns_engine_=false;}}
    void fail(std::string error){stop();starting_=false;error_=std::move(error);}
};
}
std::unique_ptr<ui::Screen> emby_player(AppContext& c,provider::Ref ref,bool resume){return std::make_unique<EmbyPlayerScreen>(c,std::move(ref),resume);}
} // namespace screens
