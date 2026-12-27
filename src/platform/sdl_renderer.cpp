#include "platform/sdl_renderer.h"
#include "platform/system_font.h"
#include "ui/saver_animation.h"

#include <SDL.h>
#include <SDL_image.h>
#include <SDL_ttf.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <stdexcept>
#include <vector>
#include <mutex>
#include <limits>
#ifndef _WIN32
#include <dlfcn.h>
#endif

namespace platform {

namespace {
SDL_Color to_sdl(ui::Color c) { return SDL_Color{c.r, c.g, c.b, c.a}; }
constexpr size_t kTextCacheMax = 512;
// Raw geometry avoids a new mandatory SDL symbol on older webOS firmware.
using GeometryRaw = int (SDLCALL *)(SDL_Renderer*,SDL_Texture*,const float*,int,
    const SDL_Color*,int,const float*,int,int,const void*,int,int);
GeometryRaw geometry_raw(){
#ifdef _WIN32
#if SDL_VERSION_ATLEAST(2,0,18)
    return &SDL_RenderGeometryRaw;
#else
    return nullptr;
#endif
#else
    static const auto fn=reinterpret_cast<GeometryRaw>(dlsym(RTLD_DEFAULT,"SDL_RenderGeometryRaw"));
    return fn;
#endif
}
}  // namespace

std::string SdlRenderer::find_font() {
    if (const char* e = std::getenv("WEBZY_FONT"); e && *e) return e;
#ifdef _WIN32
    if(const char* root=std::getenv("WINDIR")){
        for(const auto* name:{"segoeui.ttf","arial.ttf","tahoma.ttf"}){
            auto path=std::filesystem::path(root)/"Fonts"/name;if(std::filesystem::is_regular_file(path))return path.string();
        }
    }
    if(char* base=SDL_GetBasePath()){
        auto path=std::filesystem::path(base)/"appfont.ttf";SDL_free(base);if(std::filesystem::is_regular_file(path))return path.string();
    }
#endif
    static const char* candidates[] = {
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf",
        "/usr/share/fonts/truetype/ubuntu/Ubuntu-R.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
        "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
        "/usr/share/fonts/TTF/DejaVuSans.ttf",
    };
    for (const char* c : candidates)
        if (std::filesystem::exists(c)) return c;
    return {};
}

SdlRenderer::SdlRenderer(SDL_Renderer* r, const std::string& font_path) : r_(r), font_path_(font_path) {
    font_paths_.push_back(font_path_);
#ifdef _WIN32
    if(const char* root=std::getenv("WINDIR"))for(const auto* name:{"arial.ttf","tahoma.ttf","seguisym.ttf","msyh.ttc","msgothic.ttc","malgun.ttf","simsun.ttc","mingliu.ttc","nirmala.ttf","leelawui.ttf","times.ttf","consola.ttf"}){
        auto path=(std::filesystem::path(root)/"Fonts"/name).string();
        if(std::filesystem::is_regular_file(path)&&path!=font_path_){if(std::string_view(name)=="times.ttf")subtitle_faces_[1]=font_paths_.size();if(std::string_view(name)=="consola.ttf")subtitle_faces_[2]=font_paths_.size();font_paths_.push_back(path);}
    }
#endif
    const auto parent=std::filesystem::path(font_path_).parent_path();
    const char* names[]={"NotoSansCJK-Regular.ttc","NotoSansArabic-Regular.ttf","NotoSansHebrew-Regular.ttf","NotoSansDevanagari-Regular.ttf","NotoSansThai-Regular.ttf","NotoSansBengali-Regular.ttf","NotoSansTamil-Regular.ttf","NotoSansGeorgian-Regular.ttf","NotoSansArmenian-Regular.ttf","NotoSans-Regular.ttf","NotoSansTelugu-Regular.ttf","NotoSansKannada-Regular.ttf","NotoSansMalayalam-Regular.ttf","NotoSansGujarati-Regular.ttf","NotoSansGurmukhi-Regular.ttf","NotoSansSinhala-Regular.ttf","NotoSansMyanmar-Regular.ttf","NotoSansKhmer-Regular.ttf","NotoSansLao-Regular.ttf","NotoSansEthiopic-Regular.ttf"};
    for(const auto* name:names)for(const auto& root:{parent,std::filesystem::path("/usr/share/fonts/truetype/noto"),std::filesystem::path("/usr/share/fonts/opentype/noto")}){
        auto path=(root/name).string();if(std::filesystem::is_regular_file(path)&&std::find(font_paths_.begin(),font_paths_.end(),path)==font_paths_.end()){font_paths_.push_back(path);break;}
    }
    // Optional locally installed / packaged faces. Do not fetch fonts or replace the UI face.
    for(int family=1;family<=2;++family){
        const char* name=family==1?"DejaVuSerif.ttf":"DejaVuSansMono.ttf";
        for(const auto& root:{parent,std::filesystem::path("/usr/share/fonts/truetype/dejavu"),std::filesystem::path("/usr/share/fonts/TTF")}){
            auto path=(root/name).string();if(!std::filesystem::is_regular_file(path))continue;
            auto it=std::find(font_paths_.begin(),font_paths_.end(),path);
            if(it==font_paths_.end()){subtitle_faces_[family]=font_paths_.size();font_paths_.push_back(path);}else subtitle_faces_[family]=size_t(it-font_paths_.begin());
            break;
        }
    }
    refresh_density();
    if (!font(32)) throw std::runtime_error("cannot open font '" + font_path + "' (" + TTF_GetError() + ")");
}

SdlRenderer::~SdlRenderer() {
    for (auto& kv : text_cache_) SDL_DestroyTexture(kv.second.tex);
    for (auto& kv : textures_) SDL_DestroyTexture(kv.second);
    for (auto& kv : fonts_) if(kv.second)TTF_CloseFont(kv.second);
    for (auto& entry : gradients_) SDL_DestroyTexture(entry.second);
    if (saver_gradient_) SDL_DestroyTexture(saver_gradient_);
    if (video_) SDL_DestroyTexture(video_);
    if (subtitle_overlay_) SDL_DestroyTexture(subtitle_overlay_);
}

void SdlRenderer::clear_cached_rendering() {
    for(auto& kv:text_cache_)SDL_DestroyTexture(kv.second.tex);
    text_cache_.clear();width_cache_.clear();fit_cache_.clear();
    for (auto& entry : gradients_) SDL_DestroyTexture(entry.second);
    gradients_.clear();
    if(saver_gradient_){SDL_DestroyTexture(saver_gradient_);saver_gradient_=nullptr;}
    saver_gradient_unavailable_=false;saver_geometry_rejected_=false;
    if(video_)SDL_DestroyTexture(video_);
    if(subtitle_overlay_)SDL_DestroyTexture(subtitle_overlay_);
    video_=nullptr;subtitle_overlay_=nullptr;
    video_w_=video_h_=subtitle_w_=subtitle_h_=0;
}
void SdlRenderer::refresh_density() {
    int w=0,h=0;
    if(SDL_GetRendererOutputSize(r_,&w,&h)!=0 || w<=0 || h<=0) return;
    const double next=std::clamp(std::round(std::min(double(w)/ui::kScreenW,double(h)/ui::kScreenH)*8)/8,0.75,3.0);
    if(next==density_) return;
    for(auto& kv:text_cache_) SDL_DestroyTexture(kv.second.tex);
    text_cache_.clear();width_cache_.clear();fit_cache_.clear();
    for(auto& kv:fonts_) if(kv.second)TTF_CloseFont(kv.second);
    fonts_.clear(); density_=next;
}

TTF_Font* SdlRenderer::font(int px,size_t face) {
    const auto key=std::make_pair(px*2+int(text_bold_),face);
    auto it=fonts_.find(key);if(it!=fonts_.end())return it->second;
    if(face>=font_paths_.size())return nullptr;
    auto* f=TTF_OpenFontIndex(font_paths_[face].c_str(),std::max(1,int(std::lround(px*density_))),font_indices_.count(face)?font_indices_.at(face):0);
    if(f&&text_bold_)TTF_SetFontStyle(f,TTF_STYLE_BOLD);
    fonts_[key]=f;return f;
}
void SdlRenderer::set_text_style(int family,bool bold){
    preferred_face_=subtitle_faces_[std::clamp(family,0,2)];text_bold_=bold;
}
std::vector<SdlRenderer::FontRun> SdlRenderer::font_runs(std::string_view text,int px){
    struct Unit{size_t begin,end;uint32_t cp;};std::vector<Unit> units;
    for(size_t i=0;i<text.size();){size_t begin=i;unsigned c=static_cast<unsigned char>(text[i++]);uint32_t cp=c;int n=0;
        if(c>=0xc2&&c<=0xdf){cp=c&31;n=1;}else if(c>=0xe0&&c<=0xef){cp=c&15;n=2;}else if(c>=0xf0&&c<=0xf4){cp=c&7;n=3;}
        for(int j=0;j<n&&i<text.size();++j){unsigned next=static_cast<unsigned char>(text[i]);if((next&0xc0)!=0x80)break;cp=(cp<<6)|(next&63);++i;}units.push_back({begin,i,cp});}
#ifdef _WIN32
    auto supports=[](TTF_Font* f,uint32_t cp){return f&&TTF_GlyphIsProvided32(f,cp)!=0;};
#else
    using Glyph32=int(*)(TTF_Font*,uint32_t);static auto glyph32=reinterpret_cast<Glyph32>(dlsym(RTLD_DEFAULT,"TTF_GlyphIsProvided32"));
    auto supports=[&](TTF_Font* f,uint32_t cp){return f&&(glyph32?glyph32(f,cp)!=0:cp<=0xffff&&TTF_GlyphIsProvided(f,static_cast<Uint16>(cp))!=0);};
 #endif
    // Resolve missing glyphs once, then include the discovered faces in normal run shaping.
    for(const auto& u:units){
        bool found=false;for(size_t i=0;i<font_paths_.size();++i)if(supports(font(px,i),u.cp)){found=true;break;}
        if(found||!queried_glyphs_.insert(u.cp).second)continue;
        auto match=system_font(u.cp);if(match.path.empty())continue;
        size_t i=0;for(;i<font_paths_.size();++i)if(font_paths_[i]==match.path&&(font_indices_.count(i)?font_indices_.at(i):0)==match.index)break;
        if(i==font_paths_.size()){font_paths_.push_back(match.path);font_indices_[i]=match.index;}
    }
    // Prefer the selected subtitle face, then a single fallback face for shaping.
    if(auto* f=font(px,preferred_face_);f&&std::all_of(units.begin(),units.end(),[&](const Unit& u){return supports(f,u.cp);}))return {{f,std::string(text)}};
    for(size_t i=0;i<font_paths_.size();++i){auto* f=font(px,i);if(f&&std::all_of(units.begin(),units.end(),[&](const Unit& u){return supports(f,u.cp);}))return {{f,std::string(text)}};}
    std::vector<FontRun> out;auto* primary=font(px,preferred_face_);if(!primary)primary=font(px);
    for(auto u:units){auto* f=primary;if(!supports(f,u.cp)){for(size_t i=0;i<font_paths_.size();++i){auto* candidate=font(px,i);if(supports(candidate,u.cp)){f=candidate;break;}}}
        if(!f)continue;
        if(out.empty()||out.back().face!=f)out.push_back({f,{}});
        out.back().text.append(text.substr(u.begin,u.end-u.begin));}
    return out;
}

void SdlRenderer::clear(ui::Color c) {
    refresh_density();
    SDL_SetRenderDrawColor(r_, c.r, c.g, c.b, c.a);
    SDL_RenderClear(r_);
}

void SdlRenderer::set_clip(const ui::Rect* rect) {
    if (!rect) { SDL_RenderSetClipRect(r_, nullptr); return; }
    const SDL_Rect clip{rect->x, rect->y, rect->w, rect->h};
    SDL_RenderSetClipRect(r_, &clip);
}

void SdlRenderer::fill_rect(ui::Rect rc, ui::Color c) {
    SDL_SetRenderDrawBlendMode(r_, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(r_, c.r, c.g, c.b, c.a);
    SDL_Rect sr{rc.x, rc.y, rc.w, rc.h};
    SDL_RenderFillRect(r_, &sr);
}

void SdlRenderer::stroke_rect(ui::Rect rc, ui::Color c, int t) {
    fill_rect({rc.x, rc.y, rc.w, t}, c);
    fill_rect({rc.x, rc.y + rc.h - t, rc.w, t}, c);
    fill_rect({rc.x, rc.y, t, rc.h}, c);
    fill_rect({rc.x + rc.w - t, rc.y, t, rc.h}, c);
}

// Rounded corners drawn as one horizontal span per row (no extra libraries needed).
void SdlRenderer::fill_round_rect(ui::Rect rc, int radius, ui::Color c) {
    radius = std::min({radius, rc.w / 2, rc.h / 2});
    if (radius <= 0) { fill_rect(rc, c); return; }
    std::vector<SDL_Rect> spans;spans.reserve(1+radius*2);
    if(rc.h>2*radius)spans.push_back({rc.x,rc.y+radius,rc.w,rc.h-2*radius});
    for (int i = 0; i < radius; ++i) {
        const double dy = radius - i - 0.5;
        const int inset = radius - static_cast<int>(std::sqrt(static_cast<double>(radius) * radius - dy * dy) + 0.5);
        spans.push_back({rc.x+inset,rc.y+i,rc.w-2*inset,1});
        spans.push_back({rc.x+inset,rc.y+rc.h-1-i,rc.w-2*inset,1});
    }
    SDL_SetRenderDrawBlendMode(r_,SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(r_,c.r,c.g,c.b,c.a);
    SDL_RenderFillRects(r_,spans.data(),int(spans.size()));
}

void SdlRenderer::fill_gradient(ui::Rect rc, ui::Color top, ui::Color bottom, bool horizontal) {
    if(rc.w<=0 || rc.h<=0)return;
    // The animated caption uses a black-to-transparent gradient. One cached
    // alpha ramp replaces dozens of tiny SDL calls on each animation frame.
    if(!horizontal&&top.r==0&&top.g==0&&top.b==0&&bottom.r==0&&bottom.g==0&&bottom.b==0&&(!top.a||!bottom.a)){
        const auto opacity=std::max(top.a,bottom.a);
        if(!opacity)return;
        if(!saver_gradient_&&!saver_gradient_unavailable_){
            if(auto* surface=SDL_CreateRGBSurfaceWithFormat(0,1,256,32,SDL_PIXELFORMAT_RGBA32)){
                for(int y=0;y<256;++y){const SDL_Rect row{0,y,1,1};SDL_FillRect(surface,&row,SDL_MapRGBA(surface->format,0,0,0,static_cast<Uint8>(255-y)));}
                saver_gradient_=SDL_CreateTextureFromSurface(r_,surface);SDL_FreeSurface(surface);
                if(saver_gradient_&&SDL_SetTextureBlendMode(saver_gradient_,SDL_BLENDMODE_BLEND)!=0){SDL_DestroyTexture(saver_gradient_);saver_gradient_=nullptr;}
            }
            saver_gradient_unavailable_=!saver_gradient_;
        }
        if(saver_gradient_&&!saver_gradient_unavailable_){
            const SDL_Rect dst{rc.x,rc.y,rc.w,rc.h};
            if(SDL_SetTextureAlphaMod(saver_gradient_,opacity)==0&&SDL_RenderCopyEx(r_,saver_gradient_,nullptr,&dst,0.0,nullptr,top.a?SDL_FLIP_NONE:SDL_FLIP_VERTICAL)==0)return;
            saver_gradient_unavailable_=true;
        }
    }
    // Scale one continuous ramp. SDL software rendering can leave a one-pixel
    // gap between individually scaled strips at fractional display scales.
    auto sample=[&](double t){
        auto mix=[&](uint8_t a,uint8_t b){return static_cast<uint8_t>(a+(b-a)*t);};
        return ui::Color{mix(top.r,bottom.r),mix(top.g,bottom.g),mix(top.b,bottom.b),mix(top.a,bottom.a)};
    };
    const std::array<uint8_t,9> key{top.r,top.g,top.b,top.a,bottom.r,bottom.g,bottom.b,bottom.a,uint8_t(horizontal)};
    auto it=gradients_.find(key);
    if(it==gradients_.end() && gradients_.size()<16) {
        if(auto* surface=SDL_CreateRGBSurfaceWithFormat(0,horizontal?256:1,horizontal?1:256,32,SDL_PIXELFORMAT_RGBA32)){
            for(int i=0;i<256;++i){
                const auto c=sample(i/255.);
                const SDL_Rect pixel{horizontal?i:0,horizontal?0:i,1,1};
                SDL_FillRect(surface,&pixel,SDL_MapRGBA(surface->format,c.r,c.g,c.b,c.a));
            }
            auto* ramp=SDL_CreateTextureFromSurface(r_,surface);
            SDL_FreeSurface(surface);
            if(ramp){
                if(SDL_SetTextureBlendMode(ramp,SDL_BLENDMODE_BLEND)==0)it=gradients_.emplace(key,ramp).first;
                else SDL_DestroyTexture(ramp);
            }
        }
    }
    const SDL_Rect dst{rc.x,rc.y,rc.w,rc.h};
    if(it!=gradients_.end() && SDL_RenderCopy(r_,it->second,nullptr,&dst)==0)return;
    const int length=horizontal?rc.w:rc.h;
    for(int i=0;i<length;i+=4){
        const int size=std::min(4,length-i);
        fill_rect(horizontal?ui::Rect{rc.x+i,rc.y,size,rc.h}:ui::Rect{rc.x,rc.y+i,rc.w,size},
                  sample(double(i)/std::max(1,length-1)));
    }
}

int SdlRenderer::text_width(std::string_view text, int px) {
    TTF_Font* f = font(px);
    if (!f || text.empty()) return 0;
    auto key=std::to_string(preferred_face_)+"|"+std::to_string(text_bold_)+"|"+std::to_string(px)+"|"+std::string(text);
    if(auto found=width_cache_.find(key);found!=width_cache_.end())return found->second;
    int w=0;for(auto& run:font_runs(text,px)){int rw=0,rh=0;if(TTF_SizeUTF8(run.face,run.text.c_str(),&rw,&rh)==0)w+=rw;}
    if(width_cache_.size()>=4096)width_cache_.clear();
    return width_cache_.emplace(std::move(key),int(std::ceil(w/density_))).first->second;
}

// Cuts at a UTF-8 boundary and appends "..." until the text fits max_w.
std::string SdlRenderer::fit(std::string_view text, int px, int max_w) {
    std::string s(text);
    if(max_w<=0)return s;
    auto key=std::to_string(preferred_face_)+"|"+std::to_string(text_bold_)+"|"+std::to_string(px)+"|"+std::to_string(max_w)+"|"+s;
    if(auto found=fit_cache_.find(key);found!=fit_cache_.end())return found->second;
    if(text_width(s,px)>max_w){
        std::vector<size_t> boundaries{0};
        for(size_t i=1;i<s.size();++i)if((static_cast<unsigned char>(s[i])&0xc0)!=0x80)boundaries.push_back(i);
        boundaries.push_back(s.size());
        size_t low=0,high=boundaries.size()-1;
        while(low<high){size_t mid=(low+high+1)/2;if(text_width(s.substr(0,boundaries[mid])+"...",px)<=max_w)low=mid;else high=mid-1;}
        s=s.substr(0,boundaries[low])+"...";
    }
    if(fit_cache_.size()>=4096)fit_cache_.clear();
    return fit_cache_.emplace(std::move(key),std::move(s)).first->second;
}

void SdlRenderer::draw_text(std::string_view text, int x, int y, int px, ui::Color c, ui::Align a, int max_w) {
    if (text.empty() || c.a==0) return;
    // Cache opaque glyphs, not a separate texture for every animation alpha.
    const uint8_t opacity=c.a;
    c.a=255;
    TTF_Font* f = font(px);
    if (!f) return;
    const std::string shown = fit(text, px, max_w);
    const std::string key = std::to_string(preferred_face_)+"|"+std::to_string(text_bold_)+"|"+std::to_string(px) + '|' + std::to_string(c.r) + ',' + std::to_string(c.g) + ',' +
                            std::to_string(c.b) + ',' + std::to_string(c.a) + '|' + shown;
    auto it = text_cache_.find(key);
    if (it == text_cache_.end()) {
        if (text_cache_.size() >= kTextCacheMax) {  // drop the least recently used half
            for (auto* tex : internal::evict_text_cache(text_cache_))
                SDL_DestroyTexture(tex);
        }
        auto runs=font_runs(shown,px);SDL_Surface* surf=nullptr;
        if(runs.size()==1)surf=TTF_RenderUTF8_Blended(runs[0].face,runs[0].text.c_str(),to_sdl(c));
        else if(!runs.empty()){
            struct Piece{SDL_Surface* image;int ascent;};std::vector<Piece> pieces;int w=0,ascent=0,descent=0;
            for(auto& run:runs){auto* image=TTF_RenderUTF8_Blended(run.face,run.text.c_str(),to_sdl(c));if(!image)continue;int a=TTF_FontAscent(run.face);pieces.push_back({image,a});w+=image->w;ascent=std::max(ascent,a);descent=std::max(descent,image->h-a);}
            if(w>0&&w<=16384&&ascent+descent>0){surf=SDL_CreateRGBSurfaceWithFormat(0,w,ascent+descent,32,SDL_PIXELFORMAT_RGBA32);if(surf){SDL_FillRect(surf,nullptr,SDL_MapRGBA(surf->format,0,0,0,0));int x=0;for(auto& piece:pieces){SDL_Rect dst{x,ascent-piece.ascent,0,0};SDL_SetSurfaceBlendMode(piece.image,SDL_BLENDMODE_NONE);SDL_BlitSurface(piece.image,nullptr,surf,&dst);x+=piece.image->w;}}}
            for(auto& piece:pieces)SDL_FreeSurface(piece.image);
        }
        if (!surf) return;
        TextTex tt;
        tt.tex = SDL_CreateTextureFromSurface(r_, surf);
        tt.w = int(std::ceil(surf->w/density_));
        tt.h = int(std::ceil(surf->h/density_));
        SDL_FreeSurface(surf);
        if (!tt.tex) return;
        SDL_SetTextureBlendMode(tt.tex, SDL_BLENDMODE_BLEND);
        it = text_cache_.emplace(key, tt).first;
    }
    it->second.used = ++clock_;
    int dx = x;
    if (a == ui::Align::Center) dx = x - it->second.w / 2;
    else if (a == ui::Align::Right) dx = x - it->second.w;
    SDL_Rect dst{dx, y, it->second.w, it->second.h};
    SDL_SetTextureAlphaMod(it->second.tex,opacity);
    SDL_RenderCopy(r_, it->second.tex, nullptr, &dst);
}

void SdlRenderer::draw_marquee(std::string_view text, ui::Rect rc, int px, ui::Color c, int offset) {
    SDL_Rect previous{}; SDL_RenderGetClipRect(r_,&previous);
    const bool clipped=SDL_RenderIsClipEnabled(r_)==SDL_TRUE;
    SDL_Rect clip{rc.x,rc.y,rc.w,rc.h};
    if(clipped){SDL_Rect intersection{};if(!SDL_IntersectRect(&previous,&clip,&intersection))return;clip=intersection;}
    SDL_RenderSetClipRect(r_,&clip);
    draw_text(text,rc.x-offset,rc.y,px,c,ui::Align::Left,0);
    SDL_RenderSetClipRect(r_,clipped?&previous:nullptr);
}

int SdlRenderer::create_texture(const uint8_t* data, size_t size) { return create_texture_sized(data,size,1600); }
SdlRenderer::ImageDecoder SdlRenderer::image_decoder() const {
    return [](const uint8_t* data,size_t size,int max_side)->PreparedImage{
        // Serialize SDL_image decoding for builds with older codec libraries. No GPU calls here.
        static std::mutex decoder_mutex;
        std::lock_guard lock(decoder_mutex);
        if(!data||!size||size>size_t(std::numeric_limits<int>::max()))return {};
        SDL_RWops* rw=SDL_RWFromConstMem(data,int(size));if(!rw)return {};
        auto image=std::shared_ptr<SDL_Surface>(IMG_Load_RW(rw,1),SDL_FreeSurface);
        if(!image||image->w<=0||image->h<=0)return {};
        const int longest=std::max(image->w,image->h);max_side=std::clamp(max_side,64,1600);
        if(longest<=max_side)return image;
        int w=std::max(1,int(int64_t(image->w)*max_side/longest)),h=std::max(1,int(int64_t(image->h)*max_side/longest));
        auto scaled=std::shared_ptr<SDL_Surface>(SDL_CreateRGBSurfaceWithFormat(0,w,h,32,SDL_PIXELFORMAT_RGBA32),SDL_FreeSurface);
        if(!scaled)return {};
        auto converted=std::shared_ptr<SDL_Surface>(SDL_ConvertSurfaceFormat(image.get(),SDL_PIXELFORMAT_RGBA32,0),SDL_FreeSurface);
        if(!converted)return {};
        SDL_SetSurfaceBlendMode(converted.get(),SDL_BLENDMODE_NONE);
        if(SDL_BlitScaled(converted.get(),nullptr,scaled.get(),nullptr)!=0)return {};
        return scaled;
    };
}
int SdlRenderer::create_texture_sized(const uint8_t* data,size_t size,int max_side){return upload_image(image_decoder()(data,size,max_side));}
int SdlRenderer::upload_image(const PreparedImage& image){
    if(!image)return 0;
    SDL_Texture* t=SDL_CreateTextureFromSurface(r_,static_cast<SDL_Surface*>(image.get()));
    if(!t)return 0;
    const int id = next_id_++;
    textures_[id] = t;
    return id;
}

void SdlRenderer::draw_texture(int id, ui::Rect dst) {
    auto it = textures_.find(id);
    if (it == textures_.end()) return;
    SDL_Rect d{dst.x, dst.y, dst.w, dst.h};
    SDL_RenderCopy(r_, it->second, nullptr, &d);
}

void SdlRenderer::draw_texture_cover(int id, ui::Rect dst) {
    auto it=textures_.find(id);int w=0,h=0;
    if(it==textures_.end()||dst.w<=0||dst.h<=0||SDL_QueryTexture(it->second,nullptr,nullptr,&w,&h)!=0||w<=0||h<=0)return;
    SDL_Rect src{0,0,w,h};
    if(int64_t(w)*dst.h>int64_t(h)*dst.w){src.w=std::max(1,int(int64_t(h)*dst.w/dst.h));src.x=(w-src.w)/2;}
    else{src.h=std::max(1,int(int64_t(w)*dst.h/dst.w));src.y=(h-src.h)/2;}
    SDL_Rect d{dst.x,dst.y,dst.w,dst.h};SDL_RenderCopy(r_,it->second,&src,&d);
}

void SdlRenderer::draw_texture_cover_zoom(int id,ui::Rect dst,double zoom){
    auto it=textures_.find(id);int w=0,h=0;
    if(it==textures_.end()||SDL_QueryTexture(it->second,nullptr,nullptr,&w,&h)!=0)return;
    const auto crop=ui::saver::artwork_fractional_crop(w,h,dst,zoom);
    if(crop.w<=0||crop.h<=0)return;
    auto* texture=it->second;
    if(const auto geometry=saver_geometry_rejected_?nullptr:geometry_raw()){
        const float left=static_cast<float>(crop.x/w),right=static_cast<float>((crop.x+crop.w)/w);
        const float top=static_cast<float>(crop.y/h),bottom=static_cast<float>((crop.y+crop.h)/h);
        const float x=static_cast<float>(dst.x),y=static_cast<float>(dst.y);
        const float x2=x+dst.w,y2=y+dst.h;
        const float xy[]{x,y,x2,y,x2,y2,x,y2};
        const float uv[]{left,top,right,top,right,bottom,left,bottom};
        const SDL_Color colors[]{{255,255,255,255},{255,255,255,255},{255,255,255,255},{255,255,255,255}};
        const int indices[]{0,1,2,0,2,3};
        if(geometry(r_,texture,xy,2*static_cast<int>(sizeof(float)),colors,sizeof(SDL_Color),uv,2*static_cast<int>(sizeof(float)),4,indices,6,sizeof(int))==0)return;
        saver_geometry_rejected_=true;
        SDL_Log("Screensaver: fractional SDL geometry rejected; using interpolated crop fallback");
    }
    // SDL 2.0.8-era firmware has no geometry API. Interpolate between two
    // symmetric crops using its existing accelerated texture alpha blending.
    const auto blend=ui::saver::artwork_crop_blend(w,h,dst,zoom);
    const SDL_Rect first{blend.first.x,blend.first.y,blend.first.w,blend.first.h};
    const SDL_Rect second{blend.second.x,blend.second.y,blend.second.w,blend.second.h};
    const SDL_Rect d{dst.x,dst.y,dst.w,dst.h};
    if(SDL_RenderCopy(r_,texture,&first,&d)!=0)return;
    const auto fraction=static_cast<Uint8>(std::lround(255.0*blend.fraction));
    if(!fraction||(first.x==second.x&&first.y==second.y&&first.w==second.w&&first.h==second.h))return;
    SDL_BlendMode previous_mode{};Uint8 previous_alpha=255;
    if(SDL_GetTextureBlendMode(texture,&previous_mode)!=0||SDL_GetTextureAlphaMod(texture,&previous_alpha)!=0)return;
    if(SDL_SetTextureBlendMode(texture,SDL_BLENDMODE_BLEND)==0&&SDL_SetTextureAlphaMod(texture,static_cast<Uint8>((unsigned(previous_alpha)*fraction+127)/255))==0)
        SDL_RenderCopy(r_,texture,&second,&d);
    SDL_SetTextureAlphaMod(texture,previous_alpha);
    SDL_SetTextureBlendMode(texture,previous_mode);
}

void SdlRenderer::draw_texture_rounded(int id,ui::Rect dst,int radius){
    radius=std::clamp(radius,0,std::min(dst.w,dst.h)/2);if(!radius){draw_texture_cover(id,dst);return;}
    SDL_Rect prev{};SDL_RenderGetClipRect(r_,&prev);bool clipped=SDL_RenderIsClipEnabled(r_)==SDL_TRUE;
    auto strip=[&](int x,int y,int w,int h){if(w<=0||h<=0)return;SDL_Rect rc{x,y,w,h};if(clipped){SDL_Rect intersection{};if(!SDL_IntersectRect(&prev,&rc,&intersection))return;rc=intersection;}SDL_RenderSetClipRect(r_,&rc);draw_texture_cover(id,dst);};
    strip(dst.x,dst.y+radius,dst.w,dst.h-2*radius);
    for(int j=0;j<radius;++j){int inset=radius-int(std::sqrt(double(radius*radius-(radius-j-1)*(radius-j-1))));strip(dst.x+inset,dst.y+j,dst.w-2*inset,1);strip(dst.x+inset,dst.y+dst.h-j-1,dst.w-2*inset,1);}
    SDL_RenderSetClipRect(r_,clipped?&prev:nullptr);
}
size_t SdlRenderer::texture_bytes(int id) const {
    auto it=textures_.find(id);int w=0,h=0;
    if(it==textures_.end() || SDL_QueryTexture(it->second,nullptr,nullptr,&w,&h)!=0 || w<=0 || h<=0)return 0;
    return size_t(w)*size_t(h)*4; // conservative RGBA storage estimate
}

void SdlRenderer::destroy_texture(int id) {
    auto it = textures_.find(id);
    if (it == textures_.end()) return;
    SDL_DestroyTexture(it->second);
    textures_.erase(it);
}

void SdlRenderer::draw_video(const uint8_t* rgba, int w, int h, int stride, ui::Rect dst) {
    if (!rgba || w <= 0 || h <= 0) return;
    if (!video_ || video_w_ != w || video_h_ != h) {
        if (video_) SDL_DestroyTexture(video_);
        video_ = SDL_CreateTexture(r_, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STREAMING, w, h);
        video_w_ = w;
        video_h_ = h;
        if (!video_) return;
        SDL_SetTextureBlendMode(video_, SDL_BLENDMODE_NONE);  // mpv's "rgb0" has no alpha
    }
    SDL_UpdateTexture(video_, nullptr, rgba, stride);
    SDL_Rect d{dst.x, dst.y, dst.w, dst.h};
    SDL_RenderCopy(r_, video_, nullptr, &d);
}

void SdlRenderer::draw_bitmap_overlay(const uint8_t* rgba,int w,int h,ui::Rect dst){
    if(!rgba||w<=0||h<=0||dst.w<=0||dst.h<=0)return;
    if(!subtitle_overlay_||subtitle_w_!=w||subtitle_h_!=h){
        if(subtitle_overlay_)SDL_DestroyTexture(subtitle_overlay_);
        subtitle_overlay_=SDL_CreateTexture(r_,SDL_PIXELFORMAT_RGBA32,SDL_TEXTUREACCESS_STREAMING,w,h);subtitle_w_=w;subtitle_h_=h;
        if(!subtitle_overlay_)return;
        SDL_SetTextureBlendMode(subtitle_overlay_,SDL_BLENDMODE_BLEND);
    }
    if(SDL_UpdateTexture(subtitle_overlay_,nullptr,rgba,w*4)!=0)return;
    SDL_Rect d{dst.x,dst.y,dst.w,dst.h};SDL_RenderCopy(r_,subtitle_overlay_,nullptr,&d);
}
void SdlRenderer::present() { SDL_RenderPresent(r_); }

}  // namespace platform
