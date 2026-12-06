// SPDX-License-Identifier: GPL-3.0-or-later
#include "media/http_range.h"
#include "media/http_retry.h"
#include <curl/curl.h>
#include "net/plex_direct_resolve.h"
#include <algorithm>
#include <charconv>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string_view>
#include <vector>
namespace media {
namespace {
constexpr int64_t block=512*1024;
bool integer(std::string_view s,int64_t& out){
    if(s.empty())return false;
    auto r=std::from_chars(s.data(),s.data()+s.size(),out);
    return r.ec==std::errc{}&&r.ptr==s.data()+s.size()&&out>=0;
}
}
struct HttpRange::Impl {
    CURL* curl=nullptr;curl_slist* resolve_hosts=nullptr;
    std::function<bool()> cancel;
    std::string error;
    std::vector<unsigned char> cache;
    int64_t offset=0,total=-1,base=-1,first=-1,last=-1,reported=-1;
    bool duplicate=false,invalid=false,transient=false;
    ~Impl(){if(curl)curl_easy_cleanup(curl);curl_slist_free_all(resolve_hosts);}
    bool cancelled() const noexcept {try{return cancel&&cancel();}catch(...){return true;}}
    static int progress(void* self,curl_off_t,curl_off_t,curl_off_t,curl_off_t){return static_cast<Impl*>(self)->cancelled()?1:0;}
    static size_t body(char* data,size_t n,size_t m,void* self){
        auto& p=*static_cast<Impl*>(self);
        if(n&&m>std::numeric_limits<size_t>::max()/n)return 0;
        size_t bytes=n*m;
        if(bytes>static_cast<size_t>(block)-p.cache.size()||p.cancelled())return 0;
        try{p.cache.insert(p.cache.end(),data,data+bytes);}catch(...){return 0;}
        return bytes;
    }
    static size_t header(char* data,size_t n,size_t m,void* self){
        auto& p=*static_cast<Impl*>(self);
        if(n&&m>std::numeric_limits<size_t>::max()/n)return 0;
        std::string_view line(data,n*m);
        if(line.substr(0,5)=="HTTP/"){p.first=p.last=p.reported=-1;p.duplicate=p.invalid=false;return n*m;}
        constexpr std::string_view key="content-range:";
        if(line.size()<key.size())return n*m;
        for(size_t i=0;i<key.size();++i)if(std::tolower(static_cast<unsigned char>(line[i]))!=key[i])return n*m;
        if(p.first>=0||p.invalid){p.duplicate=true;return n*m;}
        line.remove_prefix(key.size());
        while(!line.empty()&&(line.front()==' '||line.front()=='\t'))line.remove_prefix(1);
        while(!line.empty()&&(line.back()=='\r'||line.back()=='\n'||line.back()==' '||line.back()=='\t'))line.remove_suffix(1);
        if(line.substr(0,6)!="bytes "){p.invalid=true;return n*m;}
        line.remove_prefix(6);auto dash=line.find('-'),slash=line.find('/');
        if(dash==line.npos||slash==line.npos||dash>=slash||!integer(line.substr(0,dash),p.first)||!integer(line.substr(dash+1,slash-dash-1),p.last)||!integer(line.substr(slash+1),p.reported))p.invalid=true;
        return n*m;
    }
    bool fill(int64_t pos){
        if(cancelled()){error="HTTP media read cancelled";return false;}
        auto start=pos-pos%block;
        if(start>std::numeric_limits<int64_t>::max()-block){error="HTTP range overflow";return false;}
        auto end=start+block-1;if(total>=0)end=std::min(end,total-1);
        if(end<start){error="HTTP range beyond media length";return false;}
        auto range=std::to_string(start)+"-"+std::to_string(end);
        transient=false;
        for(int attempt=0;attempt<http_attempts;++attempt){
            cache.clear();base=-1;first=last=reported=-1;duplicate=invalid=false;
            curl_easy_setopt(curl,CURLOPT_RANGE,range.c_str());
            auto rc=curl_easy_perform(curl);long status=0;curl_easy_getinfo(curl,CURLINFO_RESPONSE_CODE,&status);
            transient=!cancelled()&&transient_http_failure(rc,status);
            if(transient&&attempt+1<http_attempts&&retry_wait(attempt,[this]{return cancelled();}))continue;
            if(rc!=CURLE_OK||transient){error=cancelled()?"HTTP media read cancelled":transient?"HTTP media connection interrupted":std::string("HTTP media read: ")+curl_easy_strerror(rc);return false;}
            if(status!=206||invalid||duplicate||reported<=0||first!=start||last!=std::min(end,reported-1)||last<first||last-first+1!=static_cast<int64_t>(cache.size())||(total>=0&&reported!=total)){
                error="server did not return the requested stable byte range";return false;
            }
            total=reported;base=start;return true;
        }
        return false;
    }
};
HttpRange::HttpRange():p_(std::make_unique<Impl>()){}
HttpRange::~HttpRange()=default;
bool HttpRange::open(const std::string& url,std::function<bool()> cancel){
    p_=std::make_unique<Impl>();auto& p=*p_;p.cancel=std::move(cancel);
    if((url.rfind("https://",0)!=0&&url.rfind("http://",0)!=0)||url.find('\0')!=url.npos||url.find_first_of("\r\n\t")!=url.npos){p.error="invalid HTTP media URL";return false;}
    p.curl=curl_easy_init();if(!p.curl){p.error="curl initialization failed";return false;}
    if(auto mapping=net::plex_direct_lan_resolve(url)){
        p.resolve_hosts=curl_slist_append(nullptr,mapping->c_str());
        if(p.resolve_hosts)curl_easy_setopt(p.curl,CURLOPT_RESOLVE,p.resolve_hosts);
    }
    curl_easy_setopt(p.curl,CURLOPT_URL,url.c_str());
    // No redirects: never send a Plex token to a new origin or downgrade TLS.
    curl_easy_setopt(p.curl,CURLOPT_FOLLOWLOCATION,0L);
    curl_easy_setopt(p.curl,CURLOPT_SSL_VERIFYPEER,1L);
    curl_easy_setopt(p.curl,CURLOPT_SSL_VERIFYHOST,2L);
    if(const char* ca=std::getenv("SSL_CERT_FILE");ca&&*ca)curl_easy_setopt(p.curl,CURLOPT_CAINFO,ca);
    curl_easy_setopt(p.curl,CURLOPT_NOSIGNAL,1L);
    curl_easy_setopt(p.curl,CURLOPT_CONNECTTIMEOUT_MS,5000L);
    curl_easy_setopt(p.curl,CURLOPT_TIMEOUT_MS,60000L);
    curl_easy_setopt(p.curl,CURLOPT_HTTP_CONTENT_DECODING,0L);
    curl_easy_setopt(p.curl,CURLOPT_ACCEPT_ENCODING,"identity");
    curl_easy_setopt(p.curl,CURLOPT_LOW_SPEED_LIMIT,1024L);curl_easy_setopt(p.curl,CURLOPT_LOW_SPEED_TIME,10L);
    curl_easy_setopt(p.curl,CURLOPT_USERAGENT,"Webzy/0.1");
    curl_easy_setopt(p.curl,CURLOPT_WRITEFUNCTION,Impl::body);
    curl_easy_setopt(p.curl,CURLOPT_WRITEDATA,&p);
    curl_easy_setopt(p.curl,CURLOPT_HEADERFUNCTION,Impl::header);
    curl_easy_setopt(p.curl,CURLOPT_HEADERDATA,&p);
    curl_easy_setopt(p.curl,CURLOPT_NOPROGRESS,0L);
    curl_easy_setopt(p.curl,CURLOPT_XFERINFOFUNCTION,Impl::progress);
    curl_easy_setopt(p.curl,CURLOPT_XFERINFODATA,&p);
    return p.fill(0);
}
int HttpRange::read(unsigned char* dst,int n){
    auto& p=*p_;if(!dst||n<=0||p.total<0||!p.error.empty())return -1;
    if(p.cancelled()){p.error="HTTP media read cancelled";return -1;}
    if(p.offset==p.total)return 0;
    if(p.base<0||p.offset<p.base||p.offset-p.base>=static_cast<int64_t>(p.cache.size()))if(!p.fill(p.offset))return -1;
    auto i=static_cast<size_t>(p.offset-p.base);auto count=std::min(static_cast<size_t>(n),p.cache.size()-i);
    std::memcpy(dst,p.cache.data()+i,count);p.offset+=count;return static_cast<int>(count);
}
bool HttpRange::seek(int64_t absolute){auto& p=*p_;if(p.total<0||absolute<0||absolute>p.total||p.cancelled())return false;
    // Only an interrupted read (e.g. superseded seek) may clear its error.
    if(p.error=="HTTP media read cancelled"){p.error.clear();p.transient=false;}
    if(!p.error.empty())return false;
    p.offset=absolute;return true;}
int64_t HttpRange::size() const{return p_->total;}
int64_t HttpRange::tell() const{return p_->offset;}
const std::string& HttpRange::error() const{return p_->error;}
bool HttpRange::transient_failure() const{return p_->transient&&!p_->cancelled();}
}
