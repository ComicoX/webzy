// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <charconv>
#include <cctype>
#include <cstdint>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>
namespace media {
struct SrtCue { int64_t start=0,end=0; std::string text; };
inline std::string_view trim_sub(std::string_view s) {
    while(!s.empty() && std::isspace(static_cast<unsigned char>(s.front())))s.remove_prefix(1);
    while(!s.empty() && std::isspace(static_cast<unsigned char>(s.back())))s.remove_suffix(1);
    return s;
}
inline int sub_number(std::string_view s) {
    int n=-1; auto [p,e]=std::from_chars(s.data(),s.data()+s.size(),n);
    return e==std::errc{}&&p==s.data()+s.size()&&n>=0?n:-1;
}
// SRT and WebVTT use milliseconds; SSA/ASS uses centiseconds. Allow MM:SS.xxx for VTT.
inline int64_t subtitle_stamp(std::string_view s) {
    s=trim_sub(s); auto ws=s.find_first_of(" \t\r"); if(ws!=s.npos)s=s.substr(0,ws);
    auto dot=s.find_first_of(",."); if(dot==s.npos)return -1;
    auto frac=s.substr(dot+1); int ms=sub_number(frac);if(ms<0||frac.empty()||frac.size()>3)return -1;
    if(frac.size()==1)ms*=100;else if(frac.size()==2)ms*=10;
    auto time=s.substr(0,dot); auto last=time.rfind(':'); if(last==time.npos)return -1;
    int sec=sub_number(time.substr(last+1));time=time.substr(0,last); auto first=time.find(':');
    int hour=0,min=0;if(first==time.npos)min=sub_number(time);else{hour=sub_number(time.substr(0,first));min=sub_number(time.substr(first+1));}
    if(hour<0||hour>168||min<0||min>59||sec<0||sec>59)return -1;
    return ((int64_t(hour)*60+min)*60+sec)*1000+ms;
}
// Remove known presentation tags only; do not erase literal mathematical comparisons.
inline std::string clean_subtitle_text(std::string_view s, bool ass=false) {
    std::string out;out.reserve(std::min<size_t>(s.size(),8192));
    bool ass_close_available=true;
    for(size_t i=0;i<s.size()&&out.size()<8192;++i){
        const char c=s[i];
        if(ass&&ass_close_available&&c=='{'&&i+1<s.size()&&s[i+1]=='\\'){auto j=s.find('}',i+2);if(j!=s.npos){i=j;continue;}ass_close_available=false;}
        if(ass&&c=='\\'&&i+1<s.size()) {char n=s[i+1];if(n=='N'||n=='n'||n=='h'){out+=n=='h'?' ':'\n';++i;continue;}}
        if(c=='<'){
            const auto candidate=s.substr(i+1,254);auto j=candidate.find('>');if(j!=candidate.npos){j+=i+1;auto tag=s.substr(i+1,j-i-1);if(!tag.empty()&&tag.front()=='/')tag.remove_prefix(1);
                auto end=tag.find_first_of(" .\t/");auto name=tag.substr(0,end);std::string lower(name);for(auto& x:lower)x=static_cast<char>(std::tolower(static_cast<unsigned char>(x)));
                if(lower=="i"||lower=="b"||lower=="u"||lower=="font"||lower=="c"||lower=="v"||lower=="lang"||lower=="ruby"||lower=="rt"||lower=="br"||(!name.empty()&&std::isdigit(static_cast<unsigned char>(name.front()))&&subtitle_stamp(tag)>=0)){if(lower=="br")out+='\n';i=j;continue;}
            }
        }
        if(c=='&') {bool matched=false;for(auto [entity,replacement]:{std::pair<std::string_view,char>{"&amp;",'&'},{"&lt;",'<'},{"&gt;",'>'},{"&nbsp;",' '},{"&quot;",'"'}})if(s.substr(i,entity.size())==entity){out+=replacement;i+=entity.size()-1;matched=true;break;}if(matched)continue;}
        if(c=='\n'||c=='\t'||static_cast<unsigned char>(c)>=32)out+=c;
    }
    return out;
}
// Matroska ASS packets have ReadOrder,Layer,Style,Name,MarginL,MarginR,MarginV,Effect,Text.
inline std::string ass_packet_text(std::string_view packet) {
    size_t at=0;for(int i=0;i<8;++i){at=packet.find(',',at);if(at==packet.npos)return {}; ++at;}
    return clean_subtitle_text(packet.substr(at),true);
}
inline std::string mov_text_packet(std::string_view packet) {
    if(packet.size()<2)return {};
    size_t n=(static_cast<unsigned char>(packet[0])<<8)|static_cast<unsigned char>(packet[1]);
    if(n>packet.size()-2)return {};
    return clean_subtitle_text(packet.substr(2,n));
}
inline std::vector<SrtCue> parse_srt(const std::string& data) {
    std::vector<SrtCue> out;if(data.size()>4*1024*1024)return out;
    std::istringstream in(data);std::string line;
    bool first=true;
    while(std::getline(in,line)&&out.size()<20000){
        if(first){first=false;if(line.starts_with("\xef\xbb\xbf"))line.erase(0,3);}
        auto p=line.find("-->");if(p==line.npos)continue;
        auto a=subtitle_stamp(std::string_view(line).substr(0,p)),b=subtitle_stamp(std::string_view(line).substr(p+3));
        std::string text;while(std::getline(in,line)){if(!line.empty()&&line.back()=='\r')line.pop_back();if(trim_sub(line).empty())break;if(text.size()+line.size()<8192){if(!text.empty())text+='\n';text+=line;}}
        text=clean_subtitle_text(text);if(a>=0&&b>a&&!text.empty())out.push_back({a,b,std::move(text)});
    }
    std::stable_sort(out.begin(),out.end(),[](const auto& a,const auto& b){return a.start<b.start;});return out;
}
// Fallback text for ASS/SSA when the styled renderer is unavailable. The normal path passes
// the untouched script to libass, including styles, alignment, karaoke, timing and drawing tags.
inline std::vector<SrtCue> parse_ass_text(const std::string& data) {
    std::vector<SrtCue> out;if(data.size()>4*1024*1024)return out;
    std::istringstream in(data);std::string line;bool events=false;std::vector<std::string> fields;
    while(std::getline(in,line)&&out.size()<20000){auto s=trim_sub(line);if(s.empty())continue;if(s.front()=='['){events=s=="[Events]";continue;}if(!events)continue;
        if(s.starts_with("Format:")){fields.clear();s.remove_prefix(7);while(!s.empty()){auto p=s.find(',');fields.emplace_back(trim_sub(s.substr(0,p)));if(p==s.npos)break;s.remove_prefix(p+1);}continue;}
        if(!s.starts_with("Dialogue:")||fields.empty()||fields.back()!="Text")continue;
        s=trim_sub(s.substr(9));int64_t a=-1,b=-1;std::string text;bool valid=true;
        for(size_t i=0;i<fields.size();++i){auto p=i+1==fields.size()?s.size():s.find(',');if(p==s.npos){valid=false;break;}auto value=s.substr(0,p);if(fields[i]=="Start")a=subtitle_stamp(value);else if(fields[i]=="End")b=subtitle_stamp(value);else if(fields[i]=="Text")text=clean_subtitle_text(value,true);if(p<s.size())s.remove_prefix(p+1);}
        if(valid&&a>=0&&b>a&&!text.empty())out.push_back({a,b,std::move(text)});
    }
    std::stable_sort(out.begin(),out.end(),[](const auto& a,const auto& b){return a.start<b.start;});return out;
}
}
