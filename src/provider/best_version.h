// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "provider/models.h"
#include "plex/media_versions.h"
#include <tuple>
namespace provider {
// This compares source metadata, not a decoder capability promise. A capped
// quality favors files inside the cap before larger files that need conversion.
using SourceRank=std::tuple<bool,int64_t,int>;
inline std::optional<SourceRank> source_rank(int width,int height,int bitrate,int cap){
    if(width<=0||height<=0||width>16384||height>16384||bitrate<=0)return {};
    return SourceRank{cap==0||bitrate<=cap,int64_t(width)*height,bitrate};
}
inline std::optional<size_t> best_version(const MediaItem& item,int cap,int64_t start=0){
    std::optional<size_t> best;std::optional<SourceRank> rank;
    for(size_t n=0;n<item.versions.size();++n){
        const auto& v=item.versions[n];
        if(item.source.kind==Kind::Plex?!plex::selectable_version(v):v.id.empty())continue;
        if(v.duration_ms<=0||start>=v.duration_ms)continue;
        auto r=source_rank(v.width,v.height,v.bitrate_kbps,cap);if(r&&(!rank||*r>*rank)){best=n;rank=r;}
    }return best;
}
}
