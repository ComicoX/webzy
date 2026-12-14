#pragma once
#include <tuple>
#include "plex/models.h"
namespace plex {
// Prefer the most recently started, unfinished episode. Otherwise use the first
// regular unwatched episode in season/episode order (specials only as fallback).
inline int preferred_episode_index(const std::vector<MediaItem>& episodes){
    int started=-1, regular=-1, special=-1;
    auto earlier=[&](int a,int b){return b<0||std::tie(episodes[a].parent_index,episodes[a].index)<std::tie(episodes[b].parent_index,episodes[b].index);};
    for(int i=0;i<int(episodes.size());++i){
        const auto& e=episodes[i];if(e.type!="episode"||e.arr_placeholder||e.watched())continue;
        if(e.view_offset_ms>0&&(e.duration_ms<=0||e.view_offset_ms<e.duration_ms-e.duration_ms/20)){
            if(started<0||e.last_viewed_at>episodes[started].last_viewed_at||(e.last_viewed_at==episodes[started].last_viewed_at&&earlier(i,started)))started=i;
        }
        if(e.parent_index==0&&e.parent_index_known){if(earlier(i,special))special=i;}
        else if(earlier(i,regular))regular=i;
    }
    return started>=0?started:regular>=0?regular:special;
}
} // namespace plex
