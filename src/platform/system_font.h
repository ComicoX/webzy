#pragma once
#include <cstdint>
#include <string>
#ifndef _WIN32
#include <dlfcn.h>
#endif
namespace platform {
// Fontconfig is optional at runtime and never loaded on webOS. Ask for a face
// covering the actual missing codepoint, not a distribution-specific filename.
struct SystemFont { std::string path; long index=0; };

#if !defined(WEBZY_WEBOS) && !defined(_WIN32)
    struct FontconfigApi {
        void* lib=dlopen("libfontconfig.so.1",RTLD_LAZY|RTLD_LOCAL);
        void* (*pattern)()=sym<decltype(pattern)>("FcPatternCreate");
        void* (*charset)()=sym<decltype(charset)>("FcCharSetCreate");
        int (*addchar)(void*,uint32_t)=sym<decltype(addchar)>("FcCharSetAddChar");
        int (*addset)(void*,const char*,void*)=sym<decltype(addset)>("FcPatternAddCharSet");
        int (*substitute)(void*,void*,int)=sym<decltype(substitute)>("FcConfigSubstitute");
        void (*defaults)(void*)=sym<decltype(defaults)>("FcDefaultSubstitute");
        void* (*match)(void*,void*,int*)=sym<decltype(match)>("FcFontMatch");
        int (*string)(void*,const char*,int,unsigned char**)=sym<decltype(string)>("FcPatternGetString");
        int (*getset)(void*,const char*,int,void**)=sym<decltype(getset)>("FcPatternGetCharSet");
        int (*haschar)(const void*,uint32_t)=sym<decltype(haschar)>("FcCharSetHasChar");
        int (*integer)(void*,const char*,int,int*)=sym<decltype(integer)>("FcPatternGetInteger");
        void (*destroy)(void*)=sym<decltype(destroy)>("FcPatternDestroy");
        void (*destroyset)(void*)=sym<decltype(destroyset)>("FcCharSetDestroy");
        template<class T> T sym(const char* n){return lib?reinterpret_cast<T>(dlsym(lib,n)):nullptr;}
    };
inline SystemFont system_font(uint32_t cp) {
    if(cp>0x10ffff||(cp>=0xd800&&cp<=0xdfff)||(cp&0xffff)>=0xfffe)return {};
    static FontconfigApi a;
    if(!a.pattern||!a.charset||!a.addchar||!a.addset||!a.substitute||!a.defaults||!a.match||!a.string||!a.getset||!a.haschar||!a.integer||!a.destroy||!a.destroyset)return {};
    auto* p=a.pattern();auto* cs=a.charset();SystemFont out;
    if(p&&cs&&a.addchar(cs,cp)&&a.addset(p,"charset",cs)){
        a.substitute(nullptr,p,0);a.defaults(p);int result=0;
        if(auto* m=a.match(nullptr,p,&result)){unsigned char* file=nullptr;int index=0;
            void* coverage=nullptr;
            if(a.getset(m,"charset",0,&coverage)==0&&coverage&&a.haschar(coverage,cp)&&a.string(m,"file",0,&file)==0&&file){a.integer(m,"index",0,&index);out={reinterpret_cast<char*>(file),index};}a.destroy(m);}
    }
    if(p)a.destroy(p);
    if(cs)a.destroyset(cs);
    return out;
}
#else
inline SystemFont system_font(uint32_t){return {};}
#endif
}
