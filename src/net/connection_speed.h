// A bounded, timed authenticated original-file download, not an Internet speed test.
#pragma once
#include "net/http.h"
#include <algorithm>
#include <string_view>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdint>

namespace net {
inline constexpr size_t speed_sample_bytes=512*1024*1024;
inline constexpr size_t speed_min_file_bytes=64*1024*1024;
inline constexpr int speed_sample_ms=5000;
struct ConnectionSpeed {
    double mbps=0;
    std::string error;
    bool valid() const {return std::isfinite(mbps)&&mbps>0&&error.empty();}
};
// A server may shorten the requested range at EOF, but must describe the
// exact prefix of the original file, with a known total size.
inline size_t speed_range_bytes(const std::string& range){
    constexpr std::string_view prefix="bytes 0-";
    if(!range.starts_with(prefix))return 0;
    const char* start=range.data()+prefix.size();const char* end=range.data()+range.size();
    uint64_t last=0,total=0;auto first=std::from_chars(start,end,last);
    if(first.ec!=std::errc{}||first.ptr==end||*first.ptr!='/')return 0;
    auto second=std::from_chars(first.ptr+1,end,total);
    if(second.ec!=std::errc{}||second.ptr!=end||total<speed_min_file_bytes)return 0;
    const auto expected=std::min<uint64_t>(total,speed_sample_bytes);
    return last==expected-1?static_cast<size_t>(expected):0;
}
inline ConnectionSpeed measure_connection(IHttpClient& http,std::string url,Headers headers,Cancelled cancelled={}){
    if(cancelled&&cancelled())return {0,"Cancelled"};
    if((!url.starts_with("https://")&&!url.starts_with("http://"))||url.find('\0')!=url.npos||url.find_first_of("\r\n\t")!=url.npos)return {0,"No suitable server connection"};
    HttpRequest req;req.url=std::move(url);req.headers=std::move(headers);req.cancelled=std::move(cancelled);
    req.headers.emplace_back("Range","bytes=0-"+std::to_string(speed_sample_bytes-1));
    req.headers.emplace_back("Accept-Encoding","identity");req.headers.emplace_back("Cache-Control","no-cache");
    req.follow_redirects=false;req.https_only=req.url.starts_with("https://");req.max_body_bytes=speed_sample_bytes;req.timeout_ms=20000;req.sample_duration_ms=speed_sample_ms;
    auto response=http.send(req);
    if(req.cancelled&&req.cancelled())return {0,"Cancelled"};
    if(response.status==401||response.status==403)return {0,"Server denied access"};
    if(!response.error.empty())return {0,"Download failed or timed out"};
    const size_t expected=speed_range_bytes(response.content_range);
    if(response.status!=206||!expected||!response.body.empty()||(!response.content_encoding.empty()&&response.content_encoding!="identity")||!response.sample_bytes||response.sample_bytes>expected||(!response.sample_stopped&&response.sample_bytes!=expected))return {0,"Server did not return a valid media byte range"};
    const double seconds=response.sample_seconds;
    if(!std::isfinite(seconds)||seconds<=0||(response.sample_stopped&&seconds<speed_sample_ms/1000.0))return {0,"Download time unavailable"};
    return {double(response.sample_bytes)*8.0/seconds/1000000.0,{}};
}
inline std::string speed_label(double mbps){char text[48];std::snprintf(text,sizeof(text),"%.1f Mbps",mbps);return text;}
} // namespace net
