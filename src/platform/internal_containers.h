// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>
struct SDL_Texture;
namespace platform::internal {
struct FixturePacket {
    std::vector<unsigned char> bytes;
    long long pts;
    unsigned es;
};
void sort_fixture_packets(std::vector<FixturePacket>& packets);
struct TextTex {
    SDL_Texture* tex = nullptr;
    int w = 0, h = 0;
    std::uint64_t used = 0;
};
using TextCache = std::unordered_map<std::string, TextTex>;
// Transfer evicted handles to the renderer; only it calls SDL_DestroyTexture.
std::vector<SDL_Texture*> evict_text_cache(TextCache& cache);
}  // namespace platform::internal
