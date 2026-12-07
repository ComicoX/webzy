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
// Event IDs follow webOS Userland's StarfishMediaAPIs.h (PF_EVENT_T).
// Numeric events need not carry valid text. Preserve the established native
// ARM control-return convention: normalize the low byte, not the whole register.
inline constexpr int frame_ready=0, decoder_error=0x12, load_completed=0x16,
    unload_completed=0x17, end_of_stream=0x1c;
using StarfishCallback=void(*)(int,long long,const char*,void*);
inline constexpr bool control_succeeded(int result){return (result&255)!=0;}
struct StarfishControlAbi : StarfishFeedAbi {
    void* lib=nullptr;
    void(*ctor)(void*,const char*)=nullptr;
    void(*foreground)(void*)=nullptr;
    int(*load)(void*,const char*,StarfishCallback,void*)=nullptr;
    // Private legacy query: retain the observed low-byte return convention.
    int(*loaded)(void*)=nullptr;
    int(*play)(void*)=nullptr;
    int(*pause)(void*)=nullptr;
    int(*unload)(void*)=nullptr;
    template<class T> bool get(T& f,const char* n){
        f=reinterpret_cast<T>(dlsym(lib,n));
        if(!f)WLOG_E("Native playback missing %s",n);
        return f!=nullptr;
    }
    bool resolve_controls(void* library){
        lib=library;
        if(!lib)return false;
        // Prefer the earlier, observed status-query contract when exported.
        // Only use the numeric completion event when the query is absent.
        loaded=reinterpret_cast<decltype(loaded)>(dlsym(lib,"_ZN17StarfishMediaAPIs15isLoadCompletedEv"));
        WLOG_I("Native compat: Load completion event; optional status query=%d",loaded!=nullptr);
        return resolve(lib)&&get(ctor,"_ZN17StarfishMediaAPIsC1EPKc")&&
            get(foreground,"_ZN17StarfishMediaAPIs16notifyForegroundEv")&&
            get(load,"_ZN17StarfishMediaAPIs4LoadEPKcPFvixS1_PvES2_")&&
            get(play,"_ZN17StarfishMediaAPIs4PlayEv")&&get(pause,"_ZN17StarfishMediaAPIs5PauseEv")&&
            get(unload,"_ZN17StarfishMediaAPIs6UnloadEv");
    }
    bool load_ready(void* object,bool acknowledged)const{
        return loaded?control_succeeded(loaded(object)):acknowledged;
    }
};
inline void* open_starfish_library(){
    for(const char* name:{"libplayerAPIs.so.1","libplayerAPIs.so"}){
        WLOG_I("Native compat: opening %s",name);
        if(auto* lib=dlopen(name,RTLD_NOW|RTLD_LOCAL)){WLOG_I("Native compat: opened %s",name);return lib;}
    }
    WLOG_E("Native compat: player library unavailable");return nullptr;
}
}
