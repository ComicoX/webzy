#pragma once
#include "net/native_socket.h"
#include <algorithm>
#include <charconv>
#include <cctype>
#include <optional>
#include <string>
#include <string_view>

namespace net {
// Plex's secure LAN hostnames encode the IPv4 address in the first DNS label.
// This is an address hint only: callers keep the original HTTPS URL, SNI,
// certificate chain and hostname checks. Never infer a route for public IPs,
// arbitrary DNS names, Relay, userinfo, or HTTP.
inline std::optional<std::string> plex_direct_lan_resolve(std::string_view url) {
    if (!url.starts_with("https://")) return {};
    url.remove_prefix(8);
    auto authority=url.substr(0,url.find_first_of("/?#"));
    if(authority.empty()||authority.size()>253||authority.find_first_of("@%\\ \r\n\t")!=authority.npos)return {};
    auto colon=authority.find(':');auto host=authority.substr(0,colon);
    int port=443;
    if(colon!=authority.npos){auto text=authority.substr(colon+1);auto [p,e]=std::from_chars(text.data(),text.data()+text.size(),port);if(e!=std::errc{}||p!=text.data()+text.size()||port<1||port>65535)return {};}
    constexpr std::string_view suffix=".plex.direct";
    if(!host.ends_with(suffix))return {};
    auto labels=host.substr(0,host.size()-suffix.size());auto dot=labels.find('.');
    if(dot==labels.npos||labels.find('.',dot+1)!=labels.npos)return {};
    auto certificate=labels.substr(dot+1);
    if(certificate.empty()||certificate.size()>63||certificate.front()=='-'||certificate.back()=='-'||!std::all_of(certificate.begin(),certificate.end(),[](unsigned char c){return std::isalnum(c)||c=='-';}))return {};
    std::string ip(labels.substr(0,dot));std::replace(ip.begin(),ip.end(),'-','.');
    in_addr addr{};if(inet_pton(AF_INET,ip.c_str(),&addr)!=1)return {};
    const auto n=ntohl(addr.s_addr);
    if((n>>24)!=10&&(n>>20)!=0xac1&&(n>>16)!=0xc0a8&&(n>>16)!=0xa9fe)return {};
    return std::string(host)+":"+std::to_string(port)+":"+ip;
}
}
