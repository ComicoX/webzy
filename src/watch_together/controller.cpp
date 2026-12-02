#include "watch_together/controller.h"
#include "watch_together/emby_resolver.h"
#include <algorithm>
#include <condition_variable>
#include <deque>
#include <thread>
#include "plex/plex_tv.h"
#include "util/log.h"

namespace watch_together {
// Writes and potentially slow socket teardown never run on the UI thread.
struct Controller::Connection {
    struct Out { std::string text; int close = 0; };
    std::mutex mutex;
    std::condition_variable cv;
    std::deque<Out> queue;
    bool stopping = false;
    std::atomic<bool> finished{false};
    std::thread worker;
    Connection(net::WebSocketClient::TransportFactory factory, net::WebSocketClient::Events events, std::string url) {
        worker = std::thread([this, factory=std::move(factory), events=std::move(events), url=std::move(url)]() mutable {
            auto closed = events.on_close;
            std::atomic<bool> reported{false};
            auto report = [this, closed, &reported](int code, const std::string& reason) {
                if(!reported.exchange(true))closed(code,reason);
                { std::lock_guard lock(mutex); stopping=true; }
                cv.notify_one();
            };
            events.on_close=report;
            {
                net::WebSocketClient socket(std::move(factory),std::move(events));
                socket.connect(url);
                for (;;) {
                    Out out;
                    { std::unique_lock lock(mutex); cv.wait(lock,[this]{return stopping||!queue.empty();});
                      if (stopping) break;
                      out=std::move(queue.front()); queue.pop_front(); }
                    if (out.close) { socket.close(out.close); break; }
                    if (!socket.send_text(out.text)) { report(1006,"send failed"); break; }
                }
            }
            report(1000,"closed");
            finished=true;
        });
    }
    void push(Out out) { { std::lock_guard lock(mutex); if (!stopping) queue.push_back(std::move(out)); } cv.notify_one(); }
    ~Connection() {
        // Preserve a queued leave followed by close during orderly shutdown.
        { std::lock_guard lock(mutex); if(!stopping && !finished) queue.push_back({{},1000}); }
        cv.notify_one(); if(worker.joinable()) worker.join();
    }
};
Controller::Controller(util::Executor& e, net::IHttpClient& h, net::WebSocketClient::TransportFactory f,
                       std::vector<Server> servers, std::string name, std::optional<Discovery> discovery, std::shared_ptr<provider::Catalog> emby)
    : exec_(e),http_(h),factory_(std::move(f)),servers_(std::move(servers)),discovery_(std::move(discovery)),emby_(std::move(emby)),resolver_(std::make_shared<PlexResolver>(servers_)),
      party_(*this,{owp::valid_name(name)?std::move(name):"Webzy","Webzy/0.1"},this) {
    party_.on_attempt_result=[this](const std::string& e){error=e;};
    party_.on_event=[this](const owp::PartyEvent& e){
        if(e.type==owp::PartyEvent::Type::Error || e.type==owp::PartyEvent::Type::ResolveFailed) error=e.error.code.empty()?"Media lookup failed":e.error.code;
        if(e.type==owp::PartyEvent::Type::PlayBlocked) error="Playback was refused";
        if(e.type==owp::PartyEvent::Type::Ended){
            WLOG_I("watch together: session ended (reason %d)",static_cast<int>(e.reason));
            if(e.reason!=owp::EndReason::Left) error=e.error.code.empty()?"Room ended":e.error.code;
        }
    };
}
Controller::~Controller() {
    party_.leave();
    for(auto& [id,f]:searches_) *f=true;
    for(auto& [id,f]:directories_) *f=true;
    connections_.clear();
}
bool Controller::active() const { auto s=party_.connection(); return s==owp::ConnState::Connecting||s==owp::ConnState::Connected||s==owp::ConnState::Reconnecting; }
void Controller::tick(int dt) { now_+=std::max(0,dt); party_.advance(now_); std::erase_if(connections_,[](auto& p){return p.second->finished.load();}); }
const Copy* Controller::copy(const std::string& ref) const { auto it=copies_.find(ref); return it==copies_.end()?nullptr:&it->second; }
std::shared_ptr<plex::PlexServer> Controller::server(const std::string& id) const { for(auto& s:servers_) if(s.id==id)return s.client; return {}; }
int Controller::open(const std::string& url) {
    int id=++connection_seq_; auto tok=life_.token(); auto* ex=&exec_;
    net::WebSocketClient::Events ev;
    ev.on_open=[this,tok,ex,id]{ex->post_main([this,tok,id]{if(*tok)party_.on_open(id);});};
    ev.on_text=[this,tok,ex,id](const std::string& s){ex->post_main([this,tok,id,s]{if(*tok)party_.on_text(id,s);});};
    ev.on_close=[this,tok,ex,id](int code,const std::string&){ex->post_main([this,tok,id,code]{if(*tok){WLOG_I("watch together: connection %d closed (%d)",id,code);party_.on_closed(id,code);}});};
    if(factory_) connections_.emplace(id,std::make_unique<Connection>(factory_,std::move(ev),url));
    else ev.on_close(1006,"transport unavailable");
    return id;
}
void Controller::send(int id,const std::string& s){if(auto it=connections_.find(id);it!=connections_.end())it->second->push({s,0});}
void Controller::close(int id,int code){if(auto it=connections_.find(id);it!=connections_.end())it->second->push({{},code});}
double Controller::random(){return std::generate_canonical<double,32>(rng_);}
Controller::Flag Controller::new_flag(std::map<int,Flag>& m,int id){cancel_flag(m,id);return m[id]=std::make_shared<std::atomic<bool>>(false);}
void Controller::cancel_flag(std::map<int,Flag>& m,int id){if(auto i=m.find(id);i!=m.end()){*i->second=true;m.erase(i);}}
bool Controller::consume(std::map<int,Flag>& m,int id,const Flag& f){auto i=m.find(id);if(i==m.end()||i->second!=f||*f)return false;m.erase(i);return true;}
void Controller::cancel(int id){cancel_flag(searches_,id);}
void Controller::cancel_relay_list(int id){cancel_flag(directories_,id);}
void Controller::get_relay_list(int id){
    auto f=new_flag(directories_,id);auto* h=&http_;
    exec_.async<std::optional<std::string>>([h,f]()->std::optional<std::string>{net::HttpRequest r;r.url=std::string(owp::Party::kPublicRelaySource);r.timeout_ms=5000;r.cancelled=[f]{return f->load();};r.follow_redirects=false;r.max_body_bytes=65536;auto s=h->send(r);if(s.status==200&&s.error.empty()&&s.body.size()<=65536)return s.body;return {};},
      [this,id,f](auto body){if(consume(directories_,id,f))party_.on_relay_list(id,std::move(body));},life_);
}
void Controller::resolve(int id,const owp::Media& m){
    if(cache_epoch_!=party_.epoch()){copies_.clear();cache_epoch_=party_.epoch();}
    auto f=new_flag(searches_,id);auto servers=servers_;auto discovery=discovery_;auto emby=emby_;auto* h=&http_;
    struct Resolution { std::vector<Server> servers; util::Result<std::vector<Copy>> copies; };
    exec_.async<Resolution>([f,m,servers=std::move(servers),discovery,emby,h]() mutable -> Resolution {
        auto cancelled=[f]{return f->load();};
        bool discovery_failed=false;
        if(discovery && !discovery->profile_token.empty()) {
            plex::PlexTv tv(*h,discovery->identity);
            auto resources=tv.servers(discovery->profile_token,cancelled);
            if(resources){
                std::vector<Server> current;
                for(auto& r:*resources){
                    if(cancelled())return {{},util::Result<std::vector<Copy>>::fail("cancelled")};
                    // Only servers in the active profile's authenticated resource list may be used.
                    auto existing=std::find_if(servers.begin(),servers.end(),[&](auto& s){return s.id==r.client_identifier && s.client;});
                    if(existing!=servers.end()){current.push_back(*existing);continue;}
                    if(r.access_token.empty())r.access_token=discovery->profile_token;
                    auto url=plex::pick_connection(*h,discovery->identity,r,cancelled);
                    current.push_back({r.client_identifier,url?std::make_shared<plex::PlexServer>(*h,discovery->identity,*url,r.access_token,r.name,discovery->user_scope.empty()?provider::Scope{}:provider::Scope{provider::Kind::Plex,r.client_identifier,discovery->user_scope}):nullptr});
                }
                servers=std::move(current);
            }else discovery_failed=true;
        }
        using R=util::Result<std::vector<Copy>>;
        auto copies=PlexResolver(servers).resolve(m,cancelled);
        if(discovery_failed&&copies&&copies->empty())copies=R::fail("Plex server discovery failed");
        if(emby&&!cancelled()){
            auto other=resolve_emby(*emby,m,cancelled);
            if(other){
                if(copies)for(auto& copy:*other)copies->push_back(std::move(copy));
                else if(!other->empty())copies=std::move(other);
            }else if(copies&&copies->empty())copies=R::fail(other.error);
        }
        if(cancelled())copies=R::fail("cancelled");
        return {std::move(servers),std::move(copies)};
    },[this,id,f](Resolution result){
        if(!consume(searches_,id,f))return;
        if(!result.copies){party_.on_resolved(id,{});return;}
        servers_=std::move(result.servers);
        resolver_=std::make_shared<PlexResolver>(servers_);
        std::vector<owp::Candidate> candidates;
        std::optional<Copy> previous;
        if(party_.choice())if(auto c=copy(party_.choice()->ref))previous=*c;
        copies_.clear();
        if(previous)remember_copy(std::move(*previous));
        for(auto& c:*result.copies){auto ref=c.ref();candidates.push_back(c.candidate());copies_.try_emplace(std::move(ref),std::move(c));}
        party_.on_resolved(id,std::move(candidates));
    },life_);
}
void Controller::probe(int id,const owp::Candidate& c){
    auto f=new_flag(searches_,id);auto r=resolver_;auto p=copy(c.ref);std::optional<Copy> value;if(p)value=*p;
    exec_.async<std::optional<int64_t>>([r,f,value]{return value?(value->is_emby()?value->duration():r->probe(*value,[f]{return f->load();})):std::optional<int64_t>{};},[this,id,f](auto d){if(consume(searches_,id,f))party_.on_probed(id,d);},life_);
}
}
