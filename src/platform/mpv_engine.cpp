#include "platform/mpv_engine.h"

#include <mpv/client.h>
#include <mpv/render.h>

#include <clocale>
#include <cmath>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <cstring>

#include "util/log.h"
#include "util/media_info.h"

namespace platform {
namespace {
constexpr const char* kReconnect="reconnect=1,reconnect_on_network_error=1,reconnect_on_http_error=5xx,reconnect_delay_max=5,reconnect_max_retries=2,reconnect_delay_total_max=10";
}

MpvPlaybackEngine::MpvPlaybackEngine() : buf_(static_cast<size_t>(kW) * kH * 4, 0) {
    std::setlocale(LC_NUMERIC, "C");  // libmpv refuses to start under another numeric locale
    h_ = mpv_create();
    if (!h_) { WLOG_E("mpv: mpv_create failed"); return; }
    mpv_set_option_string(h_, "vo", "libmpv");
    mpv_set_option_string(h_, "hwdec", "auto-copy"); // hardware decode with CPU copy for SDL software renderer
    mpv_set_option_string(h_, "volume-max", "400");
    // Keep PCM device negotiation; compressed passthrough needs explicit device support.
    mpv_set_option_string(h_, "audio-spdif", "");
    mpv_set_option_string(h_, "terminal", "no");
    mpv_set_option_string(h_, "ytdl", "no");
    mpv_set_option_string(h_, "input-default-bindings", "no");
    mpv_set_option_string(h_, "input-vo-keyboard", "no");
    mpv_set_option_string(h_, "idle", "yes");
    mpv_set_option_string(h_, "keep-open", "no");
    mpv_set_option_string(h_, "user-agent", "Webzy/0.1");
    mpv_set_option_string(h_, "tls-verify", "yes");
    // HTTP reconnect resumes the same seekable resource, not a new player/session.
    if(mpv_set_option_string(h_,"stream-lavf-o",kReconnect)<0)WLOG_W("mpv: HTTP reconnect options unavailable");
    if(mpv_set_option_string(h_,"demuxer-lavf-o",kReconnect)<0)WLOG_W("mpv: nested HTTP reconnect options unavailable");
    mpv_set_option_string(h_,"network-timeout","15");
    mpv_set_option_string(h_,"cache","yes");
    mpv_set_option_string(h_,"cache-on-disk","no");
    mpv_set_option_string(h_,"cache-pause","yes");
    mpv_set_option_string(h_,"cache-pause-initial","no");
    mpv_set_option_string(h_,"cache-pause-wait","3");
    if(const char* ca=std::getenv("SSL_CERT_FILE");ca&&*ca) mpv_set_option_string(h_,"tls-ca-file",ca);
    else if (std::filesystem::exists("/etc/ssl/certs/ca-certificates.crt")) mpv_set_option_string(h_, "tls-ca-file", "/etc/ssl/certs/ca-certificates.crt");
    if (mpv_initialize(h_) < 0) { WLOG_E("mpv: mpv_initialize failed"); mpv_terminate_destroy(h_); h_ = nullptr; return; }
    mpv_request_log_messages(h_, "warn");
    mpv_observe_property(h_, 0, "time-pos", MPV_FORMAT_DOUBLE);
    mpv_observe_property(h_, 0, "duration", MPV_FORMAT_DOUBLE);
    mpv_observe_property(h_, 0, "paused-for-cache", MPV_FORMAT_FLAG);

    mpv_render_param params[] = {{MPV_RENDER_PARAM_API_TYPE, const_cast<char*>(MPV_RENDER_API_TYPE_SW)},
                                 {MPV_RENDER_PARAM_INVALID, nullptr}};
    if (mpv_render_context_create(&rc_, h_, params) < 0) {
        WLOG_E("mpv: software render context failed");
        mpv_terminate_destroy(h_);
        h_ = nullptr;
        rc_ = nullptr;
        return;
    }
    WLOG_I("mpv: ready (client API %lu)", static_cast<unsigned long>(mpv_client_api_version()));
}

MpvPlaybackEngine::~MpvPlaybackEngine() {
    if (rc_) mpv_render_context_free(rc_);  // must go before the handle
    if (h_) mpv_terminate_destroy(h_);
}

void MpvPlaybackEngine::set_allow_audio_downmix(bool allow){
    if(h_&&mpv_set_property_string(h_,"audio-channels",allow?"auto-safe":"auto")<0)WLOG_W("mpv: audio channel preference rejected");
}
void MpvPlaybackEngine::set_presentation_preferences(int subtitle_size,int audio_boost) {
    if(!h_)return;
    double scale=subtitle_size/100.0,volume=audio_boost;
    mpv_set_property(h_,"sub-scale",MPV_FORMAT_DOUBLE,&scale);
    mpv_set_property(h_,"volume",MPV_FORMAT_DOUBLE,&volume);
}
void MpvPlaybackEngine::set_subtitle_style(const webzy::SubtitleStyle& style,int size){
    if(!h_)return;
    const auto s=webzy::normalize_subtitle_style(style);
    auto option=[this](const char* key,const std::string& value){
        if(mpv_set_property_string(h_,key,value.c_str())>=0)return true;
        const std::string name=std::string("options/")+key;
        return mpv_set_property_string(h_,name.c_str(),value.c_str())>=0;
    };
    auto color=[](uint32_t rgb,int alpha){char b[10];std::snprintf(b,sizeof(b),"#%02X%06X",static_cast<unsigned>(alpha)&0xffu,static_cast<unsigned>(rgb)&0xffffffu);return std::string(b);};
    const char* fonts[]={"sans-serif","serif","monospace"};
    const char* align[]={"bottom","center","top"};
    option("sub-scale",std::to_string(std::clamp(size,50,200)/100.0));
    option("sub-font",fonts[s.font]);option("sub-bold",s.bold?"yes":"no");
    option("sub-color",color(webzy::subtitle_colors[s.color],255));
    option("sub-border-color",color(s.color==4?0xffffff:0,255));
    option("sub-border-size",std::to_string(s.outline));
    // Current mpv supports explicit background styles; older releases enable
    // a box implicitly when sub-back-color is nontransparent.
    const auto background=color(webzy::subtitle_backgrounds[s.background],s.opacity*255/100);
    if(s.opacity>0&&option("sub-border-style","background-box")){
        option("sub-back-color",background);
    }else if(s.opacity>0&&option("sub-border-style","opaque-box")){
        option("sub-border-color",background);
        option("sub-back-color",color(0,190));
    }else if(option("sub-border-style","outline-and-shadow")){
        option("sub-back-color",color(0,190));
    }else{
        option("sub-shadow-color",color(0,190));
        option("sub-back-color",background);
    }
    option("sub-shadow-offset",std::to_string(s.shadow));
    option("sub-align-y",align[s.position]);
    option("sub-margin-y",std::to_string(34+(s.position==1?0:s.offset*720/100)));
    option("sub-ass-override",s.respect_ass?"no":"strip");
}
void MpvPlaybackEngine::set_hwdec(bool enabled) {
    if (h_) mpv_set_property_string(h_, "hwdec", enabled ? "auto-copy" : "no");
}

bool MpvPlaybackEngine::using_software_video_decode() const {
    if(!h_||!loaded_||!have_frame_)return false;
    char* v=mpv_get_property_string(h_,"hwdec-current");
    bool software=v&&std::strcmp(v,"no")==0; if(v)mpv_free(v); return software;
}

bool MpvPlaybackEngine::load(const webzy::PlaybackSource& src) {
    error_message_.clear();
    if (!ok() || src.url.empty()) {error_message_="Desktop playback backend or media source unavailable";return false;}
    // Apply each time so switching between VOD and a live/room stream cannot inherit a large cache.
    auto cache_option=[this](const char* key,const char* value){
        const std::string name=std::string("options/")+key;
        if(mpv_set_property_string(h_,name.c_str(),value)<0)WLOG_W("mpv: cache option %s rejected",key);
    };
    // Explicit Plex DVR offsets already position the playlist. Do not let FFmpeg
    // jump to its usual live start near the end. Restore defaults for every other load.
    const auto demux_options=std::string(kReconnect)+(src.live_offset?",live_start_index=0":"");
    if(mpv_set_property_string(h_,"options/demuxer-lavf-o",demux_options.c_str())<0)
        WLOG_W("mpv: HLS start option unavailable");
    cache_option("cache-secs",src.low_latency?"8":"300");
    cache_option("cache-pause-wait",src.low_latency?"1":"3");
    cache_option("demuxer-max-bytes",src.low_latency?"32MiB":"512MiB");
    cache_option("demuxer-max-back-bytes",src.low_latency?"4MiB":"32MiB");
    drain_events();  // discard events still queued from the previous stream before the new one starts
    ended_ = errored_ = have_frame_ = loaded_ = false;
    loading_ = true;
    cache_paused_=seeking_=presentation_started_=false;
    want_pause_ = true;
    pos_ms_ = src.start_ms;
    subtitle_pos_ms_.reset();
    dur_ms_ = src.duration_hint_ms;
    preferred_audio_index_=src.hls?-1:src.preferred_audio_index;
    preferred_subtitle_index_=src.hls?-1:src.preferred_subtitle_index;
    if(preferred_subtitle_index_!=-1)mpv_set_property_string(h_,"sid","no");
    mpv_set_property_string(h_, "pause", "yes");
    set_rate(1.0);
    char start[32];
    std::snprintf(start, sizeof start, "%.3f", static_cast<double>(src.start_ms) / 1000.0);
    mpv_set_property_string(h_, "start", start);
    const char* cmd[] = {"loadfile", src.url.c_str(), nullptr};
    const int rc = mpv_command(h_, cmd);
    if (rc < 0) { WLOG_E("mpv: loadfile failed: %s", mpv_error_string(rc)); loading_ = false; errored_ = true; error_message_=mpv_error_string(rc);return false; }
    return true;
}

void MpvPlaybackEngine::play() { (void)try_play(); }
bool MpvPlaybackEngine::try_play() { if (!h_ || mpv_set_property_string(h_, "pause", "no") < 0) return false; want_pause_=false; return true; }
void MpvPlaybackEngine::pause() { want_pause_ = true; if (h_) mpv_set_property_string(h_, "pause", "yes"); }

void MpvPlaybackEngine::seek_ms(int64_t ms) { (void)try_seek_ms(ms); }
bool MpvPlaybackEngine::try_seek_ms(int64_t ms) {
    if (!h_) return false;
    drain_events();
    if (!loaded_) return false;
    char t[32];
    std::snprintf(t, sizeof t, "%.3f", static_cast<double>(ms < 0 ? 0 : ms) / 1000.0);
    const char* cmd[] = {"seek", t, "absolute+exact", nullptr};
    if (mpv_command(h_, cmd) < 0) return false;
    seeking_=true;
    presentation_started_=false;
    subtitle_pos_ms_.reset();
    return true;
}

std::optional<std::pair<int64_t,int64_t>> MpvPlaybackEngine::cached_seek_window_ms() const {
    if(!loaded_||!h_||!have_frame_)return {};
    mpv_node root{};if(mpv_get_property(h_,"demuxer-cache-state",MPV_FORMAT_NODE,&root)<0)return {};
    auto field=[](const mpv_node& n,const char* key)->const mpv_node*{
        if(n.format!=MPV_FORMAT_NODE_MAP||!n.u.list)return nullptr;
        for(int i=0;i<n.u.list->num;++i)if(std::strcmp(n.u.list->keys[i],key)==0)return &n.u.list->values[i];
        return nullptr;
    };
    std::optional<std::pair<int64_t,int64_t>> out;
    const auto* ranges=field(root,"seekable-ranges");
    if(ranges&&ranges->format==MPV_FORMAT_NODE_ARRAY&&ranges->u.list){
        for(int i=0;i<ranges->u.list->num;++i){const auto& range=ranges->u.list->values[i];const auto* a=field(range,"start");const auto* b=field(range,"end");
            if(!a||!b||a->format!=MPV_FORMAT_DOUBLE||b->format!=MPV_FORMAT_DOUBLE)continue;
            const double lo=a->u.double_,hi=b->u.double_;
            if(!std::isfinite(lo)||!std::isfinite(hi)||lo<0||hi<=lo||hi>604800)continue;
            const auto start=static_cast<int64_t>(std::ceil(lo*1000)),end=static_cast<int64_t>(std::floor(hi*1000));
            if(pos_ms_>=start-1000&&pos_ms_<=end+1000&&end>start){out=std::pair{start,end};break;}
        }
    }
    mpv_free_node_contents(&root);return out;
}

void MpvPlaybackEngine::set_rate(double rate) { if(h_) mpv_set_property(h_, "speed", MPV_FORMAT_DOUBLE, &rate); }

void MpvPlaybackEngine::stop() {
    if (h_) { const char* cmd[] = {"stop", nullptr}; mpv_command(h_, cmd); }
    loading_ = loaded_ = ended_ = errored_ = have_frame_ = false;
    pos_ms_ = dur_ms_ = 0;
    subtitle_pos_ms_.reset();
    cache_paused_=seeking_=presentation_started_=false;
    preferred_audio_index_=preferred_subtitle_index_=-1;
    if (h_) drain_events();  // the stop's own end-of-file event must not be mistaken for the next stream's
    loading_ = loaded_ = ended_ = errored_ = false;
}

webzy::PlaybackState MpvPlaybackEngine::state() const {
    if (errored_) return webzy::PlaybackState::Error;
    if (ended_) return webzy::PlaybackState::Ended;
    if (loading_ && !loaded_) return webzy::PlaybackState::Loading;
    if (!loaded_) return webzy::PlaybackState::Idle;
    return want_pause_ ? webzy::PlaybackState::Paused : webzy::PlaybackState::Playing;
}

void MpvPlaybackEngine::drain_events() {
    for (;;) {
        mpv_event* ev = mpv_wait_event(h_, 0);
        if (ev->event_id == MPV_EVENT_NONE) return;
        switch (ev->event_id) {
            case MPV_EVENT_SEEK: seeking_=true;presentation_started_=false;subtitle_pos_ms_.reset();break;
            case MPV_EVENT_PLAYBACK_RESTART: seeking_=false;presentation_started_=loaded_;break;
            case MPV_EVENT_FILE_LOADED: {
                loaded_=true;loading_=false;
                if (preferred_audio_index_ >= 0 || preferred_subtitle_index_ >= 0) {
                    for (const auto& t : tracks()) {
                        if (t.stream_index < 0 || t.selected) continue;
                        if (t.type == "audio" && t.stream_index == preferred_audio_index_) select_track("audio", t.id);
                        if (t.type == "sub" && t.stream_index == preferred_subtitle_index_) select_track("sub", t.id);
                    }
                }
                preferred_audio_index_=preferred_subtitle_index_=-1;
                WLOG_I("mpv: file loaded");break;
            }
            case MPV_EVENT_END_FILE: {
                const auto* ef = static_cast<mpv_event_end_file*>(ev->data);
                seeking_=false;
                if (!loading_ && !loaded_) break;  // belongs to a stream we already stopped
                if (ef->reason == MPV_END_FILE_REASON_EOF) { ended_ = true; WLOG_I("mpv: end of file"); }
                else if (ef->reason == MPV_END_FILE_REASON_ERROR) {
                    errored_ = true;error_message_=mpv_error_string(ef->error);
                    WLOG_E("mpv: playback error: %s", mpv_error_string(ef->error));
                }
                break;
            }
            case MPV_EVENT_PROPERTY_CHANGE: {
                const auto* p = static_cast<mpv_event_property*>(ev->data);
                if (std::strcmp(p->name, "paused-for-cache") == 0) {
                    cache_paused_ = (loading_ || loaded_) && p->format == MPV_FORMAT_FLAG &&
                                    p->data && *static_cast<int*>(p->data) != 0;
                    break;
                }
                if (!loaded_) break;  // stale values from the previous stream until the new one is up
                if (p->format == MPV_FORMAT_DOUBLE && p->data) {
                    const double v = *static_cast<double*>(p->data);
                    if (std::strcmp(p->name, "time-pos") == 0) pos_ms_ = static_cast<int64_t>(v * 1000.0);
                    else if (std::strcmp(p->name, "duration") == 0) dur_ms_ = static_cast<int64_t>(v * 1000.0);
                }
                break;
            }
            case MPV_EVENT_LOG_MESSAGE: {
                const auto* m = static_cast<mpv_event_log_message*>(ev->data);
                std::string text = m->text ? m->text : "";
                while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) text.pop_back();
                WLOG_W("mpv[%s] %s", m->prefix ? m->prefix : "", text.c_str());
                break;
            }
            default: break;
        }
    }
}

void MpvPlaybackEngine::render_frame() {
    int size[2] = {kW, kH};
    size_t stride = static_cast<size_t>(kW) * 4;
    const char* fmt = "rgb0";
    mpv_render_param p[] = {{MPV_RENDER_PARAM_SW_SIZE, size},
                            {MPV_RENDER_PARAM_SW_FORMAT, const_cast<char*>(fmt)},
                            {MPV_RENDER_PARAM_SW_STRIDE, &stride},
                            {MPV_RENDER_PARAM_SW_POINTER, buf_.data()},
                            {MPV_RENDER_PARAM_INVALID, nullptr}};
    if (mpv_render_context_render(rc_, p) >= 0) {
        have_frame_ = true;
        // During startup and seek, mpv can be waiting for this thread to
        // submit another frame. A synchronous property read here can stall
        // presentation long enough to exhaust the audio buffer.
        if (!presentation_started_ || seeking_ || ended_ || errored_) return;
        // Rendering can wait for the next presentation. A time-pos event
        // drained before that wait belongs to the preceding video frame.
        double seconds=0;
        if(mpv_get_property(h_,"time-pos",MPV_FORMAT_DOUBLE,&seconds)>=0&&
           std::isfinite(seconds)&&seconds>=0&&seconds<=604800)
            subtitle_pos_ms_=static_cast<int64_t>(std::llround(seconds*1000.0));
        else subtitle_pos_ms_.reset();
    }
}

void MpvPlaybackEngine::update(int) {
    if (!ok()) return;
    drain_events();
    if (mpv_render_context_update(rc_) & MPV_RENDER_UPDATE_FRAME) render_frame();
}

namespace {
std::string get_prop(mpv_handle* h, const std::string& name) {
    char* v = mpv_get_property_string(h, name.c_str());
    if (!v) return {};
    std::string out = v;
    mpv_free(v);
    return out;
}
}  // namespace

webzy::PlaybackStatistics MpvPlaybackEngine::playback_statistics() const {
    webzy::PlaybackStatistics out;
    if(!ok()||!loaded_||ended_||errored_)return out;
    auto count=[&](const char* name)->std::optional<int64_t>{
        int64_t value=0;
        if(mpv_get_property(h_,name,MPV_FORMAT_INT64,&value)<0||value<0)return {};
        return value;
    };
    auto seconds=[&](const char* name,double min,double max)->std::optional<double>{
        double value=0;
        if(mpv_get_property(h_,name,MPV_FORMAT_DOUBLE,&value)<0||!std::isfinite(value)||value<min||value>max)return {};
        return value;
    };
    if(!seeking_){
        out.buffered_seconds=seconds("demuxer-cache-duration",0,604800);
        out.input_bytes_per_second=count("cache-speed");
        mpv_node root{};
        if(mpv_get_property(h_,"demuxer-cache-state",MPV_FORMAT_NODE,&root)>=0){
            if(root.format==MPV_FORMAT_NODE_MAP&&root.u.list){
                for(int i=0;i<root.u.list->num;++i){
                    const auto& value=root.u.list->values[i];
                    if(std::strcmp(root.u.list->keys[i],"fw-bytes")==0&&value.format==MPV_FORMAT_INT64&&value.u.int64>=0){out.buffered_bytes=value.u.int64;break;}
                }
            }
            mpv_free_node_contents(&root);
        }
        if(have_frame_&&!cache_paused_)out.av_sync_seconds=seconds("avsync",-3600,3600);
    }
    if(have_frame_){
        out.output_dropped_frames=count("frame-drop-count");
        out.decoder_dropped_frames=count("decoder-frame-drop-count");
    }
    return out;
}
std::string MpvPlaybackEngine::subtitle_rendering_method(){return loaded_?"Local libmpv":std::string{};}

std::vector<std::string> MpvPlaybackEngine::playback_details() {
    std::vector<std::string> out;
    if(!ok()||!loaded_)return out;
    auto add=[&](const char* label,const std::string& value){if(!value.empty())out.push_back(std::string(label)+value);};
    auto prop=[&](const char* name){return get_prop(h_,name);};
    add("Video: ",util::media_codec(prop("video-format")));
    auto w=prop("width"),h=prop("height");if(!w.empty()&&!h.empty())add("Video dimensions: ",w+" x "+h);
    add("Frame rate: ",util::media_fps(util::media_number(prop("container-fps"))));
    const auto gamma=prop("video-params/gamma");
    if(gamma=="pq")add("Dynamic range: ","HDR (PQ)");else if(gamma=="hlg")add("Dynamic range: ","HLG");
    else if(gamma=="bt.1886"||gamma=="srgb"||gamma=="gamma2.2"||gamma=="gamma2.4"||gamma=="gamma2.6"||gamma=="gamma2.8")add("Dynamic range: ","SDR");
    add("Color primaries: ",util::media_codec(prop("video-params/primaries")));
    add("Decoded pixel format: ",util::media_codec(prop("video-params/pixelformat")));
    add("Video bitrate: ",util::media_bitrate(util::media_number(prop("video-bitrate"))/1000));
    for(const auto& t:tracks())if(t.type=="audio"&&t.selected){auto value=util::media_codec(t.codec);if(t.channels>0)value+=(value.empty()?"":" / ")+std::to_string(t.channels)+" ch";add("Audio source: ",value);add("Audio language: ",t.lang);break;}
    add("Audio bitrate: ",util::media_bitrate(util::media_number(prop("audio-bitrate"))/1000));
    const auto fmt=prop("audio-out-params/format"),output=prop("audio-out-params/channel-count");
    if(!fmt.empty())add("Audio path: ",(fmt.find("spdif")!=std::string::npos?std::string("Compressed passthrough"):std::string("PCM"))+(output.empty()?"":" / "+output+" ch"));
    const auto hw=prop("hwdec-current");if(!hw.empty())add("Video decoding: ",hw=="no"?"Software":"Hardware");
    return out;
}

std::vector<webzy::Track> MpvPlaybackEngine::tracks() {
    std::vector<webzy::Track> out;
    if (!ok() || !loaded_) return out;
    const int n = std::atoi(get_prop(h_, "track-list/count").c_str());
    for (int i = 0; i < n; ++i) {
        const std::string base = "track-list/" + std::to_string(i) + "/";
        const std::string type = get_prop(h_, base + "type");
        if (type != "audio" && type != "sub") continue;
        webzy::Track t;
        t.type = type;
        t.id = std::atoi(get_prop(h_, base + "id").c_str());
        auto index=get_prop(h_,base+"ff-index");
        if(!index.empty()&&index.size()<6&&index.find_first_not_of("0123456789")==std::string::npos)t.stream_index=std::atoi(index.c_str());
        t.title = get_prop(h_, base + "title");
        t.lang = get_prop(h_, base + "lang");
        t.codec = get_prop(h_, base + "codec");
        t.channels = std::atoi(get_prop(h_, base + "demux-channel-count").c_str());
        t.selected = get_prop(h_, base + "selected") == "yes";
        t.forced = get_prop(h_, base + "forced") == "yes";
        t.is_default = get_prop(h_, base + "default") == "yes";
        if (t.id > 0) out.push_back(std::move(t));
    }
    return out;
}

void MpvPlaybackEngine::select_track(const std::string& type, int id) {
    if (!h_) return;
    const std::string v = id > 0 ? std::to_string(id) : "no";
    mpv_set_property_string(h_, type == "audio" ? "aid" : "sid", v.c_str());
}

void MpvPlaybackEngine::set_picture_mode(int mode){
    if(!h_)return;
    if(mpv_set_property_string(h_,"keepaspect",mode==2?"no":"yes")<0)WLOG_W("mpv: picture aspect preference rejected");
    if(mpv_set_property_string(h_,"panscan",mode==1?"1":"0")<0)WLOG_W("mpv: picture fill preference rejected");
}
void MpvPlaybackEngine::set_audio_processing(int delay_ms,bool night_mode){
    if(!h_)return;
    double seconds=std::clamp(delay_ms,-2000,2000)/1000.0;
    if(mpv_set_property(h_,"audio-delay",MPV_FORMAT_DOUBLE,&seconds)<0)WLOG_W("mpv: audio delay rejected");
    // PCM-only dynamic-range compression, not loudness normalization or passthrough.
    if(mpv_set_property_string(h_,"af",night_mode?"lavfi=[acompressor=threshold=0.125:ratio=4:attack=20:release=250:makeup=2]":"")<0)WLOG_W("mpv: night mode filter unavailable");
}
void MpvPlaybackEngine::set_subtitle_delay_ms(int ms){if(h_){double seconds=ms/1000.0;mpv_set_property(h_,"sub-delay",MPV_FORMAT_DOUBLE,&seconds);}}

void MpvPlaybackEngine::set_preferences(const std::string& audio_lang, bool subtitles_on, const std::string& subtitle_lang) {
    if (!h_) return;
    mpv_set_property_string(h_, "alang", audio_lang.c_str());
    mpv_set_property_string(h_, "slang", subtitle_lang.c_str());
    mpv_set_property_string(h_, "sid", subtitles_on ? "auto" : "no");
    mpv_set_property_string(h_, "aid", "auto");
}

bool MpvPlaybackEngine::video_frame(webzy::VideoFrame& out) {
    if (!have_frame_) return false;
    out = {buf_.data(), kW, kH, kW * 4};
    return true;
}

}  // namespace platform
