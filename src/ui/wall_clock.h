#pragma once
#include "platform/portable.h"
#include "ui/theme.h"
#include <algorithm>
#include <cstdio>
#include <ctime>
#include <string>
#include <string_view>

namespace ui {
// Device-local wall time, never the media position or the party clock.
inline std::string wall_clock_text(const std::tm& local,int format){
    if((format!=12&&format!=24)||local.tm_hour<0||local.tm_hour>23||local.tm_min<0||local.tm_min>59)return {};
    char text[24]{};
    if(format==24)std::snprintf(text,sizeof(text),"%02d:%02d",local.tm_hour,local.tm_min);
    else std::snprintf(text,sizeof(text),"%d:%02d %s",(local.tm_hour+11)%12+1,local.tm_min,local.tm_hour<12?"AM":"PM");
    return text;
}
inline std::string wall_clock_text(int64_t epoch,int format){
    if(format!=12&&format!=24)return {};
    const auto time=static_cast<std::time_t>(epoch);
    std::tm local{};
    if(!platform::local_time(&time,&local))return {};
    return wall_clock_text(local,format);
}
// A restrained text-only caption. A soft edge scrim preserves contrast on
// bright artwork without a floating panel or obscuring the center of the image.
inline void draw_saver_caption(IRenderer& r,std::string_view clock,std::string_view title,unsigned corner,uint8_t opacity=255){
    if(opacity==0||(clock.empty()&&title.empty()))return;
    auto fade=[opacity](Color c){c.a=static_cast<uint8_t>((unsigned(c.a)*opacity+127)/255);return c;};
    const bool right=corner%2!=0,bottom=corner%4>=2;
    constexpr int margin=kMargin+24,width=900,clock_px=64,title_px=28;
    const int height=(clock.empty()?0:78)+(title.empty()?0:36);
    const int x=right?kScreenW-margin:margin;
    const int y=bottom?kScreenH-margin-height:margin;
    const Align align=right?Align::Right:Align::Left;
    constexpr int gradient_height=340;
    const Color dark{0,0,0,175},clear{0,0,0,0};
    r.fill_gradient({0,bottom?kScreenH-gradient_height:0,kScreenW,gradient_height},bottom?clear:fade(dark),bottom?fade(dark):clear);
    auto line=[&](std::string_view text,int top,int px,Color color){
        if(text.empty())return;
        r.draw_text(text,x+2,top+2,px,fade({0,0,0,200}),align,width);
        r.draw_text(text,x,top,px,fade(color),align,width);
    };
    line(clock,y,clock_px,theme::kText);
    line(title,y+(clock.empty()?0:78),title_px,{218,223,232,255});
}
inline void draw_playback_wall_clock(IRenderer& r,int64_t epoch,int format,int y=48){
    const auto text=wall_clock_text(epoch,format);
    if(text.empty())return;
    constexpr int right=kScreenW-kMargin,px=24,width=240;
    r.draw_text(text,right+1,y+1,px,{0,0,0,210},Align::Right,width);
    r.draw_text(text,right,y,px,theme::kText,Align::Right,width);
}
} // namespace ui
