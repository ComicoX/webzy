#include "app/server_quality.h"
#include "app/quality_display.h"
#include "platform/portable.h"
#include <algorithm>
#include <ctime>
#include <cctype>
#include <set>

#include "screens/screens.h"
#include "app/home_shelves.h"
#ifdef WEBZY_TV_LAUNCHER
#include "app/launcher_management.h"
#include "app/launcher_bridge.h"
#endif
#include "ui/widgets.h"
#include "owp/relay_list.h"

namespace ui {
void SubtitleAppearance::draw(IRenderer& r,const app::PlaybackSettings& st,const std::function<void(Rect,int)>& hit)const{
    const auto s=webzy::normalize_subtitle_style(st.subtitle_style);
    const char* labels[]={"Text size","Font family","Font weight","Text color","Background color","Background opacity","Outline thickness","Shadow","Position","Vertical offset","Original ASS / SSA styling"};
    const char* fonts[]={"Default sans","Serif","Monospace"};
    const char* colors[]={"White","Yellow","Cyan","Green","Black"};
    const char* backgrounds[]={"Black","Slate","White"};
    const char* positions[]={"Bottom","Middle","Top"};
    std::string values[]={std::to_string(st.subtitle_size)+"%",fonts[s.font],s.bold?"Bold":"Regular",colors[s.color],backgrounds[s.background],std::to_string(s.opacity)+"%",s.outline?std::to_string(s.outline):"Off",s.shadow?std::to_string(s.shadow):"Off",positions[s.position],s.position==1?"Not used":std::to_string(s.offset)+"%",s.respect_ass?"Respect original":"Use custom text"};
    r.fill_rect({0,0,kScreenW,kScreenH},{0,0,0,210});
    r.fill_round_rect({80,60,1760,960},24,theme::kPanel);
    r.draw_text("Subtitle appearance",120,89,44,theme::kText);
    r.draw_text("Changes are saved automatically",120,145,27,theme::kTextDim);
    for(int i=0;i<11;++i){
        Rect row{120,205+i*65,770,58};const bool foc=focus_==i;
        r.fill_round_rect(row,10,foc?theme::kPanelLight:theme::kPanel);
        if(foc)r.fill_round_rect({row.x,row.y+7,5,row.h-14},2,theme::kAccent);
        r.draw_text(labels[i],row.x+20,row.y+12,27,theme::kText,Align::Left,385);
        r.draw_text(values[i],row.x+row.w-57,row.y+13,26,foc?theme::kAccent:theme::kText,Align::Right,300);
        const Rect minus{row.x+390,row.y+5,45,48},plus{row.x+row.w-48,row.y+5,45,48};
        r.draw_text("‹",minus.x+22,minus.y+3,34,theme::kTextDim,Align::Center);
        r.draw_text("›",plus.x+22,plus.y+3,34,theme::kTextDim,Align::Center);
        hit(row,Hit+i*3);hit(minus,Hit+i*3+1);hit(plus,Hit+i*3+2);
    }
    r.draw_text("Preview",930,205,32,theme::kText);
    const Rect sample{930,258,870,490};
    r.fill_gradient(sample,{36,54,76,255},{166,145,111,255});
    r.fill_round_rect({1550,305,110,110},55,{220,199,148,255});
    r.fill_rect({sample.x,sample.y+320,sample.w,170},{35,54,58,255});
    r.fill_gradient({sample.x,sample.y+290,sample.w,100},{74,93,90,255},{35,54,58,255});
    draw_styled_subtitle(r,"This is a subtitle preview.\nChoose an appearance that suits you.",s,st.subtitle_size,{sample.x+18,sample.y+12,sample.w-36,sample.h-24});
    r.draw_text("Local text subtitles",930,776,28,theme::kText);
    int y=816;for(const auto& line:wrap_text(r,"Bitmap and server-burned subtitles cannot be restyled locally. Original ASS / SSA styles are preserved unless you choose custom text. Fonts and effects depend on the playback backend.",25,850,4)){r.draw_text(line,930,y,25,theme::kTextDim);y+=32;}
    Rect reset{120,940,365,54},done{505,940,385,54};
    draw_button(r,reset,"Reset defaults",focus_==11);hit(reset,Hit+33);
    draw_button(r,done,"Done",focus_==12);hit(done,Hit+36);
}
} // namespace ui

namespace screens {
using namespace ui;

namespace {
constexpr const char* source_options[]={"Ask","Plex","Emby","Best available"};
constexpr const char* skip_options[]={"Off","Manual","Automatic","Auto except season premieres"};
constexpr int clock_formats[]={0,12,24};
constexpr const char* clock_labels[]={"Off","12-hour","24-hour"};
constexpr const char* home_row_labels[]={"1 row · With preview","2 rows · With preview","3 rows · No preview"};
int home_row_index(int rows){return std::clamp(rows,1,3)-1;}
int clock_index(int format){return format==0?0:format==12?1:2;}
constexpr int screensaver_options[]={0,1,3,5,10,15};
constexpr const char* screensaver_labels[]={"Off","1 minute","3 minutes","5 minutes","10 minutes","15 minutes"};
int screensaver_index(int minutes){for(int i=0;i<6;++i)if(screensaver_options[i]==minutes)return i;return 3;}
constexpr int countdown_options[]={0,5,10,15,30};
constexpr const char* countdown_labels[]={"Instant","5 seconds","10 seconds","15 seconds","30 seconds"};
int countdown_index(int seconds){for(int i=0;i<5;++i)if(countdown_options[i]==seconds)return i;return 2;}
constexpr int boost_options[]={100,125,150,175,200,250,300,350,400};
constexpr int boost_count=sizeof(boost_options)/sizeof(boost_options[0]);
int boost_index(int n){int best=0;for(int i=1;i<boost_count;++i)if(std::abs(boost_options[i]-n)<std::abs(boost_options[best]-n))best=i;return best;}
size_t lang_index(const std::string& code) {
    const auto& l = app::language_options();
    for (size_t i = 0; i < l.size(); ++i) if (code == l[i].code) return i;
    return 0;
}
}  // namespace

namespace {
class HomeShelvesEditor final : public Screen {
    struct Entry {std::string key,title,category;bool shown=false;};
    std::vector<Entry> rows_;
    app::PlaybackSettings draft_;
    std::shared_ptr<provider::Catalog> plex_,emby_;
    std::string profile_;
    int row_=0,action_=0,first_=0;
    bool loading_=true,partial_=false,edited_=false;
    std::string notice_;
    bool current()const{return plex_==ctx_.catalog()&&emby_==ctx_.catalog(provider::Kind::Emby)&&profile_==ctx_.settings_profile;}
    void add(std::string key,std::string title,std::string category){
        if(key.empty()||rows_.size()>=512||std::any_of(rows_.begin(),rows_.end(),[&](const auto& r){return r.key==key;}))return;
        const bool shown=app::home::visible(draft_,key);rows_.push_back({std::move(key),std::move(title),std::move(category),shown});
    }
    void apply(){
        if(!current()){ctx_.nav.pop();return;}
        auto& settings=ctx_.settings;
        // Retain unavailable seasonal shelves and other server scopes. Only edit known entries.
        if(!edited_){ctx_.nav.pop();return;}
        const auto saved=settings.home_shelf_order;
        std::vector<std::string> order;
        for(const auto& row:rows_){
            if(app::home::custom(row.key)&&!row.shown&&!app::home::contains(saved,row.key))continue;
            app::home::set_visible(settings,row.key,row.shown);order.push_back(row.key);
        }
        settings.home_shelf_order=app::home::merge_order(saved,order);
        if (ctx_.save_settings()) ctx_.nav.pop();
    }
    void activate(){
        notice_.clear();
        if(row_==int(rows_.size())){if(action_==0)apply();else if(action_==1)ctx_.nav.pop();else {edited_=true;for(auto& r:rows_)r.shown=!app::home::custom(r.key);std::stable_partition(rows_.begin(),rows_.end(),[](const auto& r){return !app::home::custom(r.key);});}return;}
        if(row_<0||row_>=int(rows_.size()))return;
        if(action_==0){
            if(!rows_[row_].shown&&app::home::custom(rows_[row_].key)&&std::count_if(rows_.begin(),rows_.end(),[](const auto& r){return r.shown&&app::home::custom(r.key);})>=32){notice_="Up to 32 library and collection shelves can be visible.";return;}
            rows_[row_].shown=!rows_[row_].shown;edited_=true;
        }
        else {int next=row_+(action_==1?-1:1);if(next>=0&&next<int(rows_.size())){std::swap(rows_[row_],rows_[next]);row_=next;edited_=true;}}
    }
public:
    using Screen::Screen;
    void on_enter()override{
        draft_=ctx_.settings;profile_=ctx_.settings_profile;plex_=ctx_.catalog();emby_=ctx_.catalog(provider::Kind::Emby);
        for(const auto& [key,title]:ctx_.home_shelves)add(key,title,"Recommendation");
        std::stable_sort(rows_.begin(),rows_.end(),[&](const auto& a,const auto& b){return app::home::rank(draft_,a.key)<app::home::rank(draft_,b.key);});
        auto p=plex_,e=emby_;
        using Choices=std::pair<std::vector<Entry>,bool>;
        ctx_.exec.async<Choices>([p,e]{
            Choices result;auto& out=result.first;
            const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(25);
            auto stopped=[deadline]{return std::chrono::steady_clock::now()>=deadline;};
            for(const auto& cat:{p,e}){
                if(!cat)continue;
                auto libs=cat->libraries();if(!libs){result.second=true;continue;}
                int scanned=0;
                for(const auto& lib:*libs){
                    if(lib.type!="movie"&&lib.type!="show"&&lib.type!="mixed")continue;
                    if(scanned++>=32||stopped()||out.size()>=256){result.second=true;break;}
                    out.push_back({app::home::custom_key(lib.ref(),false),lib.title,cat->scope().kind==provider::Kind::Plex?"Plex library":"Emby library",false});
                    if(!cat->supports(provider::Capability::Collections))continue;
                    util::Result<std::vector<plex::MediaItem>> collections;
                    if(auto srv=std::dynamic_pointer_cast<plex::PlexServer>(cat))collections=srv->group_items(plex::PlexServer::Group::Collections,lib.id,stopped);
                    else collections=emby::browse(*cat,emby::Browse::Collections,lib.id,stopped);
                    if(!collections){result.second=true;continue;}
                    for(const auto& item:*collections){if(out.size()>=256){result.second=true;break;}if(item.type=="collection"&&item.source==cat->scope())out.push_back({app::home::custom_key(item.ref(),true),item.pretty_title(),cat->scope().kind==provider::Kind::Plex?"Plex collection":"Emby collection",false});}
                }
            }return result;
        },[this](auto result){
            if(!current())return;
            loading_=false;partial_=result.second;const bool footer=row_==int(rows_.size());
            // Include rows received while the editor was loading, without changing existing draft choices.
            for(const auto& [key,title]:ctx_.home_shelves)add(key,title,"Recommendation");
            for(auto& row:result.first)add(std::move(row.key),std::move(row.title),std::move(row.category));
            if(!edited_){
                const auto selected=footer||rows_.empty()?std::string{}:rows_[row_].key;
                std::stable_sort(rows_.begin(),rows_.end(),[&](const auto& a,const auto& b){return app::home::rank(draft_,a.key)<app::home::rank(draft_,b.key);});
                if(!selected.empty())for(size_t i=0;i<rows_.size();++i)if(rows_[i].key==selected){row_=int(i);break;}
            }
            if(footer)row_=int(rows_.size());
        },life_);
    }
    void on_key(Key k)override{
        if(!current()||k==Key::Back){ctx_.nav.pop();return;}
        if(k==Key::Green){apply();return;}
        if(k==Key::Up)row_=std::max(0,row_-1);
        else if(k==Key::Down)row_=std::min(int(rows_.size()),row_+1);
        else if(k==Key::Left)action_=std::max(0,action_-1);
        else if(k==Key::Right)action_=std::min(2,action_+1);
        else if(k==Key::Ok)activate();
        if(row_<int(rows_.size())){
            if(action_==1&&row_==0)action_=rows_.size()>1&&k==Key::Right?2:0;
            if(action_==2&&row_+1==int(rows_.size()))action_=row_>0?1:0;
        }
    }
    void focus_hit(int id)override{if(id>=0&&id<3*(int(rows_.size())+1)){row_=id/3;action_=id%3;}}
    void draw(IRenderer& r)override{
        r.fill_rect({0,0,kScreenW,kScreenH},theme::kBg);
        r.draw_text("Home shelves",90,64,48,theme::kText);
        r.draw_text("Choose what appears on Home and arrange it in your preferred order.",90,130,27,theme::kTextDim);
        r.draw_text("Continue Watching stays at the top. New recommendation shelves appear automatically.",90,174,25,theme::kTextDim);
        const int shown=int(std::count_if(rows_.begin(),rows_.end(),[](const auto& row){return row.shown;}));
        std::string count=std::to_string(shown);count+=" visible shelves";r.draw_text(count,90,232,26,theme::kAccent);
        r.draw_text("Visibility",1255,232,25,theme::kTextDim,Align::Center);r.draw_text("Order",1630,232,25,theme::kTextDim,Align::Center);
        constexpr int page=7;first_=std::clamp(first_,0,std::max(0,int(rows_.size())-page));if(row_<first_)first_=row_;if(row_<int(rows_.size())&&row_>=first_+page)first_=row_-page+1;
        for(int i=first_;i<int(rows_.size())&&i<first_+page;++i){const auto& entry=rows_[i];const int y=276+(i-first_)*87;const bool focus=row_==i;
            r.fill_round_rect({90,y,1740,78},12,focus?theme::kPanelLight:theme::kPanel);
            if(focus)r.fill_round_rect({90,y+8,5,62},2,theme::kAccent);
            r.draw_text(std::to_string(i+1),122,y+24,25,theme::kTextDim);
            r.draw_text(entry.title,190,y+7,30,entry.shown?theme::kText:theme::kTextDim,Align::Left,880);
            r.draw_text(entry.category,190,y+45,21,theme::kTextDim,Align::Left,880);
            const Rect toggle{1140,y+10,230,58},up{1510,y+10,115,58},down{1640,y+10,115,58};
            if(focus&&action_==0)draw_button(r,toggle,entry.shown?"Visible":"Hidden",true);
            else {r.fill_round_rect({toggle.x+14,y+33,12,12},6,entry.shown?theme::kGreen:theme::kTextDim);r.draw_text(entry.shown?"Visible":"Hidden",toggle.x+43,y+23,26,entry.shown?theme::kText:theme::kTextDim);}
            if(i>0){if(focus&&action_==1)draw_button(r,up,"Up",true);else r.draw_text("Up",up.x+up.w/2,y+23,26,theme::kTextDim,Align::Center);}
            if(i+1<int(rows_.size())){if(focus&&action_==2)draw_button(r,down,"Down",true);else r.draw_text("Down",down.x+down.w/2,y+23,26,theme::kTextDim,Align::Center);}
            add_hit({90,y,1040,78},i*3);add_hit(toggle,i*3);if(i>0)add_hit(up,i*3+1);if(i+1<int(rows_.size()))add_hit(down,i*3+2);
        }
        if(rows_.size()>page){const int track=page*87-9;const int thumb=std::max(30,track*page/int(rows_.size()));r.fill_round_rect({1850,276,5,track},2,theme::kPanelLight);r.fill_round_rect({1850,276+(track-thumb)*first_/int(rows_.size()-page),5,thumb},2,theme::kTextDim);}
        if(rows_.empty())r.draw_text(loading_?"Loading shelves…":"No shelves available",960,470,34,theme::kTextDim,Align::Center);
        r.draw_text(!notice_.empty()?notice_:loading_?"Loading libraries and collections…":partial_?"Some libraries or collections could not be loaded.":"OK toggles visibility or moves a shelf. Green applies changes.",90,906,24,theme::kTextDim);
        const char* labels[]={"Apply","Cancel","Restore visibility"};for(int i=0;i<3;++i){Rect rc{90+585*i,954,565,70};draw_button(r,rc,labels[i],row_==int(rows_.size())&&action_==i);add_hit(rc,int(rows_.size())*3+i);}
    }
};
} // namespace

void NetworkTestScreen::on_enter(){
    for(auto kind:{provider::Kind::Plex,provider::Kind::Emby})if(auto c=ctx_.catalog(kind))servers_.push_back(std::move(c));
    results_.resize(servers_.size());tested_.resize(servers_.size());
}
void NetworkTestScreen::focus_hit(int id){if(id>=0&&id<static_cast<int>(servers_.size()))focus_=id;}
void NetworkTestScreen::start_test(){
    if(running_>=0||focus_<0||focus_>=static_cast<int>(servers_.size()))return;
    auto server=servers_[focus_];if(!ctx_.providers.current(server))return;
    if(ctx_.watch&&ctx_.watch->active())return;
    running_=focus_;cancel_=std::make_shared<std::atomic_bool>(false);auto cancel=cancel_;const int index=running_;
    ctx_.exec.async<net::ConnectionSpeed>([server,cancel]{
        const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(35);
        auto result=server->test_connection([cancel,deadline]{return cancel->load()||std::chrono::steady_clock::now()>=deadline;});
        if(!cancel->load()&&std::chrono::steady_clock::now()>=deadline)return net::ConnectionSpeed{0,"Connection test timed out"};
        return result;
    },[this,server,cancel,index](auto result){
        if(cancel->load()||running_!=index)return;
        running_=-1;if(!ctx_.providers.current(server))return;
        results_[index]=std::move(result);tested_[index]=true;ctx_.connection_measurements.record(server,results_[index]);
    },life_);
}
void NetworkTestScreen::on_key(Key k){
    if(k==Key::Back){if(cancel_)cancel_->store(true);ctx_.nav.pop();return;}
    if(running_>=0||servers_.empty())return;
    if(k==Key::Up||k==Key::Left)focus_=std::max(0,focus_-1);
    else if(k==Key::Down||k==Key::Right)focus_=std::min(static_cast<int>(servers_.size())-1,focus_+1);
    else if(k==Key::Ok)start_test();
}
void NetworkTestScreen::draw(IRenderer& r){
    draw_background(r);draw_header(r,"Network speed test","Server connection");
    r.draw_text("Measure the connection to your media server.",kMargin,145,36,theme::kText);
    r.draw_text("Measures about five seconds of original-file transfer (up to 512 MiB).",kMargin,200,28,theme::kTextDim,Align::Left,1760);
    if(servers_.empty()){r.draw_text("No connected media server",kMargin,320,32,theme::kTextDim);return;}
    const bool room=ctx_.watch&&ctx_.watch->active();
    for(int i=0;i<static_cast<int>(servers_.size());++i){
        const auto& server=servers_[i];const bool active=ctx_.providers.current(server);
        Rect rc{kMargin,280+i*290,kScreenW-2*kMargin,260};const bool focus=focus_==i;
        r.fill_round_rect(rc,20,focus?theme::kPanelLight:theme::kPanel);
        const std::string provider=server->scope().kind==provider::Kind::Plex?"Plex":"Emby";
        r.draw_text(provider+(server->name().empty()?"":" · "+server->name()),rc.x+30,rc.y+26,34,theme::kText,Align::Left,rc.w-480);
        const auto recent=ctx_.connection_measurements.recent(server);
        if(running_==i)r.draw_text("Testing connection...",rc.x+30,rc.y+85,40,theme::kAccent);
        else if(!active)r.draw_text("Connection changed. Reopen this screen.",rc.x+30,rc.y+90,30,theme::kTextDim);
        else if(tested_[i]&&!results_[i].valid())r.draw_text(results_[i].error,rc.x+30,rc.y+88,30,theme::kTextDim,Align::Left,rc.w-80);
        else if(recent||(tested_[i]&&results_[i].valid())){
            const double speed=recent?*recent:results_[i].mbps;
            r.draw_text(net::speed_label(speed),rc.x+30,rc.y+78,50,theme::kText);
            const int quality=app::quality_for_speed(speed);
            r.draw_text(app::original_quality_headroom(speed)?"Suggested: Original (Direct Play) · depends on source bitrate":quality?"Suggested maximum: "+std::string(app::quality_options()[quality].label):"Below the suggested bandwidth for the lowest quality",rc.x+30,rc.y+156,28,theme::kTextDim,Align::Left,rc.w-80);
        }else r.draw_text("Not tested",rc.x+30,rc.y+90,32,theme::kTextDim);
        Rect button{rc.x+rc.w-320,rc.y+26,290,70};
        draw_button(r,button,running_==i?"Testing...":room?"In a room":!active?"Unavailable":recent||tested_[i]?"Test again":"Run test",focus&&running_<0&&active&&!room);
        if(active&&!room&&running_<0)add_hit(rc,i);
    }
    r.draw_text(room?"Leave Watch Together before running a speed test.":"Estimated server throughput, not a guarantee of streaming quality.",kMargin,880,26,theme::kTextDim,Align::Left,1760);
    r.draw_text("Back: "+std::string(running_>=0?"cancel test and return":"return to Settings"),kMargin,947,26,theme::kTextDim);
}

void ServerManagementScreen::on_enter(){
    if(!ctx_.settings_admin()){ctx_.nav.pop();return;}
    plex_servers_.clear();quality_target_.reset();error_.clear();first_=focus_=0;
    if(ctx_.auth.token.empty()||ctx_.standalone_emby())return;
    auto* http=&ctx_.http;auto id=ctx_.identity;auto auth=ctx_.auth;loading_=true;
    ctx_.exec.async<util::Result<std::vector<plex::ServerInfo>>>([http,id,auth]{return plex::PlexTv(*http,id).servers(auth.token);},[this,auth](auto result){
        loading_=false;if(ctx_.auth.token!=auth.token||ctx_.auth.profile_uuid!=auth.profile_uuid||!ctx_.settings_admin())return;
        if(result){std::set<std::string> seen;for(auto& server:*result){if(server.client_identifier.empty()||!seen.insert(server.client_identifier).second)continue;plex_servers_.push_back(std::move(server));if(plex_servers_.size()>=24)break;}}
        else error_="Could not load Plex servers.";
        if(auth.known_server&&std::none_of(plex_servers_.begin(),plex_servers_.end(),[&](const auto& server){return server.client_identifier==auth.server_id;}))plex_servers_.insert(plex_servers_.begin(),*auth.known_server);
        for(int i=0;i<int(plex_servers_.size());++i)if(plex_servers_[i].client_identifier==auth.server_id){focus_=i;break;}
        first_=std::max(0,focus_-6);
    },life_);
}
void ServerManagementScreen::switch_plex(){
    if(switching_||loading_||focus_<0||focus_>=int(plex_servers_.size())||!ctx_.settings_admin()||ctx_.standalone_emby()||ctx_.auth.token.empty())return;
    if(ctx_.watch&&ctx_.watch->active()){error_="Leave Watch Together before changing servers.";return;}
    auto target=plex_servers_[focus_];auto old=ctx_.server;auto auth=ctx_.auth;auto* http=&ctx_.http;auto id=ctx_.identity;auto discover=ctx_.lan_discovery;bool local=ctx_.settings.plex_local_only;
    auto manual=target.client_identifier==auth.server_id?auth.manual_endpoint:std::string{};
    switching_=true;error_.clear();
    ctx_.exec.async<util::Result<plex::ConnectedPms>>([http,id,auth,target,discover,local,manual]{return plex::connect_pms(*http,id,auth.token,target.client_identifier,target,manual,local,discover,nullptr,true);},[this,old,auth,target](auto result){
        switching_=false;
        if(ctx_.server!=old||ctx_.auth.token!=auth.token||ctx_.auth.profile_uuid!=auth.profile_uuid||ctx_.auth.account_scope!=auth.account_scope||!ctx_.settings_admin()||(ctx_.watch&&ctx_.watch->active()))return;
        if(!result||result->server.client_identifier!=target.client_identifier){error_="Could not connect to the selected Plex server.";return;}
        const auto& connected=*result;auto next=ctx_.auth;
        if(next.server_id!=connected.server.client_identifier)next.forget_server();
        next.server_id=connected.server.client_identifier;next.server_pinned=true;next.known_server=connected.server;
        auto server=std::make_shared<plex::PlexServer>(ctx_.http,ctx_.identity,connected.route.uri,connected.server.access_token,connected.server.name,next.scope());
        server->seed_libraries(connected.libraries);
        auto previous=ctx_.auth;ctx_.auth=std::move(next);
        if(!ctx_.bind_plex(server)){ctx_.auth=std::move(previous);error_="Could not connect to the selected Plex server.";return;}
        ctx_.plex_route=connected.route.relay?"Relay":connected.route.local?"Local":"Remote direct";
        ctx_.watch.reset();ctx_.images.prefetch_disk({});ctx_.storage.remove("glasshouse-home.json");ctx_.connection_measurements.clear();ctx_.home_shelves.clear();ctx_.save_auth();
        ctx_.nav.reset(std::make_unique<HomeScreen>(ctx_));
    },life_);
}
std::shared_ptr<provider::Catalog> ServerManagementScreen::quality_catalog(int row) const {
    int index=row-int(plex_servers_.size())-1;
    if(index<0)return {};
    if(ctx_.server){if(index==0)return ctx_.server;--index;}
    return index==0?ctx_.catalog(provider::Kind::Emby):nullptr;
}
void ServerManagementScreen::focus_hit(int id){
    if(loading_||switching_)return;
    if(quality_target_){if(id>=100&&id<100+int(app::quality_options().size())+1)quality_focus_=id-100;return;}
    if(id>=0&&id<count())focus_=id;
}
void ServerManagementScreen::on_key(Key k){
    if(quality_target_){
        if(k==Key::Back||!ctx_.providers.current(quality_target_)){quality_target_.reset();return;}
        if(k==Key::Up)quality_focus_=std::max(0,quality_focus_-1);
        if(k==Key::Down)quality_focus_=std::min(int(app::quality_options().size()),quality_focus_+1);
        if(k==Key::Ok){if(!app::save_server_quality(ctx_.storage,quality_target_->scope(),quality_focus_?app::quality_display_order()[quality_focus_-1]:-1))error_="Could not save quality preference";quality_target_.reset();}
        return;
    }
    if(switching_)return;
    if(k==Key::Back){ctx_.nav.pop();return;}
    if(loading_)return;
    if(k==Key::Up)focus_=std::max(0,focus_-1);
    if(k==Key::Down)focus_=std::min(count()-1,focus_+1);
    first_=std::clamp(first_,std::max(0,focus_-6),focus_);
    if(k!=Key::Ok)return;
    if(ctx_.watch&&ctx_.watch->active()){error_="Leave Watch Together before changing servers.";return;}
    if(focus_<int(plex_servers_.size())){switch_plex();return;}
    if(auto target=quality_catalog(focus_)){quality_target_=target;const int q=app::server_quality(ctx_.storage,target->scope());quality_focus_=q<0?0:app::quality_display_position(q)+1;return;}
    if(ctx_.auth.token.empty()||ctx_.standalone_emby())ctx_.nav.push(std::make_unique<ProfileMatchScreen>(ctx_,false));
    else if(ctx_.emby_profiles.entries.empty())ctx_.nav.push(std::make_unique<EmbyAccountScreen>(ctx_,false,false,true,false,false,true));
    else ctx_.nav.push(std::make_unique<ProfileMatchScreen>(ctx_,false));
}
void ServerManagementScreen::draw(IRenderer& r){
    draw_background(r);draw_header(r,"Media servers");
    if(quality_target_){
        r.draw_text(quality_target_->name()+" · Video quality",270,150,34,theme::kText,Align::Left,1380);
        const int start=std::max(0,quality_focus_-6);
        for(int i=start;i<std::min(start+7,int(app::quality_options().size())+1);++i){
            Rect rc{270,224+(i-start)*92,1380,80};r.fill_round_rect(rc,12,i==quality_focus_?theme::kAccent:theme::kPanelLight);
            r.draw_text(i?app::quality_options()[app::quality_display_order()[i-1]].label:"Use default",rc.x+26,rc.y+22,30,i==quality_focus_?theme::kAccentText:theme::kText,Align::Left,1300);add_hit(rc,100+i);
        }return;
    }
    const std::string current_emby=ctx_.emby_auth.valid()?ctx_.emby_auth.server_name+" · "+ctx_.emby_auth.user_name:"Not signed in";
    r.draw_text("Choose your active Plex server and manage your Emby connections.",kMargin,145,30,theme::kTextDim,Align::Left,1760);
    if(loading_||switching_){r.draw_text(loading_?"Loading servers...":"Connecting...",960,475,42,theme::kText,Align::Center);return;}
    for(int i=first_;i<std::min(first_+7,count());++i){
        const Rect rc{270,224+(i-first_)*92,1380,80};const bool active=i<int(plex_servers_.size())&&ctx_.server&&plex_servers_[i].client_identifier==ctx_.auth.server_id;
        const auto target=quality_catalog(i);
        const auto text=target?target->name()+" · Video quality":i<int(plex_servers_.size())?"Plex · "+plex_servers_[i].name:std::string("Manage Emby servers and users");
        r.fill_round_rect(rc,12,focus_==i?theme::kAccent:theme::kPanelLight);
        r.draw_text(text,rc.x+26,rc.y+22,30,focus_==i?theme::kAccentText:theme::kText,Align::Left,880);if(active)r.draw_text("Connected",rc.x+rc.w-30,rc.y+25,24,focus_==i?theme::kAccentText:theme::kGreen,Align::Right);
        if(target){const int q=app::server_quality(ctx_.storage,target->scope());r.draw_text(q<0?"Use default":app::quality_options()[q].label,rc.x+rc.w-30,rc.y+25,24,focus_==i?theme::kAccentText:theme::kTextDim,Align::Right,410);}
        if(i==int(plex_servers_.size()))r.draw_text(current_emby,rc.x+rc.w-30,rc.y+25,24,focus_==i?theme::kAccentText:theme::kTextDim,Align::Right,410);
        add_hit(rc,i);
    }
    if(!error_.empty())r.draw_text(error_,960,935,28,theme::kAccent,Align::Center,1700);
}

void SettingsScreen::reconnect(){
    if(ctx_.watch&&ctx_.watch->active())return;
    ctx_.watch.reset();ctx_.nav.reset(std::make_unique<BootScreen>(ctx_));
}
void SettingsScreen::change(int dir) {
    const auto visible=group_rows();if(std::find(visible.begin(),visible.end(),row_)==visible.end())return;
    auto& st = ctx_.settings;
    if((row_>=arr_first_row()&&row_<arr_first_row()+4)||(row_>=seerr_first_row()&&row_<seerr_first_row()+2)){
        if(!ctx_.settings_admin()||ctx_.selected_settings_profile().empty())return;
        arr_edit_=row_>=seerr_first_row()?4+row_-seerr_first_row():row_-arr_first_row();editing_pms_=false;editing_relay_=true;
        const auto& c=arr_connections_[arr_edit_/2];relay_edit_=arr_edit_%2?c.key:c.url;
        relay_replace_=!relay_edit_.empty();relay_cursor_=relay_edit_.size();relay_shift_=false;relay_input_rejected_=false;relay_key_=relay_keyboard_visible()?10:45;relay_error_.clear();return;
    }
    arr_edit_=-1;
    if(row_==advanced_statistics_row()){st.advanced_playback_statistics=!st.advanced_playback_statistics;ctx_.save_settings();return;}
    if(row_==playback_bookmarks_row()){st.playback_bookmarks=!st.playback_bookmarks;ctx_.save_settings();return;}
    if(row_==clock_format_row()){language_choice_=clock_index(st.clock_format);return;}
    if(row_==screensaver_row()){language_choice_=screensaver_index(st.screensaver_minutes);return;}
    if(row_==arr_hide_completed_row()){if(ctx_.settings_admin()){st.hide_completed_arr=!st.hide_completed_arr;ctx_.save_settings();}return;}
    if(row_==picture_mode_row()){language_choice_=st.picture_mode;return;}
    if(row_==audio_delay_row()){language_choice_=(st.audio_delay_ms+2000)/50;return;}
    if(row_==night_mode_row()){st.night_mode=!st.night_mode;ctx_.save_settings();return;}
    if(row_==media_servers_row()){ctx_.nav.push(std::make_unique<ServerManagementScreen>(ctx_));return;}
    if(row_==emby_preferences_row()){st.emby_account_preferences=!st.emby_account_preferences;ctx_.save_settings();return;}
    if(row_==forced_subtitles_row()){st.forced_subtitles=!st.forced_subtitles;ctx_.save_settings();return;}
    if(row_==network_row()){ctx_.nav.push(std::make_unique<NetworkTestScreen>(ctx_));return;}
#ifdef WEBZY_TV_LAUNCHER
    if(row_==launcher_row()){if(ctx_.launcher_bridge&&ctx_.settings_admin())ctx_.nav.push(std::make_unique<LauncherSettingsScreen>(ctx_));return;}
#endif
    if(row_==reset_row()){if(ctx_.settings_admin()&&!ctx_.update_install_submitted)reset_choice_=0;return;}
    if(row_==live_quality_row()){language_choice_=st.live_quality<0?0:app::quality_display_position(st.live_quality)+1;return;}
    if(row_==ask_profile_row()){st.ask_profile_at_launch=!st.ask_profile_at_launch;ctx_.save_settings();return;}
    if(row_==marker_row()+19){language_choice_=st.shared_content_preference;return;}
    if(row_==marker_row()+18){ctx_.toggle_emby_insecure();return;}
    if(row_==marker_row()+17){if(ctx_.emby_profiles.entries.empty()&&!ctx_.auth.token.empty())ctx_.nav.push(std::make_unique<EmbyAccountScreen>(ctx_,false,false,true,false,false,true));else if(ctx_.auth.token.empty())ctx_.nav.push(std::make_unique<EmbyAccountScreen>(ctx_,true,false,false,false,true));else ctx_.nav.push(std::make_unique<ProfileMatchScreen>(ctx_,false));return;}
    if(row_==marker_row()+14){
        if(!ctx_.auth.known_server||(ctx_.watch&&ctx_.watch->active()))return;
        editing_pms_=true;editing_relay_=true;relay_edit_=ctx_.auth.manual_endpoint;relay_replace_=!relay_edit_.empty();relay_cursor_=relay_edit_.size();relay_shift_=false;relay_input_rejected_=false;relay_key_=relay_keyboard_visible()?10:45;relay_error_.clear();return;
    }
    if(row_==marker_row()+15){if(ctx_.watch&&ctx_.watch->active())return;st.plex_local_only=!st.plex_local_only;if(ctx_.save_settings())reconnect();return;}
    if(row_==marker_row()+16){reconnect();return;}
    if(row_==this->marker_row()+13){subtitle_appearance_.open();return;}
    const int marker_row=relay_row()+14+bool(ctx_.set_desktop_fullscreen)+2*bool(ctx_.has_updater());
    if(row_==marker_row+8){st.cinema_trailers=!st.cinema_trailers;ctx_.save_settings();return;}
    if(row_==marker_row+9){language_choice_=st.cinema_trailer_count;return;}
    if(row_==marker_row+10){st.cinema_prerolls=!st.cinema_prerolls;ctx_.save_settings();return;}
    if(row_==marker_row+12){st.allow_sleep_timer=!st.allow_sleep_timer;if(ctx_.save_settings()&&!st.allow_sleep_timer)ctx_.sleep_timer.reset();return;}
    if(row_==marker_row+11){st.post_play_recommendations=!st.post_play_recommendations;ctx_.save_settings();return;}
    if(row_==marker_row+7){if(ctx_.server||ctx_.catalog(provider::Kind::Emby))ctx_.nav.push(std::make_unique<WatchHistoryScreen>(ctx_));return;}
    if(row_==marker_row+6){language_choice_=st.skip_commercials;return;}
    if(row_==marker_row+4){st.show_collections=!st.show_collections;ctx_.save_settings();return;}
    if(row_==marker_row+5){st.show_playlists=!st.show_playlists;ctx_.save_settings();return;}
    if(row_==marker_row+2){st.autoplay_next=!st.autoplay_next;ctx_.save_settings();return;}
    if(row_==marker_row+3){language_choice_=countdown_index(st.autoplay_countdown);return;}
    if(row_==marker_row||row_==marker_row+1){language_choice_=row_==marker_row?st.skip_intro:st.skip_credits;return;}
    if(ctx_.has_updater()&&row_==relay_row()+15+bool(ctx_.set_desktop_fullscreen)){st.auto_check_updates=!st.auto_check_updates;ctx_.save_settings();return;}
    if(row_==relay_row()+13+bool(ctx_.set_desktop_fullscreen)+bool(ctx_.has_updater())){st.allow_server_transcoding=!st.allow_server_transcoding;ctx_.save_settings();return;}
    if(row_==relay_row()+12+bool(ctx_.set_desktop_fullscreen)+bool(ctx_.has_updater())){st.allow_audio_downmix=!st.allow_audio_downmix;ctx_.save_settings();return;}
    if(ctx_.has_updater()&&row_==relay_row()+12+bool(ctx_.set_desktop_fullscreen)){ctx_.nav.push(std::make_unique<UpdateScreen>(ctx_));return;}
    if(row_==relay_row()+10+bool(ctx_.set_desktop_fullscreen)){language_choice_=home_row_index(st.home_rows);return;}
    if(row_==relay_row()+11+bool(ctx_.set_desktop_fullscreen)){ctx_.nav.push(std::make_unique<ProfileMatchScreen>(ctx_,false));return;}
    if(row_==relay_row()+9+bool(ctx_.set_desktop_fullscreen)){st.show_home_server=!st.show_home_server;ctx_.save_settings();return;}
    if(row_==0){language_choice_=app::quality_display_position(st.quality);return;}
    if(row_==relay_row()+6+bool(ctx_.set_desktop_fullscreen)){signout_choice_=0;return;}
    if(row_==1||row_==3){language_choice_=int(lang_index(row_==1?st.audio_lang:st.subtitle_lang));return;}
    const int extra=row_-relay_row()-1;
    if(extra>=0){
        if(extra==0)st.allow_direct_play=!st.allow_direct_play;
        else if(extra==1)st.allow_direct_stream=!st.allow_direct_stream;
        else if(extra==2)st.subtitle_size=std::clamp(st.subtitle_size+dir*25,50,200);
        else if(extra==3){language_choice_=boost_index(st.audio_boost);return;}
        else if(extra==4&&ctx_.set_desktop_fullscreen)st.desktop_onscreen_keyboard=!st.desktop_onscreen_keyboard;
        else if(extra==4+bool(ctx_.set_desktop_fullscreen)){ctx_.nav.push(std::make_unique<HomeShelvesEditor>(ctx_));return;}
        else if(extra==7+bool(ctx_.set_desktop_fullscreen))st.transcode_software=!st.transcode_software;
        ctx_.save_settings();return;
    }
    if(row_==relay_row()) {
        editing_pms_=false;editing_relay_=true; relay_edit_=owp::relay_display_address(ctx_.party_relay); relay_replace_=!relay_edit_.empty(); relay_cursor_=relay_edit_.size(); relay_shift_=false; relay_input_rejected_=false; relay_key_=relay_keyboard_visible()?10:45; relay_error_.clear(); return;
    }
    if(row_==5+bool(ctx_.set_desktop_fullscreen) && ctx_.set_desktop_hwdec){
        st.desktop_hwdec=!st.desktop_hwdec; if(ctx_.save_settings())ctx_.set_desktop_hwdec(st.desktop_hwdec); return;
    }
    switch (row_) {

        case 2: st.subtitles_on = !st.subtitles_on; break;
        case 4: st.allow_hevc = !st.allow_hevc; break;
        case 5: {
            const bool next = !ctx_.desktop_fullscreen_active;
            if (!ctx_.set_desktop_fullscreen || !ctx_.set_desktop_fullscreen(next)) return;
            st.desktop_fullscreen = next;
            if (ctx_.save_settings()) ctx_.desktop_fullscreen_active = next;
            else if (!ctx_.set_desktop_fullscreen(!next)) ctx_.desktop_fullscreen_active = next;
            return;
        }
    }
    ctx_.save_settings();
}

namespace {
constexpr std::string_view relay_keys="1234567890qwertyuiopasdfghjkl-zxcvbnm./:";
constexpr int relay_shift=40,relay_delete=41,relay_clear=42,relay_cancel=43,relay_save=44,relay_field=45;
char relay_character(int key,bool shift){
    char c=relay_keys[key];
    if(!shift)return c;
    if(c=='-')return '_';
    return char(std::toupper(static_cast<unsigned char>(c)));
}
}
void SettingsScreen::on_text(const std::string& text){
    if(!editing_relay_)return;
    // Reject a malformed or oversized paste atomically rather than silently
    // saving a truncated or altered endpoint.
    std::string draft=relay_edit_;
    size_t cursor=relay_cursor_;
    bool replace=relay_replace_;
    for(unsigned char c:text){
        if(c==1&&text.size()==1){replace=true;continue;} // physical Ctrl+A
        if(c=='\b'&&text.size()==1){
            if(replace){draft.clear();cursor=0;}else if(cursor>0){draft.erase(--cursor,1);}
            replace=false;
        }else if(c>=32&&c<=126){
            if(replace){draft.clear();cursor=0;replace=false;}
            if(draft.size()>=512){relay_input_rejected_=true;relay_error_="Address is too long.";return;}
            draft.insert(cursor++,1,char(c));
        }else {relay_input_rejected_=true;relay_error_="Address must use printable ASCII characters.";return;}
    }
    relay_edit_=std::move(draft);relay_cursor_=cursor;relay_replace_=replace;
    relay_input_rejected_=false;relay_error_.clear();
}
bool SettingsScreen::personal_row(int row) const {
    const int rr=relay_row(), m=marker_row();
    if(row==1||row==2||row==3||row==rr+5+bool(ctx_.set_desktop_fullscreen)||row==rr+9+bool(ctx_.set_desktop_fullscreen)||row==rr+10+bool(ctx_.set_desktop_fullscreen))return true;
    if(ctx_.set_desktop_fullscreen&&row==rr+5)return true;
    return row==advanced_statistics_row()||row==playback_bookmarks_row()||row==clock_format_row()||row==screensaver_row()||(row>=m&&row<=m+13)||row==m+19||row==network_row()||row==picture_mode_row()||row==audio_delay_row()||row==night_mode_row()||row==forced_subtitles_row()||row==emby_preferences_row();
}
std::vector<int> SettingsScreen::group_rows(int group) const {
    const auto raw=[&]() -> std::vector<int> {
    const int rr=relay_row();
    if(connection_only_)return {marker_row()+14,marker_row()+15,marker_row()+16,rr+6+bool(ctx_.set_desktop_fullscreen),marker_row()+17,marker_row()+18};
    switch(group){
        case 0:{std::vector<int> rows={0,marker_row(),marker_row()+1,rr+1,rr+2,4};if(ctx_.set_desktop_hwdec)rows.push_back(rr+8+bool(ctx_.set_desktop_fullscreen));rows.push_back(rr+13+bool(ctx_.set_desktop_fullscreen)+bool(ctx_.has_updater()));if(ctx_.set_desktop_hwdec)rows.push_back(5+bool(ctx_.set_desktop_fullscreen));rows.push_back(marker_row()+2);rows.push_back(marker_row()+3);rows.push_back(marker_row()+6);rows.push_back(marker_row()+12);rows.push_back(playback_bookmarks_row());rows.push_back(marker_row()+8);if(ctx_.settings.cinema_trailers){rows.push_back(marker_row()+9);rows.push_back(marker_row()+10);}rows.push_back(marker_row()+11);if(ctx_.catalog()&&ctx_.catalog(provider::Kind::Emby))rows.insert(rows.begin()+1,marker_row()+19);if(!ctx_.auth.token.empty()&&!ctx_.standalone_emby())rows.insert(rows.begin()+1,live_quality_row());return rows;}
        case 1:return {1,rr+4,rr+12+bool(ctx_.set_desktop_fullscreen)+bool(ctx_.has_updater())};
        case 2:return {2,3,marker_row()+13};
        case 3:{std::vector<int> rows;if(ctx_.set_desktop_fullscreen){rows.push_back(5);rows.push_back(rr+5);}rows.push_back(rr+5+bool(ctx_.set_desktop_fullscreen));rows.push_back(rr+10+bool(ctx_.set_desktop_fullscreen));rows.push_back(rr+9+bool(ctx_.set_desktop_fullscreen));rows.push_back(marker_row()+4);rows.push_back(marker_row()+5);rows.push_back(screensaver_row());rows.push_back(clock_format_row());rows.push_back(advanced_statistics_row());return rows;}
        case 4:return {rr};
        case 5:{
            const bool plex_account=ctx_.server||(!ctx_.standalone_emby()&&!ctx_.auth.token.empty());
            std::vector<int> rows={rr+11+bool(ctx_.set_desktop_fullscreen),ask_profile_row()};
            if(plex_account||ctx_.catalog(provider::Kind::Emby))rows.push_back(marker_row()+7);
            if(ctx_.settings_admin())rows.push_back(media_servers_row());
            if(plex_account)rows.insert(rows.end(),{marker_row()+14,marker_row()+15,marker_row()+16});
            rows.insert(rows.end(),{marker_row()+17,marker_row()+18});
            if(plex_account)rows.push_back(rr+6+bool(ctx_.set_desktop_fullscreen));
            return rows;
        }
        case 6:{std::vector<int> rows;if(ctx_.has_updater()){rows.push_back(rr+12+bool(ctx_.set_desktop_fullscreen));rows.push_back(rr+15+bool(ctx_.set_desktop_fullscreen));}if(ctx_.launcher_bridge)rows.push_back(launcher_row());rows.push_back(reset_row());return rows;}
        case 7:{
            if(!ctx_.settings_admin()||ctx_.selected_settings_profile().empty())return {};
            return {arr_first_row(),arr_first_row()+1,arr_first_row()+2,arr_first_row()+3,seerr_first_row(),seerr_first_row()+1,arr_hide_completed_row()};
        }
        default:return {};
    }
    };
    auto rows=raw();
    if(connection_only_&&group==5&&ctx_.settings_admin())rows.push_back(media_servers_row());
    if(!connection_only_&&group==0){rows.push_back(picture_mode_row());if(ctx_.catalog()||ctx_.catalog(provider::Kind::Emby))rows.push_back(network_row());}
    if(!connection_only_&&group==1&&ctx_.set_desktop_hwdec){rows.push_back(audio_delay_row());rows.push_back(night_mode_row());}
    if(!connection_only_&&group==2){rows.push_back(forced_subtitles_row());if(ctx_.catalog(provider::Kind::Emby))rows.push_back(emby_preferences_row());}
    if(!ctx_.settings_admin()){
        if(connection_only_)return {};
        std::erase_if(rows,[&](int row){return !personal_row(row);});
    }
    return rows;
}
std::vector<int> SettingsScreen::available_groups() const {
    std::vector<int> groups;
    if(connection_only_){groups.push_back(5);return groups;}
    for(int i:{0,1,2,3,4,5,7,6})if(!group_rows(i).empty())groups.push_back(i);
    return groups;
}
void SettingsScreen::on_enter(){on_resume();}
void SettingsScreen::on_resume(){
    const auto scope=ctx_.settings_admin()?ctx_.selected_settings_profile():std::string{};
    arr_connections_[0]=arr::load(ctx_.storage,scope,arr::Service::Sonarr);arr_connections_[1]=arr::load(ctx_.storage,scope,arr::Service::Radarr);arr_connections_[2]=arr::load(ctx_.storage,scope,arr::Service::Seerr);
    auto groups=available_groups();
    if(!groups.empty()&&std::find(groups.begin(),groups.end(),group_)==groups.end())group_=groups.front();
    auto rows=group_rows();if(std::find(rows.begin(),rows.end(),row_)==rows.end()){row_=rows.empty()?-1:rows.front();setting_first_=0;}
}
void SettingsScreen::move_group(int dir){
    auto groups=available_groups();auto it=std::find(groups.begin(),groups.end(),group_);
    if(it==groups.end())return;
    if(dir<0&&it!=groups.begin())select_group(*std::prev(it));
    if(dir>0&&std::next(it)!=groups.end())select_group(*std::next(it));
}
int SettingsScreen::choice_count() const {
    if(row_==clock_format_row()||row_==relay_row()+10+bool(ctx_.set_desktop_fullscreen))return 3;
    if(row_==screensaver_row())return 6;
    if(row_==picture_mode_row())return 3;
    if(row_==audio_delay_row())return 81;
    if(row_==live_quality_row())return int(app::quality_options().size())+1;
    return int(row_==marker_row()+19?4:row_==marker_row()+9?6:row_==marker_row()+3?5:marker_setting()?(row_==marker_row()?4:3):row_==relay_row()+4?boost_count:row_==0?app::quality_options().size():app::language_options().size());
}
void SettingsScreen::select_group(int group){if(connection_only_)return;group=std::clamp(group,0,7);if(group==group_||group_rows(group).empty())return;group_=group;setting_first_=0;auto rows=group_rows();row_=rows.empty()?-1:rows.front();}
void SettingsScreen::focus_hit(int id){
    if(subtitle_appearance_.is_open()){subtitle_appearance_.hover(id);return;}
    if(editing_relay_){if(id>=100&&id<=145)relay_key_=id-100;return;}
    if(reset_choice_>=0){if(id==700||id==701)reset_choice_=id-700;return;}
    if(signout_choice_>=0){if(id==400||id==401)signout_choice_=id-400;return;}
    if(language_choice_>=0){if(id>=300&&id<300+choice_count())language_choice_=id-300;return;}
    if(id>=200&&id<208){if(connection_only_)return;select_group(id-200);group_focus_=true;return;}
    auto rows=group_rows();if(std::find(rows.begin(),rows.end(),id)!=rows.end()){row_=id;group_focus_=false;}
}
void SettingsScreen::on_key(Key k) {
    if(subtitle_appearance_.is_open()){if(subtitle_appearance_.key(k,ctx_.settings)){ctx_.save_settings();ctx_.player.set_subtitle_style(ctx_.settings.subtitle_style,ctx_.settings.subtitle_size);}return;}


    if(reset_choice_>=0){
        if(k==Key::Back){reset_choice_=-1;return;}
        if(k==Key::Left||k==Key::Up)reset_choice_=0;
        if(k==Key::Right||k==Key::Down)reset_choice_=1;
        if(k==Key::Ok){const bool yes=reset_choice_==1;reset_choice_=-1;if(yes&&ctx_.settings_admin()&&!ctx_.update_install_submitted)ctx_.reset_app_requested=true;}
        return;
    }
    if(signout_choice_>=0){
        if(k==Key::Back){signout_choice_=-1;return;}
        if(k==Key::Left||k==Key::Up)signout_choice_=0;
        if(k==Key::Right||k==Key::Down)signout_choice_=1;
        if(k==Key::Ok){bool yes=signout_choice_==1;signout_choice_=-1;if(yes){ctx_.sign_out_plex();ctx_.nav.reset(std::make_unique<BootScreen>(ctx_));}}return;
    }
    if(editing_relay_){
        const bool keyboard=relay_keyboard_visible();
        if(k==Key::Back){editing_relay_=false;arr_edit_=-1;relay_edit_.clear();return;}
        if(k==Key::Green){relay_key_=relay_save;k=Key::Ok;}
        if(k==Key::Left||k==Key::Right){
            const bool left=k==Key::Left;
            if(relay_key_==relay_field){
                if(relay_replace_){relay_cursor_=left?0:relay_edit_.size();relay_replace_=false;}
                else if(left&&relay_cursor_>0)--relay_cursor_;
                else if(!left&&relay_cursor_<relay_edit_.size())++relay_cursor_;
            }else if(relay_key_<40){if(left&&relay_key_%10)--relay_key_;else if(!left&&relay_key_%10<9)++relay_key_;}
            else relay_key_=std::clamp(relay_key_+(left?-1:1),keyboard?relay_shift:relay_clear,relay_save);
        }
        if(k==Key::Up){
            if(!keyboard)relay_key_=relay_field;
            else if(relay_key_>=40&&relay_key_!=relay_field)relay_key_=30+(relay_key_-40)*2+1;
            else if(relay_key_>=10&&relay_key_<40)relay_key_-=10;
            else if(relay_key_<10)relay_key_=relay_field;
        }
        if(k==Key::Down){
            if(relay_key_==relay_field)relay_key_=keyboard?0:relay_save;
            else if(keyboard&&relay_key_<30)relay_key_+=10;
            else if(keyboard&&relay_key_<40)relay_key_=40+(relay_key_%10)/2;
        }
        if(k==Key::Ok){
            if(relay_key_==relay_field){relay_replace_=false;relay_cursor_=relay_edit_.size();}
            else if(keyboard&&relay_key_<40)on_text(std::string(1,relay_character(relay_key_,relay_shift_)));
            else if(relay_key_==relay_shift)relay_shift_=!relay_shift_;
            else if(relay_key_==relay_delete)on_text("\b");
            else if(relay_key_==relay_clear){relay_edit_.clear();relay_cursor_=0;relay_replace_=false;relay_input_rejected_=false;relay_error_.clear();}
            else if(relay_key_==relay_cancel){editing_relay_=false;arr_edit_=-1;relay_edit_.clear();}
            else if(relay_key_==relay_save){
                if(relay_input_rejected_)return;
                if(arr_edit_>=0){
                    if(!ctx_.settings_admin()){editing_relay_=false;arr_edit_=-1;relay_edit_.clear();return;}
                    auto c=arr_connections_[arr_edit_/2];const auto service=arr_edit_<2?arr::Service::Sonarr:arr_edit_<4?arr::Service::Radarr:arr::Service::Seerr;
                    if(arr_edit_%2){if(!relay_edit_.empty()&&!arr::valid_key(relay_edit_)){relay_error_="Enter a valid API key or clear it to disable the connection.";return;}c.key=relay_edit_;}
                    else{auto url=relay_edit_.empty()?std::optional<std::string>(std::string{}):arr::normalize_url(relay_edit_);if(!url){relay_error_="Enter a valid server address or HTTP(S) URL.";return;}if(c.url!=*url)c.key.clear();c.url=*url;}
                    if(!arr::save(ctx_.storage,ctx_.selected_settings_profile(),service,c)){relay_error_="Could not save integration settings.";return;}
                    arr_connections_[arr_edit_/2]=std::move(c);editing_relay_=false;arr_edit_=-1;relay_edit_.clear();return;
                }
                if(editing_pms_){
                    auto endpoint=relay_edit_.empty()?std::optional<std::string>(std::string{}):plex::normalize_pms_origin(relay_edit_,true);
                    if(!endpoint){relay_error_="Enter a private IPv4 address or HTTPS origin.";return;}
                    const auto previous = ctx_.auth.manual_endpoint;
                    ctx_.auth.manual_endpoint = *endpoint;
                    if (!ctx_.save_auth()) {
                        ctx_.auth.manual_endpoint = previous;
                        relay_error_ = "Could not save server address. Check storage and try again.";
                        return;
                    }
                    editing_relay_=false;editing_pms_=false;reconnect();return;
                }
                auto normalized=owp::normalize_relay_address(relay_edit_);
                if(!normalized){relay_error_="Enter a valid secure relay host or HTTPS address.";return;}
                if(ctx_.watch&&ctx_.watch->active()&&*normalized!=ctx_.party_relay){relay_error_="Leave the current room before changing relay.";return;}
                ctx_.settings.relay_url = *normalized;
                ctx_.settings.relay_configured = true;
                if (!ctx_.save_settings()) return;
                if (*normalized != ctx_.party_relay) ctx_.watch.reset();
                ctx_.party_relay = *normalized;
                editing_relay_ = false;
            }
        }
        return;
    }
    if(language_choice_>=0){
        const auto& langs=app::language_options();const int min=row_==3?1:0;const int count=choice_count();
        if(k==Key::Back){language_choice_=-1;return;}
        if(k==Key::Up)language_choice_=std::max(min,language_choice_-1);
        if(k==Key::Down)language_choice_=std::min(count-1,language_choice_+1);
        if(k==Key::Ok&&language_choice_>=min&&language_choice_<count){if(row_==relay_row()+10+bool(ctx_.set_desktop_fullscreen)){ctx_.settings.home_rows=language_choice_+1;}else if(row_==clock_format_row()){ctx_.settings.clock_format=clock_formats[language_choice_];}else if(row_==screensaver_row()){ctx_.settings.screensaver_minutes=screensaver_options[language_choice_];}else if(row_==picture_mode_row()){ctx_.settings.picture_mode=language_choice_;}else if(row_==audio_delay_row()){ctx_.settings.audio_delay_ms=(language_choice_-40)*50;}else if(row_==live_quality_row()){ctx_.settings.live_quality=language_choice_?app::quality_display_order()[language_choice_-1]:-1;}else if(row_==marker_row()+19){ctx_.settings.shared_content_preference=language_choice_;}else if(row_==marker_row()+9){ctx_.settings.cinema_trailer_count=language_choice_;}else if(row_==marker_row()+3){ctx_.settings.autoplay_countdown=countdown_options[language_choice_];}else if(marker_setting()){(row_==marker_row()?ctx_.settings.skip_intro:row_==marker_row()+6?ctx_.settings.skip_commercials:ctx_.settings.skip_credits)=language_choice_;}else if(row_==relay_row()+4)ctx_.settings.audio_boost=boost_options[language_choice_];else if(row_==0)ctx_.settings.quality=app::quality_display_order()[language_choice_];else if(row_==1)ctx_.settings.audio_lang=langs[language_choice_].code;else ctx_.settings.subtitle_lang=langs[language_choice_].code;if(ctx_.save_settings())language_choice_=-1;}
        return;
    }
    if(group_focus_){
        if(k==Key::Up)move_group(-1);
        if(k==Key::Down)move_group(1);
        if(k==Key::Right||k==Key::Ok)group_focus_=group_rows().empty();
        if(k==Key::Back)ctx_.nav.pop();
        return;
    }
    auto rows=group_rows();auto it=std::find(rows.begin(),rows.end(),row_);
    if(k==Key::Back){ctx_.nav.pop();return;}
    if(k==Key::Left){if(!connection_only_)group_focus_=true;return;}
    if(it==rows.end())return;
    if(k==Key::Up&&it!=rows.begin())row_=*std::prev(it);
    if(k==Key::Down&&std::next(it)!=rows.end())row_=*std::next(it);
    if(k==Key::Right||k==Key::Ok)change(1);

}

void SettingsScreen::draw(IRenderer& r) {
    draw_background(r);
    draw_header(r, "Settings", ctx_.server?ctx_.auth.profile_name:ctx_.emby_auth.user_name);
    if(subtitle_appearance_.is_open()){subtitle_appearance_.draw(r,ctx_.settings,[this](Rect rc,int id){add_hit(rc,id);});return;}
    r.draw_text("Webzy " + ctx_.installed_version(), kMargin, 1010, 26, theme::kTextDim);
    if(editing_relay_){
        const bool keyboard=relay_keyboard_visible();
        const Rect panel{340,keyboard?126:300,1240,keyboard?830:470};
        r.fill_round_rect(panel,24,theme::kPanel);
        const bool secret=arr_edit_>=0&&arr_edit_%2;
        const std::string service=arr_edit_<2?"Sonarr":arr_edit_<4?"Radarr":"Seerr";
        r.draw_text(arr_edit_>=0?service+(secret?" API key":" server address"):editing_pms_?"Plex server address":"Watch Together relay",panel.x+48,panel.y+28,40,theme::kText);
        r.draw_text(arr_edit_>=0?(secret?"Enter the API key from the server’s General settings":"Enter the address, including port or proxy path (HTTP by default)"):editing_pms_?"Enter the address of your authorized server":"Enter your trusted relay address",panel.x+48,panel.y+85,27,theme::kTextDim);
        const Rect field{panel.x+48,panel.y+135,panel.w-96,76};
        r.fill_round_rect(field,12,theme::kPanelLight);
        if(relay_replace_)r.fill_round_rect({field.x+10,field.y+10,field.w-20,field.h-20},8,{65,57,38,255});
        // Keep the editing caret visible even for long addresses. The displayed
        // substring is presentation-only; the entire draft is retained.
        const std::string displayed=secret?std::string(relay_edit_.size(),'*'):relay_edit_;
        size_t first=0,last=displayed.size();
        const int room=field.w-100;
        while(first<relay_cursor_&&r.text_width(std::string_view(displayed).substr(first,relay_cursor_-first),32)>room)++first;
        while(last>relay_cursor_&&r.text_width(std::string_view(displayed).substr(first,last-first),32)>room)--last;
        const std::string value=(first?"…":"")+displayed.substr(first,last-first)+(last<displayed.size()?"…":"");
        const int text_x=field.x+24;
        r.draw_text(value.empty()?(arr_edit_>=0?(secret?"API key":arr_edit_==0?"http://192.168.1.10:8989":arr_edit_==2?"http://192.168.1.10:7878":"http://192.168.1.10:5055"):editing_pms_?"192.168.1.10:32400":"relay.example"):value,text_x,field.y+19,32,value.empty()?theme::kTextDim:theme::kText,Align::Left,field.w-48);
        if(relay_key_==relay_field){
            r.fill_round_rect({field.x,field.y+12,4,field.h-24},2,theme::kAccent);
            if(!relay_replace_){const int caret=text_x+r.text_width((first?"…":"")+displayed.substr(first,relay_cursor_-first),32);r.fill_rect({caret,field.y+16,2,43},theme::kAccent);}
        }
        add_hit(field,100+relay_field);
        r.draw_text(relay_error_.empty()?(arr_edit_>=0?(secret?"Stored privately. Clear to disable this integration.":"HTTPS recommended; HTTP sends the key unencrypted. Changing URL clears the key."):editing_pms_?"Use HTTPS or a trusted private IP. Empty restores automatic discovery.":"Secure WebSocket endpoint is added automatically. Empty disables Watch Together."):relay_error_,panel.x+48,panel.y+224,25,relay_error_.empty()?theme::kTextDim:theme::kAccent,Align::Left,panel.w-96);
        if(keyboard){
            for(int i=0;i<40;++i){Rect rc{panel.x+48+(i%10)*115,panel.y+292+(i/10)*86,106,74};draw_button(r,rc,std::string(1,relay_character(i,relay_shift_)),i==relay_key_);add_hit(rc,100+i);}
        }
        const char* actions[]={relay_shift_?"abc":"ABC","Delete","Clear","Cancel","Save"};
        const int start=keyboard?0:2, total=5-start, gap=14, width=(panel.w-96-(total-1)*gap)/total;
        for(int i=start;i<5;++i){Rect rc{panel.x+48+(i-start)*(width+gap),panel.y+(keyboard?656:304),width,72};draw_button(r,rc,actions[i],relay_key_==40+i);add_hit(rc,140+i);}
        r.draw_text(keyboard?"Green: Save   ·   Back: Cancel":"Type or paste  ·  Ctrl+A: Select all  ·  Enter: Save  ·  Esc: Cancel",panel.x+48,panel.y+(keyboard?760:403),24,theme::kTextDim);
        return;
    }
    const auto& st = ctx_.settings;
    const auto& q = app::quality_options()[st.quality];
    const auto& al = app::language_options()[lang_index(st.audio_lang)];
    const auto& sl = app::language_options()[lang_index(st.subtitle_lang)];
    struct Row { std::string label; std::string value; const char* hint; };
    std::vector<Row> rows = {
        {"Video quality", q.label, "Original plays the file as it is. Lower settings make your server transcode to save bandwidth."},
        {"Audio language", al.name, "Preferred audio track. Automatic uses the file's own default."},
        {"Subtitles", st.subtitles_on ? "On" : "Off", "Show subtitles automatically when a track in your language exists."},
        {"Subtitle language", sl.name, "Language used when subtitles are on."},
        {"Transcode to HEVC", st.allow_hevc ? "Allowed" : "Not allowed", "Lets the server use HEVC when it has to re-encode. Turn off if playback stutters."},
    };
    if(ctx_.set_desktop_fullscreen)rows.push_back({"Desktop display",ctx_.desktop_fullscreen_active?"Fullscreen":"Windowed","Switch between fullscreen and windowed mode."});
    if(ctx_.set_desktop_hwdec)rows.push_back({"Hardware decoding",st.desktop_hwdec?"Automatic":"Software","Use available GPU video decoding on desktop."});
    rows.push_back({"Watch Together relay",ctx_.party_relay.empty()?"Disabled":owp::relay_display_address(ctx_.party_relay),"Configure a trusted secure relay, or clear it to disable Watch Together."});
    rows.push_back({"Allow Direct Play",st.allow_direct_play?"On":"Off","Use the original file when quality allows (except Watch Together, which requires direct playback)."});
    rows.push_back({"Allow Direct Stream",st.allow_direct_stream?"On":"Off","Allow the server to remux media without re-encoding when possible."});
    rows.push_back({"Subtitle size",std::to_string(st.subtitle_size)+"%","Desktop subtitle scale and server-rendered VOD subtitle size."});
    rows.push_back({"Audio boost",std::to_string(st.audio_boost)+"%",ctx_.identity.platform=="webOS"?"100% applies 200% PCM gain on TV. Requires app audio downmix.":"Adjust software PCM volume amplification."});
    if(ctx_.set_desktop_fullscreen)rows.push_back({"On-screen keyboard",st.desktop_onscreen_keyboard?"On":"Off","Show the virtual keyboard in search and address or account editors."});
    rows.push_back({"Home shelves","Customize","Choose, hide and reorder recommendations, libraries and collections."});
    rows.push_back({"Sign out of Plex", "", "Disconnect this device from your Plex account."});
    rows.push_back({}); // reserved legacy row index
    rows.push_back({"Transcode when software decoding",st.transcode_software?"On":"Off","Request server video conversion if desktop hardware decoding is unavailable."});
    rows.push_back({"Show server name on Home",st.show_home_server?"On":"Off","Show the active server beside your profile on Home."});
    rows.push_back({"Home rows",home_row_labels[home_row_index(st.home_rows)],"Choose how many shelves are visible at once. One or two retain the title preview; three show more artwork instead."});
    rows.push_back({"Profile management","Manage","Choose visible profiles, the administrator and linked accounts."});
    if(ctx_.has_updater())rows.push_back({"Check for updates",ctx_.update_repository.empty()?"Not configured":ctx_.update_release&&ctx_.update_release->available?"Available":"Check","Check for updates, install and relaunch Webzy."});
    rows.push_back({"Allow app audio downmix",st.allow_audio_downmix?"On":"Off",ctx_.identity.platform=="webOS"?"On uses stereo PCM with audio boost. Off prefers native audio and disables boost.":"On uses mpv safe channel layouts. Off prefers the original layout; your audio device may still downmix."});
    rows.push_back({"Allow server side transcoding",st.allow_server_transcoding?"On":"Off","Permit server conversion and server-rendered subtitles. Off uses direct playback only (Live TV requires server streaming)."});
    if(ctx_.has_updater())rows.push_back({"Check for updates at startup",st.auto_check_updates?"On":"Off","Check GitHub when Webzy starts. Installation always requires your approval."});
    rows.push_back({"Skip intro",skip_options[st.skip_intro],"Off, manual button, or automatically skip server-detected intros."});
    rows.push_back({"Skip credits",skip_options[st.skip_credits],"Off, manual button, or automatically skip server-detected credits."});
    rows.push_back({"Autoplay next episode",st.autoplay_next?"On":"Off","Automatically advance to the next episode or playlist item after completion."});
    rows.push_back({"Autoplay countdown",countdown_labels[countdown_index(st.autoplay_countdown)],"Time to choose Play now or Cancel before the next episode or playlist item starts."});
    rows.push_back({"Show Collections",st.show_collections?"On":"Off","Show the Collections button in movie and TV libraries."});
    rows.push_back({"Show Playlists",st.show_playlists?"On":"Off","Show Playlists in the navigation drawer."});
    rows.push_back({"Skip commercials",skip_options[st.skip_commercials],"Off, manual button, or automatically skip server-detected commercials."});
    rows.push_back({"Watch history","Browse","View your recent plays on connected media servers."});
    rows.push_back({"Cinema mode",st.cinema_trailers?"On":"Off","Play extras before a movie started from the beginning. Trailer sources follow server settings and available media."});
    rows.push_back({"Number of trailers",st.cinema_trailer_count?std::to_string(st.cinema_trailer_count):"None","Number of trailers before the movie. None allows pre-roll only."});
    rows.push_back({"Cinema pre-rolls",st.cinema_prerolls?"On":"Off","Play server-configured pre-rolls before a new movie."});
    rows.push_back({"Post-play recommendations",st.post_play_recommendations?"On":"Off","Show related titles after a movie or the final episode of a series."});
    rows.push_back({"Allow sleep timer",st.allow_sleep_timer?"On":"Off","Show the sleep timer button in playback controls. When Off, sleep timers are unavailable."});
    rows.push_back({"Subtitle appearance","Customize","Text size, fonts, colors, background, outline, shadow and positioning with a live preview."});
    const bool room=ctx_.watch&&ctx_.watch->active();
    rows.push_back({"Plex server address",room?"Leave room first":!ctx_.auth.known_server?"Sign in online first":ctx_.auth.manual_endpoint.empty()?"Automatic":ctx_.auth.manual_endpoint,"Optional address for your previously authorized server. HTTP on a private IP sends your server token without encryption."});
    rows.push_back({"Local connections only",st.plex_local_only?"On":"Off","Restrict PMS connections to local routes. Changing this reconnects the app."});
    rows.push_back({"Reconnect to Plex",room?"Leave room first":ctx_.connection_label(),"Reconnect using local discovery and saved endpoints. No active room may be interrupted."});
    rows.push_back({"Emby account",ctx_.emby_status(),"Manage Emby users and profile matching."});
    rows.push_back({"Allow insecure connections",st.emby_allow_insecure?"On":"Off","Allow unencrypted HTTP for Emby. HTTPS certificates are always verified."});
    rows.push_back({"Shared content preference",source_options[std::clamp(st.shared_content_preference,0,3)],"Choose a provider or the best available version based on source quality."});
    rows.push_back({"Live TV quality",st.live_quality<0?"Use default":app::quality_options()[st.live_quality].label,"Preferred quality for Live TV only. Use default follows Video quality."});
    rows.push_back({"Ask profile at launch",st.ask_profile_at_launch?"On":"Off","Show the profile picker whenever Webzy starts."});
    rows.push_back({"Reset app","",""});
#ifdef WEBZY_TV_LAUNCHER
    rows.push_back({"Webzy Launcher","Manage","Install, enable, disable or update the optional television launcher."});
#else
    rows.push_back({"","",""}); // reserved launcher row; never exposed on desktop
#endif
    rows.push_back({"Network speed test","Test","Measure the download speed from your connected Plex or Emby server, not your Internet provider."});
    static constexpr const char* picture_modes[]={"Fit","Fill","Stretch"};
    rows.push_back({"Picture size",picture_modes[std::clamp(st.picture_mode,0,2)],"Fit preserves the picture, Fill crops to the screen, Stretch fills without preserving aspect ratio."});
    rows.push_back({"Audio delay",std::to_string(st.audio_delay_ms)+" ms","Positive delays audio. Negative advances it. Select in 50 ms steps."});
    rows.push_back({"Night mode",st.night_mode?"On":"Off","Reduce loud peaks and lift quieter audio using desktop PCM compression."});
    rows.push_back({"Automatic forced subtitles",st.forced_subtitles?"On":"Off","When normal subtitles are off, select a forced track in your subtitle language if available. Explicit pre-play choices override."});
    rows.push_back({"Use Emby playback preferences",st.emby_account_preferences?"On":"Off","Use Emby audio/subtitle defaults, resume rewind and episode autoplay. Saved and explicit track choices take priority."});
    rows.push_back({"Media servers","Manage","Choose the active Plex server or manage saved Emby server connections."});
    for(int i=0;i<2;++i){const auto& c=arr_connections_[i];const std::string service=i?"Radarr":"Sonarr";rows.push_back({service+" server",c.url.empty()?"Not configured":c.url,"Read-only download status. Enter a trusted server address; HTTP is added if omitted."});rows.push_back({service+" API key",c.key.empty()?"Not configured":"Configured","Set the server API key. Clear the key to disable the integration."});}
    rows.push_back({"Hide completed Sonarr/Radarr progress",st.hide_completed_arr?"On":"Off","Hide finished acquisition bars and labels; keep pending downloads, imports and missing content visible."});
    rows.push_back({"Seerr server",arr_connections_[2].url.empty()?"Not configured":arr_connections_[2].url,"Optional media requests. Enter a trusted Seerr address; HTTP is added if omitted."});
    rows.push_back({"Seerr API key",arr_connections_[2].key.empty()?"Not configured":"Configured","Administrator key: requests may be automatically approved. Clear to disable Seerr."});
    rows.push_back({"Screensaver",screensaver_labels[screensaver_index(st.screensaver_minutes)],"Show dimmed movie and TV library artwork after inactivity. Off disables it; playback is not interrupted."});
    rows.push_back({"Clock format",clock_labels[clock_index(st.clock_format)],"Show device-local time on the moving screensaver caption and playback controls. Off hides the clock only."});
    rows.push_back({"Playback bookmarks",st.playback_bookmarks?"On":"Off","Show the Bookmarks action during eligible movie and episode playback. Off hides the action without deleting saved bookmarks."});
    rows.push_back({"Advanced playback statistics",st.advanced_playback_statistics?"On":"Off","Show extra buffer, bitrate, frame-drop and timing details in the player Info overlay, when available."});
    const char* groups[]={"Playback","Audio","Subtitles","Interface","Watch Together","Account","App information","Integrations"};
    const char* descriptions[]={"Quality, playback behavior and cinema","Language, volume and channel layout","Language and text appearance","Home, navigation, screensaver and player display","Connect to a trusted room relay","Profiles, watch history and media servers","Version, updates, storage and reset","Optional download tracking and media requests"};
    const auto visible_groups=available_groups();
    r.fill_round_rect({kMargin-12,150,398,20+100*int(visible_groups.size())},22,theme::kPanel);
    int group_pos=0;
    for(int i:visible_groups){
        Rect rc{kMargin,180+group_pos++*100,374,84};
        const bool focus=group_focus_&&i==group_;
        if(focus||i==group_)r.fill_round_rect(rc,12,focus?theme::kPanelLight:Color{30,33,38,255});
        if(i==group_)r.fill_round_rect({rc.x+8,rc.y+18,5,48},2,theme::kAccent);
        r.draw_text(groups[i],rc.x+30,rc.y+24,31,focus?theme::kAccent: i==group_?theme::kText:theme::kTextDim,Align::Left,rc.w-54);
        if(focus)r.draw_text("›",rc.x+rc.w-16,rc.y+22,32,theme::kAccent,Align::Right);
        add_hit(rc,200+i);
    }
    if(group_==6&&ctx_.settings_admin()&&!connection_only_){
        const auto disk=ctx_.images.disk_usage();
        const auto mib=[](uintmax_t n){return std::to_string((n+524288)/1048576)+" MiB";};
        r.draw_text("App information",510,152,42,theme::kText);
        r.draw_text(descriptions[group_],510,205,25,theme::kTextDim);
        r.fill_round_rect({500,240,1310,300},20,theme::kPanel);
        const std::pair<std::string,std::string> info[]={
            {"Version",ctx_.installed_version()}, {"Platform",ctx_.identity.platform},
            {"Playback engine",ctx_.player.backend_name()},
            {"Artwork cache",mib(disk.bytes)+" · "+std::to_string(disk.files)+" files"},
            {"Artwork in memory",mib(ctx_.images.resident_bytes())+" · "+std::to_string(ctx_.images.texture_count())+" textures"},
            {"Connected providers",ctx_.catalog()?(ctx_.catalog(provider::Kind::Emby)?"Plex + Emby":"Plex"):(ctx_.catalog(provider::Kind::Emby)?"Emby":"None")}};
        for(int i=0;i<6;++i){const int y=247+i*48;r.draw_text(info[i].first,538,y+8,27,theme::kTextDim);r.draw_text(info[i].second,1770,y+8,27,theme::kText,Align::Right,730);if(i!=5)r.fill_rect({530,y+47,1240,1},theme::kPanelLight);}
        const auto ids=group_rows();
        const int info_step=ctx_.launcher_bridge?75:90;
        const int info_hint=ctx_.launcher_bridge?920:882;
        r.fill_round_rect({500,560,1310,info_step*int(ids.size())},20,theme::kPanel);
        for(int n=0;n<int(ids.size());++n){
            const int id=ids[n];const bool focus=!group_focus_&&row_==id;
            const Rect rc{510,565+n*info_step,1290,info_step-10};
            if(focus){r.fill_round_rect(rc,12,theme::kPanelLight);r.fill_round_rect({rc.x+5,rc.y+15,4,rc.h-30},2,theme::kAccent);}
            if(id==reset_row()){
                r.draw_text("Reset app",rc.x+28,rc.y+24,30,theme::kText);
                r.draw_text("›",rc.x+rc.w-24,rc.y+20,36,focus?theme::kAccent:theme::kTextDim,Align::Right);
            }else{
                r.draw_text(rows[id].label,rc.x+28,rc.y+24,30,theme::kText,Align::Left,800);
                if(id==relay_row()+15+bool(ctx_.set_desktop_fullscreen)){
                    const bool enabled=st.auto_check_updates;const int tx=rc.x+rc.w-92,ty=rc.y+23;
                    r.fill_round_rect({tx,ty,64,34},17,enabled?theme::kAccent:theme::kBar);
                    r.fill_round_rect({tx+(enabled?33:5),ty+5,24,24},12,enabled?theme::kAccentText:theme::kTextDim);
                    r.draw_text(rows[id].value,tx-18,rc.y+26,26,enabled?theme::kAccent:theme::kTextDim,Align::Right);
                }else{
                    r.draw_text(rows[id].value,rc.x+rc.w-58,rc.y+25,28,focus?theme::kAccent:theme::kTextDim,Align::Right,465);
                    r.draw_text("›",rc.x+rc.w-24,rc.y+20,36,focus?theme::kAccent:theme::kTextDim,Align::Right);
                }
            }
            add_hit(rc,id);
        }
        if(!group_focus_&&row_==reset_row()){
            r.draw_text("Removes local accounts, preferences and cached data.",535,info_hint,27,theme::kTextDim);
            r.draw_text("Media and watch history on your servers are not affected.",535,info_hint+40,27,theme::kTextDim);
        }else if(!group_focus_&&std::find(ids.begin(),ids.end(),row_)!=ids.end()){
            int y=info_hint;for(const auto& line:wrap_text(r,rows[row_].hint,26,1280,2)){r.draw_text(line,535,y,26,theme::kTextDim);y+=32;}
        }
        if(reset_choice_>=0){hits_.clear();r.fill_rect({0,0,kScreenW,kScreenH},{0,0,0,190});r.fill_round_rect({460,300,1000,430},24,theme::kPanel);
            r.draw_text("Reset Webzy?",960,345,44,theme::kText,Align::Center);
            r.draw_text("All local settings, accounts and caches will be removed.",960,429,29,theme::kTextDim,Align::Center);
            r.draw_text("You will need to sign in again.",960,474,29,theme::kTextDim,Align::Center);
            for(int i=0;i<2;++i){Rect rc{510+i*460,585,440,80};draw_button(r,rc,i?"Reset app":"Cancel",i==reset_choice_);add_hit(rc,700+i);}
        }
        return;
    }
    const auto ids=group_rows();
    if(ids.empty()){r.draw_text("Connection settings are managed by an administrator.",510,270,30,theme::kTextDim);return;}
    const int selected_index=int(std::find(ids.begin(),ids.end(),row_)-ids.begin());
    constexpr int visible=7, step=92, start_y=240;
    setting_first_=std::clamp(setting_first_,0,std::max(0,int(ids.size())-visible));
    if(selected_index<setting_first_)setting_first_=selected_index;
    else if(selected_index>=setting_first_+visible)setting_first_=selected_index-visible+1;
    const int first_setting=setting_first_;
    const int end=std::min(int(ids.size()),first_setting+visible);
    const int cinema_row=marker_row()+8;
    const int home_rows_id=relay_row()+10+bool(ctx_.set_desktop_fullscreen);
    const auto is_choice=[&](int id){
        return id==0||id==1||id==3||id==relay_row()+4||id==home_rows_id||
            id==marker_row()||id==marker_row()+1||id==marker_row()+3||id==marker_row()+6||
            id==marker_row()+9||id==marker_row()+19||id==live_quality_row()||
            id==picture_mode_row()||id==audio_delay_row()||id==screensaver_row()||id==clock_format_row();
    };
    r.draw_text(groups[group_],510,152,42,theme::kText);
    r.draw_text(descriptions[group_],510,205,25,theme::kTextDim);
    if(ctx_.settings_admin()&&group_==5&&(ctx_.server||connection_only_)){const auto cloud=ctx_.cloud_status==AppContext::CloudStatus::Available?"Cloud available":ctx_.cloud_status==AppContext::CloudStatus::Unavailable?"Cloud unavailable":"Cloud not checked";r.draw_text(ctx_.connection_label()+" · "+cloud,1810,205,24,theme::kTextDim,Align::Right,660);}
    r.draw_text(ids.empty()?"":std::to_string(selected_index+1)+" / "+std::to_string(ids.size()),1810,164,24,theme::kTextDim,Align::Right);
    r.fill_round_rect({500,start_y,1310,step*std::max(1,end-first_setting)},20,theme::kPanel);
    const auto service_heading=[&](int index,const char* name){
        const auto& c=arr_connections_[index];
        return std::string(name)+(c.configured()?" · Configured":c.url.empty()?" · Not configured":" · API key required");
    };
    const auto section=[&](int id)->std::string{
        if(group_==7){
            if(id==arr_hide_completed_row())return "Display preferences";
            if(id>=seerr_first_row())return service_heading(2,"Seerr");
            if(id>=arr_first_row()+2)return service_heading(1,"Radarr");
            return service_heading(0,"Sonarr");
        }
        if(group_!=5||connection_only_)return {};
        if(id==relay_row()+11+bool(ctx_.set_desktop_fullscreen)||id==ask_profile_row())return "Profiles";
        if(id==marker_row()+7)return "Activity";
        if(id==media_servers_row())return "Connections";
        if(id==marker_row()+17||id==marker_row()+18)return "Emby";
        if(id==relay_row()+6+bool(ctx_.set_desktop_fullscreen))return "Sign-in";
        return "Plex";
    };
    for(int n=first_setting;n<end;++n){
        const int i=ids[n];const bool foc=!group_focus_&&i==row_;
        const bool cinema_child=i==cinema_row+1||i==cinema_row+2;
        const int slot_y=start_y+(n-first_setting)*step;
        const auto heading=section(i);
        const bool section_start=!heading.empty()&&(n==first_setting||heading!=section(ids[n-1]));
        if(section_start)r.draw_text(heading,538,slot_y+3,20,theme::kTextDim,Align::Left,1210);
        const Rect rc{510,slot_y+(section_start?29:5),1290,step-(section_start?34:10)};
        const int label_y=rc.y+(rc.h-34)/2;
        if(foc){r.fill_round_rect(rc,12,theme::kPanelLight);r.fill_round_rect({rc.x+5,rc.y+12,4,rc.h-24},2,theme::kAccent);}
        else if(n!=end-1)r.fill_rect({rc.x+20,rc.y+rc.h+4,rc.w-40,1},theme::kPanelLight);
        const int labelx=rc.x+(cinema_child?68:28);
        if(cinema_child){r.fill_rect({rc.x+38,rc.y,2,rc.h},theme::kBar);r.fill_rect({rc.x+38,rc.y+rc.h/2,18,2},theme::kBar);}
        r.draw_text(rows[i].label,labelx,label_y,30,theme::kText,Align::Left,rc.w-520-(labelx-rc.x));
        const auto& value=rows[i].value;
        if(!is_choice(i)&&(value=="On"||value=="Off"||value=="Allowed"||value=="Not allowed")){
            const bool enabled=value=="On"||value=="Allowed";
            const int tx=rc.x+rc.w-92,ty=rc.y+(rc.h-34)/2;
            r.fill_round_rect({tx,ty,64,34},17,enabled?theme::kAccent:theme::kBar);
            r.fill_round_rect({tx+(enabled?33:5),ty+5,24,24},12,enabled?theme::kAccentText:theme::kTextDim);
            r.draw_text(value,tx-18,label_y+2,26,enabled?theme::kAccent:theme::kTextDim,Align::Right);
        }else{
            const int right=rc.x+rc.w-58;
            const auto ink=foc?theme::kAccent:theme::kTextDim;
            if(is_choice(i)){
                const Rect field{right-455,rc.y+10,490,62};
                r.fill_round_rect(field,10,foc?theme::kBgTop:theme::kPanelLight);
                r.draw_text(value,right-12,rc.y+25,28,ink,Align::Right,425);
                for(int d=0;d<7;++d){r.fill_rect({right+7+d,rc.y+37+d,3,3},ink);r.fill_rect({right+19-d,rc.y+37+d,3,3},ink);}
            }else{
                r.draw_text(value,right,label_y+1,28,ink,Align::Right,465);
                r.draw_text("›",rc.x+rc.w-24,label_y-4,36,ink,Align::Right);
            }
        }
        add_hit(rc,i);
    }
    if(int(ids.size())>visible){
        const int trackH=step*visible-12;
        r.fill_round_rect({1822,start_y+6,5,trackH},2,theme::kPanelLight);
        const int thumb=std::max(32,trackH*visible/int(ids.size()));
        r.fill_round_rect({1822,start_y+6+(trackH-thumb)*first_setting/(int(ids.size())-visible),5,thumb},2,theme::kTextDim);
    }
    if(!group_focus_&&selected_index<int(ids.size())){
        int y=910;for(const auto& line:wrap_text(r,rows[row_].hint,26,1280,2)){r.draw_text(line,520,y,26,theme::kTextDim);y+=32;}
    }
    if(language_choice_>=0){
        hits_.clear();r.fill_rect({0,0,kScreenW,kScreenH},{0,0,0,200});
        const auto& langs=app::language_options();int min=row_==3?1:0;int count=choice_count();const int shown=std::min(8,count-min),first=std::clamp(language_choice_-shown+1,min,std::max(min,count-shown));
        const int height=150+shown*76, top=(kScreenH-height)/2;
        r.fill_round_rect({550,top,820,height},24,theme::kPanel);
        r.draw_text(rows[row_].label,590,top+24,38,theme::kText,Align::Left,740);
        for(int i=first;i<std::min(first+shown,count);++i){
            Rect rc{580,top+88+(i-first)*76,760,66};
            const bool focus=i==language_choice_;
            r.fill_round_rect(rc,12,focus?theme::kPanelLight:theme::kPanel);
            if(focus)r.fill_round_rect({rc.x+6,rc.y+12,4,rc.h-24},2,theme::kAccent);
            const std::string label=row_==home_rows_id?std::string(home_row_labels[i]):row_==clock_format_row()?std::string(clock_labels[i]):row_==screensaver_row()?std::string(screensaver_labels[i]):row_==picture_mode_row()?std::string(picture_modes[i]):row_==audio_delay_row()?std::to_string((i-40)*50)+" ms":row_==live_quality_row()?(i?app::quality_options()[app::quality_display_order()[i-1]].label:"Use default"):row_==marker_row()+19?std::string(source_options[i]):row_==marker_row()+9?(i?std::to_string(i):std::string("None")):row_==marker_row()+3?std::string(countdown_labels[i]):marker_setting()?std::string(skip_options[i]):row_==relay_row()+4?std::to_string(boost_options[i])+"%":row_==0?app::quality_options()[app::quality_display_order()[i]].label:langs[i].name;
            const bool selected=label==rows[row_].value;
            r.draw_text(label,rc.x+24,rc.y+17,30,focus?theme::kAccent:theme::kText,Align::Left,rc.w-190);
            if(selected)r.draw_text("Selected",rc.x+rc.w-24,rc.y+21,24,theme::kAccent,Align::Right);
            add_hit(rc,300+i);
        }
        if(count-min>shown){
            const int track=shown*76-10;
            const int thumb=std::max(30,track*shown/(count-min));
            r.fill_round_rect({1350,top+88,5,track},2,theme::kPanelLight);
            r.fill_round_rect({1350,top+88+(track-thumb)*(first-min)/(count-min-shown),5,thumb},2,theme::kTextDim);
        }
        r.draw_text("OK: Select   ·   Back: Cancel",590,top+height-46,24,theme::kTextDim);
    }

    if(signout_choice_>=0){hits_.clear();r.fill_rect({0,0,kScreenW,kScreenH},{0,0,0,190});r.fill_round_rect({520,330,880,360},22,theme::kPanel);r.draw_text("Sign out of Plex?",960,380,44,theme::kText,Align::Center);r.draw_text("You will need to sign in again.",960,455,30,theme::kTextDim,Align::Center);for(int i=0;i<2;++i){Rect rc{570+i*400,560,380,80};draw_button(r,rc,i?"Sign out":"Cancel",i==signout_choice_);add_hit(rc,400+i);}}
}

void WatchHistoryScreen::on_enter(){history_plex_=ctx_.catalog();history_emby_=ctx_.catalog(provider::Kind::Emby);load(0);}
void WatchHistoryScreen::load(int start){
    if(busy_||!history_current())return;
    if(history_emby_&&!emby_history_loaded_){
        busy_=true;error_.clear();auto cat=history_emby_;
        ctx_.exec.async<util::Result<std::vector<plex::MediaItem>>>([cat]{return emby::browse(*cat,emby::Browse::RecentlyWatched);},[this,start](auto result){
            if(!history_current())return;
            busy_=false;emby_history_loaded_=true;
            if(result){for(auto& item:*result)items_.push_back(std::move(item));std::stable_sort(items_.begin(),items_.end(),[](const auto& a,const auto& b){return a.last_viewed_at>b.last_viewed_at;});rebuild_rows();}
            else emby_history_error_="Emby watch history unavailable";
            if(history_plex_)load(start);else error_=emby_history_error_;
        },life_);return;
    }
    if(!history_plex_){if(!emby_history_error_.empty()){emby_history_loaded_=false;emby_history_error_.clear();load(0);}return;}
    busy_=true;error_.clear();
    if(account_>0){fetch(start,account_);return;}
    auto tv=ctx_.tv;auto token=ctx_.auth.token;auto server=ctx_.auth.server_id;auto profile=ctx_.auth.profile_uuid;
    ctx_.exec.async<util::Result<int64_t>>([tv,token,server,profile]()mutable{return tv.history_account(token,server,profile);},[this,start](auto result){
        if(!history_current())return;
        if(!result){const bool unavailable=result.error.starts_with("network:")||result.http_status>=500;
            if(unavailable){auto cached=ctx_.auth.history_account;if(!cached&&ctx_.auth.known_server&&ctx_.auth.known_server->owned&&ctx_.auth.profile_uuid.empty())cached=1;if(cached>0){account_=cached;fetch(start,account_);return;}}busy_=false;error_=std::string(history_emby_?"Plex watch history unavailable: ":"Watch history unavailable: ")+result.error;return;}account_=*result;ctx_.auth.history_account=account_;ctx_.save_auth();fetch(start,account_);
    },life_);
}
void WatchHistoryScreen::fetch(int start,int64_t account){
    auto srv=ctx_.server;
    ctx_.exec.async<util::Result<plex::PlexServer::HistoryPage>>([srv,start,account]{return srv->watch_history(account,start,40);},[this,start](auto result){
        if(!history_current())return;
        busy_=false;if(!result){error_=std::string(history_emby_?"Plex watch history unavailable: ":"Watch history unavailable: ")+result.error;return;}
        std::vector<std::pair<std::string,int64_t>> signature;
        for(const auto& item:result->items)signature.emplace_back(item.rating_key,item.last_viewed_at);
        if(start>0&&!signature.empty()&&signature==last_page_){more_=false;error_="Server returned repeated history";return;}
        last_page_=std::move(signature);
        next_=result->next;more_=result->more&&next_>start;
        std::optional<plex::MediaItem> selected;if(focus_>=3&&focus_-3<int(rows_.size()))selected=items_[rows_[focus_-3].item];
        for(auto& item:result->items)items_.push_back(std::move(item));
        if(history_emby_)std::stable_sort(items_.begin(),items_.end(),[](const auto& a,const auto& b){return a.last_viewed_at>b.last_viewed_at;});
        rebuild_rows();
        if(selected&&history_emby_)for(size_t i=0;i<rows_.size();++i){const auto& item=items_[rows_[i].item];if(item.ref()==selected->ref()&&item.last_viewed_at==selected->last_viewed_at){focus_=int(i)+3;reveal_focus();break;}}
        const int count=int(rows_.size());if(focus_>=count+3)focus_=count?count+2:filter_;
    },life_);
}
namespace {
constexpr int history_row_h=84,history_gap=7,history_date_h=29;
constexpr int history_top=250,history_bottom=kScreenH-kMargin;
constexpr int history_height=history_bottom-history_top;
std::pair<std::string,std::string> history_date(int64_t viewed_at){
    std::time_t time=static_cast<std::time_t>(viewed_at);std::tm local{};
    std::string date="Unknown date",clock;
    if(static_cast<int64_t>(time)==viewed_at&&platform::local_time(&time,&local)){
        char buf[64];if(std::strftime(buf,sizeof(buf),"%d %b %Y",&local))date=buf;
        if(std::strftime(buf,sizeof(buf),"%H:%M",&local))clock=buf;
    }
    return {date,clock};
}
}
void WatchHistoryScreen::rebuild_rows(){
    rows_.clear();int y=0;std::string previous;
    for(int i=0;i<int(items_.size());++i){
        const auto& item=items_[i];
        if(filter_!=0&&item.type!=(filter_==1?"movie":"episode"))continue;
        auto [date,clock]=history_date(item.last_viewed_at);
        const bool heading=date!=previous;
        if(heading)y+=history_date_h;
        previous=date;
        rows_.push_back({i,y,heading,std::move(date),std::move(clock)});
        y+=history_row_h+history_gap;
    }
    content_height_=rows_.empty()?0:y-history_gap;
    scroll_=std::clamp(scroll_,0,std::max(0,content_height_-history_height));
}
void WatchHistoryScreen::reveal_focus(){
    const int selected=focus_-3;
    if(selected<0||selected>=int(rows_.size()))return;
    const auto& row=rows_[selected];
    // Reveal the selected card without repacking the other rows. A date heading
    // is part of the scrollable document, not a new heading for every viewport.
    const int top=row.top-(row.heading?history_date_h:0);
    if(top<scroll_)scroll_=top;
    else if(row.top+history_row_h>scroll_+history_height)
        scroll_=row.top+history_row_h-history_height;
    scroll_=std::clamp(scroll_,0,std::max(0,content_height_-history_height));
}
void WatchHistoryScreen::update(int){
    if(busy_||!more_||!error_.empty())return;
    const int n=int(rows_.size());
    if(content_height_<scroll_+history_height||(focus_>=3&&focus_>=n-2))load(next_);
}
void WatchHistoryScreen::on_key(Key k){
    if(k==Key::Back){ctx_.nav.pop();return;}
    if(!history_current())return;
    const int n=int(rows_.size());
    if(k==Key::Left&&focus_<3)focus_=std::max(0,focus_-1);
    if(k==Key::Right&&focus_<3)focus_=std::min(2,focus_+1);
    if(k==Key::Up){if(focus_==3)focus_=filter_;else if(focus_>3)--focus_;}
    if(k==Key::Down){if(focus_<3&&n)focus_=3;else if(focus_>=3&&focus_<2+n)++focus_;else if(!error_.empty()&&!busy_)focus_=3+n;}
    if(k==Key::Up||k==Key::Down)reveal_focus();
    if(k==Key::Ok){
        if(focus_<3){if(filter_!=focus_){filter_=focus_;scroll_=0;rebuild_rows();}return;}
        if(focus_<3+n){auto item=items_[rows_[focus_-3].item];ctx_.nav.push(std::make_unique<DetailScreen>(ctx_,std::move(item)));}
        else if(!error_.empty()&&!busy_){focus_=n?2+n:filter_;load(next_);}
    }
}
void WatchHistoryScreen::focus_hit(int id){if(id>=0&&id<3+int(rows_.size())+int(!error_.empty()))focus_=id;}
void WatchHistoryScreen::draw(IRenderer& r){
    draw_background(r);draw_header(r,"Watch history",ctx_.auth.profile_name);
    if(!history_current()){r.draw_text("Connection changed. Reopen watch history.",kMargin,270,32,theme::kTextDim);return;}
    r.draw_text(history_plex_&&history_emby_?"Plex & Emby":history_plex_?history_plex_->name():history_emby_?history_emby_->name():"",kMargin,120,26,theme::kTextDim);
    if(history_plex_&&!emby_history_error_.empty())r.draw_text(emby_history_error_,kScreenW-kMargin,120,24,theme::kTextDim,Align::Right);
    const char* labels[]={"All","Movies","Episodes"};
    for(int i=0;i<3;++i){Rect rc{kMargin+i*250,165,230,60};draw_chip(r,rc,labels[i],focus_==i,filter_==i);add_hit(rc,i);}
    if(busy_&&items_.empty()){r.draw_text("Loading watch history…",kMargin,270,32,theme::kTextDim);return;}
    const int n=int(rows_.size());
    if(n==0&&error_.empty()&&!more_)r.draw_text("No matching plays",kMargin,340,34,theme::kTextDim);
    const Rect viewport{kMargin,history_top,kScreenW-2*kMargin,history_height};
    r.set_clip(&viewport);
    // Only draw rows/headers intersecting the fixed viewport, including partial
    // rows. All visible elements share one content-space scroll offset.
    auto first=std::lower_bound(rows_.begin(),rows_.end(),scroll_,[](const Row& row,int offset){return row.top+history_row_h<=offset;});
    for(auto it=first;it!=rows_.end();++it){
        const int i=int(it-rows_.begin());const auto& row=*it;
        const int y=history_top+row.top-scroll_;
        if(y-(row.heading?history_date_h:0)>=history_bottom)break;
        if(row.heading&&y>history_top)r.draw_text(row.date,kMargin+12,y-history_date_h,23,theme::kTextDim);
        if(y>=history_bottom)continue;
        const auto& item=items_[row.item];
        Rect rc{kMargin,y,viewport.w,history_row_h};bool focused=focus_==i+3;
        r.fill_round_rect(rc,14,focused?theme::kPanelLight:theme::kPanel);if(focused)r.fill_round_rect({rc.x+5,rc.y+12,5,rc.h-24},2,theme::kAccent);
        auto tex=ctx_.artwork(item,item.card_image(),96,144);if(tex)r.draw_texture_cover(tex,{rc.x+20,rc.y+6,48,72});
        r.draw_text(item_title(item),rc.x+98,rc.y+6,30,theme::kText,Align::Left,1100);
        auto subtitle=item_subtitle(item);if(item.type=="movie")subtitle=subtitle.empty()?"Movie":"Movie · "+subtitle;
        if(history_plex_&&history_emby_)subtitle+=(subtitle.empty()?"":" · ")+std::string(item.source.kind==provider::Kind::Emby?"Emby":"Plex");
        r.draw_text(subtitle,rc.x+98,rc.y+45,24,theme::kTextDim,Align::Left,1100);
        r.draw_text(row.clock,rc.x+rc.w-30,rc.y+27,26,theme::kTextDim,Align::Right,400);
        const int hit_top=std::max(y,history_top),hit_bottom=std::min(y+history_row_h,history_bottom);
        if(hit_bottom>hit_top)add_hit({rc.x,hit_top,rc.w,hit_bottom-hit_top},3+i);
    }
    r.set_clip(nullptr);
    draw_scrollbar(r,{kScreenW-kMargin+8,history_top,5,history_height},content_height_,history_height,scroll_);
    // Keep status and retry outside the scrolling viewport.
    if(!error_.empty()){
        r.draw_text(error_,kMargin+750,183,25,theme::kTextDim,Align::Left,740);
        Rect retry{kScreenW-kMargin-220,165,220,60};draw_button(r,retry,"Retry",focus_==3+n);add_hit(retry,3+n);
    }else if(busy_)r.draw_text("Loading more…",kScreenW-kMargin,183,25,theme::kTextDim,Align::Right);
    else if(!more_&&n&&scroll_+history_height>=content_height_)r.draw_text("End of history",kScreenW-kMargin,183,25,theme::kTextDim,Align::Right);
}

#ifdef WEBZY_TV_LAUNCHER
void LauncherSettingsScreen::update(int dt){
    elapsed_+=std::max(0,dt);if(elapsed_<500)return;elapsed_=0;
    status_=app::launcher_management_status(ctx_.storage,ctx_.now_epoch());
    if(pending_.empty())return;
    if(status_.available&&status_.id==pending_&&!status_.busy){message_=status_.message;pending_.clear();focus_=0;}
    else if(ctx_.now_epoch()>deadline_){message_="No completion received. Check launcher service status before retrying.";pending_.clear();}
}
bool LauncherSettingsScreen::live_on() const {
    // The local effective mode may still be On while a manager status is being
    // upgraded or reconciled. Always offer a way to turn that mode off.
    return status_.live_enabled||app::launcher_mode(ctx_.storage,ctx_.live_service_enabled);
}
void LauncherSettingsScreen::submit_action(){
    pending_=app::request_launcher_management(ctx_.storage,ctx_.now_epoch(),action_);
    deadline_=ctx_.now_epoch()+300;
    message_=pending_.empty()?"Could not submit launcher request. Check the manager status.":"Launcher request submitted.";
}
void LauncherSettingsScreen::on_key(Key k){
    if(k==Key::Back){if(confirm_){confirm_=false;focus_=0;}else ctx_.nav.pop();return;}
    if(!ctx_.launcher_bridge||!ctx_.settings_admin()||ctx_.update_install_submitted)return;
    status_=app::launcher_management_status(ctx_.storage,ctx_.now_epoch());const auto& st=status_;
    if(!st.available||st.busy||!pending_.empty()||checking_live_)return;
    const bool live_option=!st.installed.empty();
    const int max_focus=confirm_?1:live_option?2:st.installed.empty()?0:1;
    if(k==Key::Left||k==Key::Up)focus_=std::max(0,focus_-1);
    if(k==Key::Right||k==Key::Down)focus_=std::min(max_focus,focus_+1);
    focus_=std::clamp(focus_,0,max_focus);
    if(k!=Key::Ok)return;
    if(confirm_){
        confirm_=false;
        if(focus_==1){
            if(action_=="live-enable"||action_=="live-disable"){
                if(!st.live_known){message_="Update the launcher manager using launcher-install before changing Live TV replacement.";focus_=0;return;}
                if(action_=="live-enable"){
                    if(!st.enabled||!st.ready){message_="Enable Webzy Launcher before enabling Live TV replacement.";focus_=0;return;}
                    auto srv=ctx_.server;
                    if(!srv||!ctx_.supports(provider::Capability::LiveTv)){message_="Plex Live TV setup could not be found. Connect a Plex server with Live TV first.";focus_=0;return;}
                    // Validate on demand, not against a possibly stale status snapshot.
                    const auto auth=ctx_.auth;
                    checking_live_=true;message_="Checking Plex Live TV setup…";
                    ctx_.exec.async<util::Result<std::vector<plex::Dvr>>>([srv]{return srv->dvrs();},[this,srv,auth](auto result){
                        checking_live_=false;
                        if(srv!=ctx_.server||auth.scope()!=ctx_.auth.scope()||auth.account_scope!=ctx_.auth.account_scope||auth.token!=ctx_.auth.token||!ctx_.settings_admin()||ctx_.update_install_submitted){message_="Plex account or application state changed. Try again.";return;}
                        if(!result){
                            if(app::temporary_dvr_failure(result)&&app::recent_launcher_live_setup(ctx_.storage,auth,ctx_.now_epoch())){
                                // Do not renew evidence while the server is unavailable.
                                const auto saved=ctx_.storage.read("launcher-live-setup.json");
                                if(!saved||!ctx_.storage.write("launcher-live-setup.json",*saved)){message_="Could not refresh the verified Live TV setup file.";return;}
                                submit_action();return;
                            }
                            if(!app::temporary_dvr_failure(result))app::publish_launcher_live_setup(ctx_.storage,auth,false);
                            message_="Could not verify Plex Live TV setup. ";
                            if(result.http_status>0)message_+="Plex returned HTTP "+std::to_string(result.http_status)+".";
                            else if(result.error.starts_with("network: "))message_+="Plex connection failed.";
                            else message_+="Plex returned an invalid response.";
                            return;
                        }
                        if(!app::publish_launcher_live_setup(ctx_.storage,auth,!result->empty(),ctx_.now_epoch())){message_="Could not save the verified Live TV setup. Check Webzy storage.";return;}
                        if(result->empty()){message_="No Plex Live TV setup found. Configure Live TV on your Plex server first.";return;}
                        submit_action();
                    },life_);
                    focus_=0;return;
                }
            }
            submit_action();
        }
        focus_=0;return;
    }
    if(st.installed.empty()&&focus_==1)return;
    action_=focus_==2?(live_on()?"live-disable":"live-enable"):focus_==1?"update":st.installed.empty()?"install":st.enabled?"disable":"enable";
    confirm_=true;focus_=0;
}
void LauncherSettingsScreen::draw(ui::IRenderer& r){
    draw_background(r);draw_header(r,"Webzy Launcher","Optional webOS integration");
    r.fill_round_rect({80,170,1760,740},24,theme::kPanel);
    const auto& st=status_;
    if(!st.available){
        r.draw_text("Launcher management service unavailable",120,215,38,theme::kText);
        r.draw_text("On a rooted TV, run the launcher or launcher-bootstrap command once.",120,300,30,theme::kTextDim,Align::Left,1650);
        r.draw_text("Glasshouse Bar and the Homebrew startup facility must be available.",120,350,28,theme::kTextDim,Align::Left,1650);return;
    }
    r.draw_text(st.installed.empty()?"Not installed":st.enabled?(st.ready?"Enabled":"Enabled — service unavailable"):"Disabled",120,215,40,theme::kText);
    r.draw_text("Launcher version: "+(st.installed.empty()?std::string("—"):st.installed+(st.official?" (release)":" (local)")),120,280,30,theme::kTextDim);
    r.draw_text("Webzy: "+ctx_.installed_version(),120,328,30,theme::kTextDim);
    r.draw_text("Live TV replacement: "+std::string(live_on()?"On":"Off"),120,380,30,theme::kText);
    r.draw_text("Enabled launchers follow official Webzy updates. Disabled launchers stay disabled.",120,425,28,theme::kTextDim,Align::Left,1650);
    r.draw_text("Install / repair requires a published matching release. Home routing is reversible.",120,470,28,theme::kTextDim,Align::Left,1650);
    const auto notice=st.busy?st.message:!pending_.empty()?std::string("Waiting for launcher manager…"):message_.empty()?st.message:message_;
    int y=530;for(const auto& line:wrap_server_notice(r,notice,28,1650,4)){r.draw_text(line,120,y,28,theme::kText);y+=36;}
    if(ctx_.update_install_submitted){r.draw_text("A Webzy update has already been submitted. Reopen after restarting.",120,715,29,theme::kTextDim);return;}
    if(!ctx_.settings_admin()||st.busy||!pending_.empty()||checking_live_)return;
    if(confirm_)r.draw_text(action_=="live-enable"?"Enable Live TV replacement?":action_=="live-disable"?"Disable Live TV replacement?":"Confirm launcher "+action_+"?",120,715,32,theme::kText);
    Rect a{120,790,480,76};draw_button(r,a,confirm_?"Cancel":st.installed.empty()?"Install launcher":st.enabled?"Disable launcher":"Enable launcher",focus_==0);add_hit(a,0);
    if(confirm_||!st.installed.empty()){Rect b{620,790,480,76};draw_button(r,b,confirm_?"Confirm":"Update / repair",focus_==1);add_hit(b,1);}
    if(!confirm_&&!st.installed.empty()){Rect b{1120,790,640,76};draw_button(r,b,live_on()?"Disable Live TV replacement":"Enable Live TV replacement",focus_==2);add_hit(b,2);}
}

#endif
}  // namespace screens
