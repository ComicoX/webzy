#include "platform/sdl_renderer.h"
#include <SDL.h>
#include <SDL_ttf.h>
#include <iostream>
#include <vector>
#include <stdexcept>
int main(){
    if(SDL_Init(0)!=0||TTF_Init()!=0)return 1;
    auto* surface=SDL_CreateRGBSurfaceWithFormat(0,640,200,32,SDL_PIXELFORMAT_RGBA32);
    auto* renderer=surface?SDL_CreateSoftwareRenderer(surface):nullptr;
    int status=0;
    try {
        if(!renderer)throw std::runtime_error("software renderer unavailable");
        platform::SdlRenderer r(renderer,platform::SdlRenderer::find_font());
        auto pixels=[&](const char* text){
            r.clear({0,0,0,255});r.draw_text(text,20,20,64,{255,255,255,255},ui::Align::Left,0);
            std::vector<unsigned char> out(640*200*4);
            if(SDL_RenderReadPixels(renderer,nullptr,SDL_PIXELFORMAT_RGBA32,out.data(),640*4)!=0)throw std::runtime_error(SDL_GetError());
            return out;
        };
        const auto blank=pixels("");
        for(auto pair:{std::pair{"中","日"},std::pair{"한","글"},std::pair{"ا","ب"},std::pair{"Ж","Я"},std::pair{"क","ख"}}){
            const auto a=pixels(pair.first),b=pixels(pair.second);
            if(a==blank||b==blank||a==b)throw std::runtime_error(std::string("Missing or identical glyph pixels: ")+pair.first+" / "+pair.second);
        }
        std::cout<<"SDL Unicode rendering passed\n";
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';status=1;}
    if(renderer)SDL_DestroyRenderer(renderer);
    if(surface)SDL_FreeSurface(surface);
    TTF_Quit();SDL_Quit();return status;
}
