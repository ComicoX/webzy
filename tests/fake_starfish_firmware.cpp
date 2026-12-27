// Test double for both observed Starfish string ABIs. Never packaged for the TV.
#include <cstdlib>
#include <atomic>
#include <cstring>
#include <new>
#include <string>
using Callback=void(*)(int,long long,const char*,void*);
struct Object {Callback cb=nullptr;void* ctx=nullptr;bool loaded=false,playing=false;bool presented=false;unsigned status_queries=0;};
static int active=0;
static std::atomic<bool> audio_ready{false},audio_enabled{false};
static std::atomic<bool> pipeline_loaded{false};
extern "C" {
bool webzy_fake_audio_enabled(){return audio_enabled.load();}
bool webzy_fake_pipeline_loaded(){return pipeline_loaded.load();}
using Allocate=void*(*)(std::size_t);
Allocate webzy_fake_allocator(){return static_cast<Allocate>(&::operator new);}
void hook(void*,int,long long,const char*) asm("_ZN17StarfishMediaAPIs20callbackFunctionHookEixPKc");
void hook(void* self,int type,long long n,const char* text){auto& o=*static_cast<Object*>(self);if(active!=1)std::abort();if(o.cb)o.cb(type,n,text,o.ctx);}
void dtor(void*) asm("_ZN17StarfishMediaAPIsD1Ev");
void dtor(void* self){static_cast<Object*>(self)->~Object();--active;hook(self,0,999,nullptr);}

void ctor(void* self,const char*) asm("_ZN17StarfishMediaAPIsC1EPKc");
void ctor(void* self,const char*){new(self) Object;++active;}
void foreground(void*) asm("_ZN17StarfishMediaAPIs16notifyForegroundEv");
void foreground(void*){}
int load(void* self,const char*,Callback cb,void* ctx) asm("_ZN17StarfishMediaAPIs4LoadEPKcPFvixS1_PvES2_");
int load(void* self,const char* json,Callback cb,void* ctx){auto& o=*static_cast<Object*>(self);if(active!=1||!std::strstr(json,"BUFFERSTREAM")||!std::strstr(json,"\"appId\":\"io.github.comicox.webzy\"")||(!std::strstr(json,"H264")&&!(std::strstr(json,"\"AV1\"")&&std::strstr(json,"\"PCM\"")&&!std::strstr(json,"DolbyHdrInfo"))))return 0;o.cb=cb;o.ctx=ctx;if(std::strstr(json,"AC3 PLUS")||std::strstr(json,"\"DTS\"")){hook(self,18,1,nullptr);return 0;}o.loaded=true;audio_ready=false;audio_enabled=false;
#if !_GLIBCXX_USE_CXX11_ABI
    pipeline_loaded=true;
#endif
    hook(self,22,0,reinterpret_cast<const char*>(1));
    return 0x101;}
#if _GLIBCXX_USE_CXX11_ABI
int loaded(void* self) asm("_ZN17StarfishMediaAPIs15isLoadCompletedEv");
int loaded(void* self){auto& o=*static_cast<Object*>(self);if(!o.loaded||++o.status_queries<3)return 0x100;pipeline_loaded=true;return 0x101;}
#endif
int play(void* self) asm("_ZN17StarfishMediaAPIs4PlayEv");
int play(void* self){static_cast<Object*>(self)->playing=true;return 1;}
int fake_pause(void* self) asm("_ZN17StarfishMediaAPIs5PauseEv");
int fake_pause(void* self){static_cast<Object*>(self)->playing=false;return 1;}
int seek(void*,const char*) asm("_ZN17StarfishMediaAPIs4SeekEPKc");
int seek(void* self,const char*){return static_cast<Object*>(self)->presented?1:0;}
int unload(void* self) asm("_ZN17StarfishMediaAPIs6UnloadEv");
int unload(void* self){auto& o=*static_cast<Object*>(self);o.loaded=false;pipeline_loaded=false;hook(self,23,0,nullptr);return 1;}
int eos(void* self) asm("_ZN17StarfishMediaAPIs7pushEOSEv");
int eos(void* self){hook(self,28,0,reinterpret_cast<const char*>(1));return 1;}
int volume(void*,const char*) asm("_ZN17StarfishMediaAPIs9setVolumeEPKc");
int volume(void*,const char* json){
    // Simulate firmware that drops volume commands before the audio sink exists.
    if(audio_ready)audio_enabled=std::strstr(json,"\"volume\":100")!=nullptr;
    return 1;
}
#if _GLIBCXX_USE_CXX11_ABI
void feed(void* result,void* self,const char* json) asm("_ZN17StarfishMediaAPIs4FeedB5cxx11EPKc");
#else
void feed(void* result,void* self,const char* json) asm("_ZN17StarfishMediaAPIs4FeedEPKc");
#endif
void feed(void* result,void* self,const char* json){
    auto& o=*static_cast<Object*>(self);const char* pts=std::strstr(json,"\"pts\":");
    if(o.loaded&&o.playing&&pts){
        if(std::strstr(json,"\"esData\":2"))audio_ready=true;
        new(result) std::string("{\"returnValue\":\"Ok\"}");o.presented=true;hook(self,0,std::strtoll(pts+6,nullptr,10),reinterpret_cast<const char*>(1));}
    else new(result) std::string("{\"returnValue\":\"Error\"}");
}
}
