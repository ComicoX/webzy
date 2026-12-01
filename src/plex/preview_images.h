#pragma once
#include <algorithm>
#include <iterator>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace plex {
inline bool numeric_path_component(std::string_view s){
    return !s.empty()&&s.size()<=20&&s.find_first_not_of("0123456789")==std::string_view::npos;
}
// Standard PMS chapter images identify a Media, not a Metadata or Part ID.
inline std::string_view chapter_image_media_id(std::string_view path){
    constexpr std::string_view prefix="/library/media/", middle="/chapterImages/";
    if(!path.starts_with(prefix))return {};
    path.remove_prefix(prefix.size());const auto at=path.find(middle);
    if(at==std::string_view::npos)return {};
    const auto id=path.substr(0,at),chapter=path.substr(at+middle.size());
    if(!numeric_path_component(id)||!numeric_path_component(chapter))return {};
    return id;
}
inline bool safe_chapter_image_path(std::string_view path){
    if(!chapter_image_media_id(path).empty())return true;
    // Older metadata-relative paths: never accept a URL, query, escape or traversal.
    constexpr std::string_view prefix="/library/metadata/";
    if(!path.starts_with(prefix)||path.size()>256||path.find("..")!=std::string_view::npos)return false;
    path.remove_prefix(prefix.size());const auto slash=path.find('/');
    if(slash==std::string_view::npos||!numeric_path_component(path.substr(0,slash)))return false;
    const auto suffix=path.substr(slash);
    return (suffix.starts_with("/chapter/")||suffix.starts_with("/chapterImages/")||suffix.starts_with("/thumb/"))&&path.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789/_-")==std::string_view::npos;
}
// Roku BIF v0 (also used by PMS SD preview indexes): 64-byte header, little-endian
// timestamp/offset pairs, then JPEGs. The final index is a 0xffffffff sentinel.
// Keep at most one bounded index in a player, and decode only the selected JPEG.
class BifIndex {
public:
    static constexpr size_t max_bytes=32u*1024u*1024u;
    struct Frame {uint64_t time_ms;size_t offset,size;};
    static std::optional<BifIndex> parse(std::string bytes){
        if(bytes.size()<80||bytes.size()>max_bytes||bytes.compare(0,8,"\x89" "BIF\r\n\x1a\n",8)!=0)return {};
        auto le=[&](size_t p){uint32_t v=0;for(int i=0;i<4;++i)v|=uint32_t(static_cast<unsigned char>(bytes[p+i]))<<(i*8);return v;};
        const auto count=le(12),mult=le(16);const uint64_t interval=mult?mult:1000;
        if(le(8)!=0||count==0||count>100000||64ull+8ull*(count+1)>bytes.size())return {};
        const size_t table_end=64+8*(size_t(count)+1);
        if(le(64+8*size_t(count))!=0xffffffffu)return {};
        BifIndex out;out.frames_.reserve(count);
        uint64_t previous=0;
        for(size_t i=0;i<count;++i){
            const size_t p=64+i*8;const auto stamp=le(p),begin=le(p+4),end=le(p+12);
            const uint64_t time=uint64_t(stamp)*interval;
            if(stamp==0xffffffffu||(i&&time<=previous)||begin<table_end||end<=begin||end>bytes.size()||end-begin>1024*1024||end-begin<3)return {};
            if(static_cast<unsigned char>(bytes[begin])!=0xff||static_cast<unsigned char>(bytes[begin+1])!=0xd8||static_cast<unsigned char>(bytes[begin+2])!=0xff)return {};
            out.frames_.push_back({time,begin,end-begin});previous=time;
        }
        out.bytes_=std::move(bytes);return out;
    }
    const Frame* frame(int64_t ms) const {
        if(frames_.empty()||ms<0)return nullptr;
        auto it=std::upper_bound(frames_.begin(),frames_.end(),uint64_t(ms),[](uint64_t t,const Frame& f){return t<f.time_ms;});
        return it==frames_.begin()?&frames_.front():&*std::prev(it);
    }
    std::string_view jpeg(const Frame& f) const {return std::string_view(bytes_).substr(f.offset,f.size);}
private:
    std::string bytes_;
    std::vector<Frame> frames_;
};
} // namespace plex
