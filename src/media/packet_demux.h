// SPDX-License-Identifier: GPL-3.0-or-later
// A narrow demux contract independent of the LG sink and Plex.
#pragma once
#include <cstdint>
#include "media/read_ahead.h"
#include "playback/playback_engine.h"
#include <functional>
#include <memory>
#include <string>
#include <vector>
namespace media {
struct EncodedPacket {
    std::vector<unsigned char> bytes;
    int64_t pts_ns=0;
    int64_t dts_ns=0;
    unsigned es=0; // 1=video, 2=audio, 3=local text, 4=bitmap, 5=styled ASS
    int track_id=0;
    int64_t end_ns=0;
    bool key=false;
    std::shared_ptr<const webzy::SubtitleBitmap> bitmap;
};
struct StreamInfo {
    std::string video_codec, audio_codec;
    int width=0,height=0;
    int64_t duration_ms=0;
    std::string source_audio_codec{};
    int source_audio_channels=0;
};
enum class ReadResult { Packet, End, Error, Cancelled };
class PacketDemux {
public:
    PacketDemux();
    ~PacketDemux();
    PacketDemux(const PacketDemux&)=delete;
    PacketDemux& operator=(const PacketDemux&)=delete;
    // Local files only. Network access requires the explicit trusted-source API below.
    bool open(const std::string& path,std::function<bool()> cancelled={});
    // Progressive HTTP(S) with byte ranges. Caller initializes libcurl and supplies a trusted URL.
    bool open_http(const std::string& url,std::function<bool()> cancelled={});
    bool open_hls(const std::string& url,std::function<bool()> cancelled={});
    ReadResult read(EncodedPacket& packet);
    bool seek_ms(int64_t position);
    void set_audio_boost(int percent){audio_boost_=percent;}
    void set_force_pcm(bool force){force_pcm_=force;}
    void set_allow_audio_downmix(bool allow){allow_audio_downmix_=allow;}
    void set_allow_missing_preferred_audio(bool allow){allow_missing_preferred_audio_=allow;}
    void set_audio_preference(std::string language, int track_id=0);
    std::vector<webzy::Track> audio_tracks() const;
    const std::vector<webzy::SubtitleFont>& subtitle_fonts() const;
    const StreamInfo& info() const;
    const std::string& error() const;
    bool transient_network_failure() const;
    size_t buffered_bytes() const;
    void set_read_ahead_limit(size_t bytes){read_ahead_limit_=bytes;}
private:
    bool open_impl(const std::string& path,std::function<bool()> cancelled,bool network,bool hls=false);
    size_t read_ahead_limit_=vod_read_ahead_bytes;
    std::string audio_language_;
    int audio_track_id_=0, audio_boost_=100;
    bool allow_audio_downmix_=true, force_pcm_=false, allow_missing_preferred_audio_=false;
    struct Impl;
    std::unique_ptr<Impl> p_;
};
}
