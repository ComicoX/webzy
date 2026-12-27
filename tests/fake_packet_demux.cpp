// Demux test double for the native controller test, not a substitute for real FFmpeg tests.
#include "media/packet_demux.h"
#include <chrono>
#include <thread>
namespace media {
struct PacketDemux::Impl {StreamInfo info{"H264","AC3",1280,720,12000};std::string error;std::function<bool()> cancel;int64_t pos=0;bool audio_sent=false,subtitles=false,cue_sent=false,bitmap_sent=false,long_subtitles=false;int bitmap_track=0,cue_count=0;};
PacketDemux::PacketDemux():p_(std::make_unique<Impl>()){}
PacketDemux::~PacketDemux()=default;
void PacketDemux::set_audio_preference(std::string lang,int id){audio_language_=std::move(lang);audio_track_id_=id;}
std::vector<webzy::Track> PacketDemux::audio_tracks()const{
    bool second=audio_track_id_==3||(audio_track_id_==0&&audio_language_=="ron");
    std::vector<webzy::Track> tracks={{2,"audio","English","eng","ac3",2,!second},{3,"audio","Romanian","ron","ac3",2,second}};if(p_->subtitles){tracks.push_back({4,"sub","English subtitles","eng","subrip"});tracks.push_back({5,"sub","PGS subtitles","eng","hdmv_pgs_subtitle"});}return tracks;
}
const std::vector<webzy::SubtitleFont>& PacketDemux::subtitle_fonts()const{static const std::vector<webzy::SubtitleFont> empty;return empty;}
const StreamInfo& PacketDemux::info()const{return p_->info;}
const std::string& PacketDemux::error()const{return p_->error;}
bool PacketDemux::transient_network_failure() const{return false;}
size_t PacketDemux::buffered_bytes() const{return 1024;}
std::optional<ReadAheadSnapshot> PacketDemux::read_ahead_snapshot() const{return ReadAheadSnapshot{1024,1024};}
bool PacketDemux::open(const std::string& path,std::function<bool()> c){return open_impl(path,std::move(c),false);}
bool PacketDemux::open_http(const std::string& path,std::function<bool()> c){return open_impl(path,std::move(c),true);}
bool PacketDemux::open_hls(const std::string& path,std::function<bool()> c,int64_t sequence){return open_impl(path,std::move(c),true,true,sequence);}
bool PacketDemux::open_impl(const std::string& path,std::function<bool()> c,bool,bool,int64_t){p_=std::make_unique<Impl>();p_->cancel=std::move(c);p_->subtitles=path.find("subtitles")!=path.npos;p_->long_subtitles=path.find("subtitles-seek")!=path.npos;if(p_->long_subtitles)p_->info.duration_ms=90000;p_->info.source_audio_codec="ac3";p_->info.source_audio_channels=2;if(allow_audio_downmix_&&force_pcm_)p_->info.audio_codec="PCM";if(path.find("reject-native")!=path.npos&&!force_pcm_)p_->info.audio_codec="AC3 PLUS";if(path.find("reject-dts")!=path.npos&&!force_pcm_)p_->info.audio_codec="DTS";if(path.find("av1-dovi-opus")!=path.npos){p_->info.video_codec="AV1";p_->info.width=3840;p_->info.height=2160;p_->info.dovi_profile=10;p_->info.dovi_base=true;p_->info.dovi_rpu=true;p_->info.transfer=16;p_->info.audio_codec="PCM";p_->info.source_audio_codec="opus";p_->info.source_audio_channels=6;}if(path.find("video-only")!=path.npos)p_->info.audio_codec.clear();if(path.find("fail")!=path.npos){p_->error="synthetic open error";return false;}return true;}
ReadResult PacketDemux::read(EncodedPacket& packet){
    if(p_->cancel&&p_->cancel())return ReadResult::Cancelled;
    if(p_->pos>=p_->info.duration_ms)return ReadResult::End;
    std::this_thread::sleep_for(std::chrono::milliseconds(3));
    if(p_->long_subtitles&&p_->cue_count<2){
        const auto start=p_->pos*1000000+int64_t(p_->cue_count)*2000000000LL;
        packet.bytes=p_->cue_count==0?std::vector<unsigned char>{72,105}:std::vector<unsigned char>{66,121,101};
        packet.es=3;packet.track_id=4;packet.pts_ns=packet.dts_ns=start;packet.end_ns=start+1000000000LL;
        if(++p_->cue_count==2)p_->cue_sent=true;
        return ReadResult::Packet;
    }
    if(p_->subtitles&&!p_->cue_sent){p_->cue_sent=true;packet.bytes={72,105};packet.es=3;packet.track_id=4;packet.pts_ns=packet.dts_ns=0;packet.end_ns=12000000000LL;return ReadResult::Packet;}
    if(p_->subtitles&&p_->bitmap_track==5&&!p_->bitmap_sent){p_->bitmap_sent=true;auto b=std::make_shared<webzy::SubtitleBitmap>();b->canvas_w=1280;b->canvas_h=720;b->rects.push_back({10,20,1,1,{255,255,255,255}});packet.bitmap=b;packet.es=4;packet.track_id=5;packet.pts_ns=packet.dts_ns=0;packet.end_ns=12000000000LL;return ReadResult::Packet;}
    if(!p_->audio_sent&&!p_->info.audio_codec.empty()&&p_->pos>0){
        p_->audio_sent=true;
        packet.es=2;packet.bytes={1,2};packet.pts_ns=packet.dts_ns=p_->pos*1000000;
        return ReadResult::Packet;
    }
    packet.bitmap.reset();packet.bytes={1,2,3,4};packet.es=1;packet.key=true;packet.pts_ns=packet.dts_ns=p_->pos*1000000;p_->pos+=40;return ReadResult::Packet;
}
bool PacketDemux::seek_ms(int64_t ms){p_->pos=ms;if(p_->long_subtitles){p_->cue_count=0;p_->cue_sent=false;}return true;}
}
