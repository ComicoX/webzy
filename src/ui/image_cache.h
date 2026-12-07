// Fetches poster/background images off-thread and turns them into renderer textures on the
// main thread. Bounded: least-recently-used textures are destroyed past `max_textures`
// (the TV has little GPU memory).
#pragma once
#include <string>
#include <deque>
#include <vector>
#include <chrono>
#include <optional>
#include <unordered_map>
#include <unordered_set>

#include "net/http.h"
#include "provider/identity.h"
#include "ui/renderer.h"
#include "util/executor.h"

namespace ui {

class ImageCache {
public:
    ImageCache(util::Executor& exec, net::IHttpClient& http, IRenderer& r, size_t max_textures = 160, size_t max_bytes = 48*1024*1024)
        : exec_(exec), http_(http), r_(r), max_(max_textures), max_bytes_(max_bytes) {}
    ~ImageCache();
    // Texture id if ready, else 0 (and a fetch is started the first time).
    int get(const std::string& url,int max_side=1600);
    int get_scoped(const provider::Scope& scope,const std::string& url,int max_side=1600,net::Headers headers={});
    // Decode an already retrieved frame, using the same bounded texture cache.
    int get_encoded(const std::string& key,std::string_view bytes,int max_side);
    bool failed(const std::string& url,int max_side) const;
    bool loading(const std::string& url,int max_side) const;
    // Reuse a ready texture without starting a request.
    int cached_texture(const std::string& url,int max_side);
    // HTTP result of a completed request (including status 0 for network errors).
    // No result while queued/loading or before the first fetch.
    std::optional<int> response_status(const std::string& url,int max_side) const;
    // Allow a new playback session to recheck a previously missing resource.
    void forget_missing(const std::string& url,int max_side);
    size_t texture_count() const { return textures_; }
    size_t entry_count() const { return map_.size(); }
    size_t resident_bytes() const { return bytes_; }
    struct DiskUsage { uintmax_t bytes=0; size_t files=0; };
    DiskUsage disk_usage() const;
    // Owner thread only, after all outstanding work and callbacks have completed.
    bool clear();
    static std::string disk_artwork_key(const std::string& url);
    static std::string disk_artwork_key(const provider::Scope& scope,const std::string& url);
    void prefetch_disk(std::vector<std::string> urls);
    void prefetch_disk(const provider::Scope& scope,std::vector<std::string> urls);
    struct ScopedArtwork {provider::Scope scope;std::string url;net::Headers headers;};
    void prefetch_scoped_disk(std::vector<ScopedArtwork> artwork);
    void pump_disk_prefetch();
    void configure_disk(std::string directory, size_t parallel=4) { disk_=std::move(directory); parallel_=parallel; }
private:
    struct Entry { int tex = 0; bool loading = false, failed = false; uint64_t used = 0; size_t bytes = 0; unsigned attempts=0; std::optional<int> status; std::chrono::steady_clock::time_point retry{}; };
    int get_impl(const std::string& url,int max_side,std::string_view encoded,const std::string& cache_id,bool redirects=true,net::Headers headers={});
    void queue_prefetch(std::vector<std::string> urls,const std::string& scope_key,bool redirects);
    void evict(const std::string& keep);
    void trim_records();
    util::Executor& exec_;
    net::IHttpClient& http_;
    IRenderer& r_;
    size_t max_, max_bytes_, bytes_=0, textures_=0;
    uint64_t clock_ = 0;
    size_t pending_=0, parallel_=2;
    std::string disk_;
    struct Prefetch { std::string url,cache_id; bool redirects=true; net::Headers headers; };
    std::deque<Prefetch> disk_prefetch_;
    bool disk_prefetch_busy_=false;
    std::string disk_prefetch_id_;
    std::unordered_set<std::string> pending_disk_ids_;
    struct Missing {int status;std::chrono::steady_clock::time_point until;};
    std::unordered_map<std::string,Missing> missing_;
    std::optional<int> missing_status(const std::string& cache_id);
    void remember_missing(const std::string& cache_id,int status);
    std::unordered_map<std::string, Entry> map_;
    util::Lifetime life_;
};

}  // namespace ui
