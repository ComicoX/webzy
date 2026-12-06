// SPDX-License-Identifier: GPL-3.0-or-later
#include "media/hls_stream.h"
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
std::string origin(const std::string& u){
    size_t start=u.rfind("https://",0)==0?8:u.rfind("http://",0)==0?7:0;
    if(!start||u.find_first_of("\r\n\t\\#")!=u.npos||u.find('\0')!=u.npos)return {};
    auto end=u.find_first_of("/?",start);auto host=u.substr(start,end-start);
    if(host.empty()||host.find_first_of("@ %")!=host.npos)return {};
    return u.substr(0,end);
}
std::string token(const std::string& u){auto q=u.find('?');if(q==u.npos)return {};for(size_t a=q+1;a<u.size();){auto b=u.find('&',a);auto part=u.substr(a,b-a);if(part.rfind("X-Plex-Token=",0)==0||part.rfind("api_key=",0)==0)return part;if(b==u.npos)break;a=b+1;}return {};}
std::string resolve(const std::string& base,const std::string& ref){
    auto o=origin(base);if(o.empty()||ref.empty()||ref.find_first_of("\r\n\t\\# ")!=ref.npos||ref.find('\0')!=ref.npos)return {};
    if(ref.rfind("//",0)==0)return {};
    if(ref.rfind("http://",0)==0||ref.rfind("https://",0)==0)return origin(ref)==o?ref:std::string{};
    if(ref.front()=='/')return o+ref;
    auto path=base.substr(0,base.find('?'));if(path.size()==o.size())path+='/';
    if(ref.front()=='?')return path+ref;
    if(ref.find(':')<ref.find('/'))return {}; // no alternate scheme
    return path.substr(0,path.rfind('/')+1)+ref;
}
struct Playlist{std::vector<std::string> segments,variants;int64_t sequence=0;int target=4;bool end=false;};
bool number(const std::string& s,int64_t& n){auto r=std::from_chars(s.data(),s.data()+s.size(),n);return r.ec==std::errc{}&&r.ptr==s.data()+s.size()&&n>=0;}
bool parse(const std::vector<unsigned char>& bytes,Playlist& p){
    std::istringstream in(std::string(bytes.begin(),bytes.end()));std::string line;bool first=true,variant=false,segment=false;
    while(std::getline(in,line)){
        if(!line.empty()&&line.back()=='\r')line.pop_back();
        if(first){first=false;if(line!="#EXTM3U")return false;continue;}
        if(line.empty())continue;
        if(line.rfind("#EXT-X-STREAM-INF:",0)==0){variant=true;continue;}
        if(line.rfind("#EXTINF:",0)==0){segment=true;continue;}
        if(line.rfind("#EXT-X-MEDIA-SEQUENCE:",0)==0){if(!number(line.substr(22),p.sequence))return false;continue;}
        if(line.rfind("#EXT-X-TARGETDURATION:",0)==0){int64_t n;if(!number(line.substr(22),n)||n<1||n>120)return false;p.target=static_cast<int>(n);continue;}
        if(line=="#EXT-X-ENDLIST"){p.end=true;continue;}
        if(line.rfind("#EXT-X-KEY:",0)==0&&line!="#EXT-X-KEY:METHOD=NONE")return false;
        if(line.rfind("#EXT-X-MAP:",0)==0||line.rfind("#EXT-X-BYTERANGE:",0)==0||line=="#EXT-X-DISCONTINUITY"||line=="#EXT-X-GAP")return false;
        if(line.front()=='#')continue;
        if(variant){p.variants.push_back(line);variant=false;}
        else if(segment){p.segments.push_back(line);segment=false;}
        else return false;
        if(p.segments.size()>10000||p.variants.size()>64)return false;
    }
    return !first&&!variant&&!segment&&(p.variants.empty()||p.segments.empty())&&p.sequence<=INT64_MAX-static_cast<int64_t>(p.segments.size());
}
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
        Playlist p;if(!parse(bytes,p)){err="unsupported or invalid HLS playlist (requires unencrypted MPEG-TS segments)";return false;}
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
bool HlsStream::open(const std::string& url,std::function<bool()> cancel){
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
    Playlist initial;if(!parse(p.bytes,initial)){p.err="invalid or unsupported HLS playlist";return false;}
    if(!initial.variants.empty()){
        p.playlist=resolve(url,initial.variants.front());if(p.playlist.empty()){p.err="HLS master variant rejected";return false;}
        if(!p.refresh())return false;
    }else{p.list=std::move(initial);p.bytes.clear();p.offset=0;}
    p.next=p.list.sequence;return true;
}
int HlsStream::read(unsigned char* dst,int size){auto& p=*p_;if(!dst||size<=0||p.cancelled()||!p.curl)return -1;
    if(p.offset==p.bytes.size()){int r=p.segment();if(r<=0)return r;}
    auto count=std::min(static_cast<size_t>(size),p.bytes.size()-p.offset);std::memcpy(dst,p.bytes.data()+p.offset,count);p.offset+=count;return static_cast<int>(count);
}
}
