#include "platform/webos/app_identity.h"
#include "media/pcm_gain.h"
// SPDX-License-Identifier: GPL-3.0-or-later
// Native ABI/payload derived from PlxNative, Copyright 2026 Gleb Linnik (GPL-3.0-or-later),
// src/starfish.c and rust-modules/play-feed/src/lib.rs. No private firmware object offsets.
#include "platform/webos/starfish_engine.h"
#include "platform/webos/starfish_abi.h"
#include "platform/webos/media_capabilities.h"
#include "media/packet_demux.h"
#include "media/ass_overlay.h"
#include "media/srt.h"
#include "util/json.h"
#include "util/log.h"
#include "util/media_info.h"
#include <dlfcn.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <condition_variable>
#include <unordered_map>
#include <sys/mman.h>
#include <thread>
#include <vector>
namespace platform::webos {
namespace {
using webzy::PlaybackState;
using Clock=std::chrono::steady_clock;
using namespace std::chrono_literals;
struct Rect{int x,y,w,h;};
using Hook=void(*)(void*,int,long long,const char*);
std::atomic<Hook> real_hook{nullptr};
std::atomic<bool> lifecycle_blocked{false};
constexpr size_t object_size=65536;

struct Api : StarfishControlAbi {
    void(*dtor)(void*)=nullptr;
    int(*seek)(void*,const char*)=nullptr;
    int(*eos)(void*)=nullptr;
    int(*volume)(void*,const char*)=nullptr;
    bool(*hdr)(void*,const char*)=nullptr;
    const char*(*create)(int)=nullptr;
    int(*place)(const char*,Rect*,Rect*)=nullptr;
    void(*destroy)(const char*)=nullptr;
    bool resolve_window(){
        create=reinterpret_cast<decltype(create)>(dlsym(RTLD_DEFAULT,"SDL_webOSCreateExportedWindow"));
        place=reinterpret_cast<decltype(place)>(dlsym(RTLD_DEFAULT,"SDL_webOSSetExportedWindow"));
        destroy=reinterpret_cast<decltype(destroy)>(dlsym(RTLD_DEFAULT,"SDL_webOSDestroyExportedWindow"));
        WLOG_I("Native compat: SDL exported window create=%d place=%d destroy=%d",create!=nullptr,place!=nullptr,destroy!=nullptr);
        return create&&place&&destroy;
    }
    bool open(){
        if(!create||!place||!destroy||!resolve_controls(open_starfish_library()))return false;
        hdr=reinterpret_cast<decltype(hdr)>(dlsym(lib,"_ZN17StarfishMediaAPIs10setHdrInfoEPKc"));
        volume=reinterpret_cast<decltype(volume)>(dlsym(lib,"_ZN17StarfishMediaAPIs9setVolumeEPKc"));
        Hook hook=nullptr;
        if(!get(hook,"_ZN17StarfishMediaAPIs20callbackFunctionHookEixPKc"))return false;
        Dl_info owner{};
        if(!dladdr(reinterpret_cast<void*>(hook),&owner)||!owner.dli_fname||!std::strstr(owner.dli_fname,"libplayerAPIs.so"))return false;
        real_hook=hook;
        return get(dtor,"_ZN17StarfishMediaAPIsD1Ev")&&
            get(seek,"_ZN17StarfishMediaAPIs4SeekEPKc")&&get(eos,"_ZN17StarfishMediaAPIs7pushEOSEv");
    }
};
struct Session {
    // Keep the address reserved after destruction: firmware callbacks carry only `this`.
    // Discard physical object pages after successful teardown, never reuse their addresses.
    void* object=nullptr;
    std::mutex gate;
    std::condition_variable drained;
    bool admitting=true, evidence_armed=false;
    unsigned inflight=0, intercepted=0;
    std::atomic<bool> destroyed{false};
    webzy::PlaybackSource source;
    std::string window;
    std::atomic<bool> cancel{false},done{false},retired{false},constructed{false},loaded{false},unloaded{false},failed{false},eos{false};
    std::atomic<bool> placement_request{false},placed{false},placement_failed{false},want_play{false},first_frame{false},seeking{false};
    std::atomic<int> width{0},height{0},sar_num{1},sar_den{1};
    std::atomic<int64_t> position_ns{0},duration_ms{0};
    std::atomic<unsigned> frames{0},fed_video{0};
    std::atomic<bool> missing_audio{false};
    bool feed_started[2]{}; // demux worker only; log first call per stream
    std::atomic<PlaybackState> state{PlaybackState::Loading};
    std::mutex control;
    mutable std::mutex error_mutex;
    std::string error;
    void record_error(std::string message){std::lock_guard lock(error_mutex);if(error.empty())error=std::move(message);failed=true;}
    std::string video_format, audio_format, audio_language, source_audio_codec;
    int source_audio_channels=0;
    double frame_rate=0,video_bitrate_kbps=0,audio_bitrate_kbps=0;
    bool allow_audio_downmix=true, force_pcm=false, initial_audio_hint=false, prefer_atmos=false;
    std::string dynamic_range,color_primaries;
    bool audio_atmos=false;
    std::atomic<bool> native_candidate{false}, retry_audio{false}, network_failure{false};
    std::atomic<size_t> buffered_bytes{0};
    std::atomic<bool> buffer_sampled{false};
    std::atomic<int64_t> buffer_sample_time_ms{0},input_rate{-1};
    int audio_track_id=0, subtitle_id=0, audio_boost=100;
    bool subtitles_on=false;
    std::string subtitle_language;
    struct Cue { int id; int64_t start,end; std::string text; bool styled=false; uint64_t serial=0; };
    uint64_t cue_serial=0;
    std::vector<webzy::SubtitleFont> subtitle_fonts;
    std::vector<Cue> cues;
    struct BitmapCue { int id; int64_t start,end; std::shared_ptr<const webzy::SubtitleBitmap> image; };
    std::vector<BitmapCue> bitmaps;
    std::vector<webzy::Track> tracks;
    uint64_t seek_generation=0;
    int64_t seek_target=0;
};
// Registry and callback contexts intentionally survive process teardown.
struct Registry { std::mutex lock; std::unordered_map<void*,Session*> slots; };
Registry& registry(){static auto* r=new Registry;return *r;}
}
// The executable exports the same ABI as libplayerAPIs. Its PLT calls enter this
// gate before accessing the firmware object. Based on PlxNative's callback gate.
extern "C" __attribute__((visibility("default"),used)) void webzy_callback_hook(void*,int,long long,const char*) asm("_ZN17StarfishMediaAPIs20callbackFunctionHookEixPKc");
extern "C" void webzy_callback_hook(void* self,int type,long long n,const char* text){
    auto hook=real_hook.load();if(!hook)return;
    Session* s=nullptr;
    {auto& r=registry();std::lock_guard lock(r.lock);auto it=r.slots.find(self);if(it!=r.slots.end())s=it->second;}
    if(!s){hook(self,type,n,text);return;}
    {std::lock_guard lock(s->gate);if(!s->admitting)return;++s->inflight;if(s->evidence_armed)++s->intercepted;}
    struct Exit {Session* s;~Exit(){std::lock_guard lock(s->gate);if(--s->inflight==0)s->drained.notify_all();}} exit{s};
    hook(self,type,n,text);
}
namespace {
// Never destroy retired callback storage during static teardown.
std::vector<Session*>& retired_sessions(){static auto* list=new std::vector<Session*>;return *list;}
void callback(int type,long long n,const char*,void* ctx){
    auto& s=*static_cast<Session*>(ctx);
    if(s.retired)return;
    if(type==frame_ready&&n>=0&&n<=604800000000000LL){s.position_ns=n;++s.frames;if(s.fed_video)s.first_frame=true;}
    if(type==unload_completed)s.unloaded=true;
    if(type==decoder_error){if(s.native_candidate&&!s.first_frame)s.retry_audio=true;s.record_error("TV decoder error "+std::to_string(n));WLOG_E("Native playback pipeline error=%lld",n);}
    if(type==end_of_stream)s.eos=true;
    if(type==load_completed)s.loaded=true;
}
std::string payload(const std::string& window,const media::StreamInfo& info,bool vision){
    // Use the same BUFFERSTREAM load vocabulary proven by the diagnostic matrix.
    std::string p=R"({"args":[{"mediaTransportType":"BUFFERSTREAM","option":{"appId":)"+util::Json::string(std::string(current_app_id)).dump()+R"(,"windowId":)"+util::Json::string(window).dump()+R"(,"externalStreamingInfo":{"contents":{"codec":{"video":)"+util::Json::string(info.video_codec).dump();
    if(!info.audio_codec.empty())p+=",\"audio\":"+util::Json::string(info.audio_codec).dump();
    p+=R"(},"esInfo":{"pauseAtDecodeTime":false,"ptsToDecode":0,"seperatedPTS":true},"format":"RAW","provider":"plxnative")";
    if(info.audio_codec=="PCM")p+=R"(,"pcmInfo":{"format":"S16LE","channelMode":"stereo","layout":"interleaved","sampleRate":48,"bitsPerSample":16})";
    if(info.audio_codec=="AAC")p+=R"(,"aacInfo":{"format":"adts"})";
    if(vision)p+=R"(,"DolbyHdrInfo":{"trackType":"single","encryptionType":"clear","profileId":)"+std::to_string(info.dovi_profile)+"}";
    if(info.audio_atmos)p+=R"(,"immersive":"ATMOS")";
    p+=R"(},"streamQualityInfo":true,"streamQualityInfoNonFlushable":true,"audioSync":true,"restartStreaming":false,"bufferingCtrInfo":{"bufferMaxLevel":0,"bufferMinLevel":0,"preBufferByte":0,"qBufferLevelAudio":0,"qBufferLevelVideo":0,"srcBufferLevelAudio":{"minimum":1,"maximum":1048576},"srcBufferLevelVideo":{"minimum":1,"maximum":8388608}}},"needAudio":)";
    p+=info.audio_codec.empty()?"false":"true";
    p+=R"(,"queryPosition":false,"lowDelayMode":false,"transmission":{"contentsType":"LIVE"},"adaptiveStreaming":{"audioOnly":false,"maxWidth":3840,"maxHeight":2160,"maxFrameRate":60}}}]})";
    return p;
}
enum class Feed {Accepted,Full,Error};
Feed feed(const Api& api,Session& s,media::EncodedPacket& packet){
    char json[160];
    std::snprintf(json,sizeof json,"{\"bufferAddr\":\"%p\",\"bufferSize\":%u,\"pts\":%lld,\"esData\":%u}",static_cast<void*>(packet.bytes.data()),static_cast<unsigned>(packet.bytes.size()),static_cast<long long>(std::max<int64_t>(0,packet.pts_ns)),packet.es);
    const bool first=!s.feed_started[packet.es-1];
    if(first){s.feed_started[packet.es-1]=true;WLOG_I("Native compat: first Feed es=%u begin",packet.es);}
    alignas(16) unsigned char ret[32]{};api.feed(ret,s.object,json);
    if(first)WLOG_I("Native compat: first Feed es=%u returned",packet.es);
    char* reply=nullptr;std::memcpy(&reply,ret,sizeof reply);
    auto result=Feed::Error;
    if(reply){
        if(std::strstr(reply,"BufferFull"))result=Feed::Full;
        else if(std::strstr(reply,"Ok"))result=Feed::Accepted;
        else WLOG_E("Native playback feed refused es=%u",packet.es);
    }
    if(reply)api.string_dtor(ret);
    if(first)WLOG_I("Native compat: first Feed es=%u reply destroyed",packet.es);
    return result;
}
bool healthy(const Session& s){return !s.cancel&&!s.failed;}
void fail(Session& s,const char* message){WLOG_E("Native playback %s",message);s.record_error(message);}
void playback(Session& s,const Api& api){
    const auto cancelled=[&]{return !healthy(s);};
    const auto caps=query_media_capabilities(cancelled);
    if(!healthy(s))return;
    using Support=MediaCapabilities::Support;
    media::PacketDemux demux;
    demux.set_allow_native_atmos(s.prefer_atmos&&caps.atmos==Support::Yes&&!s.source.hls);
    demux.set_read_ahead_limit(s.source.low_latency?media::live_read_ahead_bytes:media::vod_read_ahead_bytes);
    demux.set_audio_preference(s.audio_language,s.audio_track_id);demux.set_allow_missing_preferred_audio(s.initial_audio_hint);demux.set_audio_boost(s.audio_boost);demux.set_allow_audio_downmix(s.allow_audio_downmix);demux.set_force_pcm(s.force_pcm);
    WLOG_I("Native compat: demux open begin");
    if(s.source.hls)WLOG_I("Native playback opening MPEG-TS HLS (complete segments)");
    if(!(s.source.hls?demux.open_hls(s.source.url,cancelled,s.source.hls_sequence):demux.open_http(s.source.url,cancelled))){if(!s.cancel){s.network_failure=demux.transient_network_failure();fail(s,demux.error().c_str());}return;}
    // Credentials are only retained by the active demux transport. Never log the URL.
    std::string{}.swap(s.source.url);
    WLOG_I("Native compat: demux open returned");
    const auto info=demux.info();
    if(s.source.hls && s.source.expect_audio && info.audio_codec.empty()){
        s.missing_audio=true;
        fail(s,"Plex stream is missing the expected audio track");
        return;
    }
    s.native_candidate=s.allow_audio_downmix&&!info.audio_codec.empty()&&info.audio_codec!="PCM";
    const bool hevc=info.video_codec=="H265";
    const bool compatible_base=hevc&&info.dovi_base&&!info.dovi_enhancement&&info.dovi_profile==8&&(info.dovi_compatibility==1||info.dovi_compatibility==2||info.dovi_compatibility==4);
    const bool vision=caps.vision==Support::Yes&&hevc&&info.dovi_base&&info.dovi_rpu&&!info.dovi_enhancement&&(info.dovi_profile==5||compatible_base);
    // The new DV declaration and base-layer checks describe HEVC only. AV1
    // can also carry DV configuration (e.g. profile 10); retain its existing
    // packet-feed path without imposing HEVC profile rules or HDR overrides.
    const bool legacy_dovi=info.dovi_profile&&!hevc;
    // HEVC profile 5 has no standard-color base; dual-layer HEVC needs a
    // separate feed contract. Preserve the existing HEVC compatibility gate.
    if(hevc&&info.dovi_profile&&!vision&&!compatible_base){fail(s,"Dolby Vision profile requires a compatible TV decoder or server video conversion");return;}
    WLOG_I("Native playback capabilities: HDR=%s DV=%s Atmos=%s; DV profile=%d declaration=%d compatible base=%d Atmos declaration=%d",
        MediaCapabilities::label(caps.hdr),MediaCapabilities::label(caps.vision),MediaCapabilities::label(caps.atmos),
        info.dovi_profile,vision,compatible_base,info.audio_atmos);
    // Describe the media being fed, not the display's advertised capabilities.
    {std::lock_guard lock(s.control);
        if(vision||legacy_dovi)s.dynamic_range="Dolby Vision (Profile "+std::to_string(info.dovi_profile)+")";
        else if(info.transfer==16)s.dynamic_range="HDR (PQ)";
        else if(info.transfer==18)s.dynamic_range="HLG";
        else if(info.transfer==1||info.transfer==4||info.transfer==5||info.transfer==6||info.transfer==7||info.transfer==13||info.transfer==14||info.transfer==15)s.dynamic_range="SDR";
        if(info.primaries==1)s.color_primaries="BT.709";
        else if(info.primaries==9)s.color_primaries="BT.2020";
        else if(info.primaries==11)s.color_primaries="DCI-P3";
        else if(info.primaries==12)s.color_primaries="Display P3";
        s.audio_atmos=info.audio_atmos;
    }
    if(info.width<=0||info.height<=0||info.width>3840||info.height>2160){fail(s,"unsupported video dimensions");return;}
    { std::lock_guard<std::mutex> lk(s.control);s.video_format=info.video_codec;s.audio_format=info.audio_codec;s.source_audio_codec=info.source_audio_codec;s.source_audio_channels=info.source_audio_channels;s.frame_rate=info.frame_rate;s.video_bitrate_kbps=info.video_bitrate_kbps;s.audio_bitrate_kbps=info.audio_bitrate_kbps;s.tracks=demux.audio_tracks();s.subtitle_fonts=demux.subtitle_fonts();
        if(s.subtitle_id>0&&!std::any_of(s.tracks.begin(),s.tracks.end(),[&](const auto& t){return t.type=="sub"&&t.id==s.subtitle_id&&webzy::native_text_codec(t.codec);})){s.subtitle_id=0;s.subtitles_on=false;}
        for(auto& t:s.tracks)if(t.type=="sub"&&webzy::native_text_codec(t.codec)&&s.subtitles_on&&!s.subtitle_id&&t.lang==s.subtitle_language)s.subtitle_id=t.id;
        for(auto& t:s.tracks)if(t.type=="sub"){t.selected=t.id==s.subtitle_id;WLOG_I("Native subtitle track index=%d codec=%s language=%s",t.id-1,t.codec.c_str(),t.lang.c_str());} }
    s.width=info.width;s.height=info.height;s.sar_num=info.sar_num;s.sar_den=info.sar_den;s.duration_ms=info.duration_ms>0?info.duration_ms:s.source.duration_hint_ms;
    WLOG_I("Native playback source %s/%s %dx%d duration=%lldms",info.video_codec.c_str(),info.audio_codec.c_str(),info.width,info.height,static_cast<long long>(s.duration_ms.load()));
    if(lifecycle_blocked){fail(s,"native lifecycle blocked; restart required");return;}
    auto* obj=mmap(nullptr,object_size,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    if(obj==MAP_FAILED){fail(s,"cannot reserve native object");return;}
    s.object=obj;
    {auto& r=registry();std::lock_guard lock(r.lock);r.slots.emplace(obj,&s);}
    s.constructed=true;WLOG_I("Native compat: constructor begin");api.ctor(obj,nullptr);
    WLOG_I("Native compat: constructor returned; notifyForeground begin");api.foreground(obj);
    WLOG_I("Native compat: notifyForeground returned");
    {std::lock_guard lock(s.gate);s.evidence_armed=true;}
    const auto load_payload=payload(s.window,info,vision);
    if(!util::parse_json(load_payload)){fail(s,"invalid native Load payload");return;}
    WLOG_I("Native compat: Load begin");
    const bool load_result=control_succeeded(api.load(obj,load_payload.c_str(),callback,&s));
    WLOG_I("Native compat: Load returned=%d",load_result);
    if(!load_result){s.retry_audio=s.native_candidate.load();fail(s,("TV decoder Load refused (video "+info.video_codec+", audio "+info.audio_codec+" / "+info.source_audio_codec+")").c_str());return;}
    auto deadline=Clock::now()+15s;
    while(healthy(s)&&Clock::now()<deadline&&!api.load_ready(obj,s.loaded))std::this_thread::sleep_for(20ms);
    if(!healthy(s))return;
    if(!api.load_ready(obj,s.loaded)){s.retry_audio=s.native_candidate.load();fail(s,("TV decoder Load timed out (video "+info.video_codec+", audio "+info.audio_codec+" / "+info.source_audio_codec+")").c_str());return;}
    WLOG_I("Native compat: Load completed");
    if(!vision&&!legacy_dovi&&caps.hdr==Support::Yes&&api.hdr&&!info.hdr_metadata.empty()){
        const bool accepted=api.hdr(obj,info.hdr_metadata.c_str());
        WLOG_I("Native HDR metadata call accepted=%d",accepted);
    }
    s.placement_request=true;
    deadline=Clock::now()+3s;
    while(healthy(s)&&!s.placed&&!s.placement_failed&&Clock::now()<deadline)std::this_thread::sleep_for(10ms);
    if(!healthy(s))return;
    if(!s.placed){fail(s,"video plane placement failed");return;}
    bool playing=true,muted=false,audio_fed=false,volume_reapplied=false;
    if(api.volume){WLOG_I("Native compat: setVolume begin");api.volume(obj,"{\"volume\":100}");WLOG_I("Native compat: setVolume returned");}
    auto set_muted=[&](bool value){if(value==muted)return;if(api.volume)api.volume(obj,value?"{\"volume\":0}":"{\"volume\":100}");muted=value;};
    if(!s.want_play)set_muted(true);
    WLOG_I("Native compat: initial Play begin");
    const bool play_result=control_succeeded(api.play(obj));
    WLOG_I("Native compat: initial Play returned=%d",play_result);
    if(!play_result){fail(s,"initial Play refused");return;}
    media::EncodedPacket packet;
    bool pending=false,at_end=false,eos_sent=false,landing=false;
    uint64_t active_seek=0;
    int64_t target=0;
    unsigned seek_frames=0,last_frames=s.frames.load();
    bool seek_video=false, presentation_logged=false;
    auto last_progress=Clock::now(),seek_deadline=last_progress+10s,eos_deadline=last_progress;
    auto rate_sample_at=last_progress;
    uint64_t rate_baseline=0;
    bool rate_baseline_valid=false;
    while(healthy(s)){
        uint64_t generation;int64_t requested;
        {std::lock_guard<std::mutex> lock(s.control);generation=s.seek_generation;requested=s.seek_target;}
        if(generation!=active_seek && s.first_frame){
            active_seek=generation;target=requested;pending=at_end=eos_sent=false;landing=true;seek_video=false;
            s.buffer_sampled=false;s.input_rate=-1;rate_baseline_valid=false;
            s.state=PlaybackState::Loading;s.eos=false;
            {std::lock_guard<std::mutex> lock(s.control);s.cues.clear();s.bitmaps.clear();}
            if(!demux.seek_ms(target)){s.network_failure=demux.transient_network_failure();fail(s,"demux seek failed");break;}
            // Public Seek flushes and reanchors; do not call flush() again. Feed original PTS.
            if(!control_succeeded(api.seek(obj,std::to_string(target).c_str()))){fail(s,"native Seek refused");break;}
            seek_frames=s.frames.load();seek_deadline=Clock::now()+9s;
            if(!playing){if(!control_succeeded(api.play(obj))){fail(s,"seek preroll Play refused");break;}playing=true;}
            if(!s.want_play)set_muted(true);
            WLOG_I("Native playback seek requested=%lldms",static_cast<long long>(target));
        }
        auto now=Clock::now();auto frame_count=s.frames.load();auto at=s.position_ns.load()/1000000;
        if(frame_count!=last_frames){last_frames=frame_count;last_progress=now;}
        if(landing&&seek_video&&frame_count>seek_frames&&std::llabs(at-target)<=1000){
            landing=false;
            {std::lock_guard<std::mutex> lock(s.control);if(s.seek_generation==active_seek)s.seeking=false;}
            WLOG_I("Native playback seek landed=%lldms",static_cast<long long>(at));
        }
        if(landing&&now>seek_deadline){fail(s,"seek presentation timeout");break;}
        if(s.first_frame&&!presentation_logged){presentation_logged=true;WLOG_I("Native compat: first presentation confirmed");}
        const bool preroll=!s.first_frame||landing||generation!=active_seek;
        const bool should_play=s.want_play||preroll;
        if(should_play!=playing){
            bool ok=control_succeeded(should_play?api.play(obj):api.pause(obj));
            if(!ok){fail(s,should_play?"Play refused":"Pause refused");break;}
            playing=should_play;last_progress=now;
        }
        set_muted(!s.want_play&&preroll);
        // Load and Play can precede audio sink creation. Reapply the session
        // volume once both streams have started, never during muted preroll.
        if(!volume_reapplied && api.volume && audio_fed && !preroll && s.want_play && !muted){
            api.volume(obj,R"({"volume":100})");
            volume_reapplied=true;
        }
        // Observe the existing read-ahead producer without changing read, feed or cache policy.
        if(const auto snapshot=demux.read_ahead_snapshot()){
            s.buffered_bytes=snapshot->buffered;
            s.buffer_sample_time_ms=std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
            s.buffer_sampled=true;
            const auto elapsed=std::chrono::duration_cast<std::chrono::milliseconds>(now-rate_sample_at).count();
            if(!rate_baseline_valid||snapshot->received<rate_baseline||landing){
                rate_baseline=snapshot->received;rate_baseline_valid=true;rate_sample_at=now;s.input_rate=-1;
            }else if(elapsed>=1000){
                // Bytes accepted into the forward cache, not socket or link throughput.
                const double rate=double(snapshot->received-rate_baseline)*1000.0/double(elapsed);
                s.input_rate=elapsed<=5000&&rate<=1e12?static_cast<int64_t>(rate):-1;
                rate_baseline=snapshot->received;rate_sample_at=now;
            }
        }else{s.buffered_bytes=0;s.buffer_sampled=false;s.input_rate=-1;}
        if(!playing){s.state=PlaybackState::Paused;std::this_thread::sleep_for(20ms);continue;}
        if(preroll||now-last_progress>1500ms)s.state=PlaybackState::Loading;
        else s.state=PlaybackState::Playing;
        if(!landing&&!s.first_frame&&now-last_progress>12s){s.retry_audio=s.native_candidate.load();fail(s,"first presentation timeout");break;}
        if(!preroll&&now-last_progress>20s){fail(s,"playback presentation stalled");break;}
        if(at_end){
            if(!eos_sent){if(!control_succeeded(api.eos(obj))){fail(s,"pushEOS refused");break;}eos_sent=true;eos_deadline=now+15s;}
            if(s.eos){s.state=PlaybackState::Ended;break;}
            if(now>eos_deadline){fail(s,"EOS acknowledgement timeout");break;}
            std::this_thread::sleep_for(20ms);continue;
        }
        if(!pending){
            const auto read_start=Clock::now();
            if(!s.buffered_bytes)s.state=PlaybackState::Loading;
            const auto r=demux.read(packet);
            // A successful network retry is not a decoder stall. Give the sink
            // time to present the newly available data without changing its clock.
            if(r==media::ReadResult::Packet&&Clock::now()-read_start>1500ms){last_progress=Clock::now();if(landing)seek_deadline=last_progress+15s;}
            if(r==media::ReadResult::End){at_end=true;continue;}
            if(r!=media::ReadResult::Packet){if(healthy(s)){s.network_failure=demux.transient_network_failure();fail(s,demux.error().c_str());}break;}
            if(packet.es==3||packet.es==5){
                std::lock_guard<std::mutex> lock(s.control);
                if(generation!=s.seek_generation)continue;
                const auto now=s.seeking?s.seek_target*1000000:s.position_ns.load();
                s.cues.erase(std::remove_if(s.cues.begin(),s.cues.end(),[&](const auto& c){return c.end<now-15000000000LL;}),s.cues.end());
                const bool styled=packet.es==5;
                std::string text(packet.bytes.begin(),packet.bytes.end());
                size_t used=text.size();for(const auto& cue:s.cues)used+=cue.text.size();
                // Limit the aggregate across all subtitle tracks; keep near-term cues first.
                if(!text.empty()&&text.size()<=256*1024&&s.cues.size()<2048&&used<=8*1024*1024)
                    s.cues.push_back({packet.track_id,packet.pts_ns,packet.end_ns,std::move(text),styled,++s.cue_serial});
                continue;
            }
            if(packet.es!=1&&packet.es!=2){WLOG_W("Native playback skipped unknown packet type %u",packet.es);continue;}
            pending=true;
        }
        // Preserve decode order; use DTS only for pacing. The sink receives PTS.
        const auto anchor=landing?target:std::max<int64_t>(0,at);
        if(packet.dts_ns/1000000>anchor+1500){std::this_thread::sleep_for(10ms);continue;}
        switch(feed(api,s,packet)){
            case Feed::Accepted:
                if(packet.es==2)audio_fed=true;
                if(packet.es==1){
                    ++s.fed_video;
                    if(landing){if(!seek_video)seek_frames=s.frames.load();seek_video=true;}
                }
                pending=false;
                break;
            case Feed::Full: std::this_thread::sleep_for(15ms);break;
            case Feed::Error: if(packet.es==2&&s.native_candidate)s.retry_audio=true;fail(s,"Feed failed");break;
        }
    }
}
void run(Session* s,Api api){
    try{playback(*s,api);}catch(...){fail(*s,"unexpected playback exception");}
    std::string{}.swap(s->source.url);
    if(s->constructed){
        WLOG_I("Native playback unloading");api.unload(s->object);
        auto end=Clock::now()+4s;
        while(!s->unloaded&&Clock::now()<end)std::this_thread::sleep_for(20ms);
        // UnloadCompleted alone does not prove no callbacks are still inside firmware.
        // Close the hook gate, then wait for all admitted hook calls to return.
        bool proven=false;
        {std::unique_lock lock(s->gate);s->admitting=false;proven=s->drained.wait_for(lock,2s,[&]{return s->inflight==0;})&&s->intercepted!=0;}
        s->retired=true;
        if(s->unloaded&&proven){
            api.dtor(s->object);s->destroyed=true;
            // Preserve the unique address as a tombstone but release its physical pages.
            if(madvise(s->object,object_size,MADV_DONTNEED)!=0)WLOG_W("Native playback object page discard failed");
            WLOG_I("Native lifecycle destroyed; intercepted=%u",s->intercepted);
        }else{
            lifecycle_blocked=true;
            fail(*s,"native teardown unproven; quarantined, restart required");
            WLOG_E("Native lifecycle unload=%d intercepted=%u",int(s->unloaded.load()),s->intercepted);
        }
    }
    s->retired=true;
    if(s->failed&&!s->cancel)s->state=PlaybackState::Error;
    else if(s->cancel)s->state=PlaybackState::Idle;
    s->done=true;
}
}
struct StarfishEngine::Impl {
    Api api;
    bool window_ready=false,initialization_attempted=false,ready=false,poisoned=false;
    std::unique_ptr<Session> s;
    std::thread worker;
    std::string audio_language, subtitle_language;
    int audio_boost=100;
    bool next_force_pcm=false, retry_start_failed=false;
    bool allow_audio_downmix=true;
    bool subtitles_on=false;
    int next_audio_track=0, next_subtitle_track=-1;
    int subtitle_delay_ms=0, picture_mode=0;
    bool respect_ass=true;
    webzy::PlaybackSource active_source;
    // Owned and called only on the UI thread. No libass calls on the demux worker.
    media::AssOverlay ass_overlay;
    int ass_track=0;uint64_t ass_generation=0,ass_serial=0;size_t ass_events=0;
    void reset_ass(){ass_overlay.reset();ass_track=0;ass_generation=ass_serial=0;ass_events=0;}
    Impl():window_ready(api.resolve_window()){}
    bool initialize(){
        if(!window_ready)return false;
        if(!initialization_attempted){
            initialization_attempted=true;
            WLOG_I("Native compat: deferred firmware initialization begin");
            ready=api.open();
            WLOG_I("Native compat: deferred firmware initialization returned=%d",ready);
        }
        return ready;
    }
    Rect viewport{0,0,1920,1080};
    bool place_video(Rect bounds){
        if(!s||s->done)return false;
        Rect src{0,0,s->width.load(),s->height.load()},dst=bounds;
        if(src.w<=0||src.h<=0)src={0,0,1920,1080};
        // Work in display aspect (coded dimensions * sample aspect ratio).
        const double sar=double(s->sar_num.load())/std::max(1,s->sar_den.load());
        const double aspect=double(src.w)/src.h*sar, target=double(bounds.w)/bounds.h;
        if(picture_mode==0){
            if(aspect>target){dst.h=std::clamp(int(std::lround(bounds.w/aspect)),1,bounds.h);dst.y+=(bounds.h-dst.h)/2;}
            else {dst.w=std::clamp(int(std::lround(bounds.h*aspect)),1,bounds.w);dst.x+=(bounds.w-dst.w)/2;}
        }else if(picture_mode==1){
            if(aspect>target){const int w=std::clamp(int(std::lround(src.h*target/sar)),1,src.w);src.x=(src.w-w)/2;src.w=w;}
            else {const int h=std::clamp(int(std::lround(src.w*sar/target)),1,src.h);src.y=(src.h-h)/2;src.h=h;}
        } // Stretch uses the complete source and destination rectangles.
        return api.place(s->window.c_str(),&src,&dst);
    }
    void place_if_needed(){
        if(!s||!s->placement_request||s->placed||s->placement_failed||s->done)return;
        WLOG_I("Native compat: post-load window placement begin");
        const bool ok=place_video(viewport);
        WLOG_I("Native compat: post-load window placement returned=%d",ok);
        if(ok)s->placed=true;else s->placement_failed=true;
    }
    void finish(){
        if(!s)return;
        if(worker.joinable())worker.join();
        if(!s->constructed||s->destroyed){api.destroy(s->window.c_str());s->placed=false;}
        else {poisoned=true;WLOG_E("Native playback refusing another session after unproven teardown");}
        reset_ass();s->cues.clear();s->cues.shrink_to_fit();s->bitmaps.clear();s->bitmaps.shrink_to_fit();s->subtitle_fonts.clear();s->subtitle_fonts.shrink_to_fit();s->tracks.clear();s->tracks.shrink_to_fit();
        if(s->constructed){retired_sessions().push_back(s.release());} // callback/object memory intentionally retained
        else s.reset();
    }
};
StarfishEngine::StarfishEngine():p_(std::make_unique<Impl>()){WLOG_I("Native compat: exported window candidate=%d; firmware initialization deferred",available());}
StarfishEngine::~StarfishEngine(){stop();}
bool StarfishEngine::available()const{return p_->window_ready&&(!p_->initialization_attempted||p_->ready)&&!p_->poisoned&&!lifecycle_blocked;}
bool StarfishEngine::hardware_video_plane()const{return p_->s&&p_->s->placed&&!p_->s->done;}
bool StarfishEngine::set_video_viewport(int x,int y,int w,int h){
    if(x<0||y<0||w<=0||h<=0||x>1920-w||y>1080-h)return false;
    Rect next{x,y,w,h};
    if(p_->s&&p_->s->placed&&!p_->s->done&&!p_->place_video(next))return false;
    p_->viewport=next;return true;
}
bool StarfishEngine::load(const webzy::PlaybackSource& src){
    const bool hint=p_->next_audio_track==0&&!src.hls&&webzy::valid_stream_index(src.preferred_audio_index);
    const int track=hint?src.preferred_audio_index+1:p_->next_audio_track, subtitle=p_->next_subtitle_track>=0?p_->next_subtitle_track:src.hls?-1:src.preferred_subtitle_index==-2?0:webzy::valid_stream_index(src.preferred_subtitle_index)?src.preferred_subtitle_index+1:-1;const bool force=p_->next_force_pcm;p_->next_audio_track=0;p_->next_subtitle_track=-1;p_->next_force_pcm=false;
    stop();if(!available()||(src.hls&&src.start_ms!=0)||src.start_ms<0||src.start_ms>604800000)return false;
    if(src.url.rfind("http://",0)!=0&&src.url.rfind("https://",0)!=0)return false;
    if(!p_->initialize())return false;
    auto s=std::make_unique<Session>();s->source=src;s->initial_audio_hint=hint;s->audio_language=p_->audio_language;s->audio_track_id=track;s->allow_audio_downmix=p_->allow_audio_downmix;s->audio_boost=p_->allow_audio_downmix?media::native_audio_gain(p_->audio_boost):100;s->force_pcm=p_->allow_audio_downmix&&(force||s->audio_boost>100);s->prefer_atmos=!force&&(!p_->allow_audio_downmix||p_->audio_boost==100);s->subtitles_on=subtitle<0?p_->subtitles_on:subtitle>0;s->subtitle_id=std::max(0,subtitle);s->subtitle_language=p_->subtitle_language;s->duration_ms=src.duration_hint_ms;
    if(src.start_ms>0){s->seek_target=src.start_ms;s->seek_generation=1;s->seeking=true;}
    WLOG_I("Native compat: create exported window begin");
    const char* id=p_->api.create(0);
    WLOG_I("Native compat: create exported window returned=%d",id&&*id);
    if(!id||!*id)return false;
    s->window=id;
    // Bind the window ID in Load first. Do not position a video plane whose
    // media pipeline has not completed Load yet. Owner thread places it below.
    p_->active_source=src;
    p_->s=std::move(s);
    try{p_->worker=std::thread(run,p_->s.get(),p_->api);}catch(...){p_->finish();return false;}
    return true;
}
void StarfishEngine::play(){
    // A missing track may be discovered before the owner issues its initial
    // play command. Keep that intent for the replacement Plex session.
    if(!try_play() && missing_audio())p_->s->want_play=true;
}
bool StarfishEngine::try_play(){if(!p_->s||p_->s->done||p_->s->failed)return false;p_->s->want_play=true;return true;}
void StarfishEngine::pause(){if(p_->s)p_->s->want_play=false;}
void StarfishEngine::seek_ms(int64_t ms){try_seek_ms(ms);}
bool StarfishEngine::try_seek_ms(int64_t ms){
    auto* s=p_->s.get();if(!s||s->source.hls||s->done||s->failed||ms<0||ms>604800000)return false;
    if(s->duration_ms>0&&ms>=s->duration_ms)ms=std::max<int64_t>(0,s->duration_ms-1);
    std::lock_guard<std::mutex> lock(s->control);if(s->seek_target==ms && (s->seeking || (s->seek_generation != 0 && std::llabs(s->position_ns.load()/1000000-ms)<=100)))return true;
    s->seek_target=ms;++s->seek_generation;s->seeking=true;return true;
}
void StarfishEngine::stop(){
    p_->retry_start_failed=false;
    p_->active_source={};
    p_->viewport={0,0,1920,1080};
    if(!p_->s)return;
    p_->s->cancel=true;
    const auto end=Clock::now()+22s;
    while(!p_->s->done&&Clock::now()<end)std::this_thread::sleep_for(10ms);
    // Never free an object/plane while a native call is hung; terminate rather than use-after-free.
    if(!p_->s->done){WLOG_E("Native playback stop timed out; restart required");std::_Exit(29);}
    p_->finish();
}
std::string StarfishEngine::error_message() const {if(p_->s){std::lock_guard lock(p_->s->error_mutex);return p_->s->error;}return p_->retry_start_failed?"Audio compatibility retry could not start":"Native playback could not initialize; check firmware compatibility";}
bool StarfishEngine::missing_audio() const{return p_->s&&p_->s->missing_audio&&!lifecycle_blocked;}
bool StarfishEngine::transient_network_failure() const{return p_->s&&p_->s->network_failure&&!lifecycle_blocked;}
bool StarfishEngine::recovery_paused() const{return p_->s&&!p_->s->want_play;}
PlaybackState StarfishEngine::state()const{if(!p_->s)return p_->retry_start_failed?PlaybackState::Error:PlaybackState::Idle;if(p_->s->retry_audio&&!p_->s->cancel&&available())return PlaybackState::Loading;return p_->s->failed&&!p_->s->cancel?PlaybackState::Error:p_->s->state.load();}
int64_t StarfishEngine::position_ms()const{return p_->s?p_->s->position_ns.load()/1000000:0;}
int64_t StarfishEngine::duration_ms()const{return p_->s?p_->s->duration_ms.load():0;}
bool StarfishEngine::paused_for_sync()const{return !p_->s||p_->s->done||p_->s->failed||!p_->s->want_play;}
bool StarfishEngine::buffering()const{return seek_pending()||state()==PlaybackState::Loading;}
bool StarfishEngine::first_frame_shown()const{return p_->s&&p_->s->first_frame&&!p_->s->failed;}
bool StarfishEngine::seek_pending()const{return p_->s&&p_->s->seeking&&!p_->s->failed&&!p_->s->done;}
webzy::PlaybackStatistics StarfishEngine::playback_statistics() const {
    webzy::PlaybackStatistics out;
    if(!p_->s)return out;
    const auto& s=*p_->s;
    if(s.done||s.failed||s.cancel||s.seeking||s.retry_audio||!s.buffer_sampled)return out;
    const auto now_ms=std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count();
    const auto age=now_ms-s.buffer_sample_time_ms.load();
    if(age<0||age>3000)return out;
    out.buffered_bytes=static_cast<int64_t>(s.buffered_bytes.load());
    if(const auto rate=s.input_rate.load();rate>=0)out.input_bytes_per_second=rate;
    out.buffer_capacity_bytes=static_cast<int64_t>(s.source.low_latency?media::live_read_ahead_bytes:media::vod_read_ahead_bytes);
    return out;
}
std::vector<std::string> StarfishEngine::playback_details(){
    if(!p_->s)return {};
    auto& s=*p_->s;
    std::string video,audio,source,range,primaries;int channels=0;bool atmos=false;double fps=0,video_kbps=0,audio_kbps=0;
    {std::lock_guard<std::mutex> lk(s.control);video=s.video_format;audio=s.audio_format;source=s.source_audio_codec;channels=s.source_audio_channels;range=s.dynamic_range;primaries=s.color_primaries;atmos=s.audio_atmos;fps=s.frame_rate;video_kbps=s.video_bitrate_kbps;audio_kbps=s.audio_bitrate_kbps;}
    std::vector<std::string> lines;
    if(!video.empty()){
        if(video=="H265")video="HEVC";
        else if(video=="H264")video="H.264";
        lines.push_back("Video: "+video);
    }
    if(s.width>0&&s.height>0)lines.push_back("Video dimensions: "+std::to_string(s.width.load())+" x "+std::to_string(s.height.load()));
    if(!range.empty())lines.push_back("Dynamic range: "+range);
    if(!primaries.empty())lines.push_back("Color primaries: "+primaries);
    if(auto value=util::media_fps(fps);!value.empty())lines.push_back("Frame rate: "+value);
    if(auto value=util::media_bitrate(video_kbps);!value.empty())lines.push_back("Video bitrate: "+value);
    if(!source.empty()){
        if(atmos)source="Dolby Atmos (E-AC3)";
        else if(source=="opus")source="Opus";
        else if(source=="eac3")source="E-AC3";
        else if(source=="ac3")source="AC-3";
        else if(source=="aac")source="AAC";
        else if(source=="dts")source="DTS";
        else if(source=="truehd")source="Dolby TrueHD";
        else if(source=="flac")source="FLAC";
        lines.push_back("Audio source: "+source+(channels>0?" / "+std::to_string(channels)+" ch":""));
    }
    if(auto value=util::media_bitrate(audio_kbps);!value.empty())lines.push_back("Audio bitrate: "+value);
    if(!audio.empty()){
        lines.push_back(audio=="PCM"?"Audio path: PCM (stereo)":"Audio path: Native compressed audio");
        lines.push_back("Effective audio gain: "+std::to_string(audio=="PCM"?s.audio_boost:100)+"%");
    }
    lines.push_back("Network buffer: "+std::to_string(s.buffered_bytes.load()/1048576)+" / "+std::to_string((s.source.low_latency?media::live_read_ahead_bytes:media::vod_read_ahead_bytes)/1048576)+" MiB");
    return lines;
}
void StarfishEngine::set_allow_audio_downmix(bool allow){p_->allow_audio_downmix=allow;}
void StarfishEngine::set_presentation_preferences(int,int boost){p_->audio_boost=std::clamp(boost,100,400);}
void StarfishEngine::set_preferences(const std::string& lang,bool on,const std::string& sub){p_->audio_language=lang;p_->subtitles_on=on;p_->subtitle_language=sub;}
void StarfishEngine::set_picture_mode(int mode){p_->picture_mode=std::clamp(mode,0,2);}
void StarfishEngine::set_subtitle_delay_ms(int ms){p_->subtitle_delay_ms=std::clamp(ms,-10000,10000);}
void StarfishEngine::set_subtitle_style(const webzy::SubtitleStyle& style,int){
    if(p_->respect_ass!=style.respect_ass){p_->respect_ass=style.respect_ass;p_->reset_ass();}
}
std::string StarfishEngine::subtitle_text(){
    if(!p_->s||p_->s->seeking||!p_->s->first_frame||p_->s->failed)return {};
    auto& s=*p_->s;std::lock_guard<std::mutex> lock(s.control);auto now=s.position_ns.load()-int64_t(p_->subtitle_delay_ms)*1000000;std::string out;
    for(const auto& cue:s.cues)if(cue.id==s.subtitle_id&&cue.start<=now&&now<cue.end){
        if(cue.styled&&p_->respect_ass&&p_->ass_track==s.subtitle_id&&p_->ass_generation==s.seek_generation&&p_->ass_overlay.loaded())continue;
        auto text=cue.styled?media::ass_packet_text(cue.text):cue.text;
        if(!text.empty()){if(!out.empty())out+='\n';out+=text;}
    }
    return out;
}
std::string StarfishEngine::subtitle_rendering_method(){
    if(!p_->s)return {};
    auto& s=*p_->s;std::lock_guard<std::mutex> lock(s.control);
    for(const auto& t:s.tracks)if(t.type=="sub"&&t.selected){
        if(webzy::native_ass_codec(t.codec))return p_->respect_ass&&p_->ass_overlay.loaded()&&p_->ass_track==t.id&&p_->ass_generation==s.seek_generation?"local styled libass":"local plain-text fallback";
        if(webzy::native_text_codec(t.codec))return "local text";
    }return {};
}
std::shared_ptr<const webzy::SubtitleBitmap> StarfishEngine::subtitle_bitmap(){
    if(!p_->respect_ass)return {};
    if(!p_->s||p_->s->seeking||!p_->s->first_frame||p_->s->failed)return {};
    auto& s=*p_->s;
    std::vector<Session::Cue> events;std::string header;std::vector<webzy::SubtitleFont> fonts;
    int selected=0,w=0,h=0;uint64_t generation=0;int64_t now=0;bool styled=false,reload=false;
    {
        std::lock_guard<std::mutex> lock(s.control);now=s.position_ns.load()-int64_t(p_->subtitle_delay_ms)*1000000;selected=s.subtitle_id;generation=s.seek_generation;w=s.width;h=s.height;
        for(const auto& t:s.tracks)if(t.id==selected&&t.type=="sub"&&webzy::native_ass_codec(t.codec)){styled=true;reload=p_->ass_track!=selected||p_->ass_generation!=generation||p_->ass_events>=4000;if(reload){header=t.subtitle_header;fonts=s.subtitle_fonts;}break;}
        if(!styled){if(p_->ass_track)p_->reset_ass();return {};}
        if(reload||p_->ass_overlay.loaded())for(const auto& cue:s.cues)if(cue.id==selected&&cue.styled&&cue.end>now-5000000000LL&&(reload||cue.serial>p_->ass_serial))events.push_back(cue);
    }
    if(reload){p_->reset_ass();p_->ass_track=selected;p_->ass_generation=generation;if(!p_->ass_overlay.load(header,false,fonts)){WLOG_W("Native styled subtitles unavailable; using text fallback");return {};}}
    if(!p_->ass_overlay.loaded())return {};
    for(const auto& cue:events){p_->ass_serial=std::max(p_->ass_serial,cue.serial);if(p_->ass_overlay.chunk(cue.text,cue.start/1000000,std::max<int64_t>(1,(cue.end-cue.start)/1000000)))++p_->ass_events;}
    return p_->ass_overlay.render(now/1000000,w,h);
}
std::vector<webzy::Track> StarfishEngine::tracks(){
    if(!p_->s||p_->s->source.hls)return {};
    std::lock_guard<std::mutex> lock(p_->s->control);return p_->s->tracks;
}
void StarfishEngine::select_track(const std::string& type,int id){
    if(type=="sub"&&p_->s){auto& s=*p_->s;std::lock_guard<std::mutex> lock(s.control);
        if(id==0||std::any_of(s.tracks.begin(),s.tracks.end(),[&](const auto& t){return t.type=="sub"&&t.id==id&&webzy::native_text_codec(t.codec);})){if(s.subtitle_id!=id){s.bitmaps.clear();p_->reset_ass();

        }s.subtitle_id=id;WLOG_I("Native subtitle selection id=%d",id);for(auto& t:s.tracks)if(t.type=="sub")t.selected=t.id==id;}return;}
    if(type!="audio"||!p_->s||p_->s->source.hls||p_->s->done||p_->s->failed||seek_pending()||!available())return;
    const auto list=tracks();auto it=std::find_if(list.begin(),list.end(),[&](const auto& t){return t.type=="audio"&&t.id==id;});
    if(it==list.end()||it->selected)return;
    auto source=p_->active_source;source.start_ms=std::max<int64_t>(0,position_ms());const bool playing=p_->s->want_play;
    p_->next_audio_track=id;{std::lock_guard<std::mutex> lock(p_->s->control);p_->next_subtitle_track=p_->s->subtitle_id;}
    if(load(source)){if(playing)play();}else WLOG_E("Native audio track reload failed");
}
void StarfishEngine::update(int){
    p_->place_if_needed();
    auto* s=p_->s.get();
    if(!s||!s->done||!s->retry_audio||s->cancel||!available())return;
    // One retry only, after proven teardown; preserve the selected track and playback intent.
    auto source=p_->active_source;
    const bool playing=s->want_play;
    const auto viewport=p_->viewport;
    int audio=s->audio_track_id, subtitle=0;
    {std::lock_guard<std::mutex> lock(s->control);
        for(const auto& t:s->tracks)if(t.type=="audio"&&t.selected)audio=t.id;
        subtitle=s->subtitle_id;
        if(!source.hls)source.start_ms=s->seeking?s->seek_target:std::max(source.start_ms,s->position_ns.load()/1000000);
    }
    p_->next_audio_track=audio;p_->next_subtitle_track=subtitle;p_->next_force_pcm=true;
    WLOG_W("Native audio rejected; retrying once with compatibility PCM");
    if(load(source)){set_video_viewport(viewport.x,viewport.y,viewport.w,viewport.h);if(playing)play();}
    else {p_->retry_start_failed=true;WLOG_E("Native audio compatibility retry could not start");}
}
}
