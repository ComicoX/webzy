// SPDX-License-Identifier: GPL-3.0-or-later
#include "media/ass_overlay.h"
#include "util/log.h"
#include "../../third_party/plx-ass/include/ass.h"
#include <algorithm>
#include <cstdlib>
#include "platform/dynamic_library.h"
#include <cstring>
#include <limits>
namespace media {
namespace {
constexpr size_t max_pixels=1920u*1080u, max_script=4u*1024u*1024u, max_chunk=256u*1024u;
// The stable public libass.so.9 ASS_Image prefix. No private upstream fields are read.
// On ARM the versioned PlxAss facade instead compiles against its exact pinned headers.
struct HostImage { int w,h,stride; unsigned char* bitmap;uint32_t color;int dst_x,dst_y;HostImage* next; };
template<class T> bool sym(void* lib,T& f,const char* name){f=platform::library_symbol<T>(lib,name);return f!=nullptr;}
std::string font_path(){if(auto* p=std::getenv("WEBZY_SUBTITLE_FONT");p&&*p)return p;return "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf";}
void unpremultiply(std::vector<uint8_t>& v){for(size_t i=0;i+3<v.size();i+=4){unsigned a=v[i+3];if(!a){v[i]=v[i+1]=v[i+2]=0;continue;}for(int c=0;c<3;++c)v[i+c]=static_cast<uint8_t>(std::min(255u,(unsigned(v[i+c])*255+a/2)/a));}}
}
struct AssOverlay::Impl {
    void* lib=nullptr;bool attempted=false,private_abi=false,active=false;
    PlxAss* plx=nullptr;
    decltype(&plx_ass_abi_version) version=nullptr;
    decltype(&plx_ass_create) create=nullptr;decltype(&plx_ass_destroy) destroy=nullptr;
    decltype(&plx_ass_load) load=nullptr;decltype(&plx_ass_add_font) add_font=nullptr;
    decltype(&plx_ass_chunk) chunk=nullptr;decltype(&plx_ass_render) render=nullptr;
    decltype(&plx_ass_prune_before) prune=nullptr;
    // Public desktop ABI, loaded at runtime to avoid a new mandatory dev package.
    void* library=nullptr;void* renderer=nullptr;void* track=nullptr;
    void*(*h_library_init)()=nullptr;void(*h_library_done)(void*)=nullptr;
    void*(*h_renderer_init)(void*)=nullptr;void(*h_renderer_done)(void*)=nullptr;
    void*(*h_new_track)(void*)=nullptr;void(*h_free_track)(void*)=nullptr;
    void*(*h_read_memory)(void*,char*,size_t,char*)=nullptr;
    void(*h_process_private)(void*,char*,int)=nullptr;
    void(*h_process_chunk)(void*,char*,int,long long,long long)=nullptr;
    void(*h_set_fonts)(void*,const char*,const char*,int,const char*,int)=nullptr;
    void(*h_frame_size)(void*,int,int)=nullptr;void(*h_storage_size)(void*,int,int)=nullptr;
    void(*h_cache_limits)(void*,int,int)=nullptr;void(*h_extract_fonts)(void*,int)=nullptr;
    void(*h_add_font)(void*,const char*,const char*,int)=nullptr;
    HostImage*(*h_render)(void*,void*,long long,int*)=nullptr;
    int last_w=0,last_h=0,last_sw=0,last_sh=0;
    int64_t last_ms=-1;size_t chunks=0;
    std::shared_ptr<const webzy::SubtitleBitmap> cached;
    ~Impl(){clear();if(lib)platform::unload_library(lib);}
    void clear(){
        if(plx){destroy(plx);plx=nullptr;}
        if(track){h_free_track(track);track=nullptr;}if(renderer){h_renderer_done(renderer);renderer=nullptr;}if(library){h_library_done(library);library=nullptr;}
        active=false;cached.reset();last_w=last_h=last_sw=last_sh=0;last_ms=-1;chunks=0;
    }
    bool open(){
        if(attempted)return lib!=nullptr;
        attempted=true;
        const char* path=std::getenv("WEBZY_ASS_LIBRARY");
        if(path&&*path){
            lib=platform::load_library(path);
            if(lib&&sym(lib,version,"plx_ass_abi_version")&&version()==PLX_ASS_ABI_VERSION&&sym(lib,create,"plx_ass_create")&&sym(lib,destroy,"plx_ass_destroy")&&sym(lib,load,"plx_ass_load")&&sym(lib,add_font,"plx_ass_add_font")&&sym(lib,chunk,"plx_ass_chunk")&&sym(lib,render,"plx_ass_render")&&sym(lib,prune,"plx_ass_prune_before")){private_abi=true;WLOG_I("Styled subtitles: private libass ABI %u",version());return true;}
            if(lib){platform::unload_library(lib);lib=nullptr;}WLOG_W("Styled subtitle library unavailable or incompatible");return false; // do not mix firmware font-stack libraries on TV
        }
        #ifdef _WIN32
        lib=platform::load_library("libass-9.dll");
#else
        lib=platform::load_library("libass.so.9");
#endif
        if(!lib)return false;
        bool ok=sym(lib,h_library_init,"ass_library_init")&&sym(lib,h_library_done,"ass_library_done")&&sym(lib,h_renderer_init,"ass_renderer_init")&&sym(lib,h_renderer_done,"ass_renderer_done")&&sym(lib,h_new_track,"ass_new_track")&&sym(lib,h_free_track,"ass_free_track")&&sym(lib,h_read_memory,"ass_read_memory")&&sym(lib,h_process_private,"ass_process_codec_private")&&sym(lib,h_process_chunk,"ass_process_chunk")&&sym(lib,h_set_fonts,"ass_set_fonts")&&sym(lib,h_frame_size,"ass_set_frame_size")&&sym(lib,h_storage_size,"ass_set_storage_size")&&sym(lib,h_cache_limits,"ass_set_cache_limits")&&sym(lib,h_extract_fonts,"ass_set_extract_fonts")&&sym(lib,h_add_font,"ass_add_font")&&sym(lib,h_render,"ass_render_frame");
        if(!ok){platform::unload_library(lib);lib=nullptr;}return ok;
    }
};
AssOverlay::AssOverlay():p_(std::make_unique<Impl>()){}
AssOverlay::~AssOverlay()=default;
bool AssOverlay::available(){return p_->open();}
void AssOverlay::reset(){p_->clear();}
bool AssOverlay::loaded()const{return p_->active;}
bool AssOverlay::load(std::string_view data,bool script,const std::vector<webzy::SubtitleFont>& fonts){
    auto& p=*p_;p.clear();if(data.empty()||data.size()>max_script||!p.open())return false;
    auto font=font_path();size_t total=0;
    if(p.private_abi){
        p.plx=p.create(font.c_str());if(!p.plx)return false;
        for(const auto& f:fonts)if(!f.name.empty()&&!f.bytes.empty()&&f.bytes.size()<=32*1024*1024-total){p.add_font(p.plx,f.name.c_str(),f.bytes.data(),f.bytes.size());total+=f.bytes.size();}
        p.active=p.load(p.plx,reinterpret_cast<const uint8_t*>(data.data()),data.size(),script?1:0)==0;
    }else{
        p.library=p.h_library_init();if(!p.library)return false;p.renderer=p.h_renderer_init(p.library);if(!p.renderer){p.clear();return false;}
        p.h_extract_fonts(p.library,1);p.h_cache_limits(p.renderer,1000,24);
        for(const auto& f:fonts)if(!f.name.empty()&&!f.bytes.empty()&&f.bytes.size()<=32*1024*1024-total){p.h_add_font(p.library,f.name.c_str(),reinterpret_cast<const char*>(f.bytes.data()),static_cast<int>(f.bytes.size()));total+=f.bytes.size();}
        std::string owned(data);
        if(script)p.track=p.h_read_memory(p.library,owned.data(),owned.size(),nullptr);
        else {p.track=p.h_new_track(p.library);if(p.track)p.h_process_private(p.track,owned.data(),static_cast<int>(owned.size()));}
        if(p.track){p.h_set_fonts(p.renderer,font.c_str(),"DejaVu Sans",1,nullptr,1);p.active=true;}
    }
    if(!p.active)p.clear();
    return p.active;
}
bool AssOverlay::chunk(std::string_view data,int64_t start,int64_t duration){
    auto& p=*p_;if(!p.active||data.empty()||data.size()>max_chunk||duration<=0||duration>604800000||start< -60000||start>604800000||p.chunks>=20000)return false;
    bool ok=true;
    if(p.private_abi)ok=p.chunk(p.plx,reinterpret_cast<const uint8_t*>(data.data()),data.size(),start,duration)==0;
    else{std::string owned(data);p.h_process_chunk(p.track,owned.data(),static_cast<int>(owned.size()),start,duration);}
    if(ok){++p.chunks;p.last_ms=-1;}return ok;
}
std::shared_ptr<const webzy::SubtitleBitmap> AssOverlay::render(int64_t ms,int sw,int sh){
    auto& p=*p_;if(!p.active||ms<0||sw<=0||sh<=0||sw>8192||sh>8192)return {};
    int w=1920,h=1080;if(int64_t(sw)*h>int64_t(sh)*w)h=std::max(1,int(int64_t(w)*sh/sw));else w=std::max(1,int(int64_t(h)*sw/sh));
    bool resized=p.last_w!=w||p.last_h!=h||p.last_sw!=sw||p.last_sh!=sh;
    if(!resized&&p.last_ms==ms)return p.cached;
    p.last_w=w;p.last_h=h;p.last_sw=sw;p.last_sh=sh;p.last_ms=ms;
    auto display=std::make_shared<webzy::SubtitleBitmap>();display->canvas_w=w;display->canvas_h=h;
    if(p.private_abi){
        PlxAssFrame frame{};int changed=p.render(p.plx,ms,w,h,sw,sh,&frame);
        if(changed==0&&!resized)return p.cached;
        if(changed<0||frame.count>PLX_ASS_MAX_REGIONS||(frame.count&&!frame.regions)){p.cached.reset();return {};}
        size_t used=0;for(size_t i=0;i<frame.count;++i){const auto& r=frame.regions[i];if(!r.rgba||r.x<0||r.y<0||r.width<=0||r.height<=0||r.width>w-r.x||r.height>h-r.y)continue;
            size_t bytes=size_t(r.width)*r.height*4;if(bytes!=r.bytes||bytes>max_pixels*4-used)continue;
            webzy::SubtitleBitmapRect rect{r.x,r.y,r.width,r.height,{}};rect.rgba.assign(r.rgba,r.rgba+bytes);unpremultiply(rect.rgba);used+=bytes;display->rects.push_back(std::move(rect));}
    }else{
        if(resized){p.h_frame_size(p.renderer,w,h);p.h_storage_size(p.renderer,sw,sh);}
        int changed=0;auto* image=p.h_render(p.renderer,p.track,ms,&changed);if(!changed&&!resized)return p.cached;
        // Composite the public ASS image list in order into one bounded rectangle, then convert
        // premultiplied color to the straight alpha expected by SDL's overlay blend.
        int left=w,top=h,right=0,bottom=0;size_t count=0,work=0;
        auto valid=[&](const HostImage* r){return r->bitmap&&r->w>0&&r->h>0&&r->w<=8192&&r->h<=8192&&r->stride>=r->w&&r->dst_x>=-8192&&r->dst_x<=8192&&r->dst_y>=-8192&&r->dst_y<=8192;};
        for(auto* r=image;r&&count++<16384;r=r->next){if(!valid(r))continue;int x=std::clamp(r->dst_x,0,w),y=std::clamp(r->dst_y,0,h),xx=std::clamp(r->dst_x+r->w,0,w),yy=std::clamp(r->dst_y+r->h,0,h);if(xx<=x||yy<=y)continue;left=std::min(left,x);top=std::min(top,y);right=std::max(right,xx);bottom=std::max(bottom,yy);work+=size_t(xx-x)*(yy-y);if(work>max_pixels*16){p.cached.reset();return {};}}
        if(right>left&&bottom>top){webzy::SubtitleBitmapRect rect{left,top,right-left,bottom-top,{}};rect.rgba.resize(size_t(rect.w)*rect.h*4);count=0;
            for(auto* r=image;r&&count++<16384;r=r->next){if(!valid(r))continue;int x=std::max(left,r->dst_x),y=std::max(top,r->dst_y),xx=std::min(right,r->dst_x+r->w),yy=std::min(bottom,r->dst_y+r->h);unsigned color[3]={r->color>>24,(r->color>>16)&255,(r->color>>8)&255},opacity=255-(r->color&255);
                for(int j=y;j<yy;++j)for(int i=x;i<xx;++i){unsigned a=(unsigned(r->bitmap[size_t(j-r->dst_y)*r->stride+i-r->dst_x])*opacity+127)/255;auto* dst=rect.rgba.data()+(size_t(j-top)*rect.w+i-left)*4;for(int c=0;c<3;++c)dst[c]=static_cast<uint8_t>((color[c]*a+unsigned(dst[c])*(255-a)+127)/255);dst[3]=static_cast<uint8_t>(a+(unsigned(dst[3])*(255-a)+127)/255);}}
            unpremultiply(rect.rgba);display->rects.push_back(std::move(rect));}
    }
    p.cached=display->rects.empty()?nullptr:std::move(display);return p.cached;
}
}
