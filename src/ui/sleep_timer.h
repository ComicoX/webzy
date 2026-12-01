// Shared sleep-timer options and expiration notice for standalone VOD and Live TV.
#pragma once
#include "ui/screen.h"
#include "ui/options_menu.h"
#include "ui/theme.h"
#include "ui/widgets.h"
#include "util/log.h"

namespace ui {
inline bool sleep_timer_allowed(const AppContext& ctx,bool room=false) {
    return ctx.settings.allow_sleep_timer&&!room&&(!ctx.watch||!ctx.watch->active());
}
inline void open_sleep_timer(OptionsMenu& menu, const AppContext& ctx, bool allow_end, bool focus_action=false) {
    OptionsMenu::Columns cols;
    const auto& timer=ctx.sleep_timer;
    for(int m:app::SleepTimer::minutes)cols[0].push_back({m?std::to_string(m)+" minutes":"Off",m,timer.choice()==m});
    if(allow_end)cols[0].push_back({"End of current movie or episode",app::SleepTimer::EndOfTitle,timer.at_end()});
    menu.set_titles({"Sleep timer", "", ""});menu.open(cols,0);
    if(ctx.request_tv_power_off){
        menu.set_footer(timer.turn_off_tv()?"On expiry: Turn off TV  (change)":"On expiry: Stop playback  (change)");
        if(focus_action)menu.focus_footer();
    }
}
inline void select_sleep_timer(OptionsMenu& menu, AppContext& ctx, bool allow_end, int col, int value) {
    if(!sleep_timer_allowed(ctx))return;
    if(col==3&&ctx.request_tv_power_off){
        ctx.sleep_timer.set_turn_off_tv(!ctx.sleep_timer.turn_off_tv());
        open_sleep_timer(menu,ctx,allow_end,true);
    }else if(col==0)ctx.sleep_timer.set(value,ctx.sleep_now(),allow_end);
}
inline void draw_sleep_remaining(IRenderer& r,const AppContext& ctx,int y) {
    if(!ctx.sleep_timer.active())return;
    auto label="Sleep timer · "+ctx.sleep_timer.remaining(ctx.sleep_now());
    if(ctx.sleep_timer.turn_off_tv()&&ctx.request_tv_power_off)label+=" · TV off";
    r.draw_text(label,kScreenW/2,y,24,theme::kTextDim,Align::Center,900);
}

class SleepStop {
public:
    static constexpr int DismissHit=9040;
    bool active() const {return active_;}
    bool failed() const {return active_&&failed_;}
    void begin(AppContext& ctx){
        active_=true;requested_=false;acknowledged_=false;failed_=false;
        power_off_=ctx.sleep_timer.turn_off_tv()&&bool(ctx.request_tv_power_off);
        ctx.sleep_timer.reset();
    }
    void cancel(){active_=false;}
    // True means the owner can pop. A rejected standby request remains visible
    // until acknowledged; it never restarts playback or retries automatically.
    bool update(AppContext& ctx,const util::Lifetime& life,bool additional_pending=false){
        if(!active_||failed_||additional_pending||ctx.sleep_timer.cleanup_pending())return false;
        if(!power_off_||acknowledged_)return true;
        if(!requested_){
            requested_=true;
            auto request=ctx.request_tv_power_off;
            ctx.exec.async<util::Result<bool>>([request]{return request();},[this](auto result){
                if(!active_)return;
                if(result&&*result)acknowledged_=true;
                else {failed_=true;WLOG_W("Sleep timer: TV power-off request not confirmed");}
            },life);
        }
        return false;
    }
    void draw(IRenderer& r,const std::function<void(Rect,int)>& hit) const {
        r.clear({0,0,0,255});
        r.draw_text("Sleep timer ended",kScreenW/2,390,46,theme::kText,Align::Center);
        const char* message=failed_?"Playback stopped. TV power-off was not confirmed.":requested_?"Requesting TV standby…":"Finishing playback session…";
        r.draw_text(message,kScreenW/2,470,30,theme::kTextDim,Align::Center,1500);
        if(failed_){Rect b{760,600,400,76};draw_button(r,b,"OK",true);hit(b,DismissHit);}
    }
private:
    bool active_=false,power_off_=false,requested_=false,acknowledged_=false,failed_=false;
};
} // namespace ui
