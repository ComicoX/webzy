// SPDX-License-Identifier: GPL-3.0-or-later
// One-shot H264 diagnostic. ABI and BUFFERSTREAM payload adapted from PlxNative
// (Copyright 2026 Gleb Linnik, GPL-3.0-or-later), src/starfish.c and play-feed/src/lib.rs.
// No private object offsets, no destructor or object reuse without a callback retirement fence.
#include "platform/webos/native_diagnostics.h"
#include "util/json.h"
#include "util/log.h"
#include <SDL.h>
#include <dlfcn.h>
#include <atomic>
#include <algorithm>
#ifdef WEBZY_HAVE_DEMUX
#include "media/packet_demux.h"
#endif
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <thread>
#include <vector>
namespace platform::webos {
namespace {
using Clock=std::chrono::steady_clock;
struct Rect { int x,y,w,h; };
struct Probe {
    alignas(16) unsigned char object[65536]{};
    struct Packet { std::vector<unsigned char> bytes; long long pts; unsigned es; };
    std::vector<Packet> packets;
    bool audio=false;
    std::string video_codec="H264",audio_codec="AC3";
    bool matrix=false;
    unsigned video_count=0,audio_count=0;
    std::atomic<bool> done{false},cancel{false},unloaded{false},error{false},load_event{false},place_requested{false},placed{false};
    std::atomic<unsigned> presentations{0}, accepted{0}, accepted_video{0}, accepted_audio{0};
    std::atomic<long long> position{0};
    int result=1;
};
void callback(int type,long long number,const char* text,void* context) {
    auto* p=static_cast<Probe*>(context);
    if(p->done) return;
    if(text&&(std::strstr(text,"loadCompleted")||std::strstr(text,"\"loaded\""))) p->load_event=true;
    if(type==0){ ++p->presentations; p->position=number; }
    if(type==23) p->unloaded=true;
    if(type==18) p->error=true;
    if(type!=0&&type!=49&&type!=48&&type!=47) WLOG_I("Native feed callback type=%d value=%lld",type,number);
}
using Callback=void(*)(int,long long,const char*,void*);
struct Api {
    void* lib=nullptr;
    void(*ctor)(void*,const char*)=nullptr;
    void(*foreground)(void*)=nullptr;
    int(*load)(void*,const char*,Callback,void*)=nullptr;
    int(*loaded)(void*)=nullptr;
    int(*play)(void*)=nullptr;
    int(*pause)(void*)=nullptr;
    int(*unload)(void*)=nullptr;
    void(*feed)(void*,void*,const char*)=nullptr;
    void(*string_dtor)(void*)=nullptr;
    template<class T> bool get(T& f,const char* n){ f=reinterpret_cast<T>(dlsym(lib,n)); if(!f) WLOG_E("Native feed missing %s",n);return f!=nullptr; }
    bool open(){
        lib=dlopen("libplayerAPIs.so.1",RTLD_NOW|RTLD_LOCAL); if(!lib)return false;
        auto* stdlib=dlopen("libstdc++.so.6",RTLD_NOW|RTLD_LOCAL);
        if(stdlib)string_dtor=reinterpret_cast<decltype(string_dtor)>(dlsym(stdlib,"_ZNSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEED1Ev"));
        return string_dtor&&get(ctor,"_ZN17StarfishMediaAPIsC1EPKc")&&get(foreground,"_ZN17StarfishMediaAPIs16notifyForegroundEv")&&get(load,"_ZN17StarfishMediaAPIs4LoadEPKcPFvixS1_PvES2_")&&get(loaded,"_ZN17StarfishMediaAPIs15isLoadCompletedEv")&&get(play,"_ZN17StarfishMediaAPIs4PlayEv")&&get(pause,"_ZN17StarfishMediaAPIs5PauseEv")&&get(unload,"_ZN17StarfishMediaAPIs6UnloadEv")&&get(feed,"_ZN17StarfishMediaAPIs4FeedB5cxx11EPKc");
    }
};
bool read_fixture(const std::string& path,Probe& p){
#ifdef WEBZY_HAVE_DEMUX
    if(path.size()>=4&&path.substr(path.size()-4)==".mkv"){
        media::PacketDemux demux;
        const bool fallback=path.find("/fallback-")!=std::string::npos;
        demux.set_force_pcm(fallback);
        if(!demux.open(path)){WLOG_E("Demux diagnostic open: %s",demux.error().c_str());return false;}
        if(demux.info().video_codec!="H264"||demux.info().audio_codec!=(fallback?"PCM":"AC3")||demux.info().width!=1280||demux.info().height!=720)return false;
        p.video_codec=demux.info().video_codec;p.audio_codec=demux.info().audio_codec;
        WLOG_I("Demux diagnostic source %s/%s %dx%d duration=%lldms",demux.info().video_codec.c_str(),demux.info().audio_codec.c_str(),demux.info().width,demux.info().height,static_cast<long long>(demux.info().duration_ms));
        p.audio=true;media::EncodedPacket packet;size_t total=0,pcm_bytes=0;
        // Exercise the demux seek separately from the native pipeline (which is not yet
        // wired for seeking). A keyframe should land within one GOP of this fixture target.
        if(!demux.seek_ms(5000)){WLOG_E("Demux diagnostic seek: %s",demux.error().c_str());return false;}
        bool key_found=false;
        for(unsigned i=0;i<100;++i){
            if(demux.read(packet)!=media::ReadResult::Packet)break;
            if(packet.es==1&&packet.key){key_found=packet.pts_ns>=3900000000LL&&packet.pts_ns<=5100000000LL;
                WLOG_I("Demux diagnostic seek target=5000 keyframe=%lldms valid=%d",static_cast<long long>(packet.pts_ns/1000000),key_found);break;}
        }
        if(!key_found||!demux.open(path))return false;
        for(;;){auto result=demux.read(packet);if(result==media::ReadResult::End)break;
            if(result!=media::ReadResult::Packet){WLOG_E("Demux diagnostic read: %s",demux.error().c_str());return false;}
            if(packet.bytes.empty()||packet.bytes.size()>1024*1024||(total+=packet.bytes.size())>24*1024*1024||p.packets.size()>=16000||packet.pts_ns>11000000000LL||packet.pts_ns < -1000000000LL)return false;
            if(packet.es==1)++p.video_count;else if(packet.es==2){++p.audio_count;if(fallback){if(packet.bytes.size()%4)return false;pcm_bytes+=packet.bytes.size();}}else return false;
            p.packets.push_back({std::move(packet.bytes),std::max<long long>(0,packet.pts_ns),packet.es});
        }
        // Diagnostic source is deliberately encoded without B frames. Preserve the real
        // container's timestamps; order streams by presentation time for the sink test.
        std::stable_sort(p.packets.begin(),p.packets.end(),[](const auto& a,const auto& b){return a.pts<b.pts;});
        WLOG_I("Demux diagnostic packet counts video=%u audio=%u",p.video_count,p.audio_count);
        if(fallback){WLOG_I("PCM diagnostic samples=%u expected approximately 480000",static_cast<unsigned>(pcm_bytes/4));return p.video_count==240&&pcm_bytes/4>=465000&&pcm_bytes/4<=495000;}
        return p.video_count==240&&p.audio_count==313;
    }
#endif
    const auto name=path.substr(path.find_last_of('/')+1);
    const std::pair<const char*,const char*> cases[]={{"h264-ac3","H264/AC3"},{"hevc-eac3","H265/AC3 PLUS"},{"h264-aac","H264/AAC"},{"hevc-dts","H265/DTS"},{"vp9-ac3","VP9/AC3"},{"av1-ac3","AV1/AC3"},{"h264-opus","H264/OPUS"},{"h264-pcm","H264/PCM"}};
    for(auto [id,codecs]:cases) if(name==std::string("matrix-")+id+".bin") {std::string c=codecs;auto slash=c.find('/');p.video_codec=c.substr(0,slash);p.audio_codec=c.substr(slash+1);p.matrix=true;}
    std::ifstream f(path,std::ios::binary); char header[8];
    if(!f.read(header,8))return false;
    p.audio=std::memcmp(header,"WZFEED02",8)==0;
    if(!p.audio&&std::memcmp(header,"WZFEED01",8))return false;
    size_t total=0;
    auto read_num=[&](unsigned n,uint64_t& v){v=0;for(unsigned j=0;j<n;++j){int c=f.get();if(c==EOF)return false;v|=uint64_t(c)<<(8*j);}return true;};
    while(f.peek()!=EOF){
        uint64_t n=0,pts=uint64_t(p.video_count)*1000000000ULL/24,es=1;
        if(p.audio&&(!read_num(1,es)||!read_num(8,pts)))return false;
        if(!read_num(4,n)||!n||n>1024*1024||(total+=n)>24*1024*1024||pts>11000000000ULL||(es!=1&&es!=2)||p.packets.size()>=1500)return false;
        p.packets.push_back({std::vector<unsigned char>(n),static_cast<long long>(pts),static_cast<unsigned>(es)});
        if(!f.read(reinterpret_cast<char*>(p.packets.back().bytes.data()),n))return false;
        if(es==1)++p.video_count;else ++p.audio_count;
    }
    return p.video_count==240&&(p.matrix ? p.audio&&p.audio_count>0 : (!p.audio||p.audio_count==313));
}
void worker(Probe* p,Api api,std::string payload){
    auto* obj=p->object;
    WLOG_I("Native feed constructing player uid=NULL");api.ctor(obj,nullptr);api.foreground(obj);
    WLOG_I("Native feed calling BUFFERSTREAM Load");int ok=api.load(obj,payload.c_str(),callback,p)&255;
    WLOG_I("Native feed Load returned=%d",ok);
    auto end=Clock::now()+std::chrono::seconds(15);
    while(ok&&!p->cancel&&!p->error&&Clock::now()<end&&!(p->load_event||(api.loaded(obj)&255)))std::this_thread::sleep_for(std::chrono::milliseconds(20));
    if(ok&&!p->cancel&&!p->error&&(p->load_event||(api.loaded(obj)&255))){
        WLOG_I("Native feed load complete, requesting display placement");p->place_requested=true;
        auto placement_end=Clock::now()+std::chrono::seconds(2);
        while(!p->placed&&!p->cancel&&Clock::now()<placement_end)std::this_thread::sleep_for(std::chrono::milliseconds(10));
        int playing=p->placed&&!p->cancel?(api.play(obj)&255):0;
        WLOG_I("Native feed Play returned=%d",playing);
        auto start=Clock::now();unsigned i=0; bool paused_once=false, pause_ok=!p->audio; long long resume_position=-1;
        while(playing&&i<p->packets.size()&&!p->cancel&&!p->error&&Clock::now()-start<std::chrono::seconds(18)){
            if(p->audio&&!paused_once&&Clock::now()-start>=std::chrono::seconds(4)){
                paused_once=true;int stopped=api.pause(obj)&255;auto begin=Clock::now();
                std::this_thread::sleep_for(std::chrono::milliseconds(400));auto before=p->position.load();
                while(!p->cancel&&!p->error&&Clock::now()-begin<std::chrono::seconds(2))std::this_thread::sleep_for(std::chrono::milliseconds(20));
                auto after=p->position.load();int resumed=p->cancel?0:(api.play(obj)&255);
                pause_ok=stopped&&resumed&&before>0&&std::llabs(after-before)<=200000000LL;
                resume_position=after;
                WLOG_I("AV diagnostic pause=%d resume=%d before=%lld after=%lld stable=%d",stopped,resumed,before,after,pause_ok);
                start+=Clock::now()-begin;if(!resumed)break;
            }
            const auto pts=p->packets[i].pts;
            auto elapsed=std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now()-start).count();
            if(pts>elapsed+500000000LL){std::this_thread::sleep_for(std::chrono::milliseconds(10));continue;}
            auto& entry=p->packets[i];auto& packet=entry.bytes;char json[160];std::snprintf(json,sizeof json,"{\"bufferAddr\":\"%p\",\"bufferSize\":%u,\"pts\":%lld,\"esData\":%u}",static_cast<void*>(packet.data()),static_cast<unsigned>(packet.size()),pts,entry.es);
            alignas(16) unsigned char ret[32]{};api.feed(ret,obj,json);char* reply=nullptr;std::memcpy(&reply,ret,sizeof reply);
            bool full=reply&&std::strstr(reply,"BufferFull"),accepted=reply&&!full&&std::strstr(reply,"Ok");
            if((entry.es==1&&!p->accepted_video)||(entry.es==2&&!p->accepted_audio)||(!accepted&&!full))WLOG_I("Native feed es=%u reply %.120s",entry.es,reply?reply:"(null)");
            if(reply)api.string_dtor(ret);
            if(accepted){++i;p->accepted=i;if(entry.es==1)++p->accepted_video;else ++p->accepted_audio;}else if(full)std::this_thread::sleep_for(std::chrono::milliseconds(15));else {p->error=true;break;}
        }
        while(i==p->packets.size()&&!p->cancel&&!p->error&&Clock::now()-start<std::chrono::seconds(11))std::this_thread::sleep_for(std::chrono::milliseconds(20));
        if(p->audio){bool advanced=resume_position>=0&&p->position.load()>resume_position+1000000000LL;WLOG_I("AV diagnostic resume advanced=%d final-position-ns=%lld",advanced,p->position.load());if(!pause_ok||!advanced)p->error=true;}
    }
    WLOG_I("Native feed requesting Unload");api.unload(obj);
    end=Clock::now()+std::chrono::seconds(3);while(!p->unloaded&&Clock::now()<end)std::this_thread::sleep_for(std::chrono::milliseconds(20));
    p->result=(!p->error&&!p->cancel&&p->accepted==p->packets.size()&&p->presentations>0&&p->unloaded)?0:25;
    WLOG_I("Native feed summary accepted=%u presentation-events=%u unload=%d error=%d cancelled=%d",p->accepted.load(),p->presentations.load(),p->unloaded.load(),p->error.load(),p->cancel.load());
    WLOG_I("Native feed stream counts video=%u/%u audio=%u/%u",p->accepted_video.load(),p->video_count,p->accepted_audio.load(),p->audio_count);
    p->done=true;
}
}
int run_feed_probe(const std::string& path,void* renderer){
    static bool attempted=false;if(attempted)return 26;attempted=true;
    auto* p=new Probe; // deliberately retained for the process lifetime after any native call
    if(!read_fixture(path,*p)){WLOG_E("Native feed invalid fixture");delete p;return 22;}
    Api api;if(!api.open()){WLOG_E("Native feed required ABI unavailable");delete p;return 23;}
    auto create=reinterpret_cast<const char*(*)(int)>(dlsym(RTLD_DEFAULT,"SDL_webOSCreateExportedWindow"));
    auto place=reinterpret_cast<int(*)(const char*,Rect*,Rect*)>(dlsym(RTLD_DEFAULT,"SDL_webOSSetExportedWindow"));
    auto destroy=reinterpret_cast<void(*)(const char*)>(dlsym(RTLD_DEFAULT,"SDL_webOSDestroyExportedWindow"));
    if(!create||!place||!destroy){delete p;return 24;}
    const char* id=create(0);if(!id||!*id){delete p;return 24;}std::string window(id);
    Rect src{0,0,1280,720},dst{0,0,1920,1080};if(!place(window.c_str(),&src,&dst)){destroy(window.c_str());delete p;return 24;}
    std::string payload=R"({"args":[{"mediaTransportType":"BUFFERSTREAM","option":{"appId":"dev.webzy.app","windowId":)"+util::Json::string(window).dump()+R"(,"externalStreamingInfo":{"contents":{"codec":{"video":"H264"},"esInfo":{"pauseAtDecodeTime":false,"ptsToDecode":0,"seperatedPTS":true},"format":"RAW","provider":"plxnative"},"streamQualityInfo":true,"streamQualityInfoNonFlushable":true,"audioSync":true,"restartStreaming":false,"bufferingCtrInfo":{"bufferMaxLevel":0,"bufferMinLevel":0,"preBufferByte":0,"qBufferLevelAudio":0,"qBufferLevelVideo":0,"srcBufferLevelAudio":{"minimum":1,"maximum":32768},"srcBufferLevelVideo":{"minimum":1,"maximum":8388608}}},"needAudio":false,"queryPosition":false,"lowDelayMode":true,"transmission":{"contentsType":"LIVE"},"adaptiveStreaming":{"audioOnly":false,"maxWidth":1920,"maxHeight":1080,"maxFrameRate":30}}}]})";
    if(p->audio){
        auto replace=[&](const std::string& from,const std::string& to){auto at=payload.find(from);if(at!=std::string::npos)payload.replace(at,from.size(),to);};
        replace("\"video\":\"H264\"", "\"video\":\""+p->video_codec+"\",\"audio\":\""+p->audio_codec+"\"");
        if(p->video_codec!="H264"){replace("\"maxWidth\":1920","\"maxWidth\":3840");replace("\"maxHeight\":1080","\"maxHeight\":2160");replace("\"maxFrameRate\":30","\"maxFrameRate\":60");}
        if(p->audio_codec=="OPUS")replace("\"provider\":\"plxnative\"","\"provider\":\"plxnative\",\"opusInfo\":{\"channels\":2,\"sampleRate\":48,\"streamHeader\":\"T3B1c0hlYWQBAjgBgLsAAAAAAA==\"}");
        if(p->audio_codec=="PCM")replace("\"provider\":\"plxnative\"","\"provider\":\"plxnative\",\"pcmInfo\":{\"format\":\"S16LE\",\"channelMode\":\"stereo\",\"layout\":\"interleaved\",\"sampleRate\":48,\"bitsPerSample\":16}");
        if(p->audio_codec=="AAC")replace("\"provider\":\"plxnative\"","\"provider\":\"plxnative\",\"aacInfo\":{\"format\":\"adts\"}");
        replace("\"needAudio\":false","\"needAudio\":true");replace("\"lowDelayMode\":true","\"lowDelayMode\":false");replace("32768","1048576");
        WLOG_I("AV diagnostic fixture video=%u audio=%u",p->video_count,p->audio_count);
    }
    WLOG_I("Codec diagnostic codec=%s/%s",p->video_codec.c_str(),p->audio_codec.c_str());
    std::thread native(worker,p,api,std::move(payload));auto* sdl=static_cast<SDL_Renderer*>(renderer);auto start=Clock::now();
    bool placement_attempted=false;
    while(!p->done){
        if(p->place_requested&&!placement_attempted){placement_attempted=true;p->placed=place(window.c_str(),&src,&dst)!=0;WLOG_I("Native feed post-load placement=%d",p->placed.load());}
        SDL_Event e;while(SDL_PollEvent(&e))if(e.type==SDL_QUIT||e.type==SDL_APP_TERMINATING||e.type==SDL_KEYDOWN)p->cancel=true;
        SDL_SetRenderDrawColor(sdl,0,0,0,0);SDL_RenderClear(sdl);SDL_RenderPresent(sdl);SDL_Delay(10);
        if(Clock::now()-start>std::chrono::seconds(65)){WLOG_E("Native feed native call hung; terminating diagnostic process (normal relaunch is safe)");std::_Exit(27);}
    }
    native.join();if(p->unloaded)destroy(window.c_str());else {WLOG_E("Native feed no unload acknowledgement; terminating diagnostic process");std::_Exit(28);}
    return p->result;
}
}
