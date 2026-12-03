// SPDX-License-Identifier: GPL-3.0-or-later
#include "platform/internal_containers.h"
#include <algorithm>
namespace platform::internal {
void sort_fixture_packets(std::vector<FixturePacket>& packets) {
    std::stable_sort(packets.begin(), packets.end(),
                     [](const auto& a, const auto& b) { return a.pts < b.pts; });
}
std::vector<SDL_Texture*> evict_text_cache(TextCache& cache) {
    if (cache.empty()) return {};
    std::vector<std::uint64_t> used;
    used.reserve(cache.size());
    for (const auto& kv : cache) used.push_back(kv.second.used);
    std::nth_element(used.begin(), used.begin() + used.size() / 2, used.end());
    const auto cut = used[used.size() / 2];
    std::vector<SDL_Texture*> retired;
    // Allocate before removing entries, so allocation failure cannot orphan a texture.
    retired.reserve(cache.size());
    for (auto e = cache.begin(); e != cache.end();) {
        if (e->second.used <= cut) {
            retired.push_back(e->second.tex);
            e = cache.erase(e);
        } else {
            ++e;
        }
    }
    return retired;
}
}  // namespace platform::internal
