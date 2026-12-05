// SPDX-License-Identifier: GPL-3.0-or-later
// Starfish string ABI research: PlxNative, Gleb Linnik (GPL-3.0-or-later), src/starfish.c.
#pragma once
#include <dlfcn.h>
#include <initializer_list>
#include "util/log.h"
namespace platform::webos {
// Match the firmware's returned string to its own destructor. Never try the
// other destructor if the selected ABI is incomplete, nor leak one per packet.
struct StarfishFeedAbi {
    using Feed = void(*)(void*,void*,const char*);
    using Destroy = void(*)(void*);
    Feed feed=nullptr;
    Destroy string_dtor=nullptr;
    bool legacy=false;
    bool resolve(void* lib) {
        feed=nullptr;string_dtor=nullptr;legacy=false;
        if(!lib)return false;
        feed=reinterpret_cast<Feed>(dlsym(lib,"_ZN17StarfishMediaAPIs4FeedB5cxx11EPKc"));
        if(!feed){feed=reinterpret_cast<Feed>(dlsym(lib,"_ZN17StarfishMediaAPIs4FeedEPKc"));legacy=feed!=nullptr;}
        auto* runtime=dlopen("libstdc++.so.6",RTLD_NOW|RTLD_LOCAL);
        if(runtime&&feed)string_dtor=reinterpret_cast<Destroy>(dlsym(runtime,legacy?"_ZNSsD1Ev":"_ZNSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEED1Ev"));
        WLOG_I("Native compat: Feed ABI=%s matching destructor=%d",feed?(legacy?"legacy":"cxx11"):"missing",string_dtor!=nullptr);
        return feed&&string_dtor;
    }
};
inline void* open_starfish_library(){
    for(const char* name:{"libplayerAPIs.so.1","libplayerAPIs.so"}){
        if(auto* lib=dlopen(name,RTLD_NOW|RTLD_LOCAL)){WLOG_I("Native compat: opened %s",name);return lib;}
    }
    WLOG_E("Native compat: player library unavailable");return nullptr;
}
}
