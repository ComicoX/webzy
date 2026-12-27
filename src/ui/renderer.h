// Rendering abstraction. All UI is laid out on a fixed 1920x1080 canvas; the platform layer
// scales it to the real window. Screens only draw through this interface, so they are
// testable with a recording renderer and portable between desktop and TV.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <memory>
#include <functional>

namespace ui {

constexpr int kScreenW = 1920, kScreenH = 1080, kMargin = 80;

struct Rect { int x = 0, y = 0, w = 0, h = 0; };
struct Color { uint8_t r = 0, g = 0, b = 0, a = 255; };
enum class Align { Left, Center, Right };

class IRenderer {
public:
    virtual ~IRenderer() = default;
    virtual void clear(Color c) = 0;
    // Clip subsequent drawing to a logical-canvas rectangle; nullptr removes the clip.
    virtual void set_clip(const Rect* rect) = 0;
    virtual void fill_rect(Rect r, Color c) = 0;
    virtual void stroke_rect(Rect r, Color c, int thickness) = 0;
    virtual void fill_round_rect(Rect r, int radius, Color c) = 0;
    virtual void fill_gradient(Rect r, Color from, Color to, bool horizontal=false) = 0;
    // y is the top of the text line. If max_w > 0 the text is cut with an ellipsis to fit.
    virtual void draw_text(std::string_view text, int x, int y, int px, Color c, Align a = Align::Left, int max_w = 0) = 0;
    virtual void draw_marquee(std::string_view text, Rect rc, int px, Color c, int offset) { (void)offset; draw_text(text,rc.x,rc.y,px,c,Align::Left,rc.w); }
    // Scoped subtitle font preference; reset to default after drawing the subtitle.
    virtual void set_text_style(int /*family*/,bool /*bold*/) {}
    virtual int text_width(std::string_view text, int px) = 0;
    // Encoded image bytes (JPEG/PNG). Returns a texture id > 0, or 0 if it cannot be decoded.
    virtual int create_texture(const uint8_t* data, size_t size) = 0;
    virtual int create_texture_sized(const uint8_t* data,size_t size,int) { return create_texture(data,size); }
    // Optional standalone CPU decoder (no renderer access). Workers may decode and resize
    // images; the main thread alone uploads them. The callable must not capture renderer state.
    using PreparedImage=std::shared_ptr<void>;
    using ImageDecoder=std::function<PreparedImage(const uint8_t*,size_t,int)>;
    virtual ImageDecoder image_decoder() const {return {};}
    virtual int upload_image(const PreparedImage&) {return 0;}
    virtual void draw_texture(int id, Rect dst) = 0;
    virtual void draw_texture_cover(int id, Rect dst) { draw_texture(id,dst); }
    // Centered source zoom in a fixed destination; callers own the animation clock.
    virtual void draw_texture_cover_zoom(int id, Rect dst, double zoom) { (void)zoom; draw_texture_cover(id,dst); }
    virtual void draw_texture_rounded(int id, Rect dst, int radius) { (void)radius; draw_texture_cover(id,dst); }
    virtual size_t texture_bytes(int id) const { (void)id; return 0; }
    virtual void destroy_texture(int id) = 0;
    // Software-decoded video frame (RGBA bytes, `stride` bytes per row), scaled into dst.
    virtual void draw_video(const uint8_t* rgba, int w, int h, int stride, Rect dst) = 0;
    virtual void draw_bitmap_overlay(const uint8_t* rgba,int w,int h,Rect dst) { (void)rgba;(void)w;(void)h;(void)dst; }
    virtual void present() = 0;
    virtual void clear_cached_rendering() {}
};

}  // namespace ui
