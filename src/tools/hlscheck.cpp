// SPDX-License-Identifier: GPL-3.0-or-later
#include "media/hls_stream.h"
#include <curl/curl.h>
#include <atomic>
#include <chrono>
#include <fstream>
#include <iostream>
#include <iterator>
#include <thread>
#include <vector>
int main(int argc,char** argv){
    if(argc!=3){std::cerr<<"usage: webzy_hlscheck URL EXPECTED_TS|cancel\n";return 2;}
    if(curl_global_init(CURL_GLOBAL_DEFAULT)!=0)return 1;
    struct Cleanup{~Cleanup(){curl_global_cleanup();}} cleanup;
    media::HlsStream stream;std::atomic<bool> cancel{false};
    if(!stream.open(argv[1],[&]{return cancel.load();})){std::cerr<<stream.error()<<'\n';return 1;}
    const bool cancellation=std::string(argv[2])=="cancel";
    unsigned char buf[8191];
    if(cancellation){
        auto start=std::chrono::steady_clock::now();
        std::thread t([&]{std::this_thread::sleep_for(std::chrono::milliseconds(150));cancel=true;});
        int n=stream.read(buf,sizeof buf);t.join();
        if(n!=-1||std::chrono::steady_clock::now()-start>std::chrono::seconds(4))return 1;
        std::cout<<"HLS cancellation passed\n";return 0;
    }
    std::ifstream f(argv[2],std::ios::binary);std::vector<unsigned char> expected((std::istreambuf_iterator<char>(f)),{}),actual;
    if(!f&&!f.eof())return 1;
    for(;;){int n=stream.read(buf,sizeof buf);if(n<0){std::cerr<<stream.error()<<'\n';return 1;}if(!n)break;
        if(actual.size()+n>expected.size())return 1;
        actual.insert(actual.end(),buf,buf+n);
    }
    if(actual!=expected||stream.read(buf,1)!=0)return 1;
    std::cout<<"HLS segment sequence and EOF passed ("<<actual.size()<<" bytes)\n";return 0;
}
