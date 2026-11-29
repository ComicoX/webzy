// Public relay directory validation (SDK.md §3.2). Fetching/racing belongs to the driver.
#pragma once
#include "owp/room_code.h"
#include "util/json.h"
namespace owp {
struct Relay { std::string id, name, url, prefixes; };
bool valid_relay_url(std::string_view url, bool allow_ws = false);
std::optional<std::vector<Relay>> parse_relay_list(const util::Json& doc);
std::optional<std::string> relay_url_from_base(std::string_view base);
} // namespace owp
