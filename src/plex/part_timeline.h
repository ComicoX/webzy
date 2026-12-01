#pragma once
#include "plex/models.h"
#include <limits>
#include <optional>
#include <algorithm>
namespace plex {
// A version is an ordered list of files, never a flattened list of encodes.
struct PartTimeline {
    std::vector<int64_t> starts;
    int64_t total=0;
    static std::optional<PartTimeline> make(const std::vector<MediaPart>& parts) {
        if(parts.size()<2)return {};
        PartTimeline t;
        for(const auto& p:parts){
            if(p.key.empty()||p.duration_ms<=0||p.duration_ms>std::numeric_limits<int64_t>::max()-t.total)return {};
            t.starts.push_back(t.total);t.total+=p.duration_ms;
        }
        return t;
    }
    size_t index(int64_t at) const {return size_t(std::upper_bound(starts.begin(),starts.end(),std::clamp<int64_t>(at,0,total))-starts.begin()-1);}
    int64_t length(size_t i) const {return (i+1<starts.size()?starts[i+1]:total)-starts[i];}
};
}
