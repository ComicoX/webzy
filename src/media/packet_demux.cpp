// SPDX-License-Identifier: GPL-3.0-or-later
#include "media/packet_demux.h"
#include "media/pcm_gain.h"
#include "media/http_range.h"
#include "media/hls_stream.h"
#include "media/srt.h"
#include "util/json.h"
#include <cstdio>
#include <cstring>
extern "C" {
#include <libavutil/mem.h>
#include <libavformat/avformat.h>
#include <libavcodec/bsf.h>
#include <libavcodec/avcodec.h>
#include <libswresample/swresample.h>
#include <libavutil/error.h>
#include <libavutil/mathematics.h>
#include <libavutil/dovi_meta.h>
#include <libavutil/mastering_display_metadata.h>
}
#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <optional>
#include <utility>
namespace media {
namespace {
constexpr AVRational ns{1,1000000000};
std::string av_error(int code){char text[AV_ERROR_MAX_STRING_SIZE]{};av_strerror(code,text,sizeof text);return text;}
}
struct PacketDemux::Impl {
    AVFormatContext* fmt=nullptr;
    AVIOContext* io=nullptr;
    std::unique_ptr<HttpRange> http;
    std::unique_ptr<HlsStream> hls;
    std::unique_ptr<ReadAhead> ahead;
    int64_t network_size=-1;
    bool network_read_failed=false,network_transient=false;
    AVBSFContext* bsf=nullptr;
    AVPacket* input=av_packet_alloc();
    AVPacket* output=av_packet_alloc();
    int video=-1,audio=-1;
    AVCodecContext* decoder=nullptr;
    AVFrame* frame=av_frame_alloc();
    SwrContext* swr=nullptr;
    AVChannelLayout layout{};
    int source_rate=0,source_format=-1;
    bool audio_draining=false,audio_done=false,have_clock=false;
    int64_t next_ns=0;
    std::vector<unsigned char> pcm_pending;
    int64_t pcm_pts=0;
    int aac_freq=-1,aac_channels=0;
    bool eof=false,flushed=false;
    int64_t origin_ns=0;
    StreamInfo info;
    std::vector<webzy::Track> tracks;
    std::vector<webzy::SubtitleFont> fonts;
    std::string error;
    std::function<bool()> cancel;
    ~Impl(){if(ahead)ahead->stop();swr_free(&swr);av_channel_layout_uninit(&layout);av_frame_free(&frame);avcodec_free_context(&decoder);av_packet_free(&input);av_packet_free(&output);av_bsf_free(&bsf);avformat_close_input(&fmt);if(io){av_freep(&io->buffer);avio_context_free(&io);}}
    bool cancelled() const noexcept {try{return cancel&&cancel();}catch(...){return true;}}
    static int interrupt(void* p){return static_cast<Impl*>(p)->cancelled()?1:0;}
    static int http_read(void* opaque,uint8_t* dst,int n) noexcept {
        auto& p=*static_cast<Impl*>(opaque);
        try {
            auto got=p.ahead->read(dst,n);if(got>0)return got;if(got==0)return AVERROR_EOF;
            if(p.cancelled())return AVERROR_EXIT;
            auto failure=p.ahead->failure();p.network_read_failed=true;p.network_transient=failure.second;
            p.error=failure.first.empty()?"Media network read failed":std::move(failure.first);return AVERROR(EIO);
        }
        catch(...){return AVERROR(EIO);}
    }
    static int64_t http_seek(void* opaque,int64_t offset,int whence) noexcept {
        auto& p=*static_cast<Impl*>(opaque);whence&=~AVSEEK_FORCE;
        try {
            if(whence==AVSEEK_SIZE)return p.network_size;
            int64_t base=whence==SEEK_SET?0:whence==SEEK_CUR?p.ahead->tell():whence==SEEK_END?p.network_size:-1;
            if(base<0||offset < -base||offset>p.network_size-base)return AVERROR(EINVAL);
            auto target=base+offset;return p.ahead->seek(target)?target:AVERROR(EIO);
        }catch(...){return AVERROR(EIO);}
    }
    static int deny_nested_io(AVFormatContext*,AVIOContext**,const char*,int,AVDictionary**){return AVERROR(EACCES);}
    bool fail(const char* stage,int code){error=std::string(stage)+": "+av_error(code);return false;}
    // Compatibility output: stereo 48 kHz S16, not lossless passthrough.
    int audio_boost=100;
    bool allow_audio_downmix=true;
    bool open_pcm(AVCodecParameters* par,AVRational tb){
        auto* codec=avcodec_find_decoder(par->codec_id);
        if(!codec||!frame){error="software audio decoder unavailable";return false;}
        decoder=avcodec_alloc_context3(codec);
        if(!decoder){error="audio decoder allocation failed";return false;}
        int rc=avcodec_parameters_to_context(decoder,par);
        if(rc<0)return fail("audio codec parameters",rc);
        decoder->pkt_timebase=tb;decoder->thread_count=1;
        if((rc=avcodec_open2(decoder,codec,nullptr))<0)return fail("open audio decoder",rc);
        info.audio_codec="PCM";aac_freq=-1;return true;
    }
    // 1: output, 0: need input, 2: drained, -1: error.
    int pcm_frame(EncodedPacket& dest){
        for(;;){
            int rc=avcodec_receive_frame(decoder,frame);
            if(rc==AVERROR(EAGAIN))return 0;
            if(rc!=0&&rc!=AVERROR_EOF){fail("decode audio",rc);return -1;}
            const bool drain=rc==AVERROR_EOF;
            if(drain&&!swr)return 2;
            if(!drain){
                if(frame->sample_rate<=0||frame->sample_rate>384000||frame->nb_samples<=0||frame->nb_samples>262144||frame->ch_layout.nb_channels<=0||frame->ch_layout.nb_channels>32){error="invalid decoded audio format";return -1;}
                if(!allow_audio_downmix&&frame->ch_layout.nb_channels>2){error="Decoded audio requires prohibited downmix";return -1;}
                if(!swr||source_rate!=frame->sample_rate||source_format!=frame->format||av_channel_layout_compare(&layout,&frame->ch_layout)!=0){
                    if(swr&&swr_get_delay(swr,48000)>0){error="audio format changed with buffered samples";return -1;}
                    swr_free(&swr);av_channel_layout_uninit(&layout);
                    if(av_channel_layout_copy(&layout,&frame->ch_layout)<0){error="copy audio layout failed";return -1;}
                    source_rate=frame->sample_rate;source_format=frame->format;
                    AVChannelLayout stereo=AV_CHANNEL_LAYOUT_STEREO;
                    rc=swr_alloc_set_opts2(&swr,&stereo,AV_SAMPLE_FMT_S16,48000,&layout,static_cast<AVSampleFormat>(source_format),source_rate,0,nullptr);
                    if(rc<0||!swr){fail("allocate PCM converter",rc<0?rc:AVERROR(ENOMEM));return -1;}
                    if((rc=swr_init(swr))<0){fail("initialize PCM converter",rc);return -1;}
                }
                auto stamp=frame->best_effort_timestamp;
                if(stamp==AV_NOPTS_VALUE)stamp=frame->pts;
                if(stamp!=AV_NOPTS_VALUE){
                    auto absolute=av_rescale_q(stamp,decoder->pkt_timebase,ns);
                    constexpr int64_t limit=7LL*24*60*60*1000000000LL;
                    if(absolute < -limit||absolute > limit||origin_ns < -limit||origin_ns > limit){error="audio timestamp outside supported range";return -1;}
                    auto at=absolute-origin_ns-av_rescale(swr_get_delay(swr,source_rate),1000000000LL,source_rate);
                    if(!have_clock||at-next_ns>100000000LL||next_ns-at>100000000LL)next_ns=at;
                    have_clock=true;
                }else if(!have_clock){error="missing initial audio timestamp";return -1;}
            }
            const int count=drain?0:frame->nb_samples;
            const int max=swr_get_out_samples(swr,count);
            if(max<0||max>1048576){error="PCM conversion output too large";return -1;}
            if(max==0){if(drain)return 2;av_frame_unref(frame);continue;}
            dest.bytes.resize(static_cast<size_t>(max)*4);
            uint8_t* out[]={dest.bytes.data()};
            rc=swr_convert(swr,out,max,drain?nullptr:const_cast<const uint8_t**>(frame->extended_data),count);
            av_frame_unref(frame);
            if(rc<0){fail("convert PCM",rc);return -1;}
            if(!rc){if(drain)return 2;continue;}
            dest.bytes.resize(static_cast<size_t>(rc)*4);
            apply_pcm_gain(dest.bytes,audio_boost);
            dest.es=2;dest.key=true;
            dest.pts_ns=dest.dts_ns=next_ns;next_ns+=av_rescale(rc,1000000000LL,48000);
            return 1;
        }
    }
    // TrueHD can yield only 40 samples per decoded frame. Coalesce contiguous PCM into
    // ~20ms packets, rather than asking the native API to accept 1200 writes/sec.
    int pcm_read(EncodedPacket& dest){
        auto emit_pending=[&]{dest.bytes=std::move(pcm_pending);pcm_pending.clear();dest.es=2;dest.key=true;dest.pts_ns=dest.dts_ns=pcm_pts;return 1;};
        for(;;){
            EncodedPacket frame_packet;
            const int r=pcm_frame(frame_packet);
            if(r==2&&!pcm_pending.empty())return emit_pending();
            if(r!=1)return r;
            if(!pcm_pending.empty()){
                const auto expected=pcm_pts+av_rescale(static_cast<int64_t>(pcm_pending.size()/4),1000000000LL,48000);
                if(std::llabs(frame_packet.pts_ns-expected)>5000000LL){
                    emit_pending();pcm_pts=frame_packet.pts_ns;pcm_pending=std::move(frame_packet.bytes);return 1;
                }
            }else pcm_pts=frame_packet.pts_ns;
            pcm_pending.insert(pcm_pending.end(),frame_packet.bytes.begin(),frame_packet.bytes.end());
            if(pcm_pending.size()>=3840)return emit_pending();
        }
    }
    ReadResult emit(AVPacket* p,unsigned es,AVRational tb,EncodedPacket& dest){
        if(p->size<=0||p->size>16*1024*1024||!p->data){error="invalid packet size";av_packet_unref(p);return ReadResult::Error;}
        auto pts=p->pts==AV_NOPTS_VALUE?p->dts:p->pts;
        auto dts=p->dts==AV_NOPTS_VALUE?pts:p->dts;
        if(pts==AV_NOPTS_VALUE){error="missing packet timestamp";av_packet_unref(p);return ReadResult::Error;}
        // Validate before subtraction; malformed container timestamps must not overflow.
        auto timestamp=[&](int64_t value,int64_t& out){
            const auto scaled=av_rescale_q(value,tb,ns);
            constexpr int64_t limit=7LL*24*60*60*1000000000LL;
            if(scaled < -limit || scaled > limit || origin_ns < -limit || origin_ns > limit)return false;
            out=scaled-origin_ns;return true;
        };
        if(!timestamp(pts,dest.pts_ns)||!timestamp(dts,dest.dts_ns)){error="timestamp outside supported range";av_packet_unref(p);return ReadResult::Error;}
        dest.es=es;dest.key=(p->flags&AV_PKT_FLAG_KEY)!=0;dest.bytes.assign(p->data,p->data+p->size);av_packet_unref(p);
        if(es==1&&info.video_codec=="AV1"&&((dest.bytes[0]>>3)&15)!=2)dest.bytes.insert(dest.bytes.begin(),{0x12,0x00});
        if(es==2 && aac_freq>=0){
            auto& b=dest.bytes;
            const bool adts=b.size()>=7 && b[0]==0xff && (b[1]&0xf6)==0xf0;
            if(!adts){
                const auto n=b.size()+7;
                if(n>8191){error="AAC access unit exceeds ADTS size";return ReadResult::Error;}
                const unsigned c=aac_channels,f=aac_freq;
                const unsigned char h[]={0xff,0xf1,static_cast<unsigned char>(0x40|(f<<2)|(c>>2)),static_cast<unsigned char>(((c&3)<<6)|(n>>11)),static_cast<unsigned char>(n>>3),static_cast<unsigned char>(((n&7)<<5)|0x1f),0xfc};
                b.insert(b.begin(),h,h+7);
            }
        }
        return ReadResult::Packet;
    }
};
PacketDemux::PacketDemux():p_(std::make_unique<Impl>()){}
PacketDemux::~PacketDemux()=default;
void PacketDemux::set_audio_preference(std::string lang,int id){audio_language_=std::move(lang);audio_track_id_=id;}
std::vector<webzy::Track> PacketDemux::audio_tracks() const{return p_->tracks;}
const std::vector<webzy::SubtitleFont>& PacketDemux::subtitle_fonts() const{return p_->fonts;}
const StreamInfo& PacketDemux::info() const{return p_->info;}
const std::string& PacketDemux::error() const{return p_->error;}
bool PacketDemux::transient_network_failure() const{return p_->network_transient;}
size_t PacketDemux::buffered_bytes() const{return p_->ahead?p_->ahead->buffered():0;}
std::optional<ReadAheadSnapshot> PacketDemux::read_ahead_snapshot() const{if(!p_->ahead)return {};return p_->ahead->snapshot();}
bool PacketDemux::open(const std::string& path,std::function<bool()> cancelled){return open_impl(path,std::move(cancelled),false);}
bool PacketDemux::open_http(const std::string& url,std::function<bool()> cancelled){return open_impl(url,std::move(cancelled),true);}
bool PacketDemux::open_hls(const std::string& url,std::function<bool()> cancelled,int64_t sequence){return open_impl(url,std::move(cancelled),true,true,sequence);}
bool PacketDemux::open_impl(const std::string& path,std::function<bool()> cancelled,bool network,bool hls,int64_t sequence){
    p_=std::make_unique<Impl>();auto& p=*p_;p.cancel=std::move(cancelled);p.audio_boost=std::clamp(audio_boost_,100,kMaxPcmGain);p.allow_audio_downmix=allow_audio_downmix_;
    if(path.empty()||(!network&&path.find("://")!=std::string::npos)||path.find('\0')!=std::string::npos){p.error="invalid media source";return false;}
    if(!p.input||!p.output||!(p.fmt=avformat_alloc_context())){p.error="allocation failed";return false;}
    p.fmt->interrupt_callback={Impl::interrupt,&p};
    AVDictionary* options=nullptr;
    if(network){
        p.ahead=std::make_unique<ReadAhead>(read_ahead_limit_);
        auto transport_cancel=[&p]{return p.cancelled()||p.ahead->interrupted();};
        if(hls){p.hls=std::make_unique<HlsStream>();if(!p.hls->open(path,transport_cancel,sequence)){p.error=p.hls->error();p.network_transient=p.hls->transient_failure();return false;}}
        else {p.http=std::make_unique<HttpRange>();if(!p.http->open(path,transport_cancel)){p.error=p.http->error();p.network_transient=p.http->transient_failure();return false;}p.network_size=p.http->size();}
        p.ahead->start([&p](unsigned char* dst,int size){return p.hls?p.hls->read(dst,size):p.http->read(dst,size);},
            hls?ReadAhead::Seeker{}:ReadAhead::Seeker{[&p](int64_t at){return p.http->seek(at);}},
            [&p]{return p.hls?std::make_pair(p.hls->error(),p.hls->transient_failure()):std::make_pair(p.http->error(),p.http->transient_failure());},
            [&p]{return p.cancelled();});
        auto* buffer=static_cast<unsigned char*>(av_malloc(32768));
        if(!buffer){p.error="HTTP IO allocation failed";return false;}
        p.io=avio_alloc_context(buffer,32768,0,&p,Impl::http_read,nullptr,hls?nullptr:Impl::http_seek);
        if(!p.io){av_free(buffer);p.error="HTTP IO context allocation failed";return false;}
        p.io->seekable=hls?0:AVIO_SEEKABLE_NORMAL;p.fmt->pb=p.io;p.fmt->flags|=AVFMT_FLAG_CUSTOM_IO;
        p.fmt->io_open=Impl::deny_nested_io;
    }else av_dict_set(&options,"protocol_whitelist","file",0);
    av_dict_set(&options,"format_whitelist","matroska,webm,mov,mp4,m4a,3gp,3g2,mj2,mpegts",0);
    if(hls){av_dict_set(&options,"probesize","1048576",0);av_dict_set(&options,"analyzeduration","2000000",0);}
    int rc=avformat_open_input(&p.fmt,network?nullptr:path.c_str(),hls?av_find_input_format("mpegts"):nullptr,&options);av_dict_free(&options);
    if(rc<0){if(p.network_read_failed)return false;return p.fail("open container",rc);}
    if((rc=avformat_find_stream_info(p.fmt,nullptr))<0){if(p.network_read_failed)return false;return p.fail("stream info",rc);}
    p.video=av_find_best_stream(p.fmt,AVMEDIA_TYPE_VIDEO,-1,-1,nullptr,0);
    if(p.video<0)return p.fail("video stream",p.video);
    p.audio=av_find_best_stream(p.fmt,AVMEDIA_TYPE_AUDIO,-1,p.video,nullptr,0);
    for(unsigned i=0;i<p.fmt->nb_streams;++i){
        auto* a=p.fmt->streams[i];if(a->codecpar->codec_type!=AVMEDIA_TYPE_AUDIO)continue;
        webzy::Track t; t.id=static_cast<int>(i)+1;t.type="audio";t.stream_index=static_cast<int>(i);
        if(auto* v=av_dict_get(a->metadata,"language",nullptr,0))t.lang=v->value;
        if(auto* v=av_dict_get(a->metadata,"title",nullptr,0))t.title=v->value;
        t.codec=avcodec_get_name(a->codecpar->codec_id);t.channels=a->codecpar->ch_layout.nb_channels;
        t.is_default=(a->disposition&AV_DISPOSITION_DEFAULT)!=0;t.forced=(a->disposition&AV_DISPOSITION_FORCED)!=0;
        p.tracks.push_back(std::move(t));
    }
    if(audio_track_id_>0){
        auto it=std::find_if(p.tracks.begin(),p.tracks.end(),[&](const auto& t){return t.id==audio_track_id_;});
        if(it==p.tracks.end()){if(!allow_missing_preferred_audio_){p.error="selected audio track unavailable";return false;}}else p.audio=it->id-1;
    }
    if((audio_track_id_<=0||(allow_missing_preferred_audio_&&p.audio+1!=audio_track_id_))&&!audio_language_.empty()){
        auto it=std::find_if(p.tracks.begin(),p.tracks.end(),[&](const auto& t){return t.lang==audio_language_;});
        if(it!=p.tracks.end())p.audio=it->id-1;
    }
    for(auto& t:p.tracks)t.selected=t.id==p.audio+1;
    if(!hls)for(unsigned i=0;i<p.fmt->nb_streams;++i){
        auto* st=p.fmt->streams[i];auto c=st->codecpar->codec_id;
        if(st->codecpar->codec_type!=AVMEDIA_TYPE_SUBTITLE)continue;
        webzy::Track t;t.id=static_cast<int>(i)+1;t.type="sub";t.stream_index=static_cast<int>(i);t.codec=c==AV_CODEC_ID_HDMV_PGS_SUBTITLE?"hdmv_pgs_subtitle":avcodec_get_name(c);
        if(auto* v=av_dict_get(st->metadata,"language",nullptr,0))t.lang=v->value;
        if(auto* v=av_dict_get(st->metadata,"title",nullptr,0))t.title=v->value;
        t.forced=(st->disposition&AV_DISPOSITION_FORCED)!=0;t.is_default=(st->disposition&AV_DISPOSITION_DEFAULT)!=0;
        if((webzy::native_ass_codec(avcodec_get_name(c)))&&st->codecpar->extradata&&st->codecpar->extradata_size>0&&st->codecpar->extradata_size<=4*1024*1024)t.subtitle_header.assign(reinterpret_cast<const char*>(st->codecpar->extradata),st->codecpar->extradata_size);
        p.tracks.push_back(std::move(t));
    }
    if(!hls&&std::any_of(p.tracks.begin(),p.tracks.end(),[](const auto& t){return t.type=="sub"&&webzy::native_ass_codec(t.codec);})){
        size_t used=0;
        for(unsigned i=0;i<p.fmt->nb_streams&&p.fonts.size()<64;++i){
            auto* st=p.fmt->streams[i];auto* cp=st->codecpar;if(cp->codec_type!=AVMEDIA_TYPE_ATTACHMENT||!cp->extradata||cp->extradata_size<=0||size_t(cp->extradata_size)>32*1024*1024-used)continue;
            auto* name=av_dict_get(st->metadata,"filename",nullptr,0);if(!name||!name->value)continue;
            std::string filename=name->value,lower=filename;for(auto& ch:lower)ch=static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            if(!lower.ends_with(".ttf")&&!lower.ends_with(".otf")&&!lower.ends_with(".ttc"))continue;
            webzy::SubtitleFont f;f.name=filename;f.bytes.assign(cp->extradata,cp->extradata+cp->extradata_size);used+=f.bytes.size();p.fonts.push_back(std::move(f));
        }
    }
    auto* stream=p.fmt->streams[p.video];auto* v=stream->codecpar;
    const char* filter=nullptr;
    if(v->codec_id==AV_CODEC_ID_H264){filter="h264_mp4toannexb";p.info.video_codec="H264";}
    else if(v->codec_id==AV_CODEC_ID_HEVC){filter="hevc_mp4toannexb";p.info.video_codec="H265";}
    else if(v->codec_id==AV_CODEC_ID_VP9){filter="null";p.info.video_codec="VP9";}
    else if(v->codec_id==AV_CODEC_ID_AV1){filter="null";p.info.video_codec="AV1";}
    else {p.error=std::string("Unsupported video codec: ")+avcodec_get_name(v->codec_id);return false;}
    p.info.width=v->width;p.info.height=v->height;
    if(v->bit_rate>0)p.info.video_bitrate_kbps=v->bit_rate/1000.0;
    if(stream->avg_frame_rate.num>0&&stream->avg_frame_rate.den>0)p.info.frame_rate=av_q2d(stream->avg_frame_rate);
    const auto sar=av_guess_sample_aspect_ratio(p.fmt,stream,nullptr);
    if(sar.num>0&&sar.den>0&&av_q2d(sar)>=0.1&&av_q2d(sar)<=10.0){p.info.sar_num=sar.num;p.info.sar_den=sar.den;}
    p.info.transfer=v->color_trc;p.info.primaries=v->color_primaries;p.info.matrix=v->color_space;p.info.full_range=v->color_range==AVCOL_RANGE_JPEG;
    struct SideData {const uint8_t* data=nullptr;size_t size=0;explicit operator bool()const{return data!=nullptr;}};
    auto side=[&](AVPacketSideDataType type)->SideData{
#if LIBAVCODEC_VERSION_INT >= AV_VERSION_INT(60,31,102)
        const auto* sd=av_packet_side_data_get(v->coded_side_data,v->nb_coded_side_data,type);
        return sd?SideData{sd->data,sd->size}:SideData{};
#else
        size_t size=0;const auto* data=av_stream_get_side_data(stream,type,&size);return {data,size};
#endif
    };
    if(const auto sd=side(AV_PKT_DATA_DOVI_CONF);sd&&sd.size>=sizeof(AVDOVIDecoderConfigurationRecord)){
        AVDOVIDecoderConfigurationRecord d{};std::memcpy(&d,sd.data,sizeof d);
        p.info.dovi_profile=d.dv_profile;p.info.dovi_compatibility=d.dv_bl_signal_compatibility_id;
        p.info.dovi_enhancement=d.el_present_flag;p.info.dovi_base=d.bl_present_flag;p.info.dovi_rpu=d.rpu_present_flag;
    }
    // CTA/HEVC static mastering metadata: never invent absent fields. The
    // Starfish API accepts integer chromaticity and luminance values.
    if(v->color_trc==AVCOL_TRC_SMPTE2084||v->color_trc==AVCOL_TRC_ARIB_STD_B67){
        auto hdr=util::Json::object(),vui=util::Json::object(),sei=util::Json::object();
        hdr.set("hdrType",util::Json::string(v->color_trc==AVCOL_TRC_SMPTE2084?"HDR10":"HLG"));
        vui.set("transferCharacteristics",util::Json::integer(v->color_trc));vui.set("colorPrimaries",util::Json::integer(v->color_primaries));vui.set("matrixCoeffs",util::Json::integer(v->color_space));vui.set("videoFullRangeFlag",util::Json::boolean(p.info.full_range));hdr.set("vui",std::move(vui));
        auto put=[&](const std::string& key,AVRational q,double factor,double max){if(q.den<=0)return;const double value=av_q2d(q);if(std::isfinite(value)&&value>=0&&value<=max)sei.set(key,util::Json::integer(std::llround(value*factor)));};
        if(const auto sd=side(AV_PKT_DATA_MASTERING_DISPLAY_METADATA);sd&&sd.size>=sizeof(AVMasteringDisplayMetadata)){
            AVMasteringDisplayMetadata m{};std::memcpy(&m,sd.data,sizeof m);
            if(m.has_primaries){for(int i=0;i<3;++i){put("displayPrimariesX"+std::to_string(i),m.display_primaries[i][0],50000,1);put("displayPrimariesY"+std::to_string(i),m.display_primaries[i][1],50000,1);}put("whitePointX",m.white_point[0],50000,1);put("whitePointY",m.white_point[1],50000,1);}
            if(m.has_luminance){put("minDisplayMasteringLuminance",m.min_luminance,10000,10000);put("maxDisplayMasteringLuminance",m.max_luminance,10000,10000);}
        }
        if(const auto sd=side(AV_PKT_DATA_CONTENT_LIGHT_LEVEL);sd&&sd.size>=sizeof(AVContentLightMetadata)){
            AVContentLightMetadata l{};std::memcpy(&l,sd.data,sizeof l);if(l.MaxCLL<=65535)sei.set("maxContentLightLevel",util::Json::integer(l.MaxCLL));if(l.MaxFALL<=65535)sei.set("maxPicAverageLightLevel",util::Json::integer(l.MaxFALL));
        }
        if(sei.size())hdr.set("sei",std::move(sei));
        p.info.hdr_metadata=hdr.dump();
    }
    if(p.audio>=0){auto* ap=p.fmt->streams[p.audio]->codecpar;auto codec=ap->codec_id;
        p.info.source_audio_codec=avcodec_get_name(codec);p.info.source_audio_channels=ap->ch_layout.nb_channels;
        if(ap->bit_rate>0)p.info.audio_bitrate_kbps=ap->bit_rate/1000.0;
        auto pcm=[&](AVCodecParameters* par){if(!allow_audio_downmix_&&par->ch_layout.nb_channels!=2&&par->ch_layout.nb_channels!=1){p.error=std::string("Audio ")+avcodec_get_name(par->codec_id)+" ("+std::to_string(par->ch_layout.nb_channels)+"ch) requires stereo fallback; enable app audio downmix";return false;}return p.open_pcm(par,p.fmt->streams[p.audio]->time_base);};
#if defined(AV_PROFILE_EAC3_DDP_ATMOS)
        const bool atmosphere=codec==AV_CODEC_ID_EAC3&&ap->profile==AV_PROFILE_EAC3_DDP_ATMOS&&allow_native_atmos_;
#elif defined(FF_PROFILE_EAC3_DDP_ATMOS)
        const bool atmosphere=codec==AV_CODEC_ID_EAC3&&ap->profile==FF_PROFILE_EAC3_DDP_ATMOS&&allow_native_atmos_;
#else
        const bool atmosphere=false;
#endif
        if(allow_audio_downmix_&&force_pcm_&&!atmosphere){if(!pcm(ap))return false;}
        else if(codec==AV_CODEC_ID_AC3)p.info.audio_codec="AC3";
        else if(codec==AV_CODEC_ID_EAC3)p.info.audio_codec="AC3 PLUS";
        else if(codec==AV_CODEC_ID_DTS)p.info.audio_codec="DTS"; // runtime rejection uses PCM fallback
        
        else if(codec==AV_CODEC_ID_AAC){
            auto* a=p.fmt->streams[p.audio]->codecpar;
            p.info.audio_codec="AAC";
            // AAC-LC AudioSpecificConfig, standard frequency indices and channel configurations.
            // Reject HE-AAC / PCE instead of misdeclaring the stream as LC.
            if(a->extradata_size>=2){
                const unsigned obj=a->extradata[0]>>3;
                p.aac_freq=((a->extradata[0]&7)<<1)|(a->extradata[1]>>7);
                p.aac_channels=(a->extradata[1]>>3)&15;
                if(obj!=2||p.aac_freq>12||p.aac_channels<1||p.aac_channels>7){if(!pcm(a))return false;}
            }else if(!pcm(a))return false;
        }else if(!pcm(ap))return false;
        p.info.audio_atmos=atmosphere&&p.info.audio_codec=="AC3 PLUS";
    }
    if(!hls&&p.fmt->duration!=AV_NOPTS_VALUE)p.info.duration_ms=p.fmt->duration/1000;
    if(p.fmt->start_time!=AV_NOPTS_VALUE)p.origin_ns=av_rescale_q(p.fmt->start_time,AV_TIME_BASE_Q,ns);
    // Minimal TV FFmpeg builds may derive format start_time from a late subtitle
    // because software video decoders are absent. Anchor to timed A/V streams.
    if(!hls){
        std::optional<int64_t> av_start;
        for(int index:{p.video,p.audio})if(index>=0){auto* st=p.fmt->streams[index];if(st->start_time!=AV_NOPTS_VALUE){auto at=av_rescale_q(st->start_time,st->time_base,ns);if(!av_start||at<*av_start)av_start=at;}}
        if(av_start)p.origin_ns=*av_start;
        else if(p.fmt->iformat&&std::string(p.fmt->iformat->name).find("matroska")!=std::string::npos)p.origin_ns=0;
    }
    auto* impl=av_bsf_get_by_name(filter);if(!impl){p.error="missing Annex B filter";return false;}
    if((rc=av_bsf_alloc(impl,&p.bsf))<0)return p.fail("allocate filter",rc);
    if((rc=avcodec_parameters_copy(p.bsf->par_in,v))<0)return p.fail("copy codec parameters",rc);
    p.bsf->time_base_in=stream->time_base;
    if((rc=av_bsf_init(p.bsf))<0)return p.fail("initialize filter",rc);
    return true;
}
ReadResult PacketDemux::read(EncodedPacket& dest){
    dest.bitmap.reset();
    auto& p=*p_;if(!p.bsf||!p.error.empty())return ReadResult::Error;
    while(!p.cancelled()){
        if(p.decoder&&!p.audio_done){
            auto r=p.pcm_read(dest);
            if(r==1)return ReadResult::Packet;
            if(r<0)return ReadResult::Error;
            if(r==2)p.audio_done=true;
            else if(p.eof&&!p.audio_draining){
                int rc=avcodec_send_packet(p.decoder,nullptr);
                if(rc<0&&rc!=AVERROR_EOF){p.fail("drain audio decoder",rc);return ReadResult::Error;}
                p.audio_draining=true;continue;
            }else if(p.eof&&p.audio_draining){p.error="audio decoder failed to drain";return ReadResult::Error;}
        }
        int rc=av_bsf_receive_packet(p.bsf,p.output);
        if(rc==0)return p.emit(p.output,1,p.bsf->time_base_out,dest);
        if(rc==AVERROR_EOF)return ReadResult::End;
        if(rc!=AVERROR(EAGAIN)){p.fail("receive Annex B packet",rc);return ReadResult::Error;}
        if(p.eof){
            if(p.flushed){p.error="bitstream filter failed to drain";return ReadResult::Error;}
            rc=av_bsf_send_packet(p.bsf,nullptr);p.flushed=true;
            if(rc<0&&rc!=AVERROR_EOF){p.fail("flush filter",rc);return ReadResult::Error;}
            continue;
        }
        rc=av_read_frame(p.fmt,p.input);
        if(rc==AVERROR_EOF){if(p.cancelled())return ReadResult::Cancelled;if(p.network_read_failed)return ReadResult::Error;p.eof=true;continue;}
        if(rc<0){if(p.cancelled())return ReadResult::Cancelled;if(!p.network_read_failed)p.fail("read packet",rc);return ReadResult::Error;}
        if(p.input->stream_index==p.video){
            rc=av_bsf_send_packet(p.bsf,p.input);av_packet_unref(p.input);
            if(rc<0){p.fail("send Annex B packet",rc);return ReadResult::Error;}
        }else if(p.audio>=0&&p.input->stream_index==p.audio){
            if(!p.decoder)return p.emit(p.input,2,p.fmt->streams[p.audio]->time_base,dest);
            rc=avcodec_send_packet(p.decoder,p.input);av_packet_unref(p.input);
            if(rc<0){p.fail("send audio packet",rc);return ReadResult::Error;}
        }
        else {
            auto* st=p.fmt->streams[p.input->stream_index];auto c=st->codecpar->codec_id;
            if(!p.hls&&st->codecpar->codec_type==AVMEDIA_TYPE_SUBTITLE&&(c==AV_CODEC_ID_SUBRIP||c==AV_CODEC_ID_TEXT||c==AV_CODEC_ID_WEBVTT||c==AV_CODEC_ID_MOV_TEXT||webzy::native_ass_codec(avcodec_get_name(c)))&&p.input->pts!=AV_NOPTS_VALUE&&p.input->size>0&&p.input->size<=256*1024){
                auto raw=av_rescale_q(p.input->pts,st->time_base,ns);auto len=av_rescale_q(p.input->duration,st->time_base,ns);
                if(raw>=-604800000000000LL&&raw<=604800000000000LL&&p.origin_ns>=-604800000000000LL&&p.origin_ns<=604800000000000LL){
                    bool styled=(webzy::native_ass_codec(avcodec_get_name(c)));
                    dest.es=styled?5:3;dest.track_id=p.input->stream_index+1;dest.pts_ns=dest.dts_ns=raw-p.origin_ns;dest.end_ns=dest.pts_ns+std::clamp<int64_t>(len>0?len:3000000000LL,1,604800000000000LL);
                    std::string_view packet(reinterpret_cast<const char*>(p.input->data),p.input->size);
                    if(styled)dest.bytes.assign(p.input->data,p.input->data+p.input->size);
                    else {auto text=c==AV_CODEC_ID_MOV_TEXT?mov_text_packet(packet):clean_subtitle_text(packet);dest.bytes.assign(text.begin(),text.end());}
                    av_packet_unref(p.input);return ReadResult::Packet;
                }
            }
            av_packet_unref(p.input);
        }
    }
    return ReadResult::Cancelled;
}
bool PacketDemux::seek_ms(int64_t position){
    auto& p=*p_;if(p.hls||!p.fmt||!p.bsf||position<0||position>604800000)return false;
    auto* s=p.fmt->streams[p.video];auto target=av_rescale_q(position*1000000+p.origin_ns,ns,s->time_base);
    int rc=av_seek_frame(p.fmt,p.video,target,AVSEEK_FLAG_BACKWARD);
    if(rc<0)return p.fail("seek",rc);
    av_packet_unref(p.input);av_packet_unref(p.output);av_bsf_flush(p.bsf);p.eof=p.flushed=false;
    if(p.decoder){avcodec_flush_buffers(p.decoder);av_frame_unref(p.frame);swr_free(&p.swr);av_channel_layout_uninit(&p.layout);p.audio_draining=p.audio_done=p.have_clock=false;p.pcm_pending.clear();}
    p.error.clear();p.network_read_failed=p.network_transient=false;return true;
}
}
