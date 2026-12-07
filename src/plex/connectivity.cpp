#include "net/native_socket.h"
#include "plex/connectivity.h"
#include "plex/plex_tv.h"
#include "plex/parse.h"
#include "util/json.h"
#include <algorithm>
#include <charconv>
#include <chrono>
#include <cctype>
#include <set>
#include <tuple>

namespace plex {
namespace {
using R=util::Result<ConnectedPms>;
std::string lower(std::string s){for(auto& c:s)c=char(std::tolower(static_cast<unsigned char>(c)));return s;}
bool private_ip(const std::string& host){in_addr a{};if(inet_pton(AF_INET,host.c_str(),&a)!=1)return false;const auto n=ntohl(a.s_addr);return (n>>24)==10||(n>>20)==0xac1||(n>>16)==0xc0a8||(n>>16)==0xa9fe||(n>>24)==127;}
int port_value(std::string_view s){int n=0;auto [p,e]=std::from_chars(s.data(),s.data()+s.size(),n);return e==std::errc{}&&p==s.data()+s.size()&&n>0&&n<=65535?n:0;}
bool local_manual_origin(const std::string& uri){
    const auto offset=uri.starts_with("https://")?8:7;auto host=uri.substr(offset);
    if(host.starts_with("[")){auto n=host.find(']');if(n==host.npos)return false;in6_addr a{};if(inet_pton(AF_INET6,host.substr(1,n-1).c_str(),&a)!=1)return false;return IN6_IS_ADDR_LOOPBACK(&a)||IN6_IS_ADDR_LINKLOCAL(&a)||(a.s6_addr[0]&0xfe)==0xfc;}
    auto colon=host.find(':');if(colon!=host.npos)host.resize(colon);
    if(private_ip(host)||lower(host).ends_with(".local")||lower(host).ends_with(".home.arpa"))return true;
    if(host.ends_with(".plex.direct")){auto ip=host.substr(0,host.find('.'));std::replace(ip.begin(),ip.end(),'-','.');return private_ip(ip);}return false;
}
bool id_valid(const std::string& s){return !s.empty()&&s.size()<=128&&std::all_of(s.begin(),s.end(),[](unsigned char c){return std::isalnum(c)||c=='-'||c=='_';});}
std::string machine_id(const std::string& body){
    if(auto j=util::parse_json(body))return j->get("MediaContainer").get("machineIdentifier").as_string();
    // PMS versions also return a root MediaContainer XML identity response.
    std::string_view s(body);auto trim=[&]{while(!s.empty()&&std::isspace(static_cast<unsigned char>(s.front())))s.remove_prefix(1);};trim();
    if(s.starts_with("<?xml")){auto n=s.find("?>");if(n==s.npos)return {};s.remove_prefix(n+2);trim();}
    if(!s.starts_with("<MediaContainer "))return {};
    s.remove_prefix(15);
    std::string id;
    while(!s.empty()) {trim();if(s.starts_with("/>")||s.starts_with(">"))return id;auto n=s.find_first_of("= \t\r\n");if(n==s.npos||n==0)return {};auto key=s.substr(0,n);s.remove_prefix(n);trim();if(!s.starts_with("="))return {};s.remove_prefix(1);trim();if(s.empty()||(s.front()!='\''&&s.front()!='\"'))return {};char quote=s.front();s.remove_prefix(1);n=s.find(quote);if(n==s.npos)return {};if(key=="machineIdentifier"){if(!id.empty())return {};id=std::string(s.substr(0,n));}s.remove_prefix(n+1);}
    return {};
}
std::optional<std::vector<Library>> probe(net::IHttpClient& http,const ClientIdentity& id,const ServerInfo& s,const Connection& c){
    if(!id_valid(s.client_identifier)||s.access_token.empty()||!normalize_pms_origin(c.uri))return {};
    net::HttpRequest rq;rq.url=c.uri+"/identity";rq.headers=common_headers(id);rq.timeout_ms=2500;rq.follow_redirects=false;rq.max_body_bytes=64*1024;
    auto response=http.send(rq);if(!response.ok()||machine_id(response.body)!=s.client_identifier)return {};
    // /identity is public. Prove the scoped token can actually access this PMS.
    rq.url=c.uri+"/library/sections";rq.headers=common_headers(id,s.access_token);rq.max_body_bytes=2*1024*1024;
    response=http.send(rq);if(!response.ok())return {};auto j=util::parse_json(response.body);if(!j||!j->get("MediaContainer").is_object())return {};return parse_libraries(*j);
}
void add_route(ServerInfo& s,Connection c){if(s.connections.size()<16&&std::none_of(s.connections.begin(),s.connections.end(),[&](const auto& a){return a.uri==c.uri;}))s.connections.push_back(std::move(c));}
ServerInfo sanitize(ServerInfo s,const std::string& token){
    if(s.access_token.empty())s.access_token=token;
    std::vector<Connection> routes;for(auto c:s.connections){auto uri=normalize_pms_origin(c.uri);if(!uri)continue;c.uri=*uri;if(routes.size()<16&&std::none_of(routes.begin(),routes.end(),[&](auto& old){return old.uri==c.uri;}))routes.push_back(std::move(c));}s.connections=std::move(routes);return s;
}
// Derive only a TLS hostname within the server's previously authorized plex.direct namespace.
// A GDM datagram alone cannot authorize an HTTP endpoint or a new server.
void add_hints(ServerInfo& s,const std::vector<LanHint>& hints){
    auto original=s.connections;
    for(auto& h:hints){if(h.id!=s.client_identifier||!private_ip(h.address)||h.port<=0||h.port>65535)continue;
        for(auto& c:original){if(!c.local||c.relay||!c.uri.starts_with("https://"))continue;
            auto host=c.uri.substr(8);auto dot=host.find('.');auto end=host.rfind(":");if(dot==host.npos)continue;if(end!=host.npos)host.resize(end);
            auto suffix=host.substr(dot);if(!suffix.ends_with(".plex.direct")||std::count(suffix.begin(),suffix.end(),'.')!=3)continue;
            auto ip=h.address;std::replace(ip.begin(),ip.end(),'.','-');add_route(s,{"https://"+ip+suffix+":"+std::to_string(h.port),true,false});
        }
    }
}
}
std::optional<std::string> normalize_pms_origin(std::string v,bool manual){
    if(v.empty()||v.size()>512||v.find_first_of(" \t\r\n@?#\\%")!=v.npos)return {};
    if(manual&&v.find("://")==v.npos)v="http://"+v;
    const bool https=v.starts_with("https://");if(!https&&!v.starts_with("http://"))return {};
    auto auth=v.substr(https?8:7);if(auth.ends_with('/'))auth.pop_back();if(auth.empty()||auth.find('/')!=auth.npos)return {};
    std::string host,port;
    if(auth.front()=='['){auto n=auth.find(']');if(n==auth.npos)return {};host=auth.substr(1,n-1);in6_addr a{};if(inet_pton(AF_INET6,host.c_str(),&a)!=1)return {};if(n+1<auth.size()){if(auth[n+1]!=':')return {};port=auth.substr(n+2);if(!port_value(port))return {};}}
    else{auto n=auth.find(':');host=auth.substr(0,n);if(n!=auth.npos){port=auth.substr(n+1);if(!port_value(port))return {};}if(host.empty()||!std::all_of(host.begin(),host.end(),[](unsigned char c){return std::isalnum(c)||c=='.'||c=='-';}))return {};}
    if(manual&&!https&&!private_ip(host))return {};
    if(manual&&port.empty())auth+=":32400";
    return (https?"https://":"http://")+auth;
}
std::optional<LanHint> parse_lan_reply(const std::string& reply,const std::string& address){
    if(reply.size()>8192||!reply.starts_with("HTTP/1.0 200 OK")||!private_ip(address))return {};
    LanHint h;h.address=address;bool media=false;
    size_t i=reply.find('\n');if(i==reply.npos)return {};for(++i;i<reply.size();){auto e=reply.find('\n',i);if(e==reply.npos)e=reply.size();auto line=reply.substr(i,e-i);if(line.ends_with('\r'))line.pop_back();auto n=line.find(':');if(n!=line.npos){auto key=lower(line.substr(0,n)),v=line.substr(n+1);while(!v.empty()&&v.front()==' ')v.erase(0,1);if(key=="resource-identifier")h.id=v;else if(key=="port")h.port=port_value(v);else if(key=="content-type")media=v=="plex/media-server";}i=e+1;}
    if(!media||!id_valid(h.id)||!h.port)return {};
    return h;
}
std::vector<LanHint> discover_lan(){
    std::vector<LanHint> hints;if(!net::native::ready())return hints;auto fd=socket(AF_INET,SOCK_DGRAM,0);if(fd==net::native::invalid)return hints;if(!net::native::nonblocking(fd)){net::native::close(fd);return hints;}int yes=1;net::native::option(fd,SOL_SOCKET,SO_BROADCAST,yes);
    sockaddr_in dest{};dest.sin_family=AF_INET;dest.sin_port=htons(32414);dest.sin_addr.s_addr=INADDR_BROADCAST;const char msg[]="M-SEARCH * HTTP/1.0\r\n\r\n";
    if(sendto(fd,msg,sizeof(msg)-1,0,reinterpret_cast<sockaddr*>(&dest),sizeof(dest))>=0){auto until=std::chrono::steady_clock::now()+std::chrono::milliseconds(750);while(hints.size()<32){int left=int(std::chrono::duration_cast<std::chrono::milliseconds>(until-std::chrono::steady_clock::now()).count());if(left<=0)break;net::native::Poll p{fd,POLLIN,0};if(net::native::poll(&p,left)<=0||!(p.revents&POLLIN))break;char buf[8193],ip[INET_ADDRSTRLEN];sockaddr_in from{};net::native::Length n=sizeof(from);auto len=net::native::receive_from(fd,buf,sizeof(buf),reinterpret_cast<sockaddr*>(&from),&n);if(len<=0||!inet_ntop(AF_INET,&from.sin_addr,ip,sizeof(ip)))continue;if(auto hint=parse_lan_reply(std::string(buf,size_t(len)),ip))hints.push_back(*hint);}}
    net::native::close(fd);return hints;
}
R connect_pms(net::IHttpClient& http,const ClientIdentity& id,const std::string& token,const std::string& preferred,const std::optional<ServerInfo>& known,const std::string& manual,bool local_only,const LanDiscovery& discover,std::optional<ServerInfo>* learned,bool strict_preferred){
    std::set<std::tuple<std::string,std::string,std::string>> tried;std::vector<LanHint> hints;bool scanned=false;
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(25);
    const auto manual_origin=normalize_pms_origin(manual,true);
    auto try_routes=[&](ServerInfo s,int rank)->R{
        s=sanitize(std::move(s),token);auto snapshot=s;if(s.client_identifier==preferred&&manual_origin)if(auto uri=manual_origin){bool local=local_manual_origin(*uri)||std::any_of(s.connections.begin(),s.connections.end(),[&](auto& c){return c.uri==*uri&&c.local&&!c.relay;});std::erase_if(s.connections,[&](auto& c){return c.uri==*uri;});s.connections.insert(s.connections.begin(),{*uri,local,false});}
        if(rank==0&&scanned)add_hints(s,hints);
        std::stable_sort(s.connections.begin(),s.connections.end(),[&](auto& a,auto& b){
            if(s.client_identifier==preferred&&manual_origin&&(a.uri==*manual_origin||b.uri==*manual_origin))return a.uri==*manual_origin&&b.uri!=*manual_origin;
            return a.uri.starts_with("https://")&&!b.uri.starts_with("https://");});
        for(auto& c:s.connections){if(tried.size()>=24||std::chrono::steady_clock::now()>=deadline)break;if((c.relay?2:c.local?0:1)!=rank||!tried.emplace(s.client_identifier,c.uri,s.access_token).second)continue;if(auto libraries=probe(http,id,s,c)){
            // Retain a verified discovered route but never turn a manual override into an automatic one.
            if(!manual_origin||s.client_identifier!=preferred||c.uri!=*manual_origin){std::erase_if(snapshot.connections,[&](auto& old){return old.uri==c.uri;});snapshot.connections.insert(snapshot.connections.begin(),c);if(snapshot.connections.size()>16)snapshot.connections.resize(16);}
            return R::ok({std::move(snapshot),c,std::move(*libraries)});
        }}return R::fail("No reachable authorized Plex server");
    };
    if(known&&known->client_identifier==preferred){if(auto r=try_routes(*known,0))return r;}
    if(discover){hints=discover();scanned=true;if(known&&known->client_identifier==preferred)if(auto r=try_routes(*known,0))return r;}
    auto cloud=PlexTv(http,id).servers(token);
    if(!cloud&&cloud.unauthorized())return R::fail("Plex account authorization rejected",cloud.http_status);
    std::vector<ServerInfo> list;if(cloud)list=std::move(*cloud);else if(known&&known->client_identifier==preferred)list.push_back(*known);
    std::erase_if(list,[&](const auto& s){return !id_valid(s.client_identifier)||(strict_preferred&&s.client_identifier!=preferred);});
    std::stable_partition(list.begin(),list.end(),[&](auto& s){return s.client_identifier==preferred;});if(list.size()>24)list.resize(24);
    if(cloud&&learned&&!list.empty())*learned=sanitize(list.front(),token);
    for(int rank=0;rank<(local_only?1:3);++rank)for(auto& s:list)if(auto r=try_routes(s,rank))return r;
    return R::fail(local_only?"No authorized local Plex server reachable":"No authorized Plex server reachable. Check the network or enter a known server address.");
}
}
