// SPDX-License-Identifier: GPL-3.0-or-later
#include "check.h"
#include "media/read_ahead.h"
#include <array>
#include <chrono>
#include <thread>
namespace {
using namespace std::chrono_literals;
template<class Predicate> bool until(Predicate pred){auto end=std::chrono::steady_clock::now()+3s;while(!pred()&&std::chrono::steady_clock::now()<end)std::this_thread::sleep_for(1ms);return pred();}
}
void run_read_ahead_tests(){
    constexpr int64_t length=10000;
    int64_t source=0;std::atomic<int> seeks{0};std::atomic<bool> cancel{false};
    media::ReadAhead ahead(1024);
    ahead.start([&](unsigned char* d,int n){auto count=static_cast<int>(std::min<int64_t>(n,length-source));for(int i=0;i<count;++i)d[i]=static_cast<unsigned char>((source+i)%251);source+=count;return count;},
        [&](int64_t at){++seeks;source=at;return true;},[]{return std::make_pair(std::string{},false);},[&]{return cancel.load();});
    CHECK(until([&]{return ahead.buffered()==1024;})&&ahead.tell()==0,"read-ahead fills independently while playback is paused");
    const auto initial=ahead.snapshot();CHECK(initial.buffered==1024&&initial.received==1024,"read-ahead snapshot reports accepted bytes separately from occupancy");
    CHECK(ahead.seek(23)&&seeks==0,"seek within unread cache does not contact source");
    std::array<unsigned char,50> bytes{};
    CHECK(ahead.read(bytes.data(),static_cast<int>(bytes.size()))==50&&bytes.front()==23&&bytes.back()==72&&ahead.tell()==73,"cached data and actual read offset remain exact");
    CHECK(ahead.seek(9000)&&until([&]{return ahead.buffered()==1000;}),"out-of-window seek discards old bytes and refills from new location");
    CHECK(ahead.snapshot().received>=initial.received+1000,"new reads after seek increase accepted byte count without counting consumed bytes");
    CHECK(ahead.read(bytes.data(),50)==50&&bytes.front()==9000%251&&bytes.back()==9049%251,"read after seek has no stale bytes");
    CHECK(ahead.seek(length)&&ahead.read(bytes.data(),1)==0,"end of resource remains EOF after seeking");
    CHECK(ahead.seek(2)&&until([&]{return ahead.buffered()==1024;}),"seek backwards after EOF resumes read-ahead");
    cancel=true;CHECK(ahead.read(bytes.data(),1)==-1&&!ahead.seek(0),"cancel rejects cached reads and seeks");ahead.stop();
    media::ReadAhead failed(10);int calls=0;
    failed.start([&](unsigned char* d,int){if(calls++==0){d[0]=42;return 1;}return -1;},{},[]{return std::make_pair(std::string("transport interrupted"),true);},{});
    CHECK(failed.read(bytes.data(),1)==1&&bytes[0]==42,"already downloaded data survives a later transport failure");
    CHECK(failed.read(bytes.data(),1)==-1&&failed.failure().second&&!failed.seek(0),"network error is not EOF or a seekable HLS source");failed.stop();
    media::ReadAhead stale(10);std::atomic<bool> entered{false};int64_t offset=0;
    stale.start([&](unsigned char* d,int n){if(offset==0){entered=true;while(!stale.interrupted())std::this_thread::sleep_for(1ms);return -1;}std::fill(d,d+n,static_cast<unsigned char>(offset));offset+=n;return n;},[&](int64_t pos){offset=pos;return true;},[]{return std::make_pair(std::string("cancelled"),false);},{});
    CHECK(until([&]{return entered.load();})&&stale.seek(77),"seek invalidates an in-flight download");
    CHECK(stale.read(bytes.data(),1)==1&&bytes[0]==77,"obsolete read failure does not poison newer seek");stale.stop();
    media::ReadAhead blocking(10);std::atomic<bool> pending{false};
    blocking.start([&](unsigned char*,int){pending=true;while(!blocking.interrupted())std::this_thread::sleep_for(1ms);return -1;},{},[]{return std::make_pair(std::string{},false);},{});
    CHECK(until([&]{return pending.load();}),"test transport entered blocking read");blocking.stop();CHECK(blocking.read(bytes.data(),1)==-1,"stopping cancels and joins a blocked producer");
}
