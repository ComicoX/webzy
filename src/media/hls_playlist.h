// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>
namespace media::hls {
inline std::string origin(const std::string& u){
    size_t start=u.rfind("https://",0)==0?8:u.rfind("http://",0)==0?7:0;
    if(!start||u.find_first_of("\r\n\t\\#")!=u.npos||u.find('\0')!=u.npos)return {};
    auto end=u.find_first_of("/?",start);auto host=u.substr(start,end-start);
    if(host.empty()||host.find_first_of("@ %")!=host.npos)return {};
    return u.substr(0,end);
}
inline std::string token(const std::string& u){auto q=u.find('?');if(q==u.npos)return {};for(size_t a=q+1;a<u.size();){auto b=u.find('&',a);auto part=u.substr(a,b-a);if(part.rfind("X-Plex-Token=",0)==0||part.rfind("api_key=",0)==0)return part;if(b==u.npos)break;a=b+1;}return {};}
inline std::string resolve(const std::string& base,const std::string& ref){
    auto o=origin(base);if(o.empty()||ref.empty()||ref.find_first_of("\r\n\t\\# ")!=ref.npos||ref.find('\0')!=ref.npos)return {};
    if(ref.rfind("//",0)==0)return {};
    if(ref.rfind("http://",0)==0||ref.rfind("https://",0)==0)return origin(ref)==o?ref:std::string{};
    if(ref.front()=='/')return o+ref;
    auto path=base.substr(0,base.find('?'));if(path.size()==o.size())path+='/';
    if(ref.front()=='?')return path+ref;
    if(ref.find(':')<ref.find('/'))return {}; // no alternate scheme
    return path.substr(0,path.rfind('/')+1)+ref;
}
struct Playlist{std::vector<std::string> segments,variants;int64_t sequence=0;int target=4;bool end=false;std::vector<double> durations;};
inline bool number(const std::string& s,int64_t& n){auto r=std::from_chars(s.data(),s.data()+s.size(),n);return r.ec==std::errc{}&&r.ptr==s.data()+s.size()&&n>=0;}
inline bool parse(std::string_view bytes,Playlist& p){
    std::istringstream in{std::string(bytes)};std::string line;bool first=true,variant=false,segment=false;double duration=0;
    while(std::getline(in,line)){
        if(!line.empty()&&line.back()=='\r')line.pop_back();
        if(first){first=false;if(line!="#EXTM3U")return false;continue;}
        if(line.empty())continue;
        if(line.rfind("#EXT-X-STREAM-INF:",0)==0){variant=true;continue;}
        if(line.rfind("#EXTINF:",0)==0){
            segment=true;duration=0;const auto comma=line.find(',',8);const auto value=std::string_view(line).substr(8,comma==line.npos?line.npos:comma-8);
            auto d=std::from_chars(value.data(),value.data()+value.size(),duration);
            if(d.ec!=std::errc{}||d.ptr!=value.data()+value.size()||!std::isfinite(duration)||duration<=0||duration>120)duration=0;
            continue;
        }
        if(line.rfind("#EXT-X-MEDIA-SEQUENCE:",0)==0){if(!number(line.substr(22),p.sequence))return false;continue;}
        if(line.rfind("#EXT-X-TARGETDURATION:",0)==0){int64_t n;if(!number(line.substr(22),n)||n<1||n>120)return false;p.target=static_cast<int>(n);continue;}
        if(line=="#EXT-X-ENDLIST"){p.end=true;continue;}
        if(line.rfind("#EXT-X-KEY:",0)==0&&line!="#EXT-X-KEY:METHOD=NONE")return false;
        if(line.rfind("#EXT-X-MAP:",0)==0||line.rfind("#EXT-X-BYTERANGE:",0)==0||line=="#EXT-X-DISCONTINUITY"||line=="#EXT-X-GAP")return false;
        if(line.front()=='#')continue;
        if(variant){p.variants.push_back(line);variant=false;}
        else if(segment){p.segments.push_back(line);p.durations.push_back(duration);segment=false;}
        else return false;
        if(p.segments.size()>10000||p.variants.size()>64)return false;
    }
    return !first&&!variant&&!segment&&(p.variants.empty()||p.segments.empty())&&p.sequence<=INT64_MAX-static_cast<int64_t>(p.segments.size());
}
// The requested segment must still be present; never silently jump to the live edge.
inline bool contains(const Playlist& p,int64_t sequence){return sequence>=p.sequence&&sequence-p.sequence<static_cast<int64_t>(p.segments.size());}
inline bool timed(const Playlist& p){return !p.segments.empty()&&p.durations.size()==p.segments.size()&&std::all_of(p.durations.begin(),p.durations.end(),[](double s){return s>0;});}
}
