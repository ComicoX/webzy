#include "screens/party_room.h"
#include "screens/screens.h"
#include "ui/widgets.h"
#include "owp/room_code.h"
#include <algorithm>
#include <cstdlib>
namespace screens {
using namespace ui;
namespace {
class PartyLibraryPicker final : public Screen {
public:
    using Screen::Screen;
    void on_enter() override {
        if(auto emby=ctx_.catalog(provider::Kind::Emby)){
            auto primary=ctx_.catalog();auto scope=primary?primary->scope():emby->scope();
            libs_={{"@merged-movies","Movies","movie",scope},{"@merged-shows","TV Shows","show",scope}};
            merged_=true;loading_=false;focus_=1;return;
        }
        auto srv=ctx_.server;if(!srv){loading_=false;error_="No connected libraries";return;}
        ctx_.exec.async<util::Result<std::vector<plex::Library>>>([srv]{return srv->libraries();},[this](auto r){
            loading_=false;if(!r){error_=r.error;return;}
            for(const auto& lib:*r)if(lib.type=="movie"||lib.type=="show")libs_.push_back(lib);
            if(!libs_.empty()&&focus_==0)focus_=1;
        },life_);
    }
    void on_key(Key k) override {
        if(k==Key::Back){ctx_.nav.pop();return;}
        if(k==Key::Up)focus_=std::max(0,focus_-1);
        if(k==Key::Down)focus_=std::min(static_cast<int>(libs_.size()),focus_+1);
        if(k==Key::Ok){
            if(!ctx_.watch||!ctx_.watch->active()||!ctx_.watch->party().is_host()){ctx_.nav.pop();return;}
            if(focus_==0)ctx_.nav.push(std::make_unique<SearchScreen>(ctx_));
            else if(focus_<=static_cast<int>(libs_.size()))ctx_.nav.push(std::make_unique<LibraryScreen>(ctx_,libs_[focus_-1],merged_));
        }
    }
    void focus_hit(int id) override {if(id>=0&&id<=static_cast<int>(libs_.size()))focus_=id;}
    void draw(IRenderer& r) override {
        draw_background(r);draw_header(r,"Choose something to watch","Watch Together");
        r.draw_text("Browse your movies and TV shows",kMargin,140,36,theme::kTextDim);
        int first=std::max(0,focus_-7);
        for(int i=first;i<=static_cast<int>(libs_.size())&&i<first+8;++i){
            Rect rc{kMargin,220+(i-first)*85,1100,72};draw_button(r,rc,i==0?"Search all libraries":libs_[i-1].title,focus_==i);add_hit(rc,i);
        }
        if(loading_||!error_.empty())r.draw_text(loading_?"Loading libraries...":error_,kMargin,960,28,theme::kTextDim,Align::Left,1700);
    }
private:
    int focus_=0;bool loading_=true,merged_=false;std::string error_;std::vector<plex::Library> libs_;
};
const char* connection_label(owp::ConnState s){switch(s){case owp::ConnState::Connecting:return "Connecting";case owp::ConnState::Connected:return "Connected";case owp::ConnState::Reconnecting:return "Reconnecting";case owp::ConnState::Ended:return "Room ended";default:return "Not connected";}}
const char* player_label(owp::PlayerState s){switch(s){case owp::PlayerState::Ready:return "Ready";case owp::PlayerState::Loading:return "Loading";case owp::PlayerState::Buffering:return "Buffering";default:return "Idle";}}
}
void PartyRoomScreen::on_enter(){
    relay_=ctx_.party_relay;
    auto emby=ctx_.catalog(provider::Kind::Emby);
    if(ctx_.watch&&!ctx_.watch->active()&&ctx_.watch->emby_catalog()!=emby)ctx_.watch.reset();
    if(!ctx_.watch&&!relay_.empty()&&owp::valid_relay_url(relay_)&&(ctx_.server||emby)&&ctx_.party_transport){
        std::vector<watch_together::Server> servers;
        std::optional<watch_together::Controller::Discovery> discovery;
        if(ctx_.server){servers.push_back({ctx_.auth.server_id,ctx_.server});if(!ctx_.settings.plex_local_only)discovery=watch_together::Controller::Discovery{ctx_.identity,ctx_.auth.token,ctx_.auth.scope().user};}
        ctx_.watch=std::make_unique<watch_together::Controller>(ctx_.exec,ctx_.http,ctx_.party_transport,std::move(servers),ctx_.server?ctx_.auth.profile_name:ctx_.emby_auth.user_name,std::move(discovery),std::move(emby));
    }
}
std::vector<PartyRoomScreen::Action> PartyRoomScreen::actions(){
    std::vector<Action> a;
    if(!ctx_.watch)return a;
    auto* w=ctx_.watch.get();auto* p=&w->party();
    auto command=[w](std::string e){w->error=std::move(e);};
    if(!w->active()){
        if(!relay_.empty()&&!owp::valid_relay_url(relay_)){w->error="Invalid custom relay: expected wss://.../v1/ws";return a;}
        a.push_back({"Create room",[this,p,command]{last_ref_.clear();last_epoch_=-1;command(p->create(relay_));}});
        a.push_back({"Join by code",[this]{last_ref_.clear();last_epoch_=-1;entering_=true;focus_=0;code_.clear();}});
        return a;
    }
    a.push_back({"Leave room",[this,w]{w->leave();last_ref_.clear();last_epoch_=-1;open_requested_=false;}});
    if(p->connection()!=owp::ConnState::Connected)return a;
    if(p->is_host()){
        a.push_back({"Browse movies & TV shows",[this]{ctx_.nav.push(std::make_unique<PartyLibraryPicker>(ctx_));}});
        a.push_back({p->room()->locked?"Unlock room":"Lock room",[p,command]{command(p->lock(!p->room()->locked));}});
        a.push_back({p->room()->everyone_controls?"Host controls":"Shared controls",[p,command]{command(p->set_control(!p->room()->everyone_controls));}});
        if(p->media())a.push_back({"Clear media",[p,command]{command(p->clear_media());}});
        a.push_back({"End room",[p,command]{command(p->end());}});
    }
    if(p->mismatch()){
        a.push_back({"Accept different duration",[this,p]{p->accept_mismatch();open_requested_=true;}});
        a.push_back({"Decline different duration",[p]{p->decline_mismatch();}});
    }
    if(p->media()&&!p->is_host())a.push_back({"Retry media matching",[this,p]{p->resolve_again();}});
    if(p->media())for(const auto& ranked:p->candidates()){
        auto c=w->copy(ranked.candidate.ref);if(!c)continue;
        auto label=std::string("Choose: ")+(c->is_emby()?"Emby · ":"Plex · ")+c->item.title+" / "+(c->version?"version "+std::to_string(*c->version+1):"original")+" ("+(ranked.delta_ms?std::to_string(*ranked.delta_ms)+" ms difference":"duration unknown")+")";
        a.push_back({label,[this,p,w,candidate=ranked.candidate]{
            choice_pending_=true;auto token=life_.token();
            p->choose(candidate,[this,w,token](bool ok){
                if(!*token)return;
                choice_pending_=false;
                if(ok){last_ref_.clear();last_epoch_=-1;open_requested_=true;}
                else w->error="Copy selection failed";
            });
        }});
    }
    if(ctx_.player.available()&&p->choice()&&w->copy(p->choice()->ref))a.push_back({"Open matched media",[this]{last_ref_.clear();last_epoch_=-1;open_requested_=true;}});
    if(p->is_host()&&p->room()) for(const auto& peer:p->room()->participants)if(peer.peer_id!=p->peer_id()){
        a.push_back({"Transfer host: "+peer.name,[p,command,id=peer.peer_id]{command(p->transfer_host(id));}});
        a.push_back({"Remove: "+peer.name,[p,command,id=peer.peer_id]{command(p->kick(id));}});
    }
    return a;
}
void PartyRoomScreen::update(int){
    if(!ctx_.watch)return;
    if(!ctx_.watch->active()){last_ref_.clear();last_epoch_=-1;open_requested_=false;choice_pending_=false;host_focus_set_=false;return;}
    auto& p=ctx_.watch->party();
    if(p.connection()==owp::ConnState::Connected&&p.is_host()&&!host_focus_set_){focus_=1;host_focus_set_=true;}
    if(!p.is_host())host_focus_set_=false;
    if(entering_||choice_pending_||!ctx_.player.available())return;
    if(p.connection()!=owp::ConnState::Connected||!p.choice()||!p.media())return;
    if(p.is_host()&&!open_requested_)return;
    auto ref=p.choice()->ref;
    if(ref==last_ref_&&last_epoch_==p.epoch())return;
    auto c=ctx_.watch->copy(ref);if(!c)return;
    last_ref_=ref;last_epoch_=p.epoch();open_requested_=false;
    if(c->is_emby()){
        auto catalog=ctx_.watch->emby_catalog();
        if(!ctx_.providers.current(catalog)||!catalog->owns(c->item.ref(),provider::Resource::Item)){ctx_.watch->error="Emby connection unavailable";return;}
        ctx_.nav.push(emby_player(ctx_,c->item.ref(),false,ref,p.room_position_ms().value_or(p.room()->position_ms)));return;
    }
    auto item=c->playback_item();auto srv=ctx_.watch->server(c->server_id);
    if(!item||!srv||item->parts.size()!=1){ctx_.watch->error="Matched copy is not a supported single-part file";return;}
    ctx_.nav.push(std::make_unique<PlayerScreen>(ctx_,*item,p.room_position_ms().value_or(p.room()->position_ms),srv,ref));
}
void PartyRoomScreen::on_key(Key k){
    if(k==Key::Back){
        if(entering_){entering_=false;focus_=0;}
        else {if(ctx_.watch&&ctx_.watch->active()&&!ctx_.watch->party().is_host())ctx_.watch->party().detach_player();ctx_.nav.pop();}
        return;
    }
    if(!ctx_.watch)return;
    if(entering_){
        int n=static_cast<int>(owp::kCodeAlphabet.size())+2;
        if(k==Key::Left)focus_=std::max(0,focus_-1);
        if(k==Key::Right)focus_=std::min(n-1,focus_+1);
        if(k==Key::Up)focus_=std::max(0,focus_-8);
        if(k==Key::Down)focus_=std::min(n-1,focus_+8);
        if(k==Key::Ok){if(focus_<n-2){if(code_.size()<6)code_+=owp::kCodeAlphabet[focus_];}else if(focus_==n-2){if(!code_.empty())code_.pop_back();}else if(code_.size()==6){ctx_.watch->error=ctx_.watch->party().join(relay_,code_);entering_=false;focus_=0;}}
        return;
    }
    auto a=actions();if(a.empty())return;focus_=std::clamp(focus_,0,static_cast<int>(a.size())-1);
    if(k==Key::Up)focus_=std::max(0,focus_-1);
    if(k==Key::Down)focus_=std::min(static_cast<int>(a.size())-1,focus_+1);
    if(k==Key::Ok)a[focus_].run();
}
void PartyRoomScreen::draw(IRenderer& r){
    draw_background(r);draw_header(r,"Watch Together",relay_.empty()?"Disabled":"Custom relay");
    if(!ctx_.watch){r.draw_text("Watch Together unavailable: no secure transport or connected server",kMargin,180,36,theme::kText);return;}
    if(entering_){
        r.draw_text("Room code: "+(code_.size()>3?code_.substr(0,3)+"-"+code_.substr(3):code_),kMargin,180,52,theme::kText);
        int n=static_cast<int>(owp::kCodeAlphabet.size());
        for(int i=0;i<n+2;++i){Rect rc{kMargin+(i%8)*200,300+(i/8)*110,184,94};std::string label=i<n?std::string(1,owp::kCodeAlphabet[i]):i==n?"Delete":"Join";draw_button(r,rc,label,focus_==i);add_hit(rc,i);}return;
    }
    r.fill_round_rect({55,125,945,800},24,theme::kPanel);
    auto& p=ctx_.watch->party();r.draw_text(connection_label(p.connection()),kMargin,145,38,theme::kText);
    if(p.room()){
        r.draw_text("Code: "+owp::format_code(p.code()).value_or(p.code()),kMargin,210,56,theme::kAccent);
        r.draw_text(p.media()?p.media()->title:p.is_host()?"Choose a movie or episode":"Waiting for the host to choose media",kMargin,290,32,theme::kText,Align::Left,900);
        std::string match;
        if(p.match())switch(p.match()->state){
            case owp::MatchState::Searching:match="Searching libraries...";break;
            case owp::MatchState::Matched:match="Matched";break;
            case owp::MatchState::Mismatched:match="Different duration";break;
            case owp::MatchState::Unavailable:match="No matching file";break;
        }
        if(p.mismatch()&&p.mismatch()->delta_ms)match+=" ("+std::to_string(*p.mismatch()->delta_ms)+" ms difference)";
        r.draw_text(match,kMargin,340,28,theme::kTextDim,Align::Left,900);
        r.draw_text((p.room()->everyone_controls?std::string("Shared controls"):"Host controls")+(p.room()->locked?" | Locked":" | Open"),kMargin,382,26,theme::kTextDim);
        r.draw_text("PARTICIPANTS  /  "+std::to_string(p.room()->participants.size()),kMargin,435,24,theme::kTextDim);
        int y=480;for(auto& peer:p.room()->participants){
            if(y>845)break;
            r.fill_round_rect({kMargin,y,875,60},12,theme::kPanelLight);
            r.fill_round_rect({kMargin+17,y+21,18,18},9,!peer.connected?theme::kRed:peer.player==owp::PlayerState::Ready?theme::kGreen:theme::kAccent);
            r.draw_text(peer.name+(peer.host?"  [Host]":""),kMargin+51,y+13,28,theme::kText,Align::Left,560);
            r.draw_text(peer.connected?player_label(peer.player):"Disconnected",kMargin+850,y+16,25,theme::kTextDim,Align::Right,230);
            y+=68;
        }
    }
    auto a=actions();if(!a.empty())focus_=std::clamp(focus_,0,static_cast<int>(a.size())-1);
    int first=std::max(0,focus_-7);for(int i=first;i<static_cast<int>(a.size())&&i<first+8;++i){Rect rc{1050,160+(i-first)*88,780,76};draw_button(r,rc,a[i].label,i==focus_);add_hit(rc,i);}
    if(!ctx_.watch->error.empty())r.draw_text(ctx_.watch->error,kMargin,975,30,theme::kAccent,Align::Left,1700);
    else r.draw_text("Back: return to browsing (room stays connected)",kMargin,975,26,theme::kTextDim);
}
}
