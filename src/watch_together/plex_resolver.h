#pragma once
#include "owp/matching.h"
#include "plex/plex_server.h"
#include <functional>
#include <memory>
namespace watch_together {
struct Server { std::string id; std::shared_ptr<plex::PlexServer> client; };
struct Copy {
    std::string server_id;
    plex::MediaItem item;
    std::optional<size_t> version;
    // Emby file identity is separate from Plex's Media array index.
    std::string emby_source_id{};
    std::optional<int64_t> emby_duration{},emby_size{};
    bool is_emby() const { return item.source.kind==provider::Kind::Emby; }
    std::string ref() const;
    std::optional<int64_t> duration() const;
    owp::Candidate candidate() const;
    // Preserve the exact Media index, part list and codec fields when the coordinator opens the copy.
    std::optional<plex::MediaItem> playback_item() const;
};
using Cancelled = std::function<bool()>;
owp::IdMap catalogue_ids(const plex::MediaItem& item);
std::optional<owp::Media> describe(const Copy& copy, const std::optional<plex::MediaItem>& show = {}, std::optional<int64_t> player_duration = {});
// Blocking worker-side operations. The coordinator owns dispatch and request generations.
class PlexResolver {
public:
    explicit PlexResolver(std::vector<Server> servers) : servers_(std::move(servers)) {}
    util::Result<std::vector<Copy>> resolve(const owp::Media&, Cancelled cancelled = {}) const;
    std::optional<int64_t> probe(const Copy&, Cancelled cancelled = {}) const;
    std::optional<owp::Media> describe_copy(const Copy&, std::optional<int64_t> player_duration = {}, Cancelled cancelled = {}) const;
private:
    std::vector<Server> servers_;
};
}
