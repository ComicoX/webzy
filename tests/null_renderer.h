// Recording renderer for tests: remembers every string drawn since the last clear().
#pragma once
#include <string>
#include <vector>

#include "ui/renderer.h"

struct NullRenderer : ui::IRenderer {
    std::vector<std::string> texts;
    ui::Rect last_video{};
    int next_id = 1, created = 0, destroyed = 0, fills = 0, videos = 0;

    bool has(const std::string& s) const {
        for (auto& t : texts) if (t == s) return true;
        return false;
    }
    bool has_part(const std::string& s) const {
        for (auto& t : texts) if (t.find(s) != std::string::npos) return true;
        return false;
    }
    void clear(ui::Color) override { texts.clear(); }
    void fill_rect(ui::Rect, ui::Color) override { ++fills; }
    void stroke_rect(ui::Rect, ui::Color, int) override {}
    void fill_round_rect(ui::Rect, int, ui::Color) override { ++fills; }
    void fill_gradient(ui::Rect, ui::Color, ui::Color) override { ++fills; }
    void draw_text(std::string_view t, int, int, int, ui::Color, ui::Align, int) override { texts.emplace_back(t); }
    int text_width(std::string_view t, int px) override { return static_cast<int>(t.size()) * px / 2; }
    int create_texture(const uint8_t* d, size_t n) override { if (!d || n == 0) return 0; ++created; return next_id++; }
    void draw_texture(int, ui::Rect) override {}
    void destroy_texture(int) override { ++destroyed; }
    void draw_video(const uint8_t*, int, int, int, ui::Rect rc) override { ++videos;last_video=rc; }
    void present() override {}
};
