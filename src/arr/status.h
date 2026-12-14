#pragma once
#include <map>
#include <optional>
#include <string>
#include <vector>
#include "app/storage.h"
#include "net/http.h"
#include "provider/models.h"

namespace arr {
enum class Service { Sonarr, Radarr, Seerr };
struct Connection {
    std::string url, key;
    bool operator==(const Connection&) const = default;
    bool configured() const { return !url.empty()&&!key.empty(); }
};
std::optional<std::string> normalize_url(std::string url);
bool valid_key(const std::string& key);
Connection load(app::Storage&,const std::string& profile,Service);
bool save(app::Storage&,const std::string& profile,Service,const Connection&);
struct Status {
    std::string label;
    std::optional<double> fraction;
    bool downloading=false;
    // Queue entries at 100% still need import; unknown sizes are never completed.
    bool completed() const { return !downloading&&fraction&&*fraction==1.0; }
    bool show_progress(bool hide_completed) const { return !hide_completed||!completed(); }
};
struct Episode {
    int64_t id=0;
    int season=0,number=0;
    std::string title,summary;
    bool has_file=false;
    Status status;
};
struct Entry {
    int64_t id=0;std::vector<std::string> ids;Status status;
    std::map<int,Status> seasons;
    std::vector<Episode> episodes;
    bool episodes_available=false;
    int expected_episodes=0;
    std::string next_airing;
};
struct Snapshot {
    std::vector<Entry> entries;
    bool available=false;
    std::map<std::string,size_t> index;
    const Entry* find(const provider::MediaItem&) const;
    const Status* match(const provider::MediaItem&) const;
};
Snapshot fetch(net::IHttpClient&,Service,const Connection&,net::Cancelled cancelled={},const std::optional<provider::MediaItem>& focus={});
// Presentation-only missing entries. Never use them as provider resource IDs.
std::vector<provider::MediaItem> merge_episodes(std::vector<provider::MediaItem> local,const provider::MediaItem& show,const provider::MediaItem& season,const Entry* entry);
}
