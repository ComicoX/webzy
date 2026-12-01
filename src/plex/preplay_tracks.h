#pragma once
#include <algorithm>
#include "plex/media_versions.h"

namespace plex {
// Pre-play menus remain single-file only; multipart choices are made per active file during playback.
inline bool preplay_part_available(const MediaItem& item) {
    return (item.type=="movie"||item.type=="episode")&&!item.rating_key.empty()&&
        item.parts.size()==1&&item.parts.front().id>0&&!item.parts.front().key.empty();
}
// parse_item flattens all versions into parts unless a version is selected.
// Track menus must use just the selected (or default) version's single part.
inline const MediaPart* preplay_part(const MediaItem& item) {
    if(preplay_part_available(item))return &item.parts.front();
    if(!supports_version_selection(item)||item.rating_key.empty()||item.explicit_version||item.media_index>=item.versions.size())return nullptr;
    const auto& v=item.versions[item.media_index];
    return v.parts.size()==1&&selectable_version(v)&&v.parts.front().id>0?&v.parts.front():nullptr;
}
inline std::optional<MediaItem> preplay_target(const MediaItem& item) {
    if(!preplay_part(item))return {};
    if(item.media_index<item.versions.size()&&selectable_version(item.versions[item.media_index])){
        auto selected=select_media_version(item,item.media_index);
        if(selected&&preplay_part_available(*selected)){
            if(selected->duration_ms<=0)selected->duration_ms=item.duration_ms;
            return selected;
        }
        return {};
    }
    if(preplay_part_available(item))return item;
    return {};
}
inline bool same_preplay_part(const MediaItem& a,const MediaItem& b) {
    return preplay_part_available(a)&&preplay_part_available(b)&&a.rating_key==b.rating_key&&a.type==b.type&&
        a.parts.front().id==b.parts.front().id&&a.parts.front().key==b.parts.front().key;
}
inline const MediaStream* preplay_stream(const MediaItem& item,bool audio,int id) {
    if(!preplay_part_available(item)||id<=0)return nullptr;
    const MediaStream* found=nullptr;
    for(const auto& stream:item.parts.front().streams)if(stream.type==(audio?2:3)&&stream.id==id){
        if(found)return nullptr; // never guess between duplicate IDs
        found=&stream;
    }
    return found;
}
// Change local metadata only after an explicit selection was acknowledged by PMS.
inline bool record_preplay_track(MediaItem& item,bool audio,int id) {
    if(!preplay_part_available(item)||(!(!audio&&id==0)&&!preplay_stream(item,audio,id)))return false;
    const auto part_id=item.parts.front().id;
    if(item.preplay_tracks.part_id!=part_id)item.preplay_tracks={part_id,0,-1};
    (audio?item.preplay_tracks.audio_id:item.preplay_tracks.subtitle_id)=id;
    auto& part=item.parts.front();
    for(auto& stream:part.streams)if(stream.type==(audio?2:3))stream.selected=stream.id==id;
    for(auto& version:item.versions)for(auto& p:version.parts)if(p.id==part.id&&p.key==part.key)p.streams=part.streams;
    return true;
}
inline bool retain_preplay_tracks(MediaItem& fresh,const MediaItem& prior) {
    if(!prior.preplay_tracks.active())return true;
    if(!same_preplay_part(fresh,prior)||prior.preplay_tracks.part_id!=fresh.parts.front().id)return false;
    const auto& intent=prior.preplay_tracks;
    if(intent.audio_id>0&&!preplay_stream(fresh,true,intent.audio_id))return false;
    if(intent.subtitle_id>0&&!preplay_stream(fresh,false,intent.subtitle_id))return false;
    if(intent.audio_id>0)record_preplay_track(fresh,true,intent.audio_id);
    if(intent.subtitle_id>=0)record_preplay_track(fresh,false,intent.subtitle_id);
    return true;
}
inline bool local_external_text(const std::string& codec) {
    return codec=="srt"||codec=="subrip"||codec=="webvtt"||codec=="vtt"||codec=="text"||codec=="ass"||codec=="ssa";
}
} // namespace plex
