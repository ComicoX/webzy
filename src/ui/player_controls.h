#pragma once
#include "ui/widgets.h"
#include "ui/input.h"
#include <algorithm>
#include <functional>
namespace ui {
// Timeline is focus -1; Down moves to actions, Up returns to timeline.
class PlayerControls {
public:
    enum Action { Play=0, Subtitles, Audio, Quality, Info, Room, Guide };
    static constexpr int HitBase=3000;
    int focus=-1;
    int selected_action(bool guide=false) const {return guide?(focus==Info?int(Guide):focus==Room?int(Info):focus):focus;}
    bool info=false;
    bool hidden=false;
    void timeline(){focus=-1;}
    void down(){if(focus<0)focus=Play;}
    void move(int dir,bool room,bool guide=false){focus=std::clamp(focus+dir,0,(room||guide)?int(Room):int(Info));}
    bool hit(int id,bool room,bool guide=false){if(id<HitBase||id>HitBase+((room||guide)?Room:Info))return false;focus=id-HitBase;hidden=false;return true;}
    void draw(IRenderer& r,bool paused,bool room,const std::function<void(Rect,int)>& hit,bool guide=false) const {
        const char* labels[]={paused?"Play":"Pause","Subtitles","Audio","Quality",guide?"Guide":"Info",guide?"Info":"Room"};
        int count=(room||guide)?6:5, gap=14, x=(kScreenW-count*72-(count-1)*gap-(focus>=0?140:0))/2;
        for(int i=0;i<count;++i){
            Rect rc{x,985,focus==i?212:72,64};
            x+=rc.w+gap;
            r.fill_round_rect(rc,14,focus==i?theme::kAccent:Color{34,40,48,238});
            const auto ink=focus==i?theme::kAccentText:theme::kText;
            const int ix=rc.x+21,iy=rc.y+19;
            if(i==Play&&!paused){r.fill_rect({ix,iy,7,26},ink);r.fill_rect({ix+13,iy,7,26},ink);}
            else if(i==Play)r.draw_text(">",ix,iy-5,30,ink);
            else if(i==Subtitles){r.stroke_rect({ix,iy,35,24},ink,2);r.draw_text("CC",ix+17,iy+1,17,ink,Align::Center);}
            else if(i==Audio){for(int j=0;j<4;++j)r.fill_rect({ix+j*8,iy+12-(j%2)*8,4,12+(j%2)*16},ink);}
            else if(i==Quality){r.stroke_rect({ix,iy,32,23},ink,2);r.fill_rect({ix+7,iy+27,18,2},ink);}
            else if(i==(guide?Room:Info)){r.stroke_rect({ix,iy,25,26},ink,2);r.draw_text("i",ix+12,iy-2,23,ink,Align::Center);}
            else if(guide){r.stroke_rect({ix,iy,30,26},ink,2);for(int j=1;j<3;++j){r.fill_rect({ix,iy+8*j,30,2},ink);r.fill_rect({ix+10*j,iy,2,26},ink);}}
            else {r.fill_round_rect({ix,iy,13,13},6,ink);r.fill_round_rect({ix+16,iy,13,13},6,ink);r.fill_round_rect({ix,iy+17,29,9},4,ink);}
            if(focus==i)r.draw_text(labels[i],rc.x+64,rc.y+15,27,ink,Align::Left,rc.w-74);
            hit(rc,HitBase+i);
        }
    }
};
inline void draw_playback_info(IRenderer& r,const std::vector<std::string>& lines){
    std::vector<std::string> rows;
    for(const auto& line:lines){auto wrapped=wrap_text(r,line,20,1100,4);rows.insert(rows.end(),wrapped.begin(),wrapped.end());}
    const size_t visible=std::min<size_t>(rows.size(),23);
    r.fill_round_rect({80,65,1180,94+int(visible)*29},22,{13,15,19,248});
    r.draw_text("Playback information",112,89,29,theme::kText);
    r.draw_text("Green / I: close",1220,100,18,theme::kTextDim,Align::Right);
    int y=150;for(size_t i=0;i<visible;++i){
        if(i%2==0)r.fill_round_rect({100,y-3,1140,29},5,{255,255,255,12});
        const auto split=rows[i].find(": ");
        if(split!=std::string::npos&&split<32&&r.text_width(rows[i].substr(split+2),20)<=790){
            r.draw_text(rows[i].substr(0,split),112,y,20,i==0?theme::kAccent:theme::kTextDim,Align::Left,290);
            r.draw_text(rows[i].substr(split+2),420,y,20,theme::kText,Align::Left,790);
        }else r.draw_text(rows[i],112,y,20,theme::kText,Align::Left,1100);
        y+=29;
    }
}
}
