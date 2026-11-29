// GPL-3.0-or-later. Non-invasive ABI inventory for the in-process playback path.
// Symbol names from PlxNative src/starfish.c (Gleb Linnik, 2026, GPL-3.0-or-later).
// Does not construct or invoke a firmware player, nor change LS2 permissions.
#include "platform/webos/native_diagnostics.h"
#include "util/log.h"
#include <dlfcn.h>
namespace platform::webos {
int run_starfish_preflight() {
    void* lib=nullptr;
    for (const char* name : {"libplayerAPIs.so.1", "libplayerAPIs.so"}) {
        lib=dlopen(name, RTLD_NOW|RTLD_LOCAL);
        if(lib){ WLOG_I("Starfish opened %s",name); break; }
        const char* why=dlerror(); WLOG_W("Starfish open %s: %s",name,why?why:"unknown");
    }
    if(!lib) return 20;
    struct Symbol { const char* label; const char* abi; };
    const Symbol required[] = {
        {"constructor", "_ZN17StarfishMediaAPIsC1EPKc"},
        {"load with context", "_ZN17StarfishMediaAPIs4LoadEPKcPFvixS1_PvES2_"},
        {"play", "_ZN17StarfishMediaAPIs4PlayEv"},
        {"pause", "_ZN17StarfishMediaAPIs5PauseEv"},
        {"seek", "_ZN17StarfishMediaAPIs4SeekEPKc"},
        {"unload", "_ZN17StarfishMediaAPIs6UnloadEv"},
        {"load complete", "_ZN17StarfishMediaAPIs15isLoadCompletedEv"},
        {"foreground", "_ZN17StarfishMediaAPIs16notifyForegroundEv"},
        {"callback hook", "_ZN17StarfishMediaAPIs20callbackFunctionHookEixPKc"},
        {"destructor", "_ZN17StarfishMediaAPIsD1Ev"},
    };
    unsigned missing=0;
    for(const auto& s:required){ bool present=dlsym(lib,s.abi)!=nullptr; WLOG_I("Starfish %s: %s",s.label,present?"present":"missing"); if(!present)++missing; }
    bool modern=dlsym(lib,"_ZN17StarfishMediaAPIs4FeedB5cxx11EPKc")!=nullptr;
    bool legacy=dlsym(lib,"_ZN17StarfishMediaAPIs4FeedEPKc")!=nullptr;
    WLOG_I("Starfish Feed ABI cxx11=%d legacy=%d",modern,legacy);
    if(!modern&&!legacy)++missing;
    WLOG_I("Starfish exported window create=%d place=%d destroy=%d", dlsym(RTLD_DEFAULT,"SDL_webOSCreateExportedWindow")!=nullptr,dlsym(RTLD_DEFAULT,"SDL_webOSSetExportedWindow")!=nullptr,dlsym(RTLD_DEFAULT,"SDL_webOSDestroyExportedWindow")!=nullptr);
    WLOG_I("Starfish preflight missing=%u; no player constructed or playback attempted",missing);
    // Keep the runtime library mapped until exit; avoid unloading firmware global state.
    return missing?21:0;
}
}
