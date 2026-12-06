// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "util/strutil.h"
#include <cmath>
#include <iomanip>
#include <locale>
#include <sstream>
#include <cstdlib>
#include <initializer_list>
#include <utility>
#include <string_view>
namespace util {
inline std::string media_codec(std::string value){
    value=lowercase_trimmed(value);
    if(value=="h264"||value=="avc")return "H.264";
    if(value=="hevc"||value=="h265")return "HEVC";
    if(value=="ac3"||value=="ac-3")return "AC-3";
    if(value=="eac3"||value=="e-ac3")return "E-AC3";
    if(value=="truehd")return "Dolby TrueHD";
    if(value=="dca")return "DTS";
    if(value=="opus")return "Opus";
    if(value.empty()||value.size()>24||value.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-_.")!=std::string::npos||value=="unknown")return {};
    for(auto& c:value)c=static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return value;
}
inline std::string media_decimal(double v,int precision=2){
    if(!std::isfinite(v))return {};
    std::ostringstream s;s.imbue(std::locale::classic());s<<std::fixed<<std::setprecision(precision)<<v;
    auto out=s.str();if(precision>0){while(out.ends_with('0'))out.pop_back();if(out.ends_with('.'))out.pop_back();}return out;
}
inline double media_number(const std::string& value){char* end=nullptr;const double n=std::strtod(value.c_str(),&end);return end&&end!=value.c_str()&&*end==0&&std::isfinite(n)?n:0;}
inline std::string media_fps(double fps){return fps>0&&fps<=1000?media_decimal(fps)+" fps":std::string{};}
inline std::string media_bitrate(double kbps){return kbps>0&&kbps<=100000000?media_decimal(kbps>=1000?kbps/1000:kbps,kbps>=1000?2:0)+(kbps>=1000?" Mbps":" kbps"):std::string{};}
inline std::string media_resolution(const std::string& value,int w,int h){
    const auto v=lowercase_trimmed(value);
    if(v=="4k"||v=="uhd"||v=="2160"||v=="2160p")return "4K";
    if(v=="8k"||v=="4320"||v=="4320p")return "8K";
    if(v=="1080"||v=="720"||v=="480"||v=="576")return v+"p";
    if(v=="1080p"||v=="720p"||v=="480p"||v=="576p")return v;
    if(v=="sd")return "SD";
    if(w>=7600||h>=4000)return "8K";
    if(w>=3800||h>=2000)return "4K";
    if(w>=1900||h>=1000)return "1080p";
    if(w>=1250||h>=700)return "720p";
    return h>0?std::to_string(h)+"p":std::string{};
}
// Normalize the ISO 639-1 and bibliographic/terminologic codes used by media servers.
inline std::string media_language(std::string v){
    v=lowercase_trimmed(v);if(auto sep=v.find_first_of("-_");sep!=v.npos)v.resize(sep);
    for(const auto& [a,b]:std::initializer_list<std::pair<std::string_view,std::string_view>>{{"en","eng"},{"ro","rum"},{"ron","rum"},{"es","spa"},{"fr","fre"},{"fra","fre"},{"de","ger"},{"deu","ger"},{"it","ita"},{"pt","por"},{"hu","hun"},{"pl","pol"},{"ru","rus"},{"ja","jpn"},{"ko","kor"},{"zh","chi"},{"zho","chi"},{"ar","ara"},{"tr","tur"}})if(v==a)return std::string(b);
    return v;
}
inline void append_media_field(std::string& out,const std::string& value){if(!value.empty())out+=(out.empty()?"":" · ")+value;}
}
