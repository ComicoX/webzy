// SPDX-License-Identifier: GPL-3.0-or-later
#include "media/packet_demux.h"
#include "platform/webos/install_check.h"
#include <iostream>
#include <fstream>
#include <iterator>
#include <curl/curl.h>
int main(int argc,char** argv){
    if(argc==3&&std::string(argv[1])=="--install-check")return platform::webos::install_check(argv[2]);
    if(argc!=2){std::cerr<<"usage: webzy_demuxcheck FILE | --install-check DIR\n";return 2;}
    if(curl_global_init(CURL_GLOBAL_DEFAULT)!=0)return 1;
    struct Cleanup {~Cleanup(){curl_global_cleanup();}} cleanup;
    media::PacketDemux d;
    const std::string path=argv[1];
    const bool hls=path.substr(0,path.find('?')).ends_with(".m3u8");
    const bool remote=path.rfind("http://",0)==0||path.rfind("https://",0)==0;
    auto open=[&](std::function<bool()> cancelled={}){return remote?(hls?d.open_hls(path,std::move(cancelled)):d.open_http(path,std::move(cancelled))):d.open(path,std::move(cancelled));};
    if(!open()){std::cerr<<d.error()<<'\n';return 1;}
    const auto info=d.info();
    std::cout<<info.video_codec<<'/'<<info.audio_codec<<' '<<info.width<<'x'<<info.height<<" duration="<<info.duration_ms<<"ms\n";
    media::EncodedPacket p;unsigned video=0,audio=0;
    for(;;){auto r=d.read(p);if(r==media::ReadResult::End)break;
        if(r!=media::ReadResult::Packet){std::cerr<<d.error()<<'\n';return 1;}
        if(p.es==1){if((info.video_codec=="H264"||info.video_codec=="H265")&&(p.bytes.size()<4||p.bytes[0]||p.bytes[1]||(p.bytes[2]!=1&&(p.bytes[2]!=0||p.bytes[3]!=1)))){std::cerr<<"not Annex B\n";return 1;}++video;}
        else if(p.es==2){if((info.audio_codec=="AC3"||info.audio_codec=="AC3 PLUS")&&(p.bytes.size()<2||p.bytes[0]!=0x0b||p.bytes[1]!=0x77)){std::cerr<<"bad AC3/EAC3 sync\n";return 1;}if(info.audio_codec=="PCM"&&(p.bytes.size()%4)){std::cerr<<"bad PCM alignment\n";return 1;}if(info.audio_codec=="AAC"&&(p.bytes.size()<7||p.bytes[0]!=0xff||(p.bytes[1]&0xf6)!=0xf0)){std::cerr<<"bad AAC ADTS sync\n";return 1;}++audio;}
    }
    std::cout<<"Packets: video="<<video<<" audio="<<audio<<'\n';
    if(!video||(!info.audio_codec.empty()&&!audio))return 1;
    if(info.duration_ms>1000){
        auto target=info.duration_ms/2;if(!d.seek_ms(target)){std::cerr<<d.error()<<'\n';return 1;}
        bool found=false;for(unsigned i=0;i<1000;++i){if(d.read(p)!=media::ReadResult::Packet)break;if(p.es==1&&p.key){std::cout<<"Seek "<<target<<" -> keyframe "<<p.pts_ns/1000000<<"ms\n";found=true;break;}}
        if(!found)return 1;
    }
    bool cancelled=false;if(!open([&]{return cancelled;}))return 1;cancelled=true;
    if(d.read(p)!=media::ReadResult::Cancelled){std::cerr<<"cancellation failed\n";return 1;}
    std::cout<<"Demux check passed\n";return 0;
}
