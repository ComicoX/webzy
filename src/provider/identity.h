#pragma once
#include <string>
#include "util/json.h"

namespace provider {
enum class Kind { Plex, Emby };
inline const char* name(Kind kind) { return kind == Kind::Plex ? "plex" : "emby"; }

// IDs are opaque and only meaningful within an authenticated server/user scope.
// This contains no endpoint, token or password. A default scope is legacy Plex
// data (e.g. cloud metadata before local resolution), never a routable reference.
struct Scope {
    Kind kind = Kind::Plex;
    std::string server, user;
    bool valid() const {
        return !server.empty() && server.size() <= 512 && !user.empty() && user.size() <= 512;
    }
    bool legacy_plex() const { return kind == Kind::Plex && server.empty() && user.empty(); }
    bool operator==(const Scope&) const = default;
    std::string key() const {
        if (!valid()) return {};
        auto j = util::Json::array();
        j.push(util::Json::string(name(kind))); j.push(util::Json::string(server)); j.push(util::Json::string(user));
        return j.dump();
    }
};
enum class Resource { Item, Library, Person, Session };
struct Ref {
    Scope scope;
    Resource resource = Resource::Item;
    std::string id;
    bool valid() const { return scope.valid() && !id.empty() && id.size() <= 4096; }
    bool operator==(const Ref&) const = default;
    std::string key() const {
        if (!valid()) return {};
        auto j = util::Json::array();
        j.push(util::Json::string(scope.key())); j.push(util::Json::integer(static_cast<int>(resource))); j.push(util::Json::string(id));
        return j.dump();
    }
};
} // namespace provider
