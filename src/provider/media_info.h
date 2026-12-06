// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "provider/models.h"
#include "util/media_info.h"
namespace provider {
inline std::string media_audio(const MediaItem& item,const std::string& language={},int audio_id=0){
    const MediaStream* audio=nullptr;
    const auto tracks=item.audio_streams();
    auto choose=[&](auto predicate){if(!audio)for(auto* t:tracks)if(predicate(*t)){audio=t;break;}};
    if(audio_id>0)choose([&](const auto& t){return t.id==audio_id;});
    if(item.source.kind==Kind::Plex&&item.preplay_tracks.audio_id>0)choose([&](const auto& t){return t.id==item.preplay_tracks.audio_id;});
    if(!language.empty())choose([&](const auto& t){return t.language_code==util::lowercase_trimmed(language);});
    choose([](const auto& t){return t.selected;});choose([](const auto& t){return t.is_default;});choose([](const auto&){return true;});
    auto codec=util::media_codec(audio&&!audio->codec.empty()?audio->codec:item.audio_codec);
    if(audio&&audio->channels>0&&audio->channels<=32)codec+=(codec.empty()?"":" ")+std::to_string(audio->channels)+" ch";
    return codec;
}
inline std::string media_video(const MediaItem& item){
    std::string out=util::media_resolution(item.video_resolution,item.width,item.height);
    util::append_media_field(out,item.hdr);util::append_media_field(out,util::media_codec(item.video_codec));util::append_media_field(out,util::media_fps(item.frame_rate));return out;
}
inline std::string media_summary(const MediaItem& item){
    auto out=media_video(item);util::append_media_field(out,media_audio(item));util::append_media_field(out,util::media_bitrate(item.bitrate_kbps));return out;
}
}
