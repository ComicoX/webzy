// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "app/settings.h"
#include "ui/widgets.h"
#include "ui/input.h"
#include <functional>

namespace ui {
inline Color subtitle_color(uint32_t rgb, int alpha=255){return {uint8_t(rgb>>16),uint8_t(rgb>>8),uint8_t(rgb),uint8_t(alpha)};}
// Shared plain-text renderer for the preview and locally drawn subtitles. Keep text
// within the video/safe region and preserve Unicode fallback through IRenderer.
inline void draw_styled_subtitle(IRenderer& r, std::string_view text, const webzy::SubtitleStyle& input,
                                 int size, Rect region){
    if(text.empty()||region.w<=0||region.h<=0)return;
    const auto s=webzy::normalize_subtitle_style(input);
    const int px=std::max(12, std::min(region.h/4,std::clamp(size,50,200)*42*region.w/(100*kScreenW)));
    const int pad=std::max(4,px/4), step=px+std::max(4,px/5);
    const int maxw=std::max(1,region.w-2*pad);
    const int maxlines=std::max(1,std::min(5,(region.h-2*pad)/step));
    r.set_text_style(s.font,s.bold);
    std::vector<std::string> lines;
    size_t a=0;
    while(a<text.size()&&int(lines.size())<maxlines){auto b=text.find('\n',a);auto line=text.substr(a,b==text.npos?text.size()-a:b-a);
        if(!line.empty())for(auto& part:wrap_text(r,std::string(line),px,maxw,maxlines-int(lines.size())))lines.push_back(std::move(part));
        if(b==text.npos)break;
        a=b+1;
    }
    const int height=int(lines.size())*step, offset=region.h*s.offset/100;
    const int center=region.x+region.w/2;
    int y=s.position==2?region.y+pad+offset:s.position==1?region.y+(region.h-height)/2:region.y+region.h-height-pad-offset;
    y=std::clamp(y,region.y+pad,std::max(region.y+pad,region.y+region.h-height-pad));
    const auto ink=subtitle_color(webzy::subtitle_colors[s.color]);
    const auto bg=subtitle_color(webzy::subtitle_backgrounds[s.background],s.opacity*255/100);
    const auto edge=subtitle_color(s.color==4?0xffffff:0x000000);
    for(const auto& line:lines){
        int w=std::min(region.w,r.text_width(line,px)+2*pad);
        if(s.opacity)r.fill_round_rect({center-w/2,y-pad/2,w,px+pad},std::max(2,pad/2),bg);
        const int shadow=s.shadow?std::max(1,s.shadow*px/42):0;
        if(shadow)r.draw_text(line,center+shadow,y+shadow,px,{0,0,0,190},Align::Center,maxw);
        const int outline=s.outline?std::max(1,s.outline*px/42):0;
        if(outline)for(int dx:{-1,0,1})for(int dy:{-1,0,1})if(dx||dy)r.draw_text(line,center+dx*outline,y+dy*outline,px,edge,Align::Center,maxw);
        r.draw_text(line,center,y,px,ink,Align::Center,maxw);y+=step;
    }
    r.set_text_style(0,false);
}

class SubtitleAppearance {
public:
    static constexpr int Hit=7500, Count=13;
    bool is_open() const {return open_;}
    void open(){open_=true;focus_=0;}
    void close(){open_=false;}
    void hover(int id){if(id>=Hit&&id<Hit+Count*3)focus_=(id-Hit)/3;}
    bool click(int id,app::PlaybackSettings& st){if(id<Hit||id>=Hit+Count*3)return false;hover(id);return change(st,(id-Hit)%3==1?-1:1);}
    bool key(Key k,app::PlaybackSettings& st){
        if(k==Key::Back){close();return false;}
        // The last two controls share a horizontal footer, not two setting rows.
        constexpr int reset=Count-2, done=Count-1;
        if(k==Key::Up)focus_=focus_>=reset?reset-1:std::max(0,focus_-1);
        if(k==Key::Down&&focus_<reset)++focus_;
        if(k==Key::Left||k==Key::Right){
            if(focus_<reset)return change(st,k==Key::Left?-1:1);
            focus_=k==Key::Left?reset:done;
        }
        if(k==Key::Ok)return change(st,1);
        return false;
    }
    void draw(IRenderer& r,const app::PlaybackSettings& st,const std::function<void(Rect,int)>& hit)const;
private:
    bool open_=false;int focus_=0;
    bool change(app::PlaybackSettings& st,int dir){
        auto& s=st.subtitle_style;const auto before=s;const int old_size=st.subtitle_size;
        auto cycle=[dir](int& n,int max){n=(n+dir+max+1)%(max+1);};
        switch(focus_){
            case 0:st.subtitle_size=std::clamp(st.subtitle_size+dir*25,50,200);break;
            case 1:cycle(s.font,2);break;
            case 2:s.bold=!s.bold;break;
            case 3:cycle(s.color,4);break;
            case 4:cycle(s.background,2);break;
            case 5:s.opacity=std::clamp(s.opacity+dir*10,0,100);break;
            case 6:s.outline=std::clamp(s.outline+dir,0,4);break;
            case 7:s.shadow=std::clamp(s.shadow+dir,0,4);break;
            case 8:cycle(s.position,2);break;
            case 9:if(s.position!=1)s.offset=std::clamp(s.offset+dir*5,0,20);break;
            case 10:s.respect_ass=!s.respect_ass;break;
            case 11:return reset(st);
            case 12:close();break;
        }
        return s!=before||old_size!=st.subtitle_size;
    }
public:
    // Reset only changes settings when explicitly activated.
    bool reset(app::PlaybackSettings& st){const bool changed=st.subtitle_style!=webzy::SubtitleStyle{}||st.subtitle_size!=100;st.subtitle_style={};st.subtitle_size=100;return changed;}
};
}
