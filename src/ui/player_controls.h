#pragma once
#include "ui/widgets.h"
#include "ui/input.h"
#include "util/strutil.h"
#include "provider/media_info.h"
#include "playback/playback_engine.h"
#include <algorithm>
#include <functional>
#include <cmath>
namespace ui {
// Timeline is focus -1; Down moves to actions, Up returns to timeline.
class PlayerControls {
public:
    enum Action { Play=0, Subtitles, Audio, Quality, Info, Room, Guide, Previous, Next, Queue, Record, Chapters, Timer, LastChannel, Bookmark };
    static constexpr int HitBase=3000;
    int focus=-1;
    bool bookmarks=false;
    std::vector<int> actions(bool room,bool guide=false,bool previous=false,bool next=false,bool queue=false,bool chapters=false,bool timer=false) const {
        std::vector<int> a{Play,Subtitles,Audio,Quality};
        if(guide)a.push_back(Guide);
        if(timer&&!room)a.push_back(Timer);
        a.push_back(Info);if(room)a.push_back(Room);
        if(previous)a.push_back(Previous);
        if(next)a.push_back(Next);
        if(queue)a.push_back(Queue);
        if(chapters)a.push_back(Chapters);
        if(guide){a.push_back(Record);a.push_back(LastChannel);}
        if(bookmarks&&!room&&!guide)a.push_back(Bookmark);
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
        const char* labels[]={paused?"Play":"Pause","Subtitles","Audio","Quality","Info","Room","Guide",playlist?"Previous item":"Previous episode",playlist?"Next item":"Next episode","Play queue","Record","Chapters","Sleep timer","Last channel","Bookmarks"};
        auto a=basic?std::vector<int>{Play,Info}:actions(room,guide,previous,next,queue,chapters,timer);int count=int(a.size()), gap=14;
        int expanded=focus>=0&&focus<count&&(a[focus]==Previous||a[focus]==Next||a[focus]==Queue||a[focus]==Timer||a[focus]==LastChannel)?320:212;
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
            else if(action==LastChannel){r.fill_rect({ix+6,iy+5,23,3},ink);r.fill_rect({ix+1,iy+17,23,3},ink);for(int j=0;j<7;++j){r.fill_rect({ix+j,iy+7-j,2,2},ink);r.fill_rect({ix+j,iy+7+j,2,2},ink);r.fill_rect({ix+24-j,iy+19-j,2,2},ink);r.fill_rect({ix+24-j,iy+19+j,2,2},ink);}}
            else if(action==Record){r.fill_round_rect({ix,iy,26,26},13,ink);}
            else if(action==Chapters){r.stroke_rect({ix,iy,30,26},ink,2);for(int j=1;j<3;++j)r.fill_rect({ix+j*10,iy,2,26},ink);}
            else if(action==Bookmark){r.stroke_rect({ix+4,iy-2,22,22},ink,2);r.fill_rect({ix+4,iy+20,2,7},ink);r.fill_rect({ix+24,iy+20,2,7},ink);for(int j=0;j<10;++j){r.fill_rect({ix+5+j,iy+26-j/2,2,2},ink);r.fill_rect({ix+15+j,iy+22+j/2,2,2},ink);}}
            else if(action==Queue){for(int j=0;j<3;++j){r.fill_rect({ix,iy+8*j,4,4},ink);r.fill_rect({ix+8,iy+8*j,23,3},ink);}}
            else if(action==Previous||action==Next){int bar=action==Previous?ix:ix+23; r.fill_rect({bar,iy,4,26},ink);for(int j=0;j<20;++j){int h=action==Previous?j:19-j;r.fill_rect({ix+(action==Previous?5:0)+j,iy+13-h/2,1,h+1},ink);}}
            else {r.fill_round_rect({ix,iy,13,13},6,ink);r.fill_round_rect({ix+16,iy,13,13},6,ink);r.fill_round_rect({ix,iy+17,29,9},4,ink);}
            if(focus==i)r.draw_text(labels[action],rc.x+64,rc.y+15,27,ink,Align::Left,rc.w-74);
            hit(rc,HitBase+i);
        }
    }
};
// Common VOD chrome. Controllers supply playback state and provider-specific details.
inline constexpr Rect vod_timeline{kMargin,kScreenH-165,kScreenW-2*kMargin,10};
inline void draw_vod_header(IRenderer& r,const std::string& title,const std::string& subtitle,const std::string& state,const std::string& mode,int lift=0){
    r.fill_gradient({0,kScreenH-440-lift,kScreenW,440+lift},{0,0,0,0},{0,0,0,235});
    r.draw_text(title,kMargin,kScreenH-310-lift,46,theme::kText,Align::Left,1250);
    if(!subtitle.empty())r.draw_text(subtitle,kMargin,kScreenH-255-lift,30,theme::kTextDim,Align::Left,1250);
    r.draw_text(state,kScreenW-kMargin,kScreenH-310-lift,34,theme::kAccent,Align::Right);
    r.draw_text(mode,kScreenW-kMargin,kScreenH-260-lift,26,theme::kTextDim,Align::Right);
}
inline int vod_seek_x(int64_t position,int64_t duration){return vod_timeline.x+int(vod_timeline.w*double(std::clamp<int64_t>(position,0,std::max<int64_t>(0,duration)))/std::max<int64_t>(1,duration));}
inline void draw_vod_bar(IRenderer& r,int64_t position,int64_t duration,int lift=0){
    auto bar=vod_timeline;bar.y-=lift;r.fill_rect(bar,theme::kBar);
    r.fill_rect({bar.x,bar.y,vod_seek_x(position,duration)-bar.x,bar.h},theme::kAccent);
}
inline void draw_vod_clock(IRenderer& r,int64_t position,int64_t duration,bool focused,int lift=0){
    const int y=vod_timeline.y-lift;
    if(focused)r.fill_round_rect({vod_seek_x(position,duration)-10,y-6,22,22},11,theme::kText);
    r.draw_text(util::format_clock(position),vod_timeline.x,y+24,30,theme::kText);
    r.draw_text(util::format_clock(duration),vod_timeline.x+vod_timeline.w,y+24,30,theme::kTextDim,Align::Right);
}
inline void draw_vod_seek_time(IRenderer& r,int64_t target,int64_t duration,int lift=0){
    const auto time=util::format_clock(target);
    const int w=std::max(80,r.text_width(time,24)+24);
    const int cx=std::clamp(vod_seek_x(target,duration),vod_timeline.x+w/2,vod_timeline.x+vod_timeline.w-w/2);
    const int y=vod_timeline.y-lift;
    r.fill_round_rect({cx-w/2,y-50,w,38},8,{13,15,19,235});
    r.draw_text(time,cx,y-44,24,theme::kText,Align::Center);
}
inline void draw_subtitle_timing(IRenderer& r,int delay,int focus,bool unavailable,const std::function<void(Rect,int)>& hit){
    r.fill_round_rect({480,70,960,260},22,{13,15,19,235});
    r.draw_text("Subtitle timing",960,92,36,theme::kText,Align::Center);
    if(unavailable)r.draw_text("Server-rendered subtitles cannot be adjusted locally",960,158,28,theme::kTextDim,Align::Center,900);
    else {
        r.draw_text(std::string(delay>0?"+":"")+std::to_string(delay)+" ms",960,148,42,theme::kAccent,Align::Center);
        r.draw_text(delay==0?"Original timing":delay>0?"Subtitles appear later":"Subtitles appear earlier",960,200,25,theme::kTextDim,Align::Center);
        const char* labels[]={"Earlier","Later","Reset"};
        for(int i=0;i<3;++i){Rect rc{510+i*220,240,210,64};draw_button(r,rc,labels[i],focus==i);hit(rc,2110+i);}
    }
    Rect close{1170,240,240,64};draw_button(r,close,"Done",focus==3||unavailable);hit(close,2113);
}
inline void info_field(std::vector<std::string>& lines,const std::string& name,const std::string& value){if(!value.empty())lines.push_back(name+": "+value);}
struct PlaybackInfoSample {
    std::vector<std::string> details;
    std::vector<webzy::Track> tracks;
    webzy::PlaybackStatistics stats;
    std::string subtitle_method;
    int remaining_ms=0;
    webzy::PlaybackState state=webzy::PlaybackState::Idle;
    bool seeking=false,buffering=false,valid=false,advanced=false;
    void reset(){*this=PlaybackInfoSample{};}
    void tick(int dt){remaining_ms=std::max(0,remaining_ms-std::max(0,dt));}
    void refresh(webzy::IPlaybackEngine& player,bool active,bool enable_advanced){
        if(!active||player.state()==webzy::PlaybackState::Idle||player.state()==webzy::PlaybackState::Error||player.state()==webzy::PlaybackState::Ended){reset();return;}
        const auto next=player.state();const bool seek=player.seek_pending(),buffer=player.buffering();
        if(valid&&remaining_ms>0&&state==next&&seeking==seek&&buffering==buffer&&advanced==enable_advanced)return;
        state=next;seeking=seek;buffering=buffer;valid=true;remaining_ms=1000;
        details=player.playback_details();tracks=player.tracks();advanced=enable_advanced;
        stats=advanced?player.playback_statistics():webzy::PlaybackStatistics{};
        subtitle_method=advanced?player.subtitle_rendering_method():std::string{};
    }
};
inline void append_playing_media(std::vector<std::string>& lines,const std::vector<std::string>& details,const provider::MediaItem* source=nullptr,bool original=false,int audio_id=0){
    // The engine reports the stream actually being decoded, independent of source metadata.
    bool video=false;
    for(const auto& line:details){
        if(line.starts_with("Audio volume:")||line.starts_with("Audio channels reduced")||line.starts_with("Network buffer:"))continue;
        video|=line.starts_with("Video:");
        if(line.starts_with("Audio source:"))lines.push_back("Audio:"+line.substr(13));else lines.push_back(line);
    }
    if(!source)return;
    if(!original||!video){
        info_field(lines,"Source video",provider::media_video(*source));
        if(!original)info_field(lines,"Source audio",provider::media_audio(*source,{},audio_id));
    }
    // A desktop decoder may expose only the PQ base transfer of a DV source.
    // Keep source metadata separate from decoded stream data, never assert display output.
    if(original&&video&&!source->hdr.empty()){
        const bool same=std::any_of(details.begin(),details.end(),[&](const auto& l){return l.starts_with("Dynamic range: "+source->hdr);});
        if(!same)info_field(lines,"Source dynamic range",source->hdr);
    }
    info_field(lines,"Source bitrate",util::media_bitrate(source->bitrate_kbps));
    if(!source->container.empty())info_field(lines,"Source container",util::media_codec(source->container));
}
inline std::string selected_subtitle(const std::vector<webzy::Track>& tracks){
    for(const auto& t:tracks)if(t.type=="sub"&&t.selected){auto label=util::media_codec(t.codec);util::append_media_field(label,t.lang);if(t.forced)util::append_media_field(label,"Forced");return label.empty()?"On":label;}
    return "Off";
}
inline std::string stream_conversion(const std::string& value){
    if(value=="transcode")return "Transcoding";
    if(value=="copy"||value=="directplay"||value=="directPlay"||value=="directstream"||value=="directStream")return "Original";
    return {};
}
inline std::string diagnostic_bytes(std::optional<int64_t> value){
    if(!value||*value<0)return "Unavailable";
    auto result=util::media_decimal(double(*value)/1048576.0,1);result.append(" MiB");return result;
}
inline std::string diagnostic_count(std::optional<int64_t> value){return value&&*value>=0?std::to_string(*value):"Unavailable";}
inline std::string diagnostic_rate(std::optional<int64_t> value){
    if(!value||*value<0)return "Unavailable";
    if(*value==0)return "0 kbps";
    auto result=util::media_bitrate(double(*value)*8.0/1000.0);return result.empty()?"Unavailable":result;
}
inline std::string diagnostic_ms(double seconds){
    if(!std::isfinite(seconds)||std::abs(seconds)>3600)return "Unavailable";
    const auto ms=std::llround(seconds*1000);std::string result=ms>0?"+":"";result.append(std::to_string(ms));result.append(" ms");return result;
}
inline void draw_live_statistics(IRenderer& r,const PlaybackInfoSample& sample,const char* backend,const std::string& subtitle_method,std::optional<int> subtitle_offset){
    const auto& stats=sample.stats;
    constexpr int x=1280,y=96,w=560;
    const bool capacity=stats.buffer_capacity_bytes&&*stats.buffer_capacity_bytes>0&&stats.buffered_bytes&&*stats.buffered_bytes>=0;
    r.fill_round_rect({x,y,w,550},22,{13,15,19,248});
    r.draw_text("Live statistics",x+24,y+22,29,theme::kText);
    r.draw_text("Updates every second",x+w-24,y+31,18,theme::kTextDim,Align::Right,225);
    r.fill_rect({x+24,y+76,w-48,1},{255,255,255,40});
    int row_y=y+103;
    auto row=[&](const std::string& label,const std::string& value){
        r.draw_text(label,x+24,row_y,20,theme::kTextDim,Align::Left,228);
        r.draw_text(value,x+w-24,row_y,20,theme::kText,Align::Right,266);row_y+=41;
    };
    row("Engine",backend);
    row("State",!sample.valid?"Waiting for stream":sample.seeking?"Seeking":sample.buffering?"Buffering":sample.state==webzy::PlaybackState::Paused?"Paused":sample.state==webzy::PlaybackState::Playing?"Playing":"Loading");
    auto buffered=diagnostic_bytes(stats.buffered_bytes);
    if(capacity){buffered.append(" / ");buffered.append(diagnostic_bytes(stats.buffer_capacity_bytes));}
    row(capacity?"Network read-ahead":"Forward cache",buffered);
    if(capacity){
        const double fraction=std::clamp(double(*stats.buffered_bytes)/double(*stats.buffer_capacity_bytes),0.0,1.0);
        r.fill_round_rect({x+24,row_y-5,w-48,6},3,{255,255,255,36});
        const int filled=static_cast<int>(std::lround((w-48)*fraction));
        if(filled>0)r.fill_round_rect({x+24,row_y-5,filled,6},3,theme::kAccent);
        row_y+=17;
    }
    std::string duration="Unavailable";
    if(stats.buffered_seconds&&std::isfinite(*stats.buffered_seconds)&&*stats.buffered_seconds>=0&&*stats.buffered_seconds<=604800){duration=util::media_decimal(*stats.buffered_seconds,1);duration.append(" s (est.)");}
    row("Buffered duration",duration);
    row("Cache input (est.)",diagnostic_rate(stats.input_bytes_per_second));
    row("Dropped frames",diagnostic_count(stats.output_dropped_frames));
    row("Decoder drops",diagnostic_count(stats.decoder_dropped_frames));
    row("A/V sync",stats.av_sync_seconds?diagnostic_ms(*stats.av_sync_seconds):"Unavailable");
    row("Subtitle rendering",subtitle_method.empty()?"Unavailable":subtitle_method);
    row("Subtitle offset",subtitle_offset?diagnostic_ms(double(*subtitle_offset)/1000.0):"Not applicable");
}
inline void draw_playback_info(IRenderer& r,const std::vector<std::string>& lines){
    std::vector<std::string> rows;
    for(const auto& line:lines){auto wrapped=wrap_text(r,line,20,1100,4);rows.insert(rows.end(),wrapped.begin(),wrapped.end());}
    const size_t visible=std::min<size_t>(rows.size(),23);
    r.fill_round_rect({80,65,1180,94+int(visible)*29},22,{13,15,19,248});
    r.draw_text("Playback information",112,89,29,theme::kText);
    r.draw_text("Green / I / Back: close",1220,100,18,theme::kTextDim,Align::Right);
    r.fill_rect({112,132,1108,1},{255,255,255,40});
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
