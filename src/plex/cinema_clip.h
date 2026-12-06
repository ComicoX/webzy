#pragma once
#include "plex/models.h"
#include <optional>

namespace plex {
// PMS commonly advertises several independent encodes of an IVA trailer.
// A clip is playable if one complete, single-part version has a trusted PMS path.
// Preserve the original media index for any subsequent server decision.
inline std::optional<MediaItem> select_cinema_clip(const MediaItem& item) {
    if(item.type!="clip")return {};
    if(item.versions.empty())return item.playable_cinema_clip()?std::optional<MediaItem>(item):std::nullopt;
    for(size_t index=0;index<item.versions.size();++index){
        const auto& v=item.versions[index];
        if(v.parts.size()!=1)continue;
        auto selected=item;
        selected.parts=v.parts;selected.media_index=index;
        selected.duration_ms=v.duration_ms>0?v.duration_ms:v.parts.front().duration_ms>0?v.parts.front().duration_ms:item.duration_ms;
        selected.video_resolution=v.video_resolution;selected.video_codec=v.video_codec;selected.audio_codec=v.audio_codec;
        selected.container=v.container;selected.bitrate_kbps=v.bitrate_kbps;selected.width=v.width;selected.height=v.height;selected.hdr=v.hdr;selected.frame_rate=v.frame_rate;
        selected.chapters=v.parts.front().chapters;
        if(selected.playable_cinema_clip())return selected;
    }
    return {};
}
}
