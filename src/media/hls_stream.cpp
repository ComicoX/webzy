// SPDX-License-Identifier: GPL-3.0-or-later
#include "media/hls_stream.h"
#include "media/hls_playlist.h"
#include "media/http_retry.h"
#include <curl/curl.h>
#include "net/plex_direct_resolve.h"
#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstring>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <sstream>
#include <thread>
#include <vector>
namespace media {
namespace {
using namespace std::chrono_literals;
constexpr size_t playlist_cap=1024*1024, segment_cap=64*1024*1024;
using namespace hls;
}
struct HlsStream::Impl {
    CURL* curl=nullptr;curl_slist* resolve_hosts=nullptr;std::function<bool()> cancel;std::string err,root,playlist,auth;
    Playlist list;int64_t next=-1;std::vector<unsigned char> bytes;size_t offset=0,limit=0;bool transient=false;
    ~Impl(){if(curl)curl_easy_cleanup(curl);curl_slist_free_all(resolve_hosts);}
    bool cancelled()const noexcept{try{return cancel&&cancel();}catch(...){return true;}}
    static int progress(void* p,curl_off_t,curl_off_t,curl_off_t,curl_off_t){return static_cast<Impl*>(p)->cancelled()?1:0;}
    static size_t write(char* data,size_t a,size_t b,void* ptr){auto& p=*static_cast<Impl*>(ptr);if(a&&b>SIZE_MAX/a)return 0;auto n=a*b;if(p.cancelled()||n>p.limit-p.bytes.size())return 0;try{p.bytes.insert(p.bytes.end(),data,data+n);}catch(...){return 0;}return n;}
    bool fetch(std::string url,size_t cap){
        if(origin(url)!=root||cancelled()){err="HLS request rejected or cancelled";return false;}
        if(!auth.empty()&&token(url).empty())url+=(url.find('?')==url.npos?"?":"&")+auth;
        transient=false;
        for(int attempt=0;attempt<http_attempts;++attempt){
            bytes.clear();offset=0;limit=cap;
            curl_easy_setopt(curl,CURLOPT_URL,url.c_str());auto rc=curl_easy_perform(curl);long status=0;curl_easy_getinfo(curl,CURLINFO_RESPONSE_CODE,&status);
            transient=!cancelled()&&transient_http_failure(rc,status);
            if(transient&&attempt+1<http_attempts&&retry_wait(attempt,[this]{return cancelled();}))continue;
            if(rc!=CURLE_OK||status!=200){err=cancelled()?"HLS cancelled":"HLS HTTP request failed (status "+std::to_string(status)+", curl "+std::to_string(rc)+")";return false;}
            return true;
        }
        return false;
    }
    bool refresh(){
        if(!fetch(playlist,playlist_cap))return false;
        Playlist p;if(!parse(std::string_view(reinterpret_cast<const char*>(bytes.data()),bytes.size()),p)){err="unsupported or invalid HLS playlist (requires unencrypted MPEG-TS segments)";return false;}
        if(!p.variants.empty()){err="unexpected nested HLS master playlist";return false;}
        list=std::move(p);bytes.clear();offset=0;return true;
    }
    bool wait(int ms){while(ms>0&&!cancelled()){int n=std::min(ms,100);std::this_thread::sleep_for(std::chrono::milliseconds(n));ms-=n;}return !cancelled();}
    int segment(){
        auto deadline=std::chrono::steady_clock::now()+45s;
        for(;;){
            if(cancelled()){err="HLS cancelled";return -1;}
            if(next<list.sequence){err="HLS live window moved past the requested segment";return -1;}
            auto i=next-list.sequence;
            if(i<static_cast<int64_t>(list.segments.size())){
                auto url=resolve(playlist,list.segments[static_cast<size_t>(i)]);if(url.empty()){err="HLS segment URL rejected";return -1;}if(!fetch(url,segment_cap))return -1;
                // MPEG-TS only; reject fMP4, keys and arbitrary downloads.
                if(bytes.size()<188||bytes[0]!=0x47||bytes.size()%188!=0){err="HLS segment is not complete MPEG-TS";return -1;}
                ++next;return 1;
            }
            if(list.end)return 0;
            if(std::chrono::steady_clock::now()>=deadline){err="HLS playlist stopped advancing";return -1;}
            if(!wait(std::clamp(list.target*500,500,3000))||!refresh())return -1;
        }
    }
};
HlsStream::HlsStream():p_(std::make_unique<Impl>()){} HlsStream::~HlsStream()=default;
const std::string& HlsStream::error()const{return p_->err;}
bool HlsStream::transient_failure() const{return p_->transient&&!p_->cancelled();}
bool HlsStream::open(const std::string& url,std::function<bool()> cancel,int64_t sequence){
    p_=std::make_unique<Impl>();auto& p=*p_;p.cancel=std::move(cancel);p.root=origin(url);p.playlist=url;p.auth=token(url);
    if(p.root.empty()){p.err="invalid HLS source URL";return false;}
    p.curl=curl_easy_init();if(!p.curl){p.err="HLS curl initialization failed";return false;}
    if(auto mapping=net::plex_direct_lan_resolve(url)){
        p.resolve_hosts=curl_slist_append(nullptr,mapping->c_str());
        if(p.resolve_hosts)curl_easy_setopt(p.curl,CURLOPT_RESOLVE,p.resolve_hosts);
    }
    curl_easy_setopt(p.curl,CURLOPT_FOLLOWLOCATION,0L);curl_easy_setopt(p.curl,CURLOPT_SSL_VERIFYPEER,1L);curl_easy_setopt(p.curl,CURLOPT_SSL_VERIFYHOST,2L);
    if(const char* ca=std::getenv("SSL_CERT_FILE");ca&&*ca)curl_easy_setopt(p.curl,CURLOPT_CAINFO,ca);
    curl_easy_setopt(p.curl,CURLOPT_NOSIGNAL,1L);curl_easy_setopt(p.curl,CURLOPT_CONNECTTIMEOUT_MS,5000L);curl_easy_setopt(p.curl,CURLOPT_TIMEOUT_MS,60000L);
    curl_easy_setopt(p.curl,CURLOPT_LOW_SPEED_LIMIT,1024L);curl_easy_setopt(p.curl,CURLOPT_LOW_SPEED_TIME,10L);
    curl_easy_setopt(p.curl,CURLOPT_USERAGENT,"Webzy/0.1");curl_easy_setopt(p.curl,CURLOPT_WRITEFUNCTION,Impl::write);curl_easy_setopt(p.curl,CURLOPT_WRITEDATA,&p);
    curl_easy_setopt(p.curl,CURLOPT_NOPROGRESS,0L);curl_easy_setopt(p.curl,CURLOPT_XFERINFOFUNCTION,Impl::progress);curl_easy_setopt(p.curl,CURLOPT_XFERINFODATA,&p);
    if(!p.fetch(url,playlist_cap))return false;
    Playlist initial;if(!parse(std::string_view(reinterpret_cast<const char*>(p.bytes.data()),p.bytes.size()),initial)){p.err="invalid or unsupported HLS playlist";return false;}
    if(!initial.variants.empty()){
        p.playlist=resolve(url,initial.variants.front());if(p.playlist.empty()){p.err="HLS master variant rejected";return false;}
        if(!p.refresh())return false;
    }else{p.list=std::move(initial);p.bytes.clear();p.offset=0;}
    if(sequence>=0&&!contains(p.list,sequence)){p.err="The selected part of the live buffer is no longer available";return false;}
    p.next=sequence>=0?sequence:p.list.sequence;return true;
}
int HlsStream::read(unsigned char* dst,int size){auto& p=*p_;if(!dst||size<=0||p.cancelled()||!p.curl)return -1;
    if(p.offset==p.bytes.size()){int r=p.segment();if(r<=0)return r;}
    auto count=std::min(static_cast<size_t>(size),p.bytes.size()-p.offset);std::memcpy(dst,p.bytes.data()+p.offset,count);p.offset+=count;return static_cast<int>(count);
}
}
