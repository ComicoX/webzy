#include "owp/relay_list.h"
#include "owp/protocol.h"
#include <set>
namespace owp {
bool valid_relay_url(std::string_view url, bool allow_ws) {
    if (url.starts_with("wss://")) url.remove_prefix(6);
    else if (allow_ws && url.starts_with("ws://")) url.remove_prefix(5);
    else return false;
    for (unsigned char c : url) if (c < 0x21 || c > 0x7e || c == '?' || c == '#') return false;
    auto slash = url.find('/');
    return slash != std::string_view::npos && slash > 0 && url.ends_with("/v1/ws");
}
std::optional<std::string> relay_url_from_base(std::string_view base) {
    while (base.ends_with('/')) base.remove_suffix(1);
    const bool secure = base.starts_with("https://");
    if (!secure && !base.starts_with("http://")) return std::nullopt;
    base.remove_prefix(secure ? 8 : 7);
    if (base.empty() || base.front() == '/' || base.front() == '?' || base.front() == '#') return std::nullopt;
    std::string url = std::string(secure ? "wss://" : "ws://") + std::string(base) + "/v1/ws";
    return valid_relay_url(url, !secure) ? std::optional<std::string>(url) : std::nullopt;
}
std::optional<std::vector<Relay>> parse_relay_list(const util::Json& doc) {
    if (!doc.is_object() || !doc.get("relays").is_array() || doc.get("relays").size() == 0) return std::nullopt;
    std::set<std::string> ids;
    std::set<char> prefixes;
    std::vector<Relay> out;
    for (const auto& item : doc.get("relays").items()) {
        if (!item.is_object()) return std::nullopt;
        for (auto key : {"id", "name", "url", "prefixes"}) if (!item.get(key).is_string()) return std::nullopt;
        Relay r{item.get("id").as_string(), item.get("name").as_string(), item.get("url").as_string(), item.get("prefixes").as_string()};
        if (r.id.empty() || r.id.size() > 32 || r.id.front() == '-' || !ids.insert(r.id).second) return std::nullopt;
        for (char c : r.id) if (!(c >= 'a' && c <= 'z') && !(c >= '0' && c <= '9') && c != '-') return std::nullopt;
        if (!valid_text(r.name, 1, 64) || !valid_relay_url(r.url) || r.prefixes.empty()) return std::nullopt;
        for (char c : r.prefixes) if (kCodeAlphabet.find(c) == std::string_view::npos || !prefixes.insert(c).second) return std::nullopt;
        out.push_back(std::move(r));
    }
    return out;
}
} // namespace owp
