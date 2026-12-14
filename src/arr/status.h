#pragma once
#include <map>
#include <optional>
#include <string>
#include <vector>
#include "app/storage.h"
#include "net/http.h"
#include "provider/models.h"

namespace arr {
enum class Service { Sonarr, Radarr };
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
};
struct Entry {int64_t id=0;std::vector<std::string> ids;Status status;};
struct Snapshot {
    std::vector<Entry> entries;
    bool available=false;
    std::map<std::string,size_t> index;
    const Status* match(const provider::MediaItem&) const;
};
Snapshot fetch(net::IHttpClient&,Service,const Connection&,net::Cancelled cancelled={});
}
