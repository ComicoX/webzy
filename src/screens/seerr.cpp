#include "screens/screens.h"
#include "seerr/client.h"
#include "ui/widgets.h"
#include <algorithm>
#include <set>

namespace screens {
using namespace ui;
namespace {
arr::Connection connection(AppContext& ctx){return ctx.settings_admin()?arr::load(ctx.storage,ctx.selected_settings_profile(),arr::Service::Seerr):arr::Connection{};}
class SeerrScreen final : public Screen {
public:
    SeerrScreen(AppContext& c,provider::MediaItem item):Screen(c),item_(std::move(item)),scope_(c.selected_settings_profile()),token_(c.auth.token),connection_(connection(c)),provider_(item_.source.valid()?c.providers.find(item_.source):nullptr){}
    ~SeerrScreen() override{cancel_->store(true);}
    void on_enter() override{refresh();}
    void update(int dt) override{
        if(!current()){cancel_->store(true);ctx_.nav.pop();return;}
        if(busy_||confirm_||!details_.valid()||!message_.empty())return;
        remaining_=std::max(0,remaining_-std::clamp(dt,0,1000));if(!remaining_)refresh();
    }
    void on_key(Key k) override{
        if(!current()){ctx_.nav.pop();return;}
        if(confirm_){if(k==Key::Back){confirm_=false;return;}if(k==Key::Left||k==Key::Right||k==Key::Up||k==Key::Down)yes_=!yes_;if(k==Key::Ok){confirm_=false;if(yes_)submit();}return;}
        // A confirmed request is not cancellable once submitted; prevent leaving
        // without seeing whether Seerr accepted it. Read-only lookups can be left.
        if(k==Key::Back){if(!submitting_)ctx_.nav.pop();return;}
        if(busy_)return;
        const auto rows=actions();if(k==Key::Green&&std::any_of(rows.begin(),rows.end(),[](const auto& row){return row.id==-5&&row.enabled;})){confirm_=true;yes_=false;return;}if(k==Key::Up||k==Key::Left)focus_=std::max(0,focus_-1);if(k==Key::Down||k==Key::Right)focus_=std::min(int(rows.size())-1,focus_+1);
        if(k!=Key::Ok||focus_<0||focus_>=int(rows.size()))return;
        const auto& row=rows[focus_];if(!row.enabled)return;
        if(row.id==-1){refresh();return;}
        if(row.id==-2){ctx_.nav.pop();return;}
        if(row.id==-3){for(const auto& s:details_.seasons)if(s.requestable)selected_.insert(s.number);return;}
        if(row.id==-4){selected_.clear();return;}
        if(row.id==-5){confirm_=true;yes_=false;return;}
        if(selected_.contains(row.id))selected_.erase(row.id);else selected_.insert(row.id);
    }
    void focus_hit(int id) override{if(confirm_){if(id==10001||id==10002)yes_=id==10002;return;}if(!busy_&&id>=0&&id<int(actions().size()))focus_=id;}
    void draw(IRenderer& r) override{
        draw_background(r);draw_header(r,"Seerr",ctx_.auth.profile_name);
        r.draw_text(item_.pretty_title(),kMargin,145,48,theme::kText,Align::Left,1700);
        r.draw_text("Requests use the configured Seerr account and standard quality defaults.",kMargin,207,27,theme::kTextDim,Align::Left,1700);
        const auto text=busy_?(submitting_?"Submitting request…":"Checking Seerr…"):needs_refresh_?"Refresh to check the latest request status":details_.valid()?seerr::status_label(details_.status):details_.error;
        r.draw_text(text,kMargin,250,30,theme::kAccent,Align::Left,1700);
        if(!message_.empty())r.draw_text(message_,kMargin,295,26,theme::kText,Align::Left,1700);
        if(!busy_){
            const auto rows=actions();focus_=std::clamp(focus_,0,int(rows.size())-1);constexpr int shown=8;
            first_=std::clamp(first_,std::max(0,focus_-shown+1),focus_);first_=std::min(first_,std::max(0,int(rows.size())-shown));
            for(int i=first_;i<std::min(first_+shown,int(rows.size()));++i){const auto& row=rows[i];Rect rc{kMargin,354+(i-first_)*75,1740,66};const bool f=i==focus_;draw_list_surface(r,rc,f,row.id>=0&&selected_.contains(row.id));r.draw_text(row.title,rc.x+24,rc.y+15,29,f?theme::kAccentText:row.enabled?theme::kText:theme::kTextDim,Align::Left,1080);if(!row.status.empty())r.draw_text(row.status,rc.x+rc.w-24,rc.y+19,25,f?theme::kAccentText:theme::kTextDim,Align::Right,550);add_hit(rc,i);}
            draw_scrollbar(r,{1832,354,5,shown*75-9},int(rows.size()),shown,first_);
            if(int(rows.size())>shown)r.draw_text(std::to_string(focus_+1)+" / "+std::to_string(rows.size()),1830,972,23,theme::kTextDim,Align::Right);
        }
        r.draw_text(details_.tv&&!selected_.empty()&&!needs_refresh_?"Green / F2: Review selected seasons   ·   Back: title details":"Seerr availability is not a guarantee of playback. Back returns to title details.",kMargin,1020,24,theme::kTextDim,Align::Left,1720);
        if(confirm_){
            hits_.clear();r.fill_rect({0,0,kScreenW,kScreenH},theme::kOverlay);Rect panel{435,325,1050,390};draw_panel(r,panel);
            r.draw_text("Confirm Seerr request",panel.x+44,panel.y+35,40,theme::kText);
            std::string label="Request ";if(details_.tv){label+=std::to_string(selected_.size());label+=" selected season(s) of ";}label+=item_.pretty_title();
            int y=panel.y+100;for(const auto& line:wrap_text(r,label,30,panel.w-88,3)){r.draw_text(line,panel.x+44,y,30,theme::kText);y+=40;}
            if(details_.tv){std::string nums="Seasons: ";size_t count=0;for(int n:selected_){if(count==12){nums+="…";break;}if(count++)nums+=", ";nums+=std::to_string(n);}r.draw_text(nums,panel.x+44,panel.y+218,24,theme::kTextDim,Align::Left,panel.w-88);}
            r.draw_text("Seerr may automatically approve this request.",panel.x+44,panel.y+253,25,theme::kTextDim,Align::Left,panel.w-88);
            Rect no{panel.x+44,panel.y+290,450,68},yes{panel.x+556,panel.y+290,450,68};draw_button(r,no,"Cancel",!yes_);draw_button(r,yes,"Request",yes_);add_hit(no,10001);add_hit(yes,10002);
        }
    }
private:
    struct Row{int id;std::string title,status;bool enabled=true;};
    std::vector<Row> actions() const{
        std::vector<Row> rows;
        if(details_.valid()&&!needs_refresh_){
            if(details_.tv){
                const bool any=std::any_of(details_.seasons.begin(),details_.seasons.end(),[](const auto& s){return s.requestable;});
                if(any){rows.push_back({-3,"Select all requestable seasons",""});rows.push_back({-4,"Clear selection",""});}
                for(const auto& s:details_.seasons){std::string title="Season ";title+=std::to_string(s.number);if(s.requestable)title+=selected_.contains(s.number)?"  ·  Selected":"  ·  Select";rows.push_back({s.number,std::move(title),seerr::status_label(s.status),s.requestable});}
                if(any)rows.push_back({-5,"Review request",std::to_string(selected_.size())+" selected",!selected_.empty()});
            }else if(details_.requestable)rows.push_back({-5,"Request movie",""});
        }
        rows.push_back({-1,"Refresh status",""});rows.push_back({-2,"Back",""});return rows;
    }
    bool current(bool check_connection=false)const{return ctx_.settings_admin()&&!scope_.empty()&&ctx_.selected_settings_profile()==scope_&&ctx_.auth.token==token_&&(!check_connection||connection_==connection(ctx_))&&(!item_.source.valid()||(provider_&&ctx_.providers.current(provider_)));}
    void refresh(){
        if(busy_||!current(true))return;
        busy_=true;needs_refresh_=false;message_.clear();auto* http=&ctx_.http;auto c=connection_;auto item=item_;auto cancel=cancel_;
        ctx_.exec.async<seerr::Details>([http,c,item,cancel]{return seerr::fetch(*http,c,item,[cancel]{return cancel->load();});},[this](auto result){busy_=false;if(!current(true))return;details_=std::move(result);remaining_=30000;std::erase_if(selected_,[this](int n){return std::none_of(details_.seasons.begin(),details_.seasons.end(),[&](const auto& s){return s.number==n&&s.requestable;});});focus_=std::clamp(focus_,0,int(actions().size())-1);},life_);
    }
    void submit(){
        if(busy_||!current(true)||!details_.valid()||needs_refresh_)return;
        busy_=submitting_=true;auto* http=&ctx_.http;auto c=connection_;auto item=item_;auto cancel=cancel_;const int id=details_.id;auto seasons=selected_;
        ctx_.exec.async<seerr::RequestResult>([http,c,item,cancel,id,seasons]{return seerr::submit(*http,c,item,id,seasons,[cancel]{return cancel->load();});},[this](auto result){busy_=submitting_=false;if(!current(true))return;message_=std::move(result.message);needs_refresh_=true;selected_.clear();focus_=0;first_=0;},life_);
    }
    provider::MediaItem item_;std::string scope_,token_;arr::Connection connection_;std::shared_ptr<provider::Catalog> provider_;
    std::shared_ptr<std::atomic_bool> cancel_=std::make_shared<std::atomic_bool>(false);
    seerr::Details details_;std::set<int> selected_;std::string message_;int focus_=0,first_=0,remaining_=0;bool busy_=false,submitting_=false,confirm_=false,yes_=false,needs_refresh_=false;
};
}
bool seerr_enabled(AppContext& ctx){return connection(ctx).configured();}
std::unique_ptr<ui::Screen> seerr_request_screen(AppContext& ctx,provider::MediaItem item){return std::make_unique<SeerrScreen>(ctx,std::move(item));}
}
