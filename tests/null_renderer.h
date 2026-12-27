// Recording renderer for tests: remembers every string drawn since the last clear().
#pragma once
#include <string>
#include <algorithm>
#include <vector>

#include "ui/renderer.h"
#include "ui/theme.h"

struct NullRenderer : ui::IRenderer {
    std::vector<std::string> texts;
    std::vector<int> text_positions_y;
    std::vector<ui::Color> text_colors;
    std::vector<ui::Color> fullscreen_fills;
    std::vector<ui::Rect> text_boxes; // anchor, top, max width, font size
    std::vector<std::pair<ui::Rect,ui::Color>> scanlines,rounded;
    std::vector<ui::Rect> drawn_textures;
    std::vector<double> drawn_zooms;
    std::vector<ui::Rect> clipped_rows;
    ui::Rect clip{};
    bool clipping=false;
    void set_clip(const ui::Rect* rect) override {clipping=rect!=nullptr;clip=rect?*rect:ui::Rect{};}

    int last_text_alpha(const std::string& s) const {
        for(size_t i=texts.size();i>0;--i)if(texts[i-1]==s)return text_colors[i-1].a;
        return -1;
    }
    int text_y(const std::string& s) const {
        for (size_t i=0;i<texts.size();++i) if(texts[i]==s) return text_positions_y[i];
        return -1;
    }
    ui::Rect last_text_box(const std::string& s) const {
        for(size_t i=texts.size();i>0;--i)if(texts[i-1]==s)return text_boxes[i-1];
        return {-1,-1,0,0};
    }
    ui::Rect last_video{};
    int green_badges=0;
    bool glass_prompt=false;
    bool has_glass_prompt() const { return glass_prompt; }
    int next_id = 1, created = 0, destroyed = 0, fills = 0, videos = 0;

    bool has(const std::string& s) const {
        for (auto& t : texts) if (t == s) return true;
        return false;
    }
    bool has_part(const std::string& s) const {
        for (auto& t : texts) if (t.find(s) != std::string::npos) return true;
        return false;
    }
    void clear(ui::Color) override { texts.clear(); text_colors.clear(); fullscreen_fills.clear(); text_positions_y.clear(); text_boxes.clear(); scanlines.clear(); rounded.clear(); drawn_textures.clear(); drawn_zooms.clear(); clipped_rows.clear(); glass_prompt=false;green_badges=0; }
    void fill_rect(ui::Rect rc, ui::Color c) override { ++fills; if(rc.h==1)scanlines.emplace_back(rc,c); if(rc.x==0&&rc.y==0&&rc.w==ui::kScreenW&&rc.h==ui::kScreenH)fullscreen_fills.push_back(c); }
    void stroke_rect(ui::Rect, ui::Color, int) override {}
    void fill_round_rect(ui::Rect rc, int, ui::Color c) override {
        ++fills;rounded.emplace_back(rc,c);
        if(c.r==ui::theme::kGreen.r&&c.g==ui::theme::kGreen.g&&c.b==ui::theme::kGreen.b&&(rc.w==36||rc.w==50))++green_badges;
        if(clipping&&rc.w==ui::kScreenW-2*ui::kMargin){
            const int top=std::max(rc.y,clip.y),bottom=std::min(rc.y+rc.h,clip.y+clip.h);
            if(bottom>top)clipped_rows.push_back({rc.x,top,rc.w,bottom-top});
        }
        if(rc.w==330&&rc.h==72&&c.r==34&&c.g==40&&c.b==48&&c.a>0&&c.a<255)glass_prompt=true;
    }
    void fill_gradient(ui::Rect, ui::Color, ui::Color, bool=false) override { ++fills; }
    void draw_text(std::string_view t, int x, int y, int px, ui::Color c, ui::Align, int max_w) override { if(clipping&&(y+px<=clip.y||y>=clip.y+clip.h))return; texts.emplace_back(t); text_colors.push_back(c); text_positions_y.push_back(y); text_boxes.push_back({x,y,max_w,px}); }
    int text_width(std::string_view t, int px) override { return static_cast<int>(t.size()) * px / 2; }
    int create_texture(const uint8_t* d, size_t n) override { if (!d || n == 0) return 0; ++created; return next_id++; }
    void draw_texture(int, ui::Rect rc) override {drawn_textures.push_back(rc);}
    void draw_texture_cover_zoom(int id,ui::Rect rc,double zoom) override {draw_texture(id,rc);drawn_zooms.push_back(zoom);}
    void destroy_texture(int) override { ++destroyed; }
    void draw_video(const uint8_t*, int, int, int, ui::Rect rc) override { ++videos;last_video=rc; }
    void present() override {}
};
