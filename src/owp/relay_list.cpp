#include "owp/relay_list.h"
#include "owp/protocol.h"
#include <set>
#include <algorithm>
#include <cctype>
#include <charconv>
namespace owp {
bool valid_relay_url(std::string_view url, bool allow_ws) {
    if (url.starts_with("wss://")) url.remove_prefix(6);
    else if (allow_ws && url.starts_with("ws://")) url.remove_prefix(5);
    else return false;
    for (unsigned char c : url) if (c < 0x21 || c > 0x7e || c == '?' || c == '#') return false;
    auto slash = url.find('/');
    return slash != std::string_view::npos && slash > 0 && url.ends_with("/v1/ws");
}
std::optional<std::string> normalize_relay_address(std::string_view input) {
    while(!input.empty()&&std::isspace(static_cast<unsigned char>(input.front())))input.remove_prefix(1);
    while(!input.empty()&&std::isspace(static_cast<unsigned char>(input.back())))input.remove_suffix(1);
    if(input.empty())return std::string{};
    if(input.size()>512)return std::nullopt;
    auto scheme=input.find("://");
    if(scheme!=std::string_view::npos){
        std::string prefix(input.substr(0,scheme));
        for(auto& c:prefix)c=char(std::tolower(static_cast<unsigned char>(c)));
        if(prefix!="https"&&prefix!="wss")return std::nullopt;
        input.remove_prefix(scheme+3);
    }
    while(input.ends_with('/'))input.remove_suffix(1);
    for(unsigned char c:input)if(c<0x21||c>0x7e||c=='?'||c=='#'||c=='\\'||c=='@')return std::nullopt;
    auto authority=input.substr(0,input.find('/'));
    if(authority.empty())return std::nullopt;
    // The existing WebSocket transport handles DNS names and IPv4 with optional ports.
    // Do not accept malformed ports, userinfo, or unsupported bracketed IPv6 endpoints.
    auto colon=authority.find(':');
    auto host=authority.substr(0,colon);
    if(host.empty()||host.front()=='.'||host.front()=='-'||host.back()=='-')return std::nullopt;
    for(unsigned char c:host)if(!std::isalnum(c)&&c!='.'&&c!='-')return std::nullopt;
    if(colon!=std::string_view::npos){
        auto port=authority.substr(colon+1);int number=0;
        auto [end,ec]=std::from_chars(port.data(),port.data()+port.size(),number);
        if(ec!=std::errc{}||end!=port.data()+port.size()||number<1||number>65535)return std::nullopt;
    }
    std::string url="wss://"+std::string(input);
    if(!input.ends_with("/v1/ws"))url+="/v1/ws";
    return valid_relay_url(url)?std::optional<std::string>(url):std::nullopt;
}
std::string relay_display_address(std::string_view url){
    if(url.starts_with("wss://"))url.remove_prefix(6);
    else if(url.starts_with("https://"))url.remove_prefix(8);
    if(url.ends_with("/v1/ws"))url.remove_suffix(6);
    return std::string(url);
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
