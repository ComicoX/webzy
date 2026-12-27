#include "platform/webos/starfish_engine.h"
#include "platform/webos/native_diagnostics.h"
#include "platform/webos/starfish_abi.h"
#include "platform/webos/media_capabilities.h"
#include <dlfcn.h>
#include "watch_together/player_adapter.h"
#include "owp/party.h"
#include <chrono>
#include <iostream>
#include <thread>
#include <cstdlib>
#include <cstring>
#include <array>
#include <new>
#include <algorithm>
using webzy::PlaybackState;
using namespace std::chrono_literals;
static int windows=0;
static bool(*fake_pipeline_loaded)()=nullptr;
static std::array<int,4> last_viewport{};
extern "C" const char* SDL_webOSCreateExportedWindow(int){++windows;return "test-window";}
extern "C" int SDL_webOSSetExportedWindow(const char*,void*,void* dst){if(!fake_pipeline_loaded||!fake_pipeline_loaded())std::abort();std::memcpy(last_viewport.data(),dst,sizeof(last_viewport));return 1;}
extern "C" void SDL_webOSDestroyExportedWindow(const char*){--windows;}
static void check(bool ok,const char* message){if(!ok){std::cerr<<"FAIL: "<<message<<'\n';std::exit(1);}}
template<class Predicate> static bool until(platform::webos::StarfishEngine& p,Predicate pred){auto end=std::chrono::steady_clock::now()+5s;while(std::chrono::steady_clock::now()<end){p.update(5);if(pred())return true;std::this_thread::sleep_for(5ms);}return false;}
namespace {
struct Host final:owp::IPartyHost {
    int open(const std::string&)override{return 1;}
    void send(int,const std::string&)override{}
    void close(int,int)override{}
    double random()override{return 0;}
};
const char* peers=R"([{"peerId":"p1","name":"Host","client":"Plezy/1","host":true,"connected":true,"player":"ready","match":null,"offsetMs":0},{"peerId":"p2","name":"TV","client":"Webzy/0.1","host":false,"connected":true,"player":"idle","match":null,"offsetMs":0}])";
std::string room(int rev,const char* phase,int pos,int at,bool media=false){
    return std::string("{\"type\":\"room\",\"rev\":")+std::to_string(rev)+",\"code\":\"K7MQ2X\",\"epoch\":1,\"phase\":\""+phase+"\",\"positionMs\":"+std::to_string(pos)+",\"atMs\":"+std::to_string(at)+",\"rate\":1,\"control\":\"host\",\"locked\":false,\"waitingOn\":[],\"participants\":"+peers+(media?R"(,"media":{"kind":"movie","title":"Fixture","year":2020,"durationMs":12000,"ids":{"imdb":"tt0113277"}})":"")+"}";
}
void party_native(platform::webos::StarfishEngine& engine){
    Host host;owp::Party party(host,{"TV","Webzy/0.1",true});
    watch_together::PlayerAdapter adapter(engine);
    check(party.join("wss://relay.test/v1/ws","K7MQ2X").empty(),"M7 join");party.on_open(1);
    party.on_text(1,std::string(R"({"type":"joined","code":"K7MQ2X","you":{"peerId":"p2","token":"AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"},"serverTime":1000000,"media":null,"room":{"rev":1,"code":"K7MQ2X","epoch":0,"phase":"idle","positionMs":0,"atMs":1000000,"rate":1,"control":"host","locked":false,"waitingOn":[],"participants":)")+peers+"}}");
    party.on_text(1,R"({"type":"pong","id":1,"serverTime":1000000})");
    check(party.connection()==owp::ConnState::Connected,"M7 connected");
    party.on_text(1,room(2,"paused",2500,1000000,true));
    check(engine.load({"http://test.invalid/fixture",0,12000}),"M7 load native media");
    party.set_match("ref",owp::MatchState::Matched);party.attach_player(&adapter,"ref");
    check(party.bound(),"M7 binds native adapter");
    int64_t now=0;
    auto pump=[&](auto condition){return until(engine,[&]{now+=5;party.advance(now);adapter.pump(party,5);party.player_changed();return condition();});};
    check(pump([&]{return party.player_state()==owp::PlayerState::Ready&&engine.state()==PlaybackState::Paused&&engine.position_ms()>=2500;}),"M7 ready after native async seek");
    party.on_text(1,room(3,"playing",2500,1000000+now));
    check(pump([&]{return engine.state()==PlaybackState::Playing;}),"M7 remote play");
    party.on_text(1,room(4,"paused",static_cast<int>(engine.position_ms()),1000000+now));
    check(pump([&]{return engine.state()==PlaybackState::Paused;}),"M7 remote pause");
    now+=2500;party.advance(now);party.on_text(1,room(5,"paused",7000,1000000+now));
    check(pump([&]{return !engine.seek_pending()&&party.player_state()==owp::PlayerState::Ready&&engine.position_ms()>=7000;}),"M7 remote seek while paused");
    // Rebind on an audio reload; newer room state must drive the replacement session.
    party.detach_player();adapter.abort(party);engine.select_track("audio",3);
    party.on_text(1,room(6,"paused",4000,1000000+now));
    party.attach_player(&adapter,"ref");
    now+=2500;
    check(pump([&]{return !engine.seek_pending()&&engine.state()==PlaybackState::Paused&&engine.first_frame_shown()&&std::llabs(engine.position_ms()-4000)<1000;}),"room rebind after audio reload");
    party.leave();party.detach_player();adapter.abort(party);engine.stop();check(windows==0,"M7 leave releases native plane");
    std::cout<<"M7 scripted relay + real native controller (fake firmware and demux): passed\n";
}
}
int main(){
    using Caps=platform::webos::MediaCapabilities;
    const auto caps=Caps::parse(R"({"returnValue":true,"configs":{"tv.model.supportHDR":true,"tv.config.supportDolbyHDRContents":false,"tv.config.supportDolbyTVATMOS":"true"}})");
    check(caps.hdr==Caps::Support::Yes&&caps.vision==Caps::Support::No&&caps.atmos==Caps::Support::Unknown,"only explicit boolean firmware capabilities enable features");
    platform::webos::StarfishEngine p;
    check(p.available()&&windows==0,"candidate backend does not create a video plane at startup");
    check(dlopen("libplayerAPIs.so.1",RTLD_NOLOAD|RTLD_NOW)==nullptr,"startup does not load firmware player library");
    auto* lib=platform::webos::open_starfish_library();
    check(lib!=nullptr,"fake firmware library");
    using Allocate=void*(*)(std::size_t);
    auto allocator=reinterpret_cast<Allocate(*)()>(dlsym(lib,"webzy_fake_allocator"));
    auto* runtime=dlopen("libstdc++.so.6",RTLD_NOW|RTLD_LOCAL);
    check(runtime&&allocator,"firmware allocator and dynamic runtime available");
    auto shared_allocate=reinterpret_cast<Allocate>(dlsym(runtime,sizeof(std::size_t)==8?"_Znwm":"_Znwj"));
    check(shared_allocate&&allocator()==shared_allocate,"firmware uses its shared C++ allocator");
    check(allocator()!=static_cast<Allocate>(&::operator new),"firmware allocator is not interposed by app's private static runtime");
    dlclose(runtime);
    fake_pipeline_loaded=reinterpret_cast<bool(*)()>(dlsym(lib,"webzy_fake_pipeline_loaded"));
    auto audio_enabled=reinterpret_cast<bool(*)()>(dlsym(lib,"webzy_fake_audio_enabled"));
    check(audio_enabled!=nullptr,"fake audio sink probe");
    check(fake_pipeline_loaded!=nullptr,"fake firmware placement guard");
    platform::webos::StarfishFeedAbi feed;
    check(feed.resolve(lib),"matching Feed and destructor");
    check(feed.legacy==(std::getenv("WEBZY_TEST_LEGACY_FEED")!=nullptr),"expected Feed ABI selected");
    check(!feed.resolve(nullptr)&&!feed.feed&&!feed.string_dtor,"missing library clears Feed binding");
    platform::webos::StarfishControlAbi controls;
    check(controls.resolve_controls(lib),"core ABI admitted without optional status query");
    check((controls.loaded==nullptr)==(std::getenv("WEBZY_TEST_LEGACY_FEED")!=nullptr),"optional Load status query differs by fixture");
    check(!platform::webos::control_succeeded(0x100)&&platform::webos::control_succeeded(0x101),"normalize only the historical control return byte");
    check(platform::webos::run_starfish_preflight()==0,"preflight matches playback requirements");
    check(p.supports_hls(),"HLS capability");
    check(p.load({"http://test.invalid/fixture",0,12000}),"initial load");
    check(until(p,[&]{return p.state()==PlaybackState::Paused&&p.first_frame_shown();}),"paused preroll");
    check(p.hardware_video_plane(),"owner thread placement");
    {const auto stats=p.playback_statistics();check(stats.buffered_bytes==1024&&stats.buffer_capacity_bytes==128*1048576&&!stats.output_dropped_frames&&!stats.decoder_dropped_frames&&!stats.av_sync_seconds,"native diagnostics report actual forward buffer without inventing firmware frame or sync measurements");}
    check(until(p,[&]{return p.playback_statistics().input_bytes_per_second==0;}),"native rate baseline reports a measured zero for an unchanged paused cache");
    {auto info=p.playback_details();check(std::find(info.begin(),info.end(),"Effective audio gain: 200%")!=info.end(),"default TV reference gain");check(std::find(info.begin(),info.end(),"Audio path: PCM (stereo)")!=info.end(),"default TV session uses PCM");}
    check(p.set_video_viewport(1392,24,448,252)&&last_viewport==std::array<int,4>{1392,24,448,252}&&windows==1,"native guide scales the existing exported window");
    check(!p.set_video_viewport(1900,0,448,252),"offscreen native viewport rejected");
    check(p.set_video_viewport(0,0,1920,1080)&&last_viewport==std::array<int,4>{0,0,1920,1080}&&windows==1,"native guide restores fullscreen without creating a second window");
    check(p.try_seek_ms(2500),"seek accepted");check(p.seek_pending(),"seek pending");
    for(int i=0;i<30;++i)check(p.try_seek_ms(2500),"duplicate seek accepted without requeue");
    check(until(p,[&]{return !p.seek_pending()&&p.state()==PlaybackState::Paused;}),"paused seek landed");
    check(p.position_ms()>=2500&&p.position_ms()<3500,"seek target position");
    for(int i=0;i<40;++i){check(p.try_seek_ms(2500),"landed duplicate accepted");check(!p.seek_pending(),"landed duplicate does not restart seek");}
    check(p.try_play(),"play accepted");
    check(until(p,[&]{return p.state()==PlaybackState::Playing&&p.position_ms()>3000;}),"play after seek");
    p.pause();check(until(p,[&]{return p.state()==PlaybackState::Paused;}),"pause");
    auto before=p.position_ms();std::this_thread::sleep_for(40ms);check(p.position_ms()==before,"paused position stable");
    check(p.tracks().size()==2&&p.tracks()[0].selected,"native audio track list");
    p.select_track("audio",3);
    check(until(p,[&]{return !p.seek_pending()&&p.state()==PlaybackState::Paused&&p.first_frame_shown();}),"audio track reload preserves pause");
    check(p.tracks().size()==2&&p.tracks()[1].selected,"explicit native audio track selected");
    check(std::llabs(p.position_ms()-before)<1000,"audio track reload preserves position");
    p.stop();check(windows==0&&p.state()==PlaybackState::Idle,"unload and plane release");
    check(p.load({"http://test.invalid/av1-dovi-opus",0,12000}),"AV1 DV / Opus fixture starts");
    check(until(p,[&]{return p.first_frame_shown()&&p.state()==PlaybackState::Paused;}),"AV1 with Dolby Vision metadata keeps native feed and PCM rather than HEVC rejection");
    {auto info=p.playback_details();check(std::find(info.begin(),info.end(),"Dynamic range: Dolby Vision (Profile 10)")!=info.end()&&std::find(info.begin(),info.end(),"Video: AV1")!=info.end()&&std::find(info.begin(),info.end(),"Audio source: Opus / 6 ch")!=info.end()&&std::find(info.begin(),info.end(),"Audio path: PCM (stereo)")!=info.end()&&std::none_of(info.begin(),info.end(),[](const auto& line){return line.starts_with("TV capability:")||line.find("unverified")!=std::string::npos||line.starts_with("Presentation callbacks:");}),"Info describes the playing AV1/DV/Opus stream without internal diagnostics");}
    p.stop();check(windows==0,"AV1 plane released");
    check(p.load({"http://test.invalid/reject-native",2500,12000}),"native rejection fixture starts");
    check(until(p,[&]{return p.first_frame_shown()&&!p.seek_pending()&&p.state()==PlaybackState::Paused;}),"default PCM bypasses native refusal and resumes");
    {auto info=p.playback_details();check(std::find(info.begin(),info.end(),"Audio path: PCM (stereo)")!=info.end(),"default uses compatibility PCM");check(std::find(info.begin(),info.end(),"Effective audio gain: 200%")!=info.end(),"direct PCM uses reference gain");}
    check(p.position_ms()>=2500,"fallback preserves resume offset");
    p.stop();check(windows==0,"retry plane released");
    check(p.load({"http://test.invalid/reject-dts",1500,12000,false,2,-2}),"DTS native rejection fixture starts with preferred track");
    check(until(p,[&]{return p.first_frame_shown()&&!p.seek_pending()&&p.state()==PlaybackState::Paused;}),"default PCM bypasses DTS rejection");
    {auto info=p.playback_details();check(std::find(info.begin(),info.end(),"Audio path: PCM (stereo)")!=info.end(),"DTS uses PCM");}
    check(p.tracks().size()==2&&p.tracks()[1].selected&&p.position_ms()>=1500,"DTS retry retains saved track and resume position");
    p.stop();check(windows==0,"DTS retry plane released");
    p.set_allow_audio_downmix(false);
    check(p.load({"http://test.invalid/reject-native",0,12000}),"native rejection with downmix disabled starts");
    check(until(p,[&]{return p.state()==PlaybackState::Error;}),"disabled downmix refuses retry");
    p.stop();p.set_allow_audio_downmix(true);
    check(p.load({"http://test.invalid/fixture",6000,12000}),"second load with resume");
    check(until(p,[&]{return !p.seek_pending()&&p.state()==PlaybackState::Paused;}),"initial resume preroll");
    check(p.position_ms()>=6000,"resume position");
    p.stop();check(windows==0,"second plane release");
    check(p.load({"http://test.invalid/fixture",10000,12000}),"load near end");
    check(p.try_play(),"play near end");
    check(until(p,[&]{return p.state()==PlaybackState::Ended;}),"EOS acknowledged");
    p.stop();check(windows==0,"EOS plane release");
    check(p.load({"http://test.invalid/fail",0,12000}),"async failing load starts");
    check(until(p,[&]{return p.state()==PlaybackState::Error;}),"async load error surfaced");
    check(p.error_message()=="synthetic open error","native demux error reaches UI interface");
    p.stop();check(windows==0&&p.available(),"failed load cleanup");
    check(p.load({"http://test.invalid/reject-native/start.m3u8",0,12000,true}),"HLS native rejection fixture starts");
    check(p.try_play(),"HLS fallback play");
    check(until(p,[&]{return p.first_frame_shown()&&p.state()==PlaybackState::Playing;}),"HLS uses PCM without native refusal");
    {auto info=p.playback_details();check(std::find(info.begin(),info.end(),"Audio path: PCM (stereo)")!=info.end()&&std::find(info.begin(),info.end(),"Effective audio gain: 200%")!=info.end(),"HLS PCM matches direct PCM reference gain");}
    p.stop();
    webzy::PlaybackSource silent{"http://test.invalid/video-only.m3u8",0,0,true};
    silent.expect_audio=true;
    check(p.load(silent)&&until(p,[&]{return p.state()==PlaybackState::Error&&p.missing_audio();}),"missing expected audio reported before playing silent video");
    p.play();
    check(!p.recovery_paused(),"early audio discovery failure preserves play intent");
    p.pause();
    check(p.recovery_paused(),"paused replacement stays paused");
    p.stop();silent.expect_audio=false;
    check(p.load(silent)&&p.try_play()&&until(p,[&]{return p.first_frame_shown();}),"intentional video-only playback remains supported");
    p.stop();
    check(p.load({"http://test.invalid/start.m3u8",0,0,true}),"default HLS load");
    check(p.try_play()&&until(p,[&]{return p.first_frame_shown()&&p.state()==PlaybackState::Playing;}),"default HLS presentation");
    {auto info=p.playback_details();check(std::find(info.begin(),info.end(),"Audio path: PCM (stereo)")!=info.end()&&std::find(info.begin(),info.end(),"Effective audio gain: 200%")!=info.end(),"ordinary HLS uses same PCM and gain as original file");}
    p.stop();
    p.set_presentation_preferences(100,350);
    check(p.load({"http://test.invalid/start.m3u8",0,0,true}),"HLS load");
    check(p.try_play(),"HLS play");
    check(until(p,[&]{return p.state()==PlaybackState::Playing&&p.first_frame_shown();}),"HLS presentation");
    check(until(p,[&]{return audio_enabled();}),"replacement HLS sink receives volume after accepting audio");
    check(!p.try_seek_ms(5000),"HLS native seek rejected; restart at server offset");
    {auto info=p.playback_details();check(std::find(info.begin(),info.end(),"Effective audio gain: 700%")!=info.end(),"HLS session receives doubled selected audio boost");check(std::find(info.begin(),info.end(),"Audio path: PCM (stereo)")!=info.end(),"boosted mock demux advertises PCM");}
    p.stop();check(windows==0,"HLS plane release");
    p.set_allow_audio_downmix(false);
    check(p.load({"http://test.invalid/fixture",0,12000}),"native preference load with boost selected");
    check(until(p,[&]{return p.state()==PlaybackState::Paused&&p.first_frame_shown();}),"native preference preroll");
    {auto info=p.playback_details();check(std::find(info.begin(),info.end(),"Audio path: Native compressed audio")!=info.end(),"downmix off retains native compressed audio");check(std::find(info.begin(),info.end(),"Effective audio gain: 100%")!=info.end(),"downmix off skips PCM boost");}
    p.stop();p.set_allow_audio_downmix(true);p.set_presentation_preferences(100,100);
    check(p.load({"http://test.invalid/subtitles",0,12000}),"subtitle fixture load");
    check(until(p,[&]{return p.first_frame_shown()&&p.state()==PlaybackState::Paused;}),"subtitle fixture preroll");
    check(p.tracks().size()==4&&p.subtitle_text().empty(),"embedded subtitle discovered but off");
    p.select_track("sub",4);check(p.subtitle_text()=="Hi","subtitle text visible without native reload");
    webzy::SubtitleStyle style;style.respect_ass=false;style.bold=true;p.set_subtitle_style(style,150);
    check(p.subtitle_text()=="Hi"&&windows==1,"custom subtitle style retains native text and active session");
    p.set_subtitle_style(webzy::SubtitleStyle{},100);
    p.set_subtitle_delay_ms(10000);check(p.subtitle_text().empty(),"positive subtitle delay suppresses cue before adjusted start");
    p.set_subtitle_delay_ms(0);check(p.subtitle_text()=="Hi","reset returns text cue without restarting");
    p.select_track("sub",0);check(p.subtitle_text().empty()&&windows==1,"subtitle off retains video plane");
    p.select_track("sub",5);check(!p.tracks().back().selected,"PGS selection blocked by default");
    p.stop();check(windows==0,"subtitle fixture cleanup");
    check(p.load({"http://test.invalid/subtitles-seek",40000,90000,false,-1,3}),"long subtitle fixture resume");
    check(until(p,[&]{return p.first_frame_shown()&&!p.seek_pending()&&p.state()==PlaybackState::Paused;}),"long subtitle fixture resume presented");
    check(p.position_ms()>=40000&&p.subtitle_text()=="Hi","initial resumed subtitle uses media clock");
    check(p.try_seek_ms(2000),"backward subtitle seek accepted");
    check(until(p,[&]{return !p.seek_pending()&&p.state()==PlaybackState::Paused;}),"backward subtitle seek presented");
    check(p.position_ms()>=2000&&p.position_ms()<3000&&p.subtitle_text()=="Hi","new cue retained during backward seek while old frame timestamp is still active");
    p.stop();check(windows==0,"backward subtitle seek cleanup");
    for(int i=0;i<16;++i){
        check(p.load({"http://test.invalid/fixture",0,12000}),"repeated native load beyond old limit");
        check(until(p,[&]{return p.first_frame_shown()&&p.state()==PlaybackState::Paused;}),"repeated native preroll");
        p.stop();check(windows==0&&p.available(),"repeated destructor and plane release");
    }
    // Alternate live and VOD in the same process, including cancellation before first frame.
    for(int i=0;i<6;++i){
        check(p.load({"http://test.invalid/start.m3u8",0,0,true}),"mixed lifecycle HLS load");
        p.play();
        if(i%2==0)check(until(p,[&]{return p.first_frame_shown();}),"mixed lifecycle HLS presentation");
        p.stop();check(windows==0&&p.available(),"mixed lifecycle HLS cleanup");
        check(p.load({"http://test.invalid/fixture",0,12000}),"mixed lifecycle VOD load");
        check(until(p,[&]{return p.first_frame_shown()&&p.state()==PlaybackState::Paused;}),"mixed lifecycle VOD presentation");
        p.stop();check(windows==0&&p.available(),"mixed lifecycle VOD cleanup");
    }
    party_native(p);
    std::cout<<"Native controller fake-ABI tests passed (no real hardware or FFmpeg)\n";
}
