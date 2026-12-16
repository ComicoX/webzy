#pragma once
#include "ui/renderer.h"
#include <algorithm>
#include <cmath>

namespace ui::saver {
inline constexpr int slide_ms=20000;
inline constexpr int fade_ms=1500;
inline constexpr int black_ms=1000;
inline constexpr int single_black_ms=10000;
inline constexpr int caption_delay_ms=1000;
inline constexpr int caption_fade_ms=1500;
inline constexpr double zoom_per_second=0.005;

// Smoothstep ramps have zero slope at their ends. Use elapsed time rather
// than frame count so motion is independent of the display refresh rate.
inline double ramp(int elapsed,int duration){
    const double t=std::clamp(static_cast<double>(elapsed)/duration,0.0,1.0);
    return t*t*(3.0-2.0*t);
}
inline double image_opacity(int elapsed){
    return std::min(ramp(elapsed,fade_ms),ramp(slide_ms-elapsed,fade_ms));
}
inline uint8_t caption_opacity(int elapsed){
    const double in=ramp(elapsed-caption_delay_ms,caption_fade_ms);
    const double out=ramp(slide_ms-caption_delay_ms-elapsed,caption_fade_ms);
    return static_cast<uint8_t>(255.0*std::min(in,out)+0.5);
}
// A steady push-in begins after fade-in and continues at the same rate
// until the slide is retired. No end-scale target or wrap is needed.
inline double artwork_zoom(int elapsed){
    const double seconds=std::max(0.0,static_cast<double>(elapsed)-fade_ms)/1000.0;
    return 1.0+zoom_per_second*seconds;
}
inline Rect artwork_viewport(bool portrait){
    const int w=portrait?720:kScreenW;
    return {(kScreenW-w)/2,0,w,kScreenH};
}
// Keep the viewport fixed and sample the texture at fractional coordinates.
// This avoids the repeated identical integer crops followed by a pixel jump.
struct FractionalCrop { double x=0,y=0,w=0,h=0; };
inline FractionalCrop artwork_fractional_crop(int texture_w,int texture_h,Rect dst,double zoom){
    if(texture_w<=0||texture_h<=0||dst.w<=0||dst.h<=0)return {};
    const double cover=std::min(static_cast<double>(texture_w)/dst.w,static_cast<double>(texture_h)/dst.h);
    const double scale=cover/(std::isfinite(zoom)?std::max(1.0,zoom):1.0);
    const double w=std::clamp(dst.w*scale,1.0,static_cast<double>(texture_w));
    const double h=std::clamp(dst.h*scale,1.0,static_cast<double>(texture_h));
    return {(texture_w-w)/2,(texture_h-h)/2,w,h};
}
// Older LG SDL builds may not expose fractional geometry. Blend neighboring
// centered integer crops rather than holding a crop for several frames and
// then snapping to the next one. Both endpoints share the exact same center.
struct CropBlend { Rect first,second; double fraction=0; };
inline CropBlend artwork_crop_blend(int tw,int th,Rect dst,double zoom){
    const auto base=artwork_fractional_crop(tw,th,dst,1.0);
    const auto crop=artwork_fractional_crop(tw,th,dst,zoom);
    if(base.w<=0||base.h<=0)return {};
    const double major=std::max(base.w,base.h);
    const double target=std::max(crop.w,crop.h);
    const double step=std::max(0.0,(major-target)/2.0);
    const double index=std::floor(step);
    auto sample=[&](double i){
        const double size=std::max(1.0,major-2.0*i);
        const double factor=size/major;
        const int x=std::clamp(static_cast<int>(std::lround((tw-base.w*factor)/2.0)),0,(tw-1)/2);
        const int y=std::clamp(static_cast<int>(std::lround((th-base.h*factor)/2.0)),0,(th-1)/2);
        return Rect{x,y,tw-2*x,th-2*y};
    };
    return {sample(index),sample(index+1.0),step-index};
}
} // namespace ui::saver
