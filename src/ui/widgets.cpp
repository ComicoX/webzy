#include "ui/widgets.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>

namespace ui {

namespace {
size_t next_utf8(std::string_view text, size_t pos) {
    ++pos;
    while(pos<text.size() && (static_cast<unsigned char>(text[pos])&0xc0)==0x80)++pos;
    return pos;
}
void fit_ellipsis(IRenderer& r,std::string& line,int px,int max_w) {
    while(!line.empty()&&r.text_width(line+"...",px)>max_w){
        size_t end=line.size()-1;
        while(end>0&&(static_cast<unsigned char>(line[end])&0xc0)==0x80)--end;
        line.resize(end);
    }
    if(r.text_width("...",px)<=max_w)line+="...";
}
}

std::vector<std::string> wrap_text(IRenderer& r, std::string_view text, int px, int max_w, int max_lines) {
    std::vector<std::string> lines;
    if(max_w<=0||max_lines<=0||px<=0)return lines;
    std::string cur;
    size_t pos=0;
    // Word-first wrapping keeps normal synopses cheap. Split oversized words only at UTF-8 boundaries.
    auto flush=[&]{lines.push_back(std::move(cur));cur.clear();};
    while(pos<text.size()&&int(lines.size())<max_lines){
        if(text[pos]=='\n'){++pos;flush();continue;}
        if(text[pos]==' '||text[pos]=='\t'||text[pos]=='\r'){++pos;continue;}
        const size_t end=text.find_first_of(" \t\r\n",pos);
        const auto word=text.substr(pos,end==std::string_view::npos?text.size()-pos:end-pos);
        std::string trial=cur;
        if(!trial.empty())trial+=' ';
        trial.append(word);
        if(r.text_width(trial,px)<=max_w){cur=std::move(trial);pos+=word.size();continue;}
        if(!cur.empty()){flush();continue;}
        size_t fit=0;
        for(size_t after=next_utf8(word,0);;after=next_utf8(word,after)){
            if(r.text_width(word.substr(0,after),px)>max_w)break;
            fit=after;
            if(after==word.size()||after>=1024)break;
        }
        if(!fit){ // A single glyph wider than the viewport must not overflow or loop forever.
            pos+=next_utf8(word,0);fit_ellipsis(r,cur,px,max_w);flush();continue;
        }
        cur.assign(word.substr(0,fit));pos+=fit;
        if(fit<word.size())flush();
    }
    if(!cur.empty()&&int(lines.size())<max_lines)flush();
    while(pos<text.size()&&(text[pos]==' '||text[pos]=='\t'||text[pos]=='\r'||text[pos]=='\n'))++pos;
    if(pos<text.size()&&!lines.empty())fit_ellipsis(r,lines.back(),px,max_w);
    return lines;
}

std::vector<std::string> wrap_server_notice(IRenderer& r, std::string_view text, int px, int max_w, int max_lines) {
    std::vector<std::string> lines;
    if(max_lines<=0||max_w<=0)return lines;
    // Input was normalized by the timeline parser. Advance only at UTF-8 boundaries.
    auto next=[&](size_t i){++i;while(i<text.size()&&(static_cast<unsigned char>(text[i])&0xc0)==0x80)++i;return i;};
    size_t pos=0;
    while(pos<text.size()&&int(lines.size())<max_lines){
        while(pos<text.size()&&text[pos]==' ')++pos;
        if(pos==text.size())break;
        size_t end=pos,space=std::string_view::npos,units=0;
        // Bound work even if a font cannot measure the input or it is all zero-width glyphs.
        while(end<text.size()&&text[end]!='\n'&&units<256){
            const size_t after=next(end);
            if(r.text_width(text.substr(pos,after-pos),px)>max_w)break;
            if(text[end]==' ')space=end;
            end=after;++units;
        }
        // Prefer a whole word, but long unbroken words must still fit.
        if(end<text.size()&&text[end]!='\n'&&text[end]!=' '&&space!=std::string_view::npos)end=space;
        if(end==pos&&text[pos]!='\n')end=next(pos);
        size_t trimmed=end;while(trimmed>pos&&text[trimmed-1]==' ')--trimmed;
        lines.emplace_back(text.substr(pos,trimmed-pos));
        pos=end;
        while(pos<text.size()&&text[pos]==' ')++pos;
        if(pos<text.size()&&text[pos]=='\n')++pos;
    }
    if(pos<text.size()&&!lines.empty()){
        auto& last=lines.back();
        while(!last.empty()&&r.text_width(last+"...",px)>max_w){
            size_t end=last.size()-1;while(end>0&&(static_cast<unsigned char>(last[end])&0xc0)==0x80)--end;
            last.resize(end);
        }
        last+="...";
    }
    return lines;
}

void draw_background(IRenderer& r) {
    r.clear(theme::kBg);
    r.fill_gradient({0, 0, kScreenW, kScreenH * 2 / 3}, theme::kBgTop, theme::kBg);
}

void draw_startup(IRenderer& r, int logo, std::string_view status) {
    draw_background(r);
    if(logo>0)r.draw_texture(logo,{kScreenW/2-76,318,152,152});
    r.draw_text("webzy",kScreenW/2,488,80,theme::kText,Align::Center);
    r.draw_text(status,kScreenW/2,614,30,theme::kTextDim,Align::Center,1400);
    constexpr int width=260, segment=72;
    const int left=(kScreenW-width)/2;
    using namespace std::chrono;
    const auto now=duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
    constexpr int travel=width-segment;
    const int phase=int((now/5)%(2*travel));
    const int offset=phase<=travel?phase:2*travel-phase;
    r.fill_round_rect({left,677,width,8},4,theme::kPanelLight);
    r.fill_round_rect({left+offset,677,segment,8},4,theme::kAccent);
}

namespace {
void card_label(IRenderer& r,const std::string& text,Rect rc,int px,Color color,bool focused,Align align){
    const int overflow=focused?r.text_width(text,px)-rc.w:0;
    if(overflow>0){using namespace std::chrono;const auto ms=duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();const int travel=overflow*20;const int phase=int(ms%(2*travel+2400));const int offset=std::clamp((phase<1200+travel?phase-1200:2*travel+2400-phase-1200)/20,0,overflow);r.draw_marquee(text,rc,px,color,offset);}
    else r.draw_text(text,align==Align::Center?rc.x+rc.w/2:rc.x,rc.y,px,color,align,rc.w);
}
void draw_badges(IRenderer& r, Rect img, const CardBadge& b) {
    if (b.watched) {
        r.fill_round_rect({img.x + img.w - 46, img.y + 10, 36, 36}, 18, theme::kGreen);
        r.draw_text("\xE2\x9C\x93", img.x + img.w - 28, img.y + 12, 26, {255, 255, 255, 255}, Align::Center);  // check mark
    } else if (b.unwatched > 0) {
        const std::string n = std::to_string(b.unwatched);
        const int w = std::max(40, static_cast<int>(n.size()) * 16 + 24);
        r.fill_round_rect({img.x + img.w - w - 10, img.y + 10, w, 36}, 18, theme::kAccent);
        r.draw_text(n, img.x + img.w - w / 2 - 10, img.y + 14, 24, theme::kAccentText, Align::Center);
    }
}

void draw_progress(IRenderer& r, Rect img, double progress) {
    if (!std::isfinite(progress) || progress <= 0.0) return;
    const Rect track{img.x+14, img.y+img.h-12, img.w-28, 5};
    if (track.w<=0) return;
    r.fill_round_rect(track, 2, {255,255,255,80});
    const int width=std::max(1,int(track.w*std::min(progress,1.0)));
    r.fill_round_rect({track.x,track.y,width,track.h},2,theme::kAccent);
}

Rect card_surface(IRenderer& r, Rect rc, bool focused) {
    r.fill_round_rect({rc.x,rc.y+6,rc.w,rc.h},12,theme::kShadow);
    if (focused) {
        // Keep the focus outline outside the artwork, even on a white poster.
        r.fill_round_rect({rc.x-7,rc.y-7,rc.w+14,rc.h+14},15,theme::kText);
        rc = {rc.x-3,rc.y-3,rc.w+6,rc.h+6};
    }
    r.fill_round_rect(rc,11,focused?theme::kBg:theme::kPanel);
    return rc;
}
}  // namespace

void draw_card(IRenderer& r, Rect rc, int texture, const std::string& title, const std::string& subtitle,
               bool focused, double progress, CardBadge badge, int image_radius, bool acquisition_space, bool unavailable) {
    const Rect img = card_surface(r,rc,focused);
    if (texture) r.draw_texture_rounded(texture, {img.x + 2, img.y + 2, img.w - 4, img.h - 4},focused && !image_radius ? 8 : image_radius);
    else r.draw_text(title.empty() ? "?" : title.substr(0, next_utf8(title,0)), img.x + img.w / 2, img.y + img.h / 2 - 34, 68, theme::kTextDim, Align::Center);
    if(unavailable)r.fill_round_rect({img.x+2,img.y+2,img.w-4,img.h-4},image_radius?image_radius:8,texture?theme::kUnavailableScrim:theme::kUnavailableCard);
    draw_progress(r, {img.x + 2, img.y + 2, img.w - 4, img.h - 4}, progress);
    draw_badges(r, img, badge);
    const int ty = rc.y + rc.h + (acquisition_space ? 24 : 14);
    card_label(r,title,{rc.x,ty,rc.w,32},26,unavailable?theme::kTextDim:theme::kText,focused,Align::Center);
    if (!subtitle.empty()) card_label(r,subtitle,{rc.x,ty+32,rc.w,28},22,theme::kTextDim,focused,Align::Center);
}

void draw_wide_card(IRenderer& r, Rect rc, int texture, const std::string& title, const std::string& subtitle,
                    bool focused, double progress, CardBadge badge, bool unavailable) {
    const Rect img = card_surface(r,rc,focused);
    const Rect in{img.x + 2, img.y + 2, img.w - 4, img.h - 4};
    if (texture) {
        if(focused)r.draw_texture_rounded(texture,in,8);
        else r.draw_texture_cover(texture,in);
    }
    else if(!unavailable)r.draw_text(title.empty()?"?":title.substr(0,next_utf8(title,0)),in.x+in.w/2,in.y+in.h/3-24,48,theme::kTextDim,Align::Center,in.w-24);
    if(unavailable)r.fill_round_rect(in,8,texture?theme::kUnavailableScrim:theme::kUnavailableCard);
    if(texture)r.fill_gradient({in.x, in.y + in.h * 27 / 100, in.w, in.h - in.h * 27 / 100}, {0, 0, 0, 0}, {5, 6, 9, 247});
    if(unavailable)r.draw_text("Not available",in.x+16,in.y+12,22,theme::kTextDim,Align::Left,in.w-32);
    card_label(r,title,{in.x+16,rc.y+rc.h-(subtitle.empty()?55:78),in.w-32,34},28,unavailable?theme::kTextDim:theme::kText,focused,Align::Left);
    if (!subtitle.empty()) card_label(r,subtitle,{in.x+16,rc.y+rc.h-46,in.w-32,28},22,theme::kTextDim,focused,Align::Left);
    draw_progress(r, in, progress);
    draw_badges(r,img,badge);
}

void draw_acquisition_bar(IRenderer& r,Rect rc,std::optional<double> fraction,bool downloading){
    r.fill_round_rect(rc,3,theme::kTextDim);
    const Rect inner{rc.x+1,rc.y+1,rc.w-2,rc.h-2};
    r.fill_round_rect(inner,2,theme::kPanel);
    if(fraction){const int width=int(inner.w*std::clamp(*fraction,0.,1.));if(width>0)r.fill_round_rect({inner.x,inner.y,width,inner.h},2,downloading?theme::kAccent:theme::kGreen);}
}
void draw_button(IRenderer& r, Rect rc, const std::string& label, bool focused) {
    r.fill_round_rect(rc, std::min(rc.w,rc.h)/2, focused ? theme::kText : theme::kPanelLight);
    const int inset = std::min(40,std::max(12,rc.w/5));
    int size = std::clamp(rc.h/2,20,34);
    while(size>20 && r.text_width(label,size)>rc.w-inset) size-=2;
    r.draw_text(label, rc.x + rc.w / 2, rc.y + (rc.h-size)/2, size, focused ? theme::kAccentText : theme::kText, Align::Center, rc.w-inset);
}

void draw_chip(IRenderer& r, Rect rc, const std::string& label, bool focused, bool selected) {
    if (focused || selected) r.fill_round_rect(rc, rc.h/2, focused ? theme::kText : theme::kPanelLight);
    else r.fill_round_rect(rc,rc.h/2,theme::kPanel);
    if(selected)r.fill_round_rect({rc.x+rc.w/3,rc.y+rc.h-6,rc.w/3,3},1,focused?theme::kAccentText:theme::kAccent);
    int px=std::clamp(rc.h/2,20,30);
    while(px>20&&r.text_width(label,px)>rc.w-24)px-=2;
    r.draw_text(label, rc.x + rc.w / 2, rc.y + (rc.h-px)/2-2, px,
                focused ? theme::kAccentText : theme::kText, Align::Center, rc.w - 24);
}

void draw_header(IRenderer& r, const std::string& left, const std::string& right) {
    const int right_w=right.empty()?0:std::min(640,r.text_width(right,26));
    r.set_text_style(0,true);
    r.draw_text(left,kMargin,35,46,theme::kText,Align::Left,kScreenW-2*kMargin-right_w-(right.empty()?0:48));
    r.set_text_style(0,false);
    if(!right.empty())r.draw_text(right,kScreenW-kMargin,51,26,theme::kTextDim,Align::Right,640);
    r.fill_rect({kMargin,96,kScreenW-2*kMargin,1},{255,255,255,32});
}

void draw_title_block(IRenderer& r,std::string_view title,Rect rc,int preferred_px){
    const int px=std::min(preferred_px,rc.h);
    if(px<=0||rc.w<=0)return;
    if(r.text_width(title,px)<=rc.w){r.draw_text(title,rc.x,rc.y,px,theme::kText,Align::Left,rc.w);return;}
    const int small=std::min(px,std::max(20,(rc.h-6)/2));
    if(small>=px||rc.h<2*small+6){r.draw_text(title,rc.x,rc.y,px,theme::kText,Align::Left,rc.w);return;}
    int y=rc.y;
    for(const auto& line:wrap_text(r,title,small,rc.w,2)){r.draw_text(line,rc.x,y,small,theme::kText,Align::Left,rc.w);y+=small+6;}
}

void draw_list_surface(IRenderer& r,Rect rc,bool focused,bool selected){
    r.fill_round_rect(rc,12,focused?theme::kText:selected?theme::kPanelLight:theme::kPanel);
    if(selected)r.fill_round_rect({rc.x+3,rc.y+10,4,std::max(1,rc.h-20)},2,focused?theme::kAccentText:theme::kAccent);
}

void draw_scrollbar(IRenderer& r,Rect track,int total,int visible,int first){
    if(total<=visible||visible<=0||track.h<=0||track.w<=0)return;
    const int thumb=std::clamp(int(int64_t(track.h)*visible/total),std::min(28,track.h),track.h);
    const int offset=int(int64_t(track.h-thumb)*std::clamp(first,0,total-visible)/(total-visible));
    r.fill_round_rect(track,track.w/2,theme::kPanelLight);
    r.fill_round_rect({track.x,track.y+offset,track.w,thumb},track.w/2,theme::kTextDim);
}

void draw_panel(IRenderer& r,Rect rc){
    if(rc.w<4||rc.h<4)return;
    r.fill_round_rect({rc.x+4,rc.y+8,rc.w,rc.h},20,theme::kShadow);
    r.fill_round_rect(rc,20,theme::kPanelLight);
    r.fill_round_rect({rc.x+1,rc.y+1,rc.w-2,rc.h-2},19,theme::kPanel);
}

}  // namespace ui
