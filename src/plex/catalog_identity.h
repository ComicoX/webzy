#pragma once

#include <algorithm>
#include <string>
#include <vector>
#include "plex/models.h"

namespace plex {
// Cloud rating keys and local rating keys are separate namespaces. Compare only
// typed global identifiers, never titles or unqualified rating keys.
inline std::vector<std::string> catalog_ids(const MediaItem& item, bool cloud) {
    std::vector<std::string> ids;
    auto add = [&](std::string guid) {
        for (const auto& [legacy, modern] : std::vector<std::pair<std::string,std::string>>{
                 {"com.plexapp.agents.imdb://", "imdb://"},
                 {"com.plexapp.agents.themoviedb://", "tmdb://"},
                 {"com.plexapp.agents.thetvdb://", "tvdb://"}}) {
            if (guid.starts_with(legacy)) {
                guid = modern + guid.substr(legacy.size());
                if (auto q = guid.find('?'); q != std::string::npos) guid.resize(q);
                break;
            }
        }
        if (!(guid.starts_with("plex://") || guid.starts_with("imdb://") ||
              guid.starts_with("tmdb://") || guid.starts_with("tvdb://"))) return;
        if (guid.find("://") + 3 == guid.size()) return;
        if (std::find(ids.begin(), ids.end(), guid) == ids.end()) ids.push_back(std::move(guid));
    };
    add(item.guid);
    for (const auto& guid : item.guids) add(guid);
    const auto& key = item.rating_key;
    if (cloud && (item.type == "movie" || item.type == "show") && key.size() == 24 &&
        key.find_first_not_of("0123456789abcdefABCDEF") == std::string::npos)
        add("plex://" + item.type + "/" + key);
    return ids;
}
inline bool same_catalog_identity(const MediaItem& cloud, const MediaItem& local) {
    if (cloud.type != local.type) return false;
    const auto a = catalog_ids(cloud, true), b = catalog_ids(local, false);
    return std::any_of(a.begin(), a.end(), [&](const auto& id) {
        return std::find(b.begin(), b.end(), id) != b.end();
    });
}
}  // namespace plex
