#include <chrono>
#include <condition_variable>
#include <deque>
#include <future>
#include <thread>

#include "check.h"
#include "net/websocket.h"
#include "net/sigpipe_guard.h"
#include "net/native_socket.h"
#ifndef _WIN32
#include <unistd.h>
#endif
#include <cerrno>
#include "app/app.h"
#include "screens/party_room.h"
#include "screens/screens.h"
#include "fake_http.h"
#include "null_renderer.h"
#include "fixtures.h"
#include "playback/mock_engine.h"
#include "plex/parse.h"
#include "owp/room_code.h"

using namespace net;
using namespace std::chrono_literals;

namespace {

// ------------------------------------------------------------ in-memory duplex pipe
struct Pipe {
    std::mutex m;
    std::condition_variable cv;
    std::deque<uint8_t> q;
    bool closed = false;
    void push(const uint8_t* d, size_t n) { { std::lock_guard<std::mutex> l(m); q.insert(q.end(), d, d + n); } cv.notify_all(); }
    long pop(uint8_t* buf, size_t n, std::chrono::milliseconds wait = 3000ms) {
        std::unique_lock<std::mutex> l(m);
        if (!cv.wait_for(l, wait, [&] { return !q.empty() || closed; })) return -1;
        if (q.empty()) return 0;
        const size_t k = std::min(n, q.size());
        for (size_t i = 0; i < k; ++i) { buf[i] = q.front(); q.pop_front(); }
        return static_cast<long>(k);
    }
    void close() { { std::lock_guard<std::mutex> l(m); closed = true; } cv.notify_all(); }
};

struct MemTransport : ITransport {
    std::shared_ptr<Pipe> rx, tx;
    MemTransport(std::shared_ptr<Pipe> r, std::shared_ptr<Pipe> t) : rx(std::move(r)), tx(std::move(t)) {}
    bool connect(const std::string&, int, bool, std::string*) override { return true; }
    long read(uint8_t* b, size_t n) override { return rx->pop(b, n); }
    bool write_all(const uint8_t* d, size_t n) override { tx->push(d, n); return true; }
    void shutdown() override { rx->close(); tx->close(); }
};

// ------------------------------------------------------------ scripted server side
struct Server {
    std::shared_ptr<Pipe> to_client = std::make_shared<Pipe>(), from_client = std::make_shared<Pipe>();
    WsFrameParser parser;
    std::string request;

    std::unique_ptr<ITransport> client_transport() { return std::make_unique<MemTransport>(to_client, from_client); }
    void send_raw(const std::string& s) { to_client->push(reinterpret_cast<const uint8_t*>(s.data()), s.size()); }
    void send(WsOpcode op, const std::string& payload) { send_raw(ws_encode_frame(op, payload, false)); }
    std::string read_request() {
        uint8_t b[1024];
        while (request.find("\\r\\n\\r\\n") == std::string::npos && request.find("\r\n\r\n") == std::string::npos) {
            const long n = from_client->pop(b, sizeof b);
            if (n <= 0) break;
            request.append(reinterpret_cast<char*>(b), static_cast<size_t>(n));
        }
        return request;
    }
    // Completes the handshake. `accept_override` / `status` let tests break it.
    bool handshake(const std::string& accept_override = {}, const std::string& status = "101 Switching Protocols") {
        read_request();
        const size_t k = request.find("Sec-WebSocket-Key: ");
        if (k == std::string::npos) return false;
        const std::string key = request.substr(k + 19, request.find("\r\n", k) - k - 19);
        send_raw("HTTP/1.1 " + status + "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: " +
                 (accept_override.empty() ? ws_accept_key(key) : accept_override) + "\r\n\r\n");
        return true;
    }
    bool recv(WsFrame* f) {
        for (;;) {
            if (parser.next(f) == WsFrameParser::Status::Frame) return true;
            uint8_t b[4096];
            const long n = from_client->pop(b, sizeof b);
            if (n <= 0) return false;
            parser.feed(b, static_cast<size_t>(n));
        }
    }
};

struct Seen {
    std::mutex m;
    std::condition_variable cv;
    bool opened = false, closed = false;
    int close_code = 0;
    std::string close_reason;
    std::vector<std::string> texts;
    template <class P> bool wait(P p) { std::unique_lock<std::mutex> l(m); return cv.wait_for(l, 3000ms, p); }
    WebSocketClient::Events events() {
        WebSocketClient::Events e;
        e.on_open = [this] { { std::lock_guard<std::mutex> l(m); opened = true; } cv.notify_all(); };
        e.on_text = [this](const std::string& t) { { std::lock_guard<std::mutex> l(m); texts.push_back(t); } cv.notify_all(); };
        e.on_close = [this](int c, const std::string& r) { { std::lock_guard<std::mutex> l(m); closed = true; close_code = c; close_reason = r; } cv.notify_all(); };
        return e;
    }
};

std::string hex(const std::string& s) {
    static const char* d = "0123456789abcdef";
    std::string o;
    for (unsigned char c : s) { o += d[c >> 4]; o += d[c & 15]; }
    return o;
}

#ifndef _WIN32
void test_sigpipe() {
    int fd[2];
    if (pipe(fd) != 0) { CHECK(false,"M4 create broken pipe fixture"); return; }
    ::close(fd[0]);
    { SigpipeGuard guard;
      CHECK(::write(fd[1],"x",1)==-1 && errno==EPIPE,"M4 broken pipe write is an error, not process termination"); }
    ::close(fd[1]);
    sigset_t pending; sigpending(&pending);
    CHECK(sigismember(&pending,SIGPIPE)==0,"M4 newly generated SIGPIPE consumed before mask restoration");
}
#endif
void test_native_socket() {
    CHECK(native::ready(), "native socket runtime initialization");
    if(!native::ready())return;
    struct Owner{native::Socket fd;~Owner(){if(fd!=native::invalid)native::close(fd);}};
    Owner receiver{::socket(AF_INET,SOCK_DGRAM,0)},sender{::socket(AF_INET,SOCK_DGRAM,0)};
    if(receiver.fd==native::invalid||sender.fd==native::invalid){CHECK(false,"loopback UDP sockets open");return;}
    sockaddr_in addr{};addr.sin_family=AF_INET;addr.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
    if(::bind(receiver.fd,reinterpret_cast<sockaddr*>(&addr),sizeof addr)!=0){CHECK(false,"loopback UDP binds");return;}
    native::Length size=sizeof addr;
    if(::getsockname(receiver.fd,reinterpret_cast<sockaddr*>(&addr),&size)!=0){CHECK(false,"loopback UDP address discovered");return;}
    CHECK(native::nonblocking(receiver.fd),"loopback receiver is nonblocking");
    CHECK(::sendto(sender.fd,"w",1,0,reinterpret_cast<sockaddr*>(&addr),sizeof addr)==1,"loopback UDP sends");
    native::Poll p{receiver.fd,POLLIN,0};
    if(native::poll(&p,1000)<=0||!(p.revents&POLLIN)){CHECK(false,"loopback UDP readable before deadline");return;}
    char byte{};sockaddr_in source{};size=sizeof source;
    CHECK(native::receive_from(receiver.fd,&byte,1,reinterpret_cast<sockaddr*>(&source),&size)==1&&byte=='w',"native UDP wrapper preserves payload");
}
void test_pure() {
    CHECK(hex(sha1("abc")) == "a9993e364706816aba3e25717850c26c9cd0d89d", "SHA-1 of abc");
    CHECK(hex(sha1("")) == "da39a3ee5e6b4b0d3255bfef95601890afd80709", "SHA-1 of empty");
    CHECK(hex(sha1(std::string(1000, 'a'))) == "291e9a6c66994949b57ba5e650361e98fc36b1ba", "SHA-1 across blocks");
    CHECK(base64_encode("Man") == "TWFu" && base64_encode("Ma") == "TWE=" && base64_encode("M") == "TQ==" && base64_encode("") == "", "base64");
    CHECK(ws_accept_key("dGhlIHNhbXBsZSBub25jZQ==") == "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=", "RFC 6455 accept key example");

    CHECK(hex(ws_encode_frame(WsOpcode::Text, "Hello", false)) == "810548656c6c6f", "RFC unmasked frame");
    CHECK(hex(ws_encode_frame(WsOpcode::Text, "Hello", true, 0x37fa213d)) == "818537fa213d7f9f4d5158", "RFC masked frame");
    WsFrameParser p;
    const std::string masked = ws_encode_frame(WsOpcode::Text, "Hello", true, 0x37fa213d);
    p.feed(reinterpret_cast<const uint8_t*>(masked.data()), 3);
    WsFrame f;
    CHECK(p.next(&f) == WsFrameParser::Status::NeedMore, "partial frame waits");
    p.feed(reinterpret_cast<const uint8_t*>(masked.data()) + 3, masked.size() - 3);
    CHECK(p.next(&f) == WsFrameParser::Status::Frame && f.payload == "Hello" && f.fin && f.op == WsOpcode::Text, "masked frame unmasked on parse");
    for (size_t len : {0u, 125u, 126u, 65535u, 65536u, 100000u}) {
        const std::string payload(len, 'x');
        const std::string enc = ws_encode_frame(WsOpcode::Binary, payload, false);
        WsFrameParser q;
        q.feed(reinterpret_cast<const uint8_t*>(enc.data()), enc.size());
        WsFrame g;
        CHECK(q.next(&g) == WsFrameParser::Status::Frame && g.payload.size() == len, "length form for " + std::to_string(len));
    }
    WsFrameParser bad1; const uint8_t rsv[2] = {0xC1, 0x00}; bad1.feed(rsv, 2);
    CHECK(bad1.next(&f) == WsFrameParser::Status::Error, "reserved bits rejected");
    WsFrameParser bad2; const uint8_t frag_ping[2] = {0x09, 0x00}; bad2.feed(frag_ping, 2);
    CHECK(bad2.next(&f) == WsFrameParser::Status::Error, "fragmented control frame rejected");
    WsFrameParser bad3; const uint8_t big[10] = {0x81, 0x7F, 0, 0, 0, 0, 0x7F, 0xFF, 0xFF, 0xFF}; bad3.feed(big, 10);
    CHECK(bad3.next(&f) == WsFrameParser::Status::Error, "oversized frame rejected");

    WsUrl u;
    CHECK(parse_ws_url("wss://relay.example.org/v1/ws", &u) && u.tls && u.host == "relay.example.org" && u.port == 443 && u.path == "/v1/ws", "wss url");
    CHECK(parse_ws_url("ws://localhost:8080/v1/ws", &u) && !u.tls && u.port == 8080, "ws url with port");
    CHECK(parse_ws_url("ws://host", &u) && u.path == "/" && u.port == 80, "default path and port");
    CHECK(!parse_ws_url("http://x/", &u) && !parse_ws_url("ws://:80/", &u) && !parse_ws_url("ws://h:99999/", &u), "bad urls");
    CHECK(parse_ws_url("wss://[2001:db8::1]:8443/path", &u)&&u.host=="2001:db8::1"&&u.port==8443,"IPv6 WebSocket authority preserves port and bare transport host");
    CHECK(parse_ws_url("ws://host?key=value",&u)&&u.host=="host"&&u.path=="/?key=value","query-only WebSocket path is normalized");
    CHECK(parse_ws_url("wss://host?", &u) && u.path == "/?" && u.port == 443, "empty query retains separator");
    CHECK(parse_ws_url("ws://host/path?x=1&y=2", &u) && u.path == "/path?x=1&y=2", "path and query preserved verbatim");
    CHECK(parse_ws_url("wss://[::1]?x=1", &u) && u.host == "::1" && u.path == "/?x=1", "IPv6 query-only path normalized");
    for(const auto* url:{"ws://host:80junk/","ws://host:99999999999999999999999/","ws://host:/","ws://user@host/","ws://host/x\r\nInjected: yes","ws://host/x#frag","ws://[::1]junk/","ws://::1/"})
        CHECK(!parse_ws_url(url,&u),"malformed WebSocket authority or request target rejected");
    CHECK(!parse_ws_url(std::string("ws://host/a\0b",13),&u),"embedded NUL rejected in WebSocket URL");
}

void test_client() {
    {   // text both ways, ping, fragmentation, big message, server-initiated close
        Server srv; Seen seen;
        WebSocketClient c([&] { return srv.client_transport(); }, seen.events());
        CHECK(!c.send_text("early"), "send before open fails");
        c.connect("ws://relay.test/v1/ws");
        CHECK(srv.handshake(), "server saw a handshake");
        CHECK(seen.wait([&] { return seen.opened; }) && c.is_open(), "client opens after a valid handshake");
        CHECK(srv.request.find("GET /v1/ws HTTP/1.1") == 0 && srv.request.find("Host: relay.test") != std::string::npos &&
              srv.request.find("Sec-WebSocket-Version: 13") != std::string::npos && srv.request.find("Upgrade: websocket") != std::string::npos, "handshake request shape");

        srv.send(WsOpcode::Text, "hello");
        CHECK(seen.wait([&] { return seen.texts.size() == 1; }) && seen.texts[0] == "hello", "text received");
        CHECK(c.send_text(R"({"type":"ping","id":1})"), "send ok");
        WsFrame f;
        CHECK(srv.recv(&f) && f.op == WsOpcode::Text && f.payload == R"({"type":"ping","id":1})", "server received the text (unmasked by the parser)");
        // the client masks every frame
        srv.send(WsOpcode::Ping, "pp");
        CHECK(srv.recv(&f) && f.op == WsOpcode::Pong && f.payload == "pp", "ping answered with a pong carrying the same payload");

        std::string part1 = ws_encode_frame(WsOpcode::Text, "ab", false); part1[0] = static_cast<char>(0x01);   // FIN=0, text
        std::string ping = ws_encode_frame(WsOpcode::Ping, "", false);
        std::string part2 = ws_encode_frame(WsOpcode::Cont, "cd", false); part2[0] = static_cast<char>(0x00);   // FIN=0, continuation
        std::string part3 = ws_encode_frame(WsOpcode::Cont, "ef", false);                                          // FIN=1
        srv.send_raw(part1 + ping + part2 + part3);
        CHECK(seen.wait([&] { return seen.texts.size() == 2; }) && seen.texts[1] == "abcdef", "fragments reassembled, control frame in between tolerated");

        const std::string big(70000, 'z');
        CHECK(c.send_text(big) && srv.recv(&f) && f.op == WsOpcode::Pong, "(pong for the in-between ping)");
        CHECK(srv.recv(&f) && f.payload == big, "a 70 kB message round-trips (64-bit length form)");

        srv.send(WsOpcode::Close, std::string("\x03\xE8", 2) + "bye");
        CHECK(seen.wait([&] { return seen.closed; }) && seen.close_code == 1000 && seen.close_reason == "bye", "server close reported with its code and reason");
        CHECK(srv.recv(&f) && f.op == WsOpcode::Close && f.payload.size() >= 2 && static_cast<uint8_t>(f.payload[1]) == 0xE8, "close echoed back");
        CHECK(!c.is_open(), "closed");
    }
    {   // client-initiated close
        Server srv; Seen seen;
        WebSocketClient c([&] { return srv.client_transport(); }, seen.events());
        c.connect("ws://relay.test/v1/ws");
        srv.handshake();
        seen.wait([&] { return seen.opened; });
        c.close(1000, "done");
        WsFrame f;
        CHECK(srv.recv(&f) && f.op == WsOpcode::Close && static_cast<uint8_t>(f.payload[0]) == 0x03 && static_cast<uint8_t>(f.payload[1]) == 0xE8 && f.payload.substr(2) == "done", "close frame with code and reason");
        srv.send(WsOpcode::Close, std::string("\x03\xE8", 2));
        CHECK(seen.wait([&] { return seen.closed; }) && seen.close_code == 1000, "close handshake completes");
    }
    {   // bad handshakes never open
        Server srv; Seen seen;
        WebSocketClient c([&] { return srv.client_transport(); }, seen.events());
        c.connect("ws://relay.test/v1/ws");
        srv.handshake("AAAAAAAAAAAAAAAAAAAAAAAAAAA=");
        CHECK(seen.wait([&] { return seen.closed; }) && !seen.opened && seen.close_code == 1006 && seen.close_reason.find("Accept") != std::string::npos, "wrong Sec-WebSocket-Accept is rejected");
    }
    {
        Server srv; Seen seen;
        WebSocketClient c([&] { return srv.client_transport(); }, seen.events());
        c.connect("ws://relay.test/v1/ws");
        srv.handshake({}, "403 Forbidden");
        CHECK(seen.wait([&] { return seen.closed; }) && !seen.opened && seen.close_reason.find("403") != std::string::npos, "an HTTP error instead of 101 is reported");
    }
    {
        Server srv; Seen seen;
        WebSocketClient c([&] { return srv.client_transport(); }, seen.events());
        c.connect("ws://[::1]:8080?test=yes");
        CHECK(srv.handshake({},"1010 Invalid"),"IPv6 handshake sent");
        CHECK(srv.request.starts_with("GET /?test=yes HTTP/1.1\r\nHost: [::1]:8080\r\n"),"IPv6 HTTP Host is correctly bracketed");
        CHECK(seen.wait([&]{return seen.closed;})&&!seen.opened,"non-101 status cannot establish a WebSocket");
    }
    {   // invalid UTF-8 from the server
        Server srv; Seen seen;
        WebSocketClient c([&] { return srv.client_transport(); }, seen.events());
        c.connect("ws://relay.test/v1/ws");
        srv.handshake();
        seen.wait([&] { return seen.opened; });
        srv.send(WsOpcode::Text, std::string("ok\xC3\x28", 4));
        WsFrame f;
        CHECK(srv.recv(&f) && f.op == WsOpcode::Close && static_cast<uint8_t>(f.payload[0]) == 0x03 && static_cast<uint8_t>(f.payload[1]) == 0xEF, "invalid UTF-8 closes with 1007");
        CHECK(seen.wait([&] { return seen.closed; }) && seen.close_code == 1007 && seen.texts.empty(), "the bad text is never delivered");
    }
    {   // connection dropped without a close frame
        Server srv; Seen seen;
        WebSocketClient c([&] { return srv.client_transport(); }, seen.events());
        c.connect("ws://relay.test/v1/ws");
        srv.handshake();
        seen.wait([&] { return seen.opened; });
        srv.to_client->close();
        CHECK(seen.wait([&] { return seen.closed; }) && seen.close_code == 1006, "a dropped connection is reported as 1006");
        CHECK(!c.send_text("x"), "cannot send after the drop");
    }
    {   // destroying the client while connected must not hang
        Server srv; Seen seen;
        auto c = std::make_unique<WebSocketClient>([&] { return srv.client_transport(); }, seen.events());
        c->connect("ws://relay.test/v1/ws");
        srv.handshake();
        seen.wait([&] { return seen.opened; });
        auto fut = std::async(std::launch::async, [&] { c.reset(); });
        CHECK(fut.wait_for(3000ms) == std::future_status::ready, "destructor unblocks and joins the worker");
    }
}


// The real application, room screen, WebSocket driver and Plex resolver, with a
// scripted in-memory relay. No Party internals are called to inject room events.
struct PartyTestEngine : webzy::MockPlaybackEngine {
    bool hold_seek=false;
    std::string loaded_url;
    bool load(const webzy::PlaybackSource& s) override {pending.reset();loaded_url=s.url;return webzy::MockPlaybackEngine::load(s);}
    void stop() override {pending.reset();webzy::MockPlaybackEngine::stop();}
    std::optional<int64_t> pending;
    bool try_seek_ms(int64_t ms) override { if(hold_seek){pending=ms;return true;}return webzy::MockPlaybackEngine::try_seek_ms(ms); }
    bool seek_pending() const override { return pending.has_value(); }
    void finish_seek(){if(pending){seek_ms(*pending);pending.reset();}}
};
struct PartyAppRig {
    Server relay;
    FakeHttp http;
    NullRenderer renderer;
    app::MemoryStorage storage;
    PartyTestEngine engine;
    util::Executor exec{0};
    app::App app{exec,http,renderer,storage,engine,plex::ClientIdentity{}};
    explicit PartyAppRig(bool multi=false,bool emby_only=false){
        http.on("GET","/hubs/search",200,kSearch);
        http.on("GET","/library/sections",200,kSections);
        http.on("GET","/library/sections/1/all",200,kMovies);
        http.on("GET","/library/metadata/101",200,kMetadata);
        http.on("POST","/:/timeline",200,"");
        auto& c=app.context();
        c.auth.server_id="srv-1";c.auth.profile_name="Webzy Tester";
        c.auth.token="profile-token";c.auth.account_scope=app::random_client_id();
        c.settings.plex_local_only=!multi;
        c.bind_plex(std::make_shared<plex::PlexServer>(http,c.identity,"https://pms.test","private-token","Test server",c.auth.scope()));
        if(multi){
            http.on("GET","/resources",200,R"([{"name":"First","provides":"server","clientIdentifier":"srv-1","accessToken":"private-token","connections":[{"uri":"https://pms.test","local":true}]},{"name":"Second","provides":"server","clientIdentifier":"srv-2","accessToken":"second-token","connections":[{"uri":"https://pms2.test","local":true}]}])");
            http.on("GET","pms2.test/identity",200,"{}");
            http.on("GET","pms2.test/library/metadata/101",200,R"({"MediaContainer":{"Metadata":[{"ratingKey":"101","type":"movie","title":"Alpha","year":1999,"duration":6000000,"Media":[{"id":"exact","duration":6000000,"Part":[{"key":"/library/parts/2/file.mkv"}]}]}]}})");
            http.on("GET","pms.test/library/metadata/101",200,R"({"MediaContainer":{"Metadata":[{"ratingKey":"101","type":"movie","title":"Alpha","year":1999,"duration":6005000,"Media":[{"id":"longer","duration":6005000,"Part":[{"key":"/library/parts/1/file.mkv"}]}]}]}})");
        }
        if(emby_only){
            c.disconnect_plex();c.auth={};
            c.emby_auth={"https://emby.test/emby","emby-srv","Emby server","emby-user","Viewer","emby-token"};
            c.providers.connect(emby::connection(http,c.identity,c.emby_auth));
            const std::string item=R"({"Id":"101","Type":"Movie","Name":"Alpha","ProviderIds":{"Imdb":"tt123"},"RunTimeTicks":60000000000})";
            http.on("GET","SearchTerm=Alpha",200,"{\"Items\":["+item+"],\"TotalRecordCount\":1}");
            http.on("GET","/emby/Users/emby-user/Items/101",200,item);
            http.on("GET","/emby/Items/101/PlaybackInfo",200,R"({"PlaySessionId":"emby-room-session","MediaSources":[{"Id":"long","Container":"mkv","Protocol":"File","SupportsDirectPlay":true,"RunTimeTicks":60050000000,"Size":100},{"Id":"exact","Container":"mkv","Protocol":"File","SupportsDirectPlay":true,"RunTimeTicks":60000000000,"Size":200}]})");
            http.on("POST","/emby/Sessions/Playing",204,"");
        }
        c.party_transport=[this]{return relay.client_transport();};
        c.party_relay="wss://relay.test/v1/ws";
        c.nav.reset(std::make_unique<screens::PartyRoomScreen>(c));app.tick(0);app.draw();
    }
    template<class F> bool pump(F pred){
        for(int i=0;i<500;++i){app.tick(2);if(pred())return true;std::this_thread::sleep_for(2ms);}return false;
    }
    std::optional<util::Json> receive(const std::string& type){
        for(int i=0;i<20;++i){WsFrame frame;if(!relay.recv(&frame))return {};auto j=util::parse_json(frame.payload);if(j&&j->get("type").as_string()==type)return j;}
        return {};
    }
    void wire(std::string text){relay.send(WsOpcode::Text,text);}
    std::string snapshot(int rev,int epoch,bool host,std::string phase,int64_t pos){
        return "\"rev\":"+std::to_string(rev)+",\"code\":\"K7MQ2X\",\"epoch\":"+std::to_string(epoch)+",\"phase\":\""+phase+"\",\"positionMs\":"+std::to_string(pos)+R"(,"atMs":1000000,"rate":1,"control":"host","locked":false,"waitingOn":[],"participants":[{"peerId":"p1","name":"Android","client":"Plezy/2.26.0","host":)"+(host?"false":"true")+R"(,"connected":true,"player":"ready","match":null,"offsetMs":0},{"peerId":"p2","name":"Webzy Tester","client":"Webzy/0.1","host":)"+(host?"true":"false")+R"(,"connected":true,"player":"idle","match":null,"offsetMs":0}])";
    }
    void joined(bool host,std::string media="null",int epoch=0,std::string phase="idle",int64_t pos=0){
        wire(R"({"type":"pong","id":1,"serverTime":1000000})");
        wire(R"({"type":"joined","code":"K7MQ2X","you":{"peerId":"p2","token":"AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"},"serverTime":1000000,"media":)"+media+",\"room\":{"+snapshot(1,epoch,host,phase,pos)+"}}");
    }
    void room(int rev,int epoch,bool host,std::string phase,int64_t pos,std::string media="",std::string action=""){
        auto s="{\"type\":\"room\","+snapshot(rev,epoch,host,phase,pos);
        if(!media.empty())s+=",\"media\":"+media;
        if(!action.empty())s+=",\"action\":{\"kind\":\""+action+"\",\"by\":\"p1\"}";
        wire(s+"}");
    }
    bool open_wire(){
        if(!relay.handshake())return false;
        // A prior connection may have posted a close callback before this open.
        // Pump until the current socket actually writes its first protocol frame.
        if(!pump([&]{std::lock_guard lock(relay.from_client->m);return !relay.from_client->q.empty();}))return false;
        return receive("ping").has_value();
    }
};
void test_party_app(){
    const std::string media=R"({"kind":"movie","title":"Alpha","year":1999,"durationMs":6000000,"ids":{},"ext":{"app.plezy":{"server":"srv-2","item":"101"}}})";
    {
        PartyAppRig t;
        CHECK(t.renderer.has("Create room")&&t.renderer.has("Join by code"),"M3 room screen is reachable");
        t.app.on_key(ui::Key::Ok); // create using UI
        CHECK(t.open_wire(),"M3 actual WebSocket driver handshake and ping");
        auto create=t.receive("create");
        CHECK(create&&create->get("name").as_string()=="Webzy Tester","M3 create uses the selected profile name");
        t.joined(true);CHECK(t.pump([&]{return t.app.context().watch->party().is_host();}),"M3 create receives a joined snapshot");
        t.app.draw();CHECK(t.renderer.has("Code: K7M-Q2X")&&t.renderer.has("Browse movies & TV shows"),"M3 host sees room code and controls");
        t.app.top()->focus_hit(1);t.app.on_key(ui::Key::Ok);t.app.tick(0);t.app.tick(0);t.app.draw();
        CHECK(t.renderer.has("Choose something to watch")&&t.renderer.has("Movies")&&t.renderer.has("TV Shows"),"M11 room host can browse libraries");
        t.app.on_key(ui::Key::Ok);t.app.tick(0);t.app.tick(0);t.app.draw();
        CHECK(t.renderer.has("Movies")&&t.renderer.has("Alpha"),"M11 browse opens movie library without searching");
        t.app.on_key(ui::Key::Back);t.app.tick(0);t.app.on_key(ui::Key::Back);t.app.tick(0);
        CHECK(t.app.context().watch->active(),"M11 browsing preserves room membership");
        auto meta=t.app.context().server->metadata("101");
        if(meta){t.app.context().nav.push(std::make_unique<screens::PlayerScreen>(t.app.context(),*meta,0));t.app.tick(0);t.app.tick(0);}
        auto set=t.receive("setMedia");
        CHECK(set&&set->get("media").get("title").as_string()=="Alpha"&&set->dump().find("private-token")==std::string::npos,"M3 host publishes a credential-free descriptor");
        CHECK(t.engine.state()==webzy::PlaybackState::Paused,"M3 host player holds until room plays");
        if(set){t.room(2,1,true,"waiting",0,set->get("media").dump(),"media");CHECK(t.pump([&]{return t.app.context().watch->party().bound();}),"M3 host binds its selected copy after relay acknowledgement");
            t.room(3,1,true,"playing",0);CHECK(t.pump([&]{return t.engine.state()==webzy::PlaybackState::Playing;}),"M3 host plays on room timeline");
            t.app.on_key(ui::Key::Blue);t.app.draw();CHECK(t.renderer.has("Shared controls")&&t.renderer.has("Transfer host: Android"),"M3 playback overlay exposes live host controls");
            t.app.on_key(ui::Key::Down);t.app.on_key(ui::Key::Down);t.app.on_key(ui::Key::Ok);CHECK(t.receive("lock").has_value(),"M3 in-player room lock is sent to relay");
            t.app.on_key(ui::Key::Back);
            t.app.on_key(ui::Key::PlayPause);CHECK(t.receive("pause").has_value(),"M3 local host pause goes through relay command");
            t.app.on_key(ui::Key::Blue);t.app.on_key(ui::Key::Down);t.app.on_key(ui::Key::Ok);
            CHECK(t.receive("leave").has_value(),"M4 in-player host leave is transmitted before closing");
            t.app.tick(0);t.app.draw();
            CHECK(dynamic_cast<screens::PartyRoomScreen*>(t.app.top())!=nullptr && !t.app.wants_quit() && t.engine.state()==webzy::PlaybackState::Idle,"M4 host leave returns to room screen without quitting");
            CHECK(t.renderer.has("Create room"),"M4 host may create another room after leaving");
            // Reuse the same controller and UI but give the next connection fresh pipes.
            t.relay=Server{};
            t.app.top()->focus_hit(0);t.app.on_key(ui::Key::Ok);
            CHECK(t.open_wire()&&t.receive("create").has_value(),"M4 create again without restarting Webzy");
            t.joined(true);CHECK(t.pump([&]{return t.app.context().watch->party().is_host();}),"M4 second room is connected");
            t.app.draw();
            // No media selected: End room is the fifth room action.
            t.app.top()->focus_hit(4);t.app.on_key(ui::Key::Ok);
            CHECK(t.receive("end").has_value(),"M4 host End room action sends end command");
            t.wire(R"({"type":"closed","reason":"ended"})");
            CHECK(t.pump([&]{return !t.app.context().watch->active();}),"M4 host receives room ended");
            t.app.draw();CHECK(!t.app.wants_quit()&&t.renderer.has("Create room"),"M4 ending hosted room keeps application alive");}
    }
    {
        PartyAppRig t(true);
        t.app.on_key(ui::Key::Down);t.app.on_key(ui::Key::Ok);t.app.draw();
        CHECK(t.renderer.has("Room code: "),"M3 guest join keyboard opens");
        auto* screen=t.app.top();
        for(char c:std::string("K7MQ2X")){screen->focus_hit(static_cast<int>(owp::kCodeAlphabet.find(c)));t.app.on_key(ui::Key::Ok);}
        screen->focus_hit(static_cast<int>(owp::kCodeAlphabet.size())+1);t.app.on_key(ui::Key::Ok);
        CHECK(t.open_wire(),"M3 join opens real WebSocket driver");
        auto join=t.receive("join");CHECK(join&&join->get("code").as_string()=="K7MQ2X","M3 D-pad code entry sends normalized join");
        t.joined(false,media,1,"waiting");
        CHECK(t.pump([&]{return t.app.context().watch->party().bound();}),"M3 guest resolves Plex media and automatically attaches player");
        CHECK(t.engine.duration_ms()==6000000&&t.engine.state()==webzy::PlaybackState::Paused,"M3 guest loads matched file paused");
        CHECK(t.engine.loaded_url.find("pms2.test/library/parts/2/file.mkv")!=std::string::npos&&t.engine.loaded_url.find("second-token")!=std::string::npos,"M3 guest discovers and plays the exact copy from a different authenticated server");
        t.room(2,1,false,"playing",0);CHECK(t.pump([&]{return t.engine.state()==webzy::PlaybackState::Playing;}),"M3 guest follows remote play");
        t.app.on_key(ui::Key::PlayPause);CHECK(t.app.context().watch->error=="forbidden"&&t.engine.state()==webzy::PlaybackState::Playing,"M3 host-only mode blocks local guest pause");
        t.engine.hold_seek=true;
        t.room(3,1,false,"paused",20000,"","pause");CHECK(t.pump([&]{return t.engine.state()==webzy::PlaybackState::Paused&&t.engine.seek_pending();}),"M3 guest follows remote pause and requests seek");
        CHECK(t.app.context().watch->party().player_state()==owp::PlayerState::Loading,"M3 asynchronous engine seek reports loading");
        t.engine.finish_seek();t.app.tick(1);
        CHECK(t.engine.position_ms()==20000&&t.app.context().watch->party().player_state()==owp::PlayerState::Ready,"M3 seek completion reports ready");
        // Force a real driver disconnect, then verify resume preserves the attached player.
        auto* prior_screen=t.app.top();
        t.engine.hold_seek=false;
        t.relay.send(WsOpcode::Close,std::string("\x03\xe9",2)); // 1001, recoverable
        auto& session=t.app.context().watch->party();
        CHECK(t.pump([&]{return session.connection()==owp::ConnState::Reconnecting;}),"M4 transport close enters reconnecting");
        CHECK(t.app.top()==prior_screen && t.engine.state()==webzy::PlaybackState::Paused,"M4 reconnect preserves local playback and screen");
        t.relay=Server{};
        t.app.tick(500); // covers the SDK's first retry jitter window
        CHECK(t.open_wire(),"M4 reconnect establishes a new WebSocket");
        auto resume=t.receive("resume");
        CHECK(resume&&resume->get("code").as_string()=="K7MQ2X"&&resume->get("peerId").as_string()=="p2","M4 reconnect resumes the same participant");
        t.joined(false,media,1,"paused",20000);
        CHECK(t.pump([&]{return session.connection()==owp::ConnState::Connected&&session.bound();}),"M4 same-epoch resume restores connected session");
        CHECK(t.app.top()==prior_screen&&t.engine.position_ms()==20000,"M4 resume retains the current file and position");
        t.engine.hold_seek=true;
        t.room(4,2,false,"idle",0,"null","media");CHECK(t.pump([&]{return dynamic_cast<screens::PartyRoomScreen*>(t.app.top())!=nullptr;}),"M3 remote clear media returns guest to room");
        CHECK(t.engine.state()==webzy::PlaybackState::Idle,"M3 guest stops old file after media clear");
        t.room(5,3,false,"waiting",0,media,"media");
        CHECK(t.pump([&]{return t.app.context().watch->party().bound();}),"M4 guest loads next media after clearing");
        t.room(6,3,false,"paused",45000,"","seek");
        CHECK(t.pump([&]{return t.engine.seek_pending();}),"M4 pending seek before room end");
        t.wire(R"({"type":"closed","reason":"ended"})");
        CHECK(t.pump([&]{return dynamic_cast<screens::PartyRoomScreen*>(t.app.top())!=nullptr;}),"M4 remote room end returns guest to room screen during seek");
        t.app.draw();
        CHECK(!t.app.wants_quit() && t.engine.state()==webzy::PlaybackState::Idle && t.renderer.has("Join by code"),"M4 room end keeps app and room controls alive");
        t.app.tick(0); // reset the previous room's auto-open identity
        t.relay=Server{};
        auto& party=t.app.context().watch->party();
        CHECK(party.join("wss://relay.test/v1/ws","K7MQ2X").empty(),"M4 rejoin after room termination");
        CHECK(t.open_wire()&&t.receive("join").has_value(),"M4 rejoin uses fresh connection");
        t.joined(false,media,3,"waiting");
        CHECK(t.pump([&]{return party.bound();}),"M4 same code, media and epoch reopen on new session");
        t.app.on_key(ui::Key::Blue);t.app.on_key(ui::Key::Down);t.app.on_key(ui::Key::Ok);
        CHECK(t.receive("leave").has_value(),"M4 guest leaves from player overlay");
        t.app.tick(0);CHECK(!t.app.wants_quit()&&dynamic_cast<screens::PartyRoomScreen*>(t.app.top())!=nullptr,"M4 guest leaves without closing application");
    }
}
void test_emby_party_app(){
    const std::string media=R"({"kind":"movie","title":"Alpha","year":1999,"durationMs":6000000,"ids":{"imdb":"tt123"},"ext":{"app.plezy":{"server":"other-plex","item":"101"}}})";
    {
        PartyAppRig t(false,true);auto& c=t.app.context();
        CHECK(c.watch&&!c.server&&c.catalog(provider::Kind::Emby),"Emby-only profile can open Watch Together");
        if(!c.watch)return;
        CHECK(c.watch->party().join("wss://relay.test/v1/ws","K7MQ2X").empty(),"Emby-only guest can join");
        CHECK(t.open_wire()&&t.receive("join").has_value(),"Emby guest uses the same relay protocol");
        t.joined(false,media,1,"waiting");
        const bool bound=t.pump([&]{return c.watch->party().bound();});
        CHECK(bound,"Plex host media matches exact Emby original file");
        if(bound){
            CHECK(t.engine.loaded_url.find("MediaSourceId=exact")!=std::string::npos&&t.engine.loaded_url.find("/Videos/101/stream")!=std::string::npos&&t.engine.loaded_url.find("master.m3u8")==std::string::npos,"Emby guest selects exact version without transcoding");
            CHECK(t.engine.state()==webzy::PlaybackState::Paused,"Emby guest starts paused");
            t.room(2,1,false,"playing",0);CHECK(t.pump([&]{return t.engine.state()==webzy::PlaybackState::Playing;}),"Emby guest follows remote play");
            t.app.on_key(ui::Key::PlayPause);CHECK(t.engine.state()==webzy::PlaybackState::Playing,"Guest cannot pause in host-only room");
            t.engine.hold_seek=true;t.room(3,1,false,"paused",20000,"","seek");
            CHECK(t.pump([&]{return t.engine.seek_pending()&&t.engine.state()==webzy::PlaybackState::Paused;}),"Emby guest follows pause and seek");
            t.engine.finish_seek();t.app.tick(1);
            CHECK(t.engine.position_ms()==20000&&c.watch->party().player_state()==owp::PlayerState::Ready,"Emby seek uses confirmed engine position");
            t.app.tick(2100); // existing OWP seek cooldown
            t.room(4,1,false,"paused",45000,"","seek");CHECK(t.pump([&]{return t.engine.seek_pending();}),"Emby pending seek before room closes");
            t.wire(R"({"type":"closed","reason":"ended"})");
            CHECK(t.pump([&]{return dynamic_cast<screens::PartyRoomScreen*>(t.app.top())!=nullptr;}),"Emby guest exits when room ends during seek");
            CHECK(t.engine.state()==webzy::PlaybackState::Idle&&t.http.count("/Sessions/Playing/Stopped")>0,"Emby room exit retires playback session");
        }
        CHECK(t.http.count("pms.test")==0&&t.http.count("/Videos/ActiveEncodings")==0,"Emby room does not require Plex or a transcoder");
    }
    {
        PartyAppRig t(false,true);auto& c=t.app.context();
        t.app.on_key(ui::Key::Ok);CHECK(t.open_wire()&&t.receive("create").has_value(),"Emby-only host creates room");
        t.joined(true);CHECK(t.pump([&]{return c.watch->party().is_host();}),"Emby host receives room snapshot");
        c.nav.push(screens::emby_player(c,{c.emby_auth.scope(),provider::Resource::Item,"101"},false));t.app.tick(0);t.app.tick(0);
        auto set=t.receive("setMedia");
        CHECK(set&&set->get("media").get("ids").get("imdb").as_string()=="tt123"&&set->get("media").get("durationMs").as_int()==6005000&&set->dump().find("emby-token")==std::string::npos&&set->dump().find("emby-user")==std::string::npos,"Emby host publishes shared media identity and exact file duration without credentials");
        if(set){
            t.room(2,1,true,"waiting",0,set->get("media").dump(),"media");CHECK(t.pump([&]{return c.watch->party().bound();}),"Emby host binds acknowledged file");
            t.room(3,1,true,"playing",0);CHECK(t.pump([&]{return t.engine.state()==webzy::PlaybackState::Playing;}),"Emby host follows room play");
            t.app.on_key(ui::Key::Blue);t.app.draw();CHECK(t.renderer.has("Shared controls"),"Emby uses shared room overlay");t.app.on_key(ui::Key::Back);
            t.app.on_key(ui::Key::PlayPause);CHECK(t.receive("pause").has_value(),"Emby host sends relay pause");
            t.app.on_key(ui::Key::Blue);t.app.on_key(ui::Key::Down);t.app.on_key(ui::Key::Ok);
            CHECK(t.receive("leave").has_value(),"Emby host leaves using shared room controls");
            CHECK(t.pump([&]{return dynamic_cast<screens::PartyRoomScreen*>(t.app.top())!=nullptr;}),"Emby host returns to room screen");
        }
    }
}
void test_directory_driver(){
    FakeHttp http;util::Executor exec(0);
    http.on("GET","/relays.json",200,R"({"relays":[{"id":"x","name":"Test","url":"wss://relay.test/v1/ws","prefixes":"K"}]})");
    watch_together::Controller c(exec,http,{}, {},"Tester");
    bool ok=false;c.party().refresh_relays([&](bool value){ok=value;});exec.drain_main();
    CHECK(ok&&http.log.size()==1&&!http.log[0].follow_redirects&&http.log[0].max_body_bytes==65536&&http.log[0].timeout_ms==5000,"M3 directory driver enforces no redirects and size/time bounds");
    http.on("GET","/relays.json",302,"{}");ok=true;c.party().refresh_relays([&](bool value){ok=value;});exec.drain_main();
    CHECK(!ok,"M3 directory driver rejects redirects");
}
}  // namespace

void run_websocket_tests() {
#ifndef _WIN32
    test_sigpipe();
#endif
    test_native_socket();
    test_pure();
    test_client();
    test_party_app();
    test_emby_party_app();
    test_directory_driver();
    std::printf("websocket tests done\n");
}
