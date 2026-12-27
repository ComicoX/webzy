// IRenderer on SDL2 (+ SDL_ttf for text, SDL_image for posters). Desktop and, later, the TV:
// the TV ships libSDL2, libSDL2_ttf and libSDL2_image. Main thread only.
#pragma once
#include <map>
#include <array>
#include <string>
#include <unordered_map>
#include <vector>
#include <unordered_set>

#include "ui/renderer.h"
#include "platform/internal_containers.h"

struct SDL_Renderer;
struct SDL_Texture;
#include <SDL_ttf.h>

namespace platform {

class SdlRenderer final : public ui::IRenderer {
public:
    // font_path: a TTF file. Throws std::runtime_error if it cannot be opened.
    SdlRenderer(SDL_Renderer* r, const std::string& font_path);
    ~SdlRenderer() override;

    void clear(ui::Color c) override;
    void set_clip(const ui::Rect* rect) override;
    void fill_rect(ui::Rect r, ui::Color c) override;
    void stroke_rect(ui::Rect r, ui::Color c, int thickness) override;
    void fill_round_rect(ui::Rect r, int radius, ui::Color c) override;
    void fill_gradient(ui::Rect r, ui::Color from, ui::Color to, bool horizontal=false) override;
    void draw_text(std::string_view text, int x, int y, int px, ui::Color c, ui::Align a, int max_w) override;
    void draw_marquee(std::string_view text, ui::Rect rc, int px, ui::Color c, int offset) override;
    int text_width(std::string_view text, int px) override;
    void set_text_style(int family,bool bold) override;
    int create_texture(const uint8_t* data, size_t size) override;
    int create_texture_sized(const uint8_t* data,size_t size,int max_side) override;
    ImageDecoder image_decoder() const override;
    int upload_image(const PreparedImage&) override;
    void draw_texture(int id, ui::Rect dst) override;
    void draw_texture_cover(int id, ui::Rect dst) override;
    void draw_texture_cover_zoom(int id, ui::Rect dst, double zoom) override;
    void draw_texture_rounded(int id, ui::Rect dst, int radius) override;
    size_t texture_bytes(int id) const override;
    void destroy_texture(int id) override;
    void draw_video(const uint8_t* rgba, int w, int h, int stride, ui::Rect dst) override;
    void draw_bitmap_overlay(const uint8_t* rgba,int w,int h,ui::Rect dst) override;
    void present() override;
    void clear_cached_rendering() override;

    static std::string find_font();  // $WEBZY_FONT, else a common system font; empty if none

private:
    using TextTex = internal::TextTex;
    TTF_Font* font(int px, size_t face=0);
    struct FontRun { TTF_Font* face; std::string text; };
    std::vector<FontRun> font_runs(std::string_view text,int px);
    void refresh_density();
    double density_ = 1.0;
    std::string fit(std::string_view text, int px, int max_w);
    SDL_Renderer* r_;
    std::string font_path_;
    std::map<std::pair<int,size_t>, TTF_Font*> fonts_;
    std::vector<std::string> font_paths_;
    std::array<size_t,3> subtitle_faces_{{0,0,0}};
    size_t preferred_face_=0;
    bool text_bold_=false;
    std::map<size_t,long> font_indices_;
    std::unordered_set<uint32_t> queried_glyphs_;
    internal::TextCache text_cache_;
    std::unordered_map<std::string,int> width_cache_;
    std::unordered_map<std::string,std::string> fit_cache_;
    std::unordered_map<int, SDL_Texture*> textures_;
    std::map<std::array<uint8_t,9>,SDL_Texture*> gradients_;
    SDL_Texture* saver_gradient_ = nullptr;
    bool saver_gradient_unavailable_ = false;
    bool saver_geometry_rejected_ = false;
    SDL_Texture* video_ = nullptr;
    SDL_Texture* subtitle_overlay_ = nullptr;
    int subtitle_w_=0,subtitle_h_=0;
    int video_w_ = 0, video_h_ = 0;
    int next_id_ = 1;
    uint64_t clock_ = 0;
};

}  // namespace platform
