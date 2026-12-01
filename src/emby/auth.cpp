#include "emby/auth.h"
#include "plex/connectivity.h"
#include "util/strutil.h"
#include <algorithm>
#include <arpa/inet.h>
#include <chrono>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
namespace emby {
namespace {
bool safe_id(const std::string& s){return !s.empty()&&s.size()<=512&&std::all_of(s.begin(),s.end(),[](unsigned char c){return (c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='-'||c=='_';});}
bool safe_token(const std::string& s){return !s.empty()&&s.size()<=2048&&std::all_of(s.begin(),s.end(),[](unsigned char c){return c>=33&&c<=126&&c!='"'&&c!='\\';});}
net::HttpRequest request(const std::string& base,const std::string& path,const plex::ClientIdentity& id,const std::string& token={}){
    net::HttpRequest r;r.url=base+path;r.timeout_ms=7000;r.max_body_bytes=512*1024;r.follow_redirects=false;r.https_only=base.starts_with("https://");
    r.headers={{"Accept","application/json"},{"X-Emby-Authorization","Emby Client=\"Webzy\", Device=\""+util::url_encode(id.device_name)+"\", DeviceId=\""+util::url_encode(id.client_id)+"\", Version=\""+util::url_encode(id.version)+"\""}};
    if(!token.empty())r.headers.emplace_back("X-Emby-Token",token);
    return r;
}
template<class T> util::Result<T> failure(const net::HttpResponse& r){return util::Result<T>::fail(r.status==401||r.status==403?"Emby rejected the credentials or session.":r.status>=300&&r.status<400?"Redirect refused. Enter the final server address.":r.status==0?"Cannot reach Emby. Check the address and certificate.":"Emby request failed (HTTP "+std::to_string(r.status)+").",r.status);}
util::Result<Session> identify(net::IHttpClient& http,const plex::ClientIdentity& id,const std::string& base,bool* transport_failed=nullptr){
    auto rq=request(base,"/System/Info/Public",id);rq.timeout_ms=3000;
    auto r=http.send(rq);if(transport_failed)*transport_failed=r.status==0;if(!r.ok())return failure<Session>(r);
    auto j=util::parse_json(r.body);Session s;s.endpoint=base;
    if(j){s.server_id=j->get("Id").as_string();s.server_name=j->get("ServerName").as_string();}
    // ProductName is not part of Emby's documented PublicSystemInfo schema.
    const auto product=j?j->get("ProductName").as_string():std::string{};
    if(!safe_id(s.server_id)||!j||(!product.empty()&&product.find("Emby")==std::string::npos))return util::Result<Session>::fail("Invalid Emby server identity.");
    return util::Result<Session>::ok(std::move(s));
}
class AuthCatalog final:public provider::Catalog{
    provider::Scope scope_;std::string name_;
    template<class T> static util::Result<T> pending(){return util::Result<T>::fail("Emby browsing is not available yet.");}
public:
    explicit AuthCatalog(const Session& s):scope_(s.scope()),name_(s.server_name){}
    const provider::Scope& scope()const override{return scope_;}
    provider::Capabilities capabilities()const override{return 0;}
    const std::string& name()const override{return name_;}
    util::Result<std::vector<provider::Library>> libraries()override{return pending<std::vector<provider::Library>>();}
    util::Result<provider::Page> library_page(const provider::Ref&,int,int,const util::Params&)override{return pending<provider::Page>();}
    std::optional<provider::Page> cached_page(const provider::Ref&,int,const util::Params&)const override{return {};}
    util::Result<provider::MediaItem> item(const provider::Ref&,net::Cancelled)override{return pending<provider::MediaItem>();}
    util::Result<std::vector<provider::MediaItem>> child_items(const provider::Ref&,net::Cancelled)override{return pending<std::vector<provider::MediaItem>>();}
    util::Result<std::vector<provider::Hub>> home_hubs(int)override{return pending<std::vector<provider::Hub>>();}
    util::Result<std::vector<provider::MediaItem>> continue_watching(int)override{return pending<std::vector<provider::MediaItem>>();}
    util::Result<std::vector<provider::Hub>> search(const std::string&,int,net::Cancelled)override{return pending<std::vector<provider::Hub>>();}
    std::string artwork_url(const provider::Ref&,const std::string&,int,int)const override{return {};}
};
}
std::optional<std::string> normalize_address(std::string s){
    if(s.size()>512||s.empty()||std::any_of(s.begin(),s.end(),[](unsigned char c){return c<=32||c>=127;}))return {};
    if(s.find_first_of("@?#\\%")!=s.npos)return {};
    if(!s.starts_with("http://")&&!s.starts_with("https://"))return {};
    while(s.ends_with('/'))s.pop_back();
    auto p=s.find('/',s.starts_with("https://")?8:7);auto origin=plex::normalize_pms_origin(s.substr(0,p));if(!origin)return {};
    std::string path=p==s.npos?"":s.substr(p);
    for(size_t i=0;i<path.size();){auto e=path.find('/',i+1);if(e==path.npos)e=path.size();auto segment=path.substr(i+1,e-i-1);if(segment.empty()||segment=="."||segment==".."||!std::all_of(segment.begin(),segment.end(),[](unsigned char c){return std::isalnum(c)||c=='-'||c=='_'||c=='.'||c=='~';}))return {};i=e;}
    if(!path.ends_with("/emby"))path+="/emby";
    if(origin->size()+path.size()>512)return {};
    return *origin+path;
}
bool Session::valid()const{return normalize_address(endpoint)==std::optional<std::string>(endpoint)&&safe_id(server_id)&&safe_id(user_id)&&safe_token(token)&&server_name.size()<=512&&user_name.size()<=512;}
bool address_allowed(const std::string& canonical,bool allow_insecure){return canonical.starts_with("https://")||(allow_insecure&&canonical.starts_with("http://"));}
std::optional<LanServer> parse_lan_reply(const std::string& reply,const std::string& sender){
    if(reply.size()>4096)return {};
    in_addr ip{};if(inet_pton(AF_INET,sender.c_str(),&ip)!=1)return {};
    auto n=ntohl(ip.s_addr);if(!((n>>24)==10||(n>>20)==0xac1||(n>>16)==0xc0a8||(n>>16)==0xa9fe))return {};
    auto j=util::parse_json(reply);if(!j)return {};
    auto address=normalize_address(j->get("Address").as_string());auto id=j->get("Id").as_string();auto name=j->get("Name").as_string();
    if(!address||!safe_id(id)||name.size()>256||std::any_of(name.begin(),name.end(),[](unsigned char c){return c<32||c==127;}))return {};
    // Do not suggest a remote or unrelated advertised origin from an unauthenticated datagram.
    const auto offset=address->starts_with("https://")?8:7;
    auto host=address->substr(offset,address->find('/',offset)-offset);host=host.substr(0,host.find(':'));
    if(host!=sender)return {};
    // Plaintext hints use the same HTTPS-first policy as a bare typed address.
    return LanServer{address->starts_with("http://")?address->substr(7):*address,id,name};
}
std::vector<LanServer> discover_lan(){
    std::vector<LanServer> found;int fd=socket(AF_INET,SOCK_DGRAM,0);if(fd<0)return found;
    int yes=1;setsockopt(fd,SOL_SOCKET,SO_BROADCAST,&yes,sizeof(yes));
    sockaddr_in dest{};dest.sin_family=AF_INET;dest.sin_port=htons(7359);dest.sin_addr.s_addr=INADDR_BROADCAST;
    constexpr char msg[]="who is EmbyServer?";
    if(sendto(fd,msg,sizeof(msg)-1,0,reinterpret_cast<sockaddr*>(&dest),sizeof(dest))>=0){
        auto until=std::chrono::steady_clock::now()+std::chrono::milliseconds(900);
        while(found.size()<8){
            int left=int(std::chrono::duration_cast<std::chrono::milliseconds>(until-std::chrono::steady_clock::now()).count());if(left<=0)break;
            pollfd p{fd,POLLIN,0};if(poll(&p,1,left)<=0||!(p.revents&POLLIN))break;
            char buf[4097],sender[INET_ADDRSTRLEN];sockaddr_in from{};socklen_t n=sizeof(from);
            auto len=recvfrom(fd,buf,sizeof(buf),MSG_DONTWAIT,reinterpret_cast<sockaddr*>(&from),&n);
            if(len<=0||!inet_ntop(AF_INET,&from.sin_addr,sender,sizeof(sender)))continue;
            auto h=parse_lan_reply(std::string(buf,size_t(len)),sender);
            if(h&&std::none_of(found.begin(),found.end(),[&](const auto& old){return old.address==h->address&&old.id==h->id;}))found.push_back(*h);
        }
    }
    close(fd);return found;
}
util::Result<Session> authenticate(net::IHttpClient& http,const plex::ClientIdentity& id,const std::string& address,const std::string& username,const std::string& password,bool allow_insecure,const std::string& expected_server){
    const bool bare=address.find("://")==std::string::npos;
    auto base=normalize_address(bare?"https://"+address:address);
    if(!base)return util::Result<Session>::fail("Enter a valid server address.");
    if(!address_allowed(*base,allow_insecure))return util::Result<Session>::fail("Enable Allow insecure connections to use HTTP.");
    if(username.empty()||username.size()>512||password.size()>1024)return util::Result<Session>::fail("Enter a valid username and password.");
    bool transport_failed=false;
    auto s=identify(http,id,*base,&transport_failed);
    // Only try HTTP before sending a password, never after rejected credentials,
    // an invalid identity, a redirect or an explicit HTTPS address.
    if(!s&&bare&&transport_failed){
        if(!allow_insecure)return util::Result<Session>::fail("HTTPS unavailable. Enable Allow insecure connections to try HTTP.");
        base=normalize_address("http://"+address);if(!base)return s;
        s=identify(http,id,*base);
    }
    if(!s)return s;
    if(!expected_server.empty()&&s->server_id!=expected_server)return util::Result<Session>::fail("Discovered Emby server identity does not match. Enter the address manually.");
    auto r=request(*base,"/Users/AuthenticateByName",id);r.method="POST";r.headers.emplace_back("Content-Type","application/json");auto j=util::Json::object();j.set("Username",util::Json::string(username));j.set("Pw",util::Json::string(password));r.body=j.dump();
    auto reply=http.send(r);if(!reply.ok())return failure<Session>(reply);
    auto a=util::parse_json(reply.body);if(!a||a->get("ServerId").as_string()!=s->server_id)return util::Result<Session>::fail("Emby server identity changed during login.");
    s->user_id=a->get("User").get("Id").as_string();s->user_name=a->get("User").get("Name").as_string();s->token=a->get("AccessToken").as_string();
    if(!s->valid())return util::Result<Session>::fail("Emby returned an incomplete session.");
    return s;
}
util::Result<Session> restore(net::IHttpClient& http,const plex::ClientIdentity& id,Session s,bool allow_insecure){
    if(!s.valid())return util::Result<Session>::fail("Invalid saved Emby session.");
    if(!address_allowed(s.endpoint,allow_insecure))return util::Result<Session>::fail("Enable Allow insecure connections to reconnect using HTTP.");
    auto verified=identify(http,id,s.endpoint);if(!verified)return verified;
    if(verified->server_id!=s.server_id)return util::Result<Session>::fail("Saved Emby server identity does not match.");
    auto r=http.send(request(s.endpoint,"/Users/"+util::url_encode(s.user_id),id,s.token));if(!r.ok())return failure<Session>(r);
    auto j=util::parse_json(r.body);if(!j||j->get("Id").as_string()!=s.user_id||(!j->get("ServerId").as_string().empty()&&j->get("ServerId").as_string()!=s.server_id))return util::Result<Session>::fail("Saved Emby user identity does not match.");
    if(j->get("Policy").get("IsDisabled").as_bool())return util::Result<Session>::fail("Emby user is disabled.",401);
    s.server_name=verified->server_name;s.user_name=j->get("Name").as_string();
    if(!s.valid())return util::Result<Session>::fail("Invalid Emby session metadata.");
    return util::Result<Session>::ok(std::move(s));
}
util::Result<bool> logout(net::IHttpClient& http,const plex::ClientIdentity& id,const Session& s,bool allow_insecure){if(!s.valid()||!address_allowed(s.endpoint,allow_insecure))return util::Result<bool>::fail("Emby connection is not allowed.");auto v=identify(http,id,s.endpoint);if(!v||v->server_id!=s.server_id)return util::Result<bool>::fail("Could not verify Emby server for logout.");auto r=request(s.endpoint,"/Sessions/Logout",id,s.token);r.method="POST";auto reply=http.send(r);return reply.ok()||reply.status==401?util::Result<bool>::ok(true):failure<bool>(reply);}
std::shared_ptr<provider::Catalog> connection(const Session& s){return s.valid()?std::make_shared<AuthCatalog>(s):nullptr;}
}
