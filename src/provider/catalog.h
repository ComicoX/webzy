#pragma once
#include "provider/models.h"
#include "net/http.h"
#include "net/connection_speed.h"
#include "util/result.h"
#include <memory>
#include <map>

namespace provider {
enum class Capability : unsigned {
    Discover=1u<<0, Watchlist=1u<<1, Profiles=1u<<2, LiveTv=1u<<3,
    Collections=1u<<4, Playlists=1u<<5, WatchTogether=1u<<6,
    AdvancedFilters=1u<<7, PersonalRatings=1u<<8, WatchHistory=1u<<9,
    PreferredVersions=1u<<10, PreplayTracks=1u<<11
};
using Capabilities = unsigned;
constexpr unsigned flag(Capability c) { return static_cast<unsigned>(c); }
constexpr Capabilities plex_capabilities = (1u<<12)-1;

// Blocking calls; run on the existing executor. Implementations are bound to a
// single verified server/user and must return data tagged with that same scope.
// Filters are currently provider-specific parameters, not a universal filter API.
class Catalog {
public:
    virtual ~Catalog() = default;
    virtual const Scope& scope() const = 0;
    virtual Capabilities capabilities() const = 0;
    bool supports(Capability c) const { return (capabilities() & flag(c)) != 0; }
    bool owns(const Ref& ref, Resource resource) const {
        return ref.valid() && ref.resource == resource && scope() == ref.scope;
    }
    virtual const std::string& name() const = 0;
    virtual util::Result<std::vector<Library>> libraries() = 0;
    virtual util::Result<Page> library_page(const Ref& library, int start, int size, const util::Params& filters = {}, net::Cancelled cancelled = {}) = 0;
    virtual std::optional<Page> cached_page(const Ref& library, int size, const util::Params& filters = {}) const = 0;
    virtual util::Result<MediaItem> item(const Ref& ref, net::Cancelled cancelled = {}) = 0;
    virtual util::Result<std::vector<MediaItem>> child_items(const Ref& ref, net::Cancelled cancelled = {}) = 0;
    virtual util::Result<std::vector<Hub>> home_hubs(int count = 12) = 0;
    virtual util::Result<std::vector<MediaItem>> continue_watching(int count = 20) = 0;
    virtual util::Result<std::vector<Hub>> search(const std::string& query, int limit = 20, net::Cancelled cancelled = {}) = 0;
    virtual net::ConnectionSpeed test_connection(net::Cancelled) {return {0,"Connection testing unavailable"};}
    virtual net::Headers artwork_headers() const { return {}; }
    virtual std::string artwork_url(const Ref& ref, const std::string& path, int width, int height) const = 0;
};

// Owner-thread registry: one independently connected server/user per provider.
// Workers capture a shared handle; a replacement never retargets an old handle.
class Registry {
public:
    bool connect(std::shared_ptr<Catalog> catalog) {
        if (!catalog || !catalog->scope().valid()) return false;
        const auto kind=catalog->scope().kind;
        connections_.insert_or_assign(kind,std::move(catalog));
        return true;
    }
    void disconnect(Kind kind) { connections_.erase(kind); }
    std::shared_ptr<Catalog> get(Kind kind) const {
        const auto it=connections_.find(kind); return it==connections_.end()?nullptr:it->second;
    }
    std::shared_ptr<Catalog> find(const Scope& scope) const {
        auto c=get(scope.kind); return c && c->scope()==scope ? c : nullptr;
    }
    bool current(const std::shared_ptr<Catalog>& catalog) const {
        return catalog && get(catalog->scope().kind)==catalog;
    }
private:
    std::map<Kind,std::shared_ptr<Catalog>> connections_;
};
} // namespace provider
