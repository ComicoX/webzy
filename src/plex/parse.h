// JSON -> model parsers for Plex's `Accept: application/json` responses. Tolerant: Plex
// serialises some numbers as strings and omits fields freely.
#pragma once
#include <optional>
#include <string>
#include <vector>

#include "plex/models.h"
#include "util/json.h"

namespace plex {

std::string flex_string(const util::Json& j);
int64_t flex_int(const util::Json& j, int64_t def = 0);

MediaItem parse_item(const util::Json& metadata);
std::vector<Library> parse_libraries(const util::Json& root);
Page parse_page(const util::Json& root);
std::vector<Hub> parse_hubs(const util::Json& root);
std::vector<ServerInfo> parse_resources(const util::Json& root);  // plex.tv /resources (top-level array)
std::optional<Pin> parse_pin(const util::Json& root);
std::vector<HomeUser> parse_home_users(const util::Json& root);  // clients.plex.tv /home/users
std::optional<std::string> parse_switch_token(const util::Json& root);

}  // namespace plex
