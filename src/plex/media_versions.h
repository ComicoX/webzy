#pragma once
#include "plex/models.h"
#include <optional>
#include <algorithm>

namespace plex {
// The media array index is the PMS decision index, not a filtered list index.
inline bool selectable_version(const MediaVersion& v) {
    return v.parts.size()==1 && !v.parts.front().key.empty();
}
inline std::string version_label(const MediaVersion& v, size_t index) {
    std::string label="Version "+std::to_string(index+1);
    auto add=[&](const std::string& value){if(!value.empty())label+=" · "+value;};
    add(v.video_resolution);add(v.hdr);add(v.video_codec);add(v.audio_codec);
    if(v.bitrate_kbps>0)add(std::to_string(v.bitrate_kbps)+" kbps");
    return label;
}
inline bool supports_version_selection(const MediaItem& item) {
    return item.type=="movie"||item.type=="episode";
}
inline std::optional<MediaItem> select_media_version(const MediaItem& item,size_t index) {
    if(!supports_version_selection(item)||index>=item.versions.size()||!selectable_version(item.versions[index]))return {};
    auto out=item;const auto& v=item.versions[index];
    out.explicit_version=true;out.media_index=index;out.parts=v.parts;
    if(out.parts.size()!=1||item.parts.size()!=1||out.parts.front().id!=item.parts.front().id||out.parts.front().key!=item.parts.front().key)out.preplay_tracks={};
    if(item.versions.size()!=1||!v.parts.front().chapters.empty())out.chapters=v.parts.front().chapters;
    out.duration_ms=v.duration_ms>0?v.duration_ms:v.parts.front().duration_ms;
    out.video_resolution=v.video_resolution;out.video_codec=v.video_codec;out.audio_codec=v.audio_codec;
    out.container=v.container;out.bitrate_kbps=v.bitrate_kbps;out.width=v.width;out.height=v.height;out.hdr=v.hdr;
    if(out.duration_ms>0)std::erase_if(out.markers,[&](const auto& m){return m.end_ms>out.duration_ms;});
    return out;
}
// Match the exact source, never a resolution, filename, or stale array index.
inline std::optional<size_t> find_media_version(const MediaItem& fresh,const MediaItem& selected) {
    if(!supports_version_selection(fresh)||fresh.type!=selected.type||fresh.rating_key!=selected.rating_key||selected.media_index>=selected.versions.size()||selected.parts.size()!=1)return {};
    const auto& old=selected.versions[selected.media_index];const auto& part=selected.parts.front();
    std::optional<size_t> found;
    for(size_t i=0;i<fresh.versions.size();++i){const auto& v=fresh.versions[i];if(!selectable_version(v))continue;
        if(!old.id.empty()&&v.id!=old.id)continue;
        const auto& p=v.parts.front();if(part.id>0?p.id!=part.id:p.key!=part.key)continue;
        if(found)return {};
        found=i;
    }
    return found;
}
// Local edition cards must not be collapsed merely because they share a GUID.
inline bool distinct_movie_editions(const MediaItem& a,const MediaItem& b) {
    return a.type=="movie"&&b.type=="movie"&&a.rating_key!=b.rating_key&&(!a.edition_title.empty()||!b.edition_title.empty());
}
}
