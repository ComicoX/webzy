#include "net/native_socket.h"
#include "emby/auth.h"
#include "plex/connectivity.h"
#include "util/strutil.h"
#include <algorithm>
#include <chrono>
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
bool Session::valid()const{
    const auto canonical=[](const std::string& value){return !value.empty()&&normalize_address(value)==std::optional<std::string>(value);};
    const bool connect_valid=(connect_user.empty()&&connect_key.empty()&&local_endpoint.empty()&&remote_endpoint.empty())||
        (safe_id(connect_user)&&safe_token(connect_key)&&(local_endpoint.empty()||canonical(local_endpoint))&&(remote_endpoint.empty()||canonical(remote_endpoint))&&
        (endpoint==local_endpoint||endpoint==remote_endpoint));
    return canonical(endpoint)&&safe_id(server_id)&&safe_id(user_id)&&safe_token(token)&&server_name.size()<=512&&user_name.size()<=512&&connect_valid;
}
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
    std::vector<LanServer> found;if(!net::native::ready())return found;auto fd=socket(AF_INET,SOCK_DGRAM,0);if(fd==net::native::invalid)return found;if(!net::native::nonblocking(fd)){net::native::close(fd);return found;}
    int yes=1;net::native::option(fd,SOL_SOCKET,SO_BROADCAST,yes);
    sockaddr_in dest{};dest.sin_family=AF_INET;dest.sin_port=htons(7359);dest.sin_addr.s_addr=INADDR_BROADCAST;
    constexpr char msg[]="who is EmbyServer?";
    if(sendto(fd,msg,sizeof(msg)-1,0,reinterpret_cast<sockaddr*>(&dest),sizeof(dest))>=0){
        auto until=std::chrono::steady_clock::now()+std::chrono::milliseconds(900);
        while(found.size()<8){
            int left=int(std::chrono::duration_cast<std::chrono::milliseconds>(until-std::chrono::steady_clock::now()).count());if(left<=0)break;
            net::native::Poll p{fd,POLLIN,0};if(net::native::poll(&p,left)<=0||!(p.revents&POLLIN))break;
            char buf[4097],sender[INET_ADDRSTRLEN];sockaddr_in from{};net::native::Length n=sizeof(from);
            auto len=net::native::receive_from(fd,buf,sizeof(buf),reinterpret_cast<sockaddr*>(&from),&n);
            if(len<=0||!inet_ntop(AF_INET,&from.sin_addr,sender,sizeof(sender)))continue;
            auto h=parse_lan_reply(std::string(buf,size_t(len)),sender);
            if(h&&std::none_of(found.begin(),found.end(),[&](const auto& old){return old.address==h->address&&old.id==h->id;}))found.push_back(*h);
        }
    }
    net::native::close(fd);return found;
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
    s->admin=a->get("User").get("Policy").get("IsAdministrator").as_bool();
    if(!s->valid())return util::Result<Session>::fail("Emby returned an incomplete session.");
    return s;
}
namespace {
util::Result<Session> verify_session(net::IHttpClient& http,const plex::ClientIdentity& id,Session s,bool allow_insecure){
    if(!s.valid())return util::Result<Session>::fail("Invalid saved Emby session.");
    if(!address_allowed(s.endpoint,allow_insecure))return util::Result<Session>::fail("Enable Allow insecure connections to reconnect using HTTP.");
    auto verified=identify(http,id,s.endpoint);if(!verified)return verified;
    if(verified->server_id!=s.server_id)return util::Result<Session>::fail("Saved Emby server identity does not match.");
    auto r=http.send(request(s.endpoint,"/Users/"+util::url_encode(s.user_id),id,s.token));if(!r.ok())return failure<Session>(r);
    auto j=util::parse_json(r.body);if(!j||j->get("Id").as_string()!=s.user_id||(!j->get("ServerId").as_string().empty()&&j->get("ServerId").as_string()!=s.server_id))return util::Result<Session>::fail("Saved Emby user identity does not match.");
    if(j->get("Policy").get("IsDisabled").as_bool())return util::Result<Session>::fail("Emby user is disabled.",401);
    s.admin=j->get("Policy").get("IsAdministrator").as_bool();
    s.server_name=verified->server_name;s.user_name=j->get("Name").as_string();
    if(!s.valid())return util::Result<Session>::fail("Invalid Emby session metadata.");
    return util::Result<Session>::ok(std::move(s));
}
} // namespace
util::Result<std::vector<ConnectServer>> connect_servers(net::IHttpClient& http,const plex::ClientIdentity& id,const std::string& username,const std::string& password){
    using R=util::Result<std::vector<ConnectServer>>;
    if(username.empty()||username.size()>512||password.empty()||password.size()>1024)return R::fail("Enter your Emby Connect username and password.");
    auto cloud=[&](const std::string& path){net::HttpRequest r;r.url="https://connect.emby.media"+path;r.https_only=true;r.follow_redirects=false;r.max_body_bytes=512*1024;r.timeout_ms=10000;r.headers={{"Accept","application/json"},{"X-Application","Webzy/"+id.version}};return r;};
    auto login=cloud("/service/user/authenticate");login.method="POST";login.headers.emplace_back("Content-Type","application/json");auto body=util::Json::object();body.set("nameOrEmail",util::Json::string(username));body.set("rawpw",util::Json::string(password));login.body=body.dump();
    auto reply=http.send(login);if(!reply.ok())return R::fail("Could not sign in to Emby Connect.",reply.status);
    auto auth=util::parse_json(reply.body);if(!auth)return R::fail("Invalid Emby Connect response.");
    const auto user=auth->get("ConnectUserId").as_string(),token=auth->get("ConnectAccessToken").as_string();
    if(!safe_id(user)||!safe_token(token))return R::fail("Incomplete Emby Connect sign-in.");
    auto list=cloud("/service/servers?userId="+util::url_encode(user));list.headers.emplace_back("X-Connect-UserToken",token);
    reply=http.send(list);if(!reply.ok())return R::fail("Could not load your Emby servers.",reply.status);
    auto json=util::parse_json(reply.body);if(!json||!json->is_array())return R::fail("Invalid Emby Connect server list.");
    std::vector<ConnectServer> servers;
    for(const auto& item:json->items()){
        ConnectServer server;server.id=item.get("SystemId").as_string();server.name=item.get("Name").as_string();server.connect_user=user;server.access_key=item.get("AccessKey").as_string();
        server.local_endpoint=normalize_address(item.get("LocalAddress").as_string()).value_or("");server.remote_endpoint=normalize_address(item.get("Url").as_string()).value_or("");
        if(!safe_id(server.id)||!safe_token(server.access_key)||server.name.size()>512||(server.local_endpoint.empty()&&server.remote_endpoint.empty()))continue;
        if(std::any_of(servers.begin(),servers.end(),[&](const auto& other){return other.id==server.id;}))continue;
        servers.push_back(std::move(server));if(servers.size()>=32)break;
    }
    if(servers.empty())return R::fail("No linked Emby servers found.");
    return R::ok(std::move(servers));
}
util::Result<Session> connect_server(net::IHttpClient& http,const plex::ClientIdentity& id,const ConnectServer& server,bool allow_insecure,const std::string& expected_user){
    using R=util::Result<Session>;
    if(!safe_id(server.id)||!safe_id(server.connect_user)||!safe_token(server.access_key))return R::fail("Invalid Emby Connect server.");
    std::string previous;
    for(const auto& endpoint:{server.local_endpoint,server.remote_endpoint}){
        if(endpoint.empty()||endpoint==previous||normalize_address(endpoint)!=std::optional<std::string>(endpoint)||!address_allowed(endpoint,allow_insecure))continue;
        previous=endpoint;
        auto verified=identify(http,id,endpoint);if(!verified||verified->server_id!=server.id)continue;
        auto exchange=request(endpoint,"/Connect/Exchange?format=json&ConnectUserId="+util::url_encode(server.connect_user),id,server.access_key);
        auto response=http.send(exchange);if(!response.ok())continue;
        auto json=util::parse_json(response.body);if(!json)continue;
        auto session=*verified;session.user_id=json->get("LocalUserId").as_string();session.token=json->get("AccessToken").as_string();
        if(!expected_user.empty()&&expected_user!=session.user_id)continue;
        session.connect_user=server.connect_user;session.connect_key=server.access_key;session.local_endpoint=server.local_endpoint;session.remote_endpoint=server.remote_endpoint;
        if(!session.valid())continue;
        auto result=verify_session(http,id,std::move(session),allow_insecure);if(result)return result;
    }
    return R::fail("Could not connect to this Emby server. Check its address and connection settings.");
}
util::Result<Session> restore(net::IHttpClient& http,const plex::ClientIdentity& id,Session s,bool allow_insecure){
    if(!s.valid())return util::Result<Session>::fail("Invalid saved Emby session.");
    if(!s.connect_key.empty())return connect_server(http,id,{s.server_id,s.server_name,s.local_endpoint,s.remote_endpoint,s.connect_user,s.connect_key},allow_insecure,s.user_id);
    return verify_session(http,id,std::move(s),allow_insecure);
}
util::Result<bool> logout(net::IHttpClient& http,const plex::ClientIdentity& id,const Session& s,bool allow_insecure){if(!s.valid()||!address_allowed(s.endpoint,allow_insecure))return util::Result<bool>::fail("Emby connection is not allowed.");auto v=identify(http,id,s.endpoint);if(!v||v->server_id!=s.server_id)return util::Result<bool>::fail("Could not verify Emby server for logout.");auto r=request(s.endpoint,"/Sessions/Logout",id,s.token);r.method="POST";auto reply=http.send(r);return reply.ok()||reply.status==401?util::Result<bool>::ok(true):failure<bool>(reply);}

}
