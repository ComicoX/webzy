#include "screens/screens.h"
#include "ui/widgets.h"
#include <algorithm>
namespace screens {
using namespace ui;
namespace {
constexpr std::string_view letters="1234567890qwertyuiopasdfghjkl-zxcvbnm./:";
constexpr std::string_view symbols="!@#$%^&*()[]{}<>?=+_~`|\\;\"',-0123456789:";
constexpr int shift_key=40,symbol_key=41,space_key=42,delete_key=43,clear_key=44,done_key=45;
std::string mask(const std::string& value){return std::string(std::min<size_t>(value.size(),48),'*');}
}
void EmbyAccountScreen::on_enter(){
    if(has_session()){fields_[0]=ctx_.emby_auth.endpoint;fields_[1]=ctx_.emby_auth.user_name;}
    else discover(false);
}
void EmbyAccountScreen::discover(bool select){
    if(scanning_)return;
    if(select&&!servers_.empty()){selecting_server_=true;server_focus_=0;return;}
    if(!ctx_.emby_discovery){if(select)error_="No local servers found. Enter an address.";return;}
    scanning_=true;auto discovery=ctx_.emby_discovery;
    ctx_.exec.async<std::vector<emby::LanServer>>([discovery]{return discovery();},[this,select](auto found){
        scanning_=false;servers_=std::move(found);if(servers_.size()>8)servers_.resize(8);
        if(has_session()||ctx_.emby_busy||connect_mode_)return;
        if(servers_.size()==1&&fields_[0].empty()&&editing_!=0){fields_[0]=servers_[0].address;discovered_id_=servers_[0].id;}
        if(select&&!modal()&&focus_==4){if(servers_.empty())error_="No local servers found. Enter an address.";else{selecting_server_=true;server_focus_=0;}}
    },life_);
}
void EmbyAccountScreen::leave(){if(!root_||return_to_library_){ctx_.nav.pop();return;}if(!ctx_.auth.token.empty()&&!ctx_.standalone_emby()){ctx_.nav.reset(std::make_unique<BootScreen>(ctx_));return;}ctx_.quit=true;}
void EmbyAccountScreen::open_edit(int index){editing_=index;draft_=fields_[index];replace_=!draft_.empty();key_=keyboard()?0:done_key;shift_=false;symbols_=false;error_.clear();}
void EmbyAccountScreen::on_text(const std::string& text){
    if(!wants_text_input())return;
    if(text=="\x01"){replace_=true;return;}
    if(text=="\b"){if(replace_)draft_.clear();else if(!draft_.empty()){size_t i=draft_.size()-1;while(i>0&&(static_cast<unsigned char>(draft_[i])&0xc0)==0x80)--i;draft_.erase(i);}replace_=false;error_.clear();return;}
    if(std::any_of(text.begin(),text.end(),[](unsigned char c){return c<32||c==127;})){error_="Unsupported input.";return;}
    const size_t limit=editing_==2?1024:512;if((replace_?0:draft_.size())+text.size()>limit){error_="Input is too long.";return;}
    if(replace_){draft_.clear();replace_=false;}draft_+=text;error_.clear();
}
void EmbyAccountScreen::toggle_connect_mode(){
    connect_mode_=!connect_mode_;fields_[1].clear();fields_[2].clear();draft_.clear();error_.clear();ctx_.emby_error.clear();connect_servers_.clear();focus_=connect_mode_?1:0;
}
void EmbyAccountScreen::select_connect_server(){
    if(server_focus_<0||server_focus_>=int(connect_servers_.size()))return;
    auto selected=connect_servers_[server_focus_];connect_servers_.clear();selecting_connect_=false;ctx_.emby_busy=true;
    auto* http=&ctx_.http;auto id=ctx_.identity;bool allow=ctx_.settings.emby_allow_insecure;
    ctx_.exec.async<util::Result<emby::Session>>([http,id,selected,allow]{return emby::connect_server(*http,id,selected,allow);},[this](auto result){finish_login(std::move(result));},life_);
}
void EmbyAccountScreen::submit(){
    if(ctx_.emby_busy)return;
    if(!add_&&!ctx_.auth.token.empty()){error_="Use profile matching to sign in to Emby.";return;}
    if(connect_mode_){
        if(fields_[1].empty()||fields_[2].empty()){error_="Enter your Emby Connect username and password.";return;}
        auto* http=&ctx_.http;auto id=ctx_.identity;auto username=fields_[1],password=std::move(fields_[2]);fields_[2].clear();draft_.clear();error_.clear();ctx_.emby_error.clear();ctx_.emby_busy=true;
        ctx_.exec.async<util::Result<std::vector<emby::ConnectServer>>>([http,id,username,password]{return emby::connect_servers(*http,id,username,password);},[this](auto result){
            ctx_.emby_busy=false;if(!result){error_=result.error;return;}
            connect_servers_=std::move(*result);selecting_connect_=true;server_focus_=0;connect_first_=0;
        },life_);return;
    }
    auto address=fields_[0];if(address.empty()||fields_[1].empty()){error_="Enter a server address and username.";return;}
    auto canonical=emby::normalize_address(address.find("://")==std::string::npos?"https://"+address:address);
    if(!canonical){error_="Enter a valid server address.";return;}
    if(!emby::address_allowed(*canonical,ctx_.settings.emby_allow_insecure)){error_="Enable Allow insecure connections to use HTTP.";return;}
    auto* http=&ctx_.http;auto id=ctx_.identity;auto username=fields_[1],password=std::move(fields_[2]);fields_[2].clear();draft_.clear();error_.clear();ctx_.emby_error.clear();ctx_.emby_busy=true;
    bool allow=ctx_.settings.emby_allow_insecure;auto expected=discovered_id_;
    ctx_.exec.async<util::Result<emby::Session>>([http,id,address,username,password,allow,expected]{return emby::authenticate(*http,id,address,username,password,allow,expected);},[this](auto result){finish_login(std::move(result));},life_);
}
void EmbyAccountScreen::finish_login(util::Result<emby::Session> result){
        ctx_.emby_busy=false;if(!result){error_=result.error;return;}
        auto profiles=ctx_.emby_profiles;
        const bool standalone=ctx_.auth.token.empty();
        if(!profiles.put(*result,standalone)){error_="Too many Emby users.";return;}
        if(standalone&&!add_)profiles.standalone_selected=result->scope().key();
        if(setup_&&!app::begin_profile_setup(ctx_.storage,2)){error_="Could not save profile setup.";return;}
        if(!profiles.save(ctx_.storage)){error_="Could not save the Emby session.";return;}
        if(setup_)ctx_.settings.profile_setup_mode=2;
        ctx_.emby_profiles=std::move(profiles);
        if(add_){ctx_.refresh_emby_selection();if(manage_after_add_)ctx_.nav.replace(std::make_unique<ProfileMatchScreen>(ctx_,false));else ctx_.nav.pop();return;}
        if(!ctx_.bind_emby(*result)){error_="Could not connect Emby.";return;}
        added_during_setup_=setup_;fields_[0]=result->endpoint;fields_[1]=result->user_name;focus_=setup_?90:0;
}
void EmbyAccountScreen::retry(){
    if(ctx_.emby_busy||!ctx_.emby_auth.valid())return;
    auto saved=ctx_.emby_auth;auto* http=&ctx_.http;auto id=ctx_.identity;bool allow=ctx_.settings.emby_allow_insecure;ctx_.emby_busy=true;error_.clear();ctx_.emby_error.clear();
    ctx_.exec.async<util::Result<emby::Session>>([http,id,saved,allow]{return emby::restore(*http,id,saved,allow);},[this,saved](auto result){ctx_.emby_busy=false;if(result){if(!ctx_.bind_restored_emby(saved,*result))error_="Could not save the verified Emby session.";}else{ctx_.providers.disconnect(provider::Kind::Emby);if(result.http_status==401)ctx_.forget_emby();error_=result.error;}focus_=0;},life_);
}
void EmbyAccountScreen::signout(){
    auto saved=ctx_.emby_auth;auto* http=&ctx_.http;auto id=ctx_.identity;bool allow=ctx_.settings.emby_allow_insecure;ctx_.forget_emby();ctx_.emby_error.clear();fields_[2].clear();ctx_.emby_busy=true;confirm_=false;focus_=0;error_.clear();
    ctx_.exec.async<util::Result<bool>>([http,id,saved,allow]{return emby::logout(*http,id,saved,allow);},[this](auto result){ctx_.emby_busy=false;if(!result)error_="Signed out locally. Server token revocation could not be confirmed.";if(root_&&(!ctx_.auth.token.empty()||!ctx_.emby_profiles.entries.empty()))ctx_.nav.reset(std::make_unique<ProfileScreen>(ctx_,true,true));},life_);
}
void EmbyAccountScreen::focus_hit(int id){
    if(ctx_.emby_busy)return;
    if(selecting_connect_){if(id>=400&&id<400+int(connect_servers_.size()))server_focus_=id-400;return;}
    if(selecting_server_){if(id>=300&&id<=300+int(servers_.size()))server_focus_=id-300;return;}
    if(confirm_){if(id==100||id==101)focus_=id-100;return;}
    if(editing_>=0){if(id>=200&&id<=245)key_=id-200;return;}
    if(id>=0&&id<=last_option())focus_=id;
}
void EmbyAccountScreen::on_key(Key k){
    if(ctx_.emby_busy)return;
    if(selecting_connect_){
        if(k==Key::Back){selecting_connect_=false;connect_servers_.clear();return;}
        if(k==Key::Up)server_focus_=std::max(0,server_focus_-1);
        if(k==Key::Down)server_focus_=std::min(int(connect_servers_.size())-1,server_focus_+1);
        connect_first_=std::clamp(connect_first_,std::max(0,server_focus_-7),server_focus_);
        if(k==Key::Ok)select_connect_server();
        return;
    }
    if(selecting_server_){
        if(k==Key::Back){selecting_server_=false;return;}
        if(k==Key::Up)server_focus_=std::max(0,server_focus_-1);
        if(k==Key::Down)server_focus_=std::min(int(servers_.size()),server_focus_+1);
        if(k==Key::Ok){
            if(server_focus_==int(servers_.size())){selecting_server_=false;servers_.clear();focus_=4;discover(true);}
            else if(!servers_.empty()){auto& server=servers_[server_focus_];fields_[0]=server.address;discovered_id_=server.id;selecting_server_=false;focus_=0;error_.clear();}
        }
        return;
    }
    if(confirm_){if(k==Key::Back){confirm_=false;focus_=1;}else if(k==Key::Left||k==Key::Right)focus_=1-focus_;else if(k==Key::Ok){if(focus_==1)signout();else{confirm_=false;focus_=1;}}return;}
    if(editing_>=0){
        if(k==Key::Back){editing_=-1;draft_.clear();error_.clear();return;}
        if(k==Key::Green){key_=done_key;k=Key::Ok;}
        if(k==Key::Left||k==Key::Right){if(key_<40)key_=std::clamp(key_+(k==Key::Right?1:-1),key_/10*10,key_/10*10+9);else key_=std::clamp(key_+(k==Key::Right?1:-1),keyboard()?40:done_key,done_key);}
        if(keyboard()&&k==Key::Up){if(key_>=40)key_=30+std::min(9,(key_-40)*2);else if(key_>=10)key_-=10;}
        if(keyboard()&&k==Key::Down){if(key_<30)key_+=10;else if(key_<40)key_=40+std::min(5,(key_%10)*6/10);}
        if(k==Key::Ok){if(key_==done_key){if(!error_.empty())return;if(editing_==0&&(!replace_||fields_[0]!=draft_))discovered_id_.clear();fields_[editing_]=std::move(draft_);editing_=-1;error_.clear();}else if(key_==shift_key)shift_=!shift_;else if(key_==symbol_key)symbols_=!symbols_;else if(key_==space_key)on_text(" ");else if(key_==delete_key)on_text("\b");else if(key_==clear_key){draft_.clear();replace_=false;error_.clear();}else if(keyboard()&&key_>=0&&key_<40){auto layout=symbols_?symbols:letters;if(size_t(key_)<layout.size()){char c=layout[key_];if(shift_&&c>='a'&&c<='z')c=char(c-'a'+'A');on_text(std::string(1,c));}}}
        return;
    }
    const bool saved=has_session();const int last=last_option();
    if(k==Key::Back){leave();return;}
    if(k==Key::Up)focus_=std::max(!saved&&connect_mode_?1:0,focus_-1);
    if(k==Key::Down)focus_=std::min(last,focus_+1);
    if(!saved&&connect_mode_&&focus_==4)focus_=k==Key::Up?3:5;
    if(k!=Key::Ok)return;
    auto toggle=[&]{ctx_.toggle_emby_insecure();error_.clear();};
    auto done=[&]{if(root_&&ctx_.auth.token.empty())ctx_.nav.reset(std::make_unique<LoginScreen>(ctx_));else if(root_)ctx_.nav.push(std::make_unique<ProfileScreen>(ctx_,false));else leave();};
    if(saved){if(focus_==0)retry();else if(focus_==1){confirm_=true;focus_=0;}else if(focus_==2)toggle();else if(focus_==3&&!setup_)done();else if(focus_==4&&root_){if(ctx_.auth.token.empty())ctx_.nav.push(std::make_unique<ProfileMatchScreen>(ctx_,false));else ctx_.nav.push(std::make_unique<ProfileScreen>(ctx_,false));}}
    else{if(focus_==0&&connect_mode_)toggle_connect_mode();else if(focus_<3)open_edit(focus_);else if(focus_==3)toggle();else if(focus_==4){if(connect_mode_)toggle_connect_mode();else discover(true);}else if(focus_==5)submit();else if(focus_==6&&!setup_)done();else if(focus_==last)toggle_connect_mode();}
}
void EmbyAccountScreen::draw(IRenderer& r){
    draw_background(r);draw_header(r,"Emby account");
    draw_account(r,{420,145,1080,835});draw_overlays(r);
}
void EmbyAccountScreen::draw_account(IRenderer& r,Rect pane){
    const bool saved=has_session();const int x=pane.x+36,y=pane.y,w=pane.w-72,cx=pane.x+pane.w/2;
    r.fill_round_rect(pane,24,theme::kPanel);
    r.draw_text("Emby",x,y+26,42,theme::kAccent);
    r.draw_text(add_?"Add Emby user":ctx_.emby_status(),x,y+84,27,!add_&&ctx_.catalog(provider::Kind::Emby)?theme::kGreen:theme::kTextDim);
    if(ctx_.emby_busy){r.draw_text("Connecting to Emby...",cx,y+320,36,theme::kText,Align::Center,w);return;}
    auto button=[&](int row,int yy,const std::string& value){Rect rc{x,yy,w,55};draw_button(r,rc,value,focus_==row);add_hit(rc,row);};
    auto toggle=[&](int row,int yy){Rect rc{x,yy,w,55};const bool f=focus_==row;const bool on=ctx_.settings.emby_allow_insecure;
        r.fill_round_rect(rc,12,f?theme::kPanelLight:theme::kPanel);if(f)r.fill_round_rect({rc.x,rc.y+7,5,rc.h-14},2,theme::kAccent);
        r.draw_text("Allow insecure connections",x+14,yy+13,26,theme::kText,Align::Left,w-98);
        r.fill_round_rect({x+w-58,yy+10,34,34},6,on?theme::kAccent:theme::kPanelLight);
        if(on){r.fill_round_rect({x+w-50,yy+27,10,5},2,theme::kAccentText);r.fill_round_rect({x+w-40,yy+19,5,13},2,theme::kAccentText);}
        add_hit(rc,row);
    };
    if(saved){
        r.draw_text(ctx_.emby_auth.server_name.empty()?"Emby":ctx_.emby_auth.server_name,x,y+146,39,theme::kText,Align::Left,w);
        r.draw_text(ctx_.emby_auth.user_name,x,y+200,30,theme::kTextDim,Align::Left,w);
        r.draw_text(ctx_.emby_auth.endpoint,x,y+247,25,theme::kTextDim,Align::Left,w);
        button(0,y+314,"Reconnect");button(1,y+382,"Sign out of Emby");toggle(2,y+450);
        if(!setup_)button(3,y+529,root_?(ctx_.auth.token.empty()?"Add Plex":"Switch profile"):"Done");
        if(root_&&!setup_&&ctx_.auth.token.empty())button(4,y+597,"Emby profiles");

    }else{
        const char* labels[]={connect_mode_?"Sign-in method":"Server address",connect_mode_?"Username or email":"Username","Password"};
        for(int i=0;i<3;++i){int yy=y+124+i*88;r.draw_text(labels[i],x,yy,25,theme::kTextDim);
            Rect rc{x,yy+30,w,53};const bool f=focus_==i;r.fill_round_rect(rc,10,theme::kPanelLight);if(f)r.fill_round_rect({rc.x,rc.y+6,5,rc.h-12},2,theme::kAccent);
            auto value=i==0&&connect_mode_?std::string("Emby Connect"):i==2?mask(fields_[i]):fields_[i];if(value.empty())value=i==0?"Address or hostname":i==1?"Enter username":"Enter password";
            r.draw_text(value,x+16,rc.y+11,27,fields_[i].empty()?theme::kTextDim:theme::kText,Align::Left,w-32);if(i!=0||!connect_mode_)add_hit(rc,i);
        }
        toggle(3,y+395);
        if(!connect_mode_)button(4,y+465,scanning_?"Finding local servers...":servers_.empty()?"Find local servers":"Local servers ("+std::to_string(servers_.size())+")");
        if(connect_mode_)r.draw_text("HTTP sends credentials without encryption.",cx,y+480,24,theme::kTextDim,Align::Center,w);
        button(5,y+532,"Sign in");
        if(!setup_)button(6,y+599,root_?(ctx_.auth.token.empty()?"Back to sign-in":"Switch profile"):"Cancel");
        button(setup_?6:7,y+(setup_?599:667),connect_mode_?"Use server address":"Sign in with Emby Connect");
        if(!setup_&&!connect_mode_)r.draw_text("HTTP sends credentials without encryption.",cx,y+731,24,theme::kTextDim,Align::Center,w);
    }
    auto message=error_.empty()?ctx_.emby_error:error_;if(!message.empty()){
        int yy=y+(setup_?660:765);for(const auto& line:wrap_text(r,message,24,w,2)){r.draw_text(line,cx,yy,24,theme::kAccent,Align::Center,w);yy+=29;}
    }
}
void EmbyAccountScreen::draw_overlays(IRenderer& r){
    if(selecting_connect_){hits_.clear();r.fill_rect({0,0,kScreenW,kScreenH},{0,0,0,220});r.fill_round_rect({360,135,1200,810},24,theme::kPanel);
        r.draw_text("Choose an Emby Connect server",960,175,40,theme::kText,Align::Center);
        for(int i=connect_first_;i<std::min(connect_first_+8,int(connect_servers_.size()));++i){Rect rc{420,245+(i-connect_first_)*80,1080,70};const auto& server=connect_servers_[i];draw_button(r,rc,server.name.empty()?"Emby server":server.name,server_focus_==i);add_hit(rc,400+i);}
        r.draw_text("Back to cancel",960,902,26,theme::kTextDim,Align::Center);return;
    }
    if(selecting_server_){hits_.clear();r.fill_rect({0,0,kScreenW,kScreenH},{0,0,0,220});r.fill_round_rect({360,135,1200,810},24,theme::kPanel);
        r.draw_text("Local Emby servers",960,175,40,theme::kText,Align::Center);
        for(int i=0;i<int(servers_.size());++i){Rect rc{420,245+i*80,1080,70};const auto& server=servers_[i];draw_button(r,rc,(server.name.empty()?"Emby":server.name)+"  •  "+server.address,server_focus_==i);add_hit(rc,300+i);}
        Rect refresh{420,245+int(servers_.size())*80,1080,55};draw_button(r,refresh,"Scan again",server_focus_==int(servers_.size()));add_hit(refresh,300+int(servers_.size()));
        return;
    }
    if(editing_>=0){hits_.clear();r.fill_rect({0,0,kScreenW,kScreenH},{0,0,0,220});r.fill_round_rect({360,190,1200,690},24,theme::kPanel);const char* labels[]={"Server address",connect_mode_?"Username or email":"Username","Password"};r.draw_text(labels[editing_],960,235,40,theme::kText,Align::Center);r.fill_round_rect({430,310,1060,85},12,theme::kPanelLight);r.draw_text(editing_==2?mask(draft_):draft_,450,332,32,replace_?theme::kAccent:theme::kText,Align::Left,1020);
        if(keyboard()){auto layout=symbols_?symbols:letters;for(int i=0;i<40;++i){if(size_t(i)>=layout.size())continue;char c=layout[i];if(shift_&&c>='a'&&c<='z')c=char(c-'a'+'A');Rect rc{430+(i%10)*106,435+(i/10)*70,96,60};draw_button(r,rc,std::string(1,c),key_==i);add_hit(rc,200+i);}const char* controls[]={"Shift","Symbols","Space","Delete","Clear","Done"};for(int i=0;i<6;++i){Rect rc{430+i*178,735,166,65};draw_button(r,rc,controls[i],key_==40+i);add_hit(rc,240+i);}}
        else{Rect rc{740,530,440,72};draw_button(r,rc,"Done",true);add_hit(rc,245);}
        if(!error_.empty())r.draw_text(error_,960,825,25,theme::kAccent,Align::Center,1040);
    }
    if(confirm_){hits_.clear();r.fill_rect({0,0,kScreenW,kScreenH},{0,0,0,200});r.fill_round_rect({520,330,880,360},22,theme::kPanel);r.draw_text("Sign out of Emby?",960,410,44,theme::kText,Align::Center);for(int i=0;i<2;++i){Rect rc{570+i*400,560,380,80};draw_button(r,rc,i?"Sign out":"Cancel",focus_==i);add_hit(rc,100+i);}}
}
}
