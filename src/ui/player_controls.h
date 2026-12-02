#pragma once
#include "ui/widgets.h"
#include "ui/input.h"
#include <algorithm>
#include <functional>
namespace ui {
// Timeline is focus -1; Down moves to actions, Up returns to timeline.
class PlayerControls {
public:
    enum Action { Play=0, Subtitles, Audio, Quality, Info, Room, Guide, Previous, Next, Queue, Record, Chapters, Timer };
    static constexpr int HitBase=3000;
    int focus=-1;
    std::vector<int> actions(bool room,bool guide=false,bool previous=false,bool next=false,bool queue=false,bool chapters=false,bool timer=false) const {
        std::vector<int> a{Play,Subtitles,Audio,Quality};
        if(guide)a.push_back(Guide);
        if(timer&&!room)a.push_back(Timer);
        a.push_back(Info);if(room)a.push_back(Room);
        if(previous)a.push_back(Previous);
        if(next)a.push_back(Next);
        if(queue)a.push_back(Queue);
        if(chapters)a.push_back(Chapters);
        if(guide)a.push_back(Record);
        return a;
    }
    int selected_action(bool guide=false,bool timer=false) const {auto a=actions(false,guide,false,false,false,false,timer);return focus>=0&&focus<int(a.size())?a[focus]:-1;}
    int vod_action(bool room,bool previous,bool next,bool queue=false,bool chapters=false,bool timer=false) const {auto a=actions(room,false,previous,next,queue,chapters,timer);return focus>=0&&focus<int(a.size())?a[focus]:-1;}
    bool info=false;
    bool hidden=false;
    void timeline(){focus=-1;}
    void down(){if(focus<0)focus=Play;}
    void move(int dir,bool room,bool guide=false,bool previous=false,bool next=false,bool queue=false,bool chapters=false,bool timer=false){focus=std::clamp(focus+dir,0,int(actions(room,guide,previous,next,queue,chapters,timer).size())-1);}
    bool hit(int id,bool room,bool guide=false,bool previous=false,bool next=false,bool queue=false,bool chapters=false,bool timer=false){if(id<HitBase||id>=HitBase+int(actions(room,guide,previous,next,queue,chapters,timer).size()))return false;focus=id-HitBase;hidden=false;return true;}
    void draw(IRenderer& r,bool paused,bool room,const std::function<void(Rect,int)>& hit,bool guide=false,bool previous=false,bool next=false,bool queue=false,bool playlist=false,bool chapters=false,int y=985,bool timer=false,bool basic=false) const {
        const char* labels[]={paused?"Play":"Pause","Subtitles","Audio","Quality","Info","Room","Guide",playlist?"Previous item":"Previous episode",playlist?"Next item":"Next episode","Play queue","Record","Chapters","Sleep timer"};
        auto a=basic?std::vector<int>{Play,Info}:actions(room,guide,previous,next,queue,chapters,timer);int count=int(a.size()), gap=14;
        int expanded=focus>=0&&focus<count&&(a[focus]==Previous||a[focus]==Next||a[focus]==Queue||a[focus]==Timer)?320:212;
        int x=(kScreenW-count*72-(count-1)*gap-(focus>=0?expanded-72:0))/2;
        for(int i=0;i<count;++i){
            const int action=a[i];
            Rect rc{x,y,focus==i?expanded:72,64};
            x+=rc.w+gap;
            r.fill_round_rect(rc,14,focus==i?theme::kAccent:Color{34,40,48,238});
            const auto ink=focus==i?theme::kAccentText:theme::kText;
            const int ix=rc.x+21,iy=rc.y+19;
            if(action==Play&&!paused){r.fill_rect({ix,iy,7,26},ink);r.fill_rect({ix+13,iy,7,26},ink);}
            else if(action==Play)r.draw_text(">",ix,iy-5,30,ink);
            else if(action==Subtitles){r.stroke_rect({ix,iy,35,24},ink,2);r.draw_text("CC",ix+17,iy+1,17,ink,Align::Center);}
            else if(action==Audio){for(int j=0;j<4;++j)r.fill_rect({ix+j*8,iy+12-(j%2)*8,4,12+(j%2)*16},ink);}
            else if(action==Quality){r.stroke_rect({ix,iy,32,23},ink,2);r.fill_rect({ix+7,iy+27,18,2},ink);}
            else if(action==Timer){r.fill_round_rect({ix,iy-2,30,30},15,ink);r.fill_round_rect({ix+2,iy,26,26},13,focus==i?theme::kAccent:Color{34,40,48,238});r.fill_rect({ix+14,iy+4,2,11},ink);r.fill_rect({ix+14,iy+13,8,2},ink);}
            else if(action==Info){r.stroke_rect({ix,iy,25,26},ink,2);r.draw_text("i",ix+12,iy-2,23,ink,Align::Center);}
            else if(action==Guide){r.stroke_rect({ix,iy,30,26},ink,2);for(int j=1;j<3;++j){r.fill_rect({ix,iy+8*j,30,2},ink);r.fill_rect({ix+10*j,iy,2,26},ink);}}
            else if(action==Record){r.fill_round_rect({ix,iy,26,26},13,ink);}
            else if(action==Chapters){r.stroke_rect({ix,iy,30,26},ink,2);for(int j=1;j<3;++j)r.fill_rect({ix+j*10,iy,2,26},ink);}
            else if(action==Queue){for(int j=0;j<3;++j){r.fill_rect({ix,iy+8*j,4,4},ink);r.fill_rect({ix+8,iy+8*j,23,3},ink);}}
            else if(action==Previous||action==Next){int bar=action==Previous?ix:ix+23; r.fill_rect({bar,iy,4,26},ink);for(int j=0;j<20;++j){int h=action==Previous?j:19-j;r.fill_rect({ix+(action==Previous?5:0)+j,iy+13-h/2,1,h+1},ink);}}
            else {r.fill_round_rect({ix,iy,13,13},6,ink);r.fill_round_rect({ix+16,iy,13,13},6,ink);r.fill_round_rect({ix,iy+17,29,9},4,ink);}
            if(focus==i)r.draw_text(labels[action],rc.x+64,rc.y+15,27,ink,Align::Left,rc.w-74);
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
