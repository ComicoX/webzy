// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include "media/packet_demux.h"
extern "C" {
#include <libavcodec/avcodec.h>
}
namespace platform::webos {
// No renderer, player object, firmware load, HTTP requests, Plex login or app
// configuration. Uses the same compiled decoder/demux code as production playback.
inline int install_check(const std::string& dir) {
    int failures=0, checks=0;
    auto result=[&](bool ok,const std::string& name,const std::string& detail=std::string{}){
        std::printf("[%s] %s%s%s\n",ok?"PASS":"FAIL",name.c_str(),detail.empty()?"":" — ",detail.c_str());
        std::fflush(stdout);++checks;failures+=!ok;
    };
    struct AudioCase {const char* file;const char* source;const char* native;int channels;const char* name;};
    for(const auto& c:{AudioCase{"truehd-51.mkv","truehd","PCM",6,"TrueHD 5.1"},AudioCase{"truehd-96k.mkv","truehd","PCM",2,"TrueHD 96 kHz stereo"},
                       AudioCase{"dts-51.mkv","dts","DTS",6,"DTS core 5.1"},AudioCase{"eac3-51.mkv","eac3","AC3 PLUS",6,"E-AC3 5.1"},
                       AudioCase{"ac3-51.mkv","ac3","AC3",6,"AC3 5.1"},AudioCase{"aac-20.mkv","aac","AAC",2,"AAC stereo"}}){
        const auto path=dir+"/"+c.file;
        media::PacketDemux route;
        const bool selected=route.open(path)&&route.info().source_audio_codec==c.source&&route.info().source_audio_channels==c.channels&&route.info().audio_codec==c.native;

        media::PacketDemux pcm;pcm.set_allow_audio_downmix(true);pcm.set_force_pcm(true);pcm.set_audio_boost(100);
        bool ok=pcm.open(path)&&pcm.info().audio_codec=="PCM",ended=false,signal=false,aligned=true,monotonic=true;
        size_t samples=0;int64_t previous=-1000000000LL;
        if(ok){media::EncodedPacket p;
            // The fixtures are two seconds. Bound iterations even if the demuxer regresses.
            for(unsigned i=0;i<10000;++i){
                const auto r=pcm.read(p);if(r==media::ReadResult::End){ended=true;break;}if(r!=media::ReadResult::Packet)break;
                if(p.es!=2)continue;
                aligned&=p.bytes.size()%4==0;monotonic&=p.pts_ns>=previous;previous=p.pts_ns;
                samples+=p.bytes.size()/4;
                for(auto b:p.bytes)signal|=b!=0;
                if(samples>110000)break;
            }
        }
        result(selected&&ok&&ended&&signal&&aligned&&monotonic&&samples>=93000&&samples<=99000,
               std::string(c.name)+" routing + PCM decode",!selected?"route: "+route.error():pcm.error().empty()?route.info().audio_codec+" / "+std::to_string(samples)+" stereo frames at 48 kHz":pcm.error());
    }
    {
        media::PacketDemux d;d.set_allow_audio_downmix(false);
        const bool rejected=!d.open(dir+"/truehd-51.mkv")&&d.error().find("downmix")!=std::string::npos;
        result(rejected,"Downmix disabled: multichannel TrueHD conversion refused");
    }
    std::printf("Headless decoder suite: %d passed, %d failed\n",checks-failures,failures);
    return failures?1:0;
}
} // namespace platform::webos
