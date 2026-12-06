#include "screens/screens.h"
#ifdef WEBZY_TV_LAUNCHER
#include "app/launcher_management.h"
#endif
#include "ui/widgets.h"
namespace screens {
using namespace ui;
void UpdateScreen::on_enter(){
    ctx_.update_prompt_handled=true;ctx_.startup_update_prompt=false;
    if(startup_&&ctx_.update_release&&ctx_.update_release->available){release_=ctx_.update_release;status_=ctx_.update_platform=="webos-migration"?"New Webzy app is ready to install":"Webzy "+release_->version+" is available";confirm_=true;focus_=0;}else check();
}
void UpdateScreen::check(){
    if(busy_||submitted_)return;
    if(ctx_.update_install_submitted){submitted_=true;status_="Update request already submitted. Check the installed version after restarting Webzy.";return;}
    release_.reset();confirm_=false;focus_=0;
    if(ctx_.update_repository.empty()){status_="No update repository configured";return;}
    busy_=true;status_="Checking for updates…";
    auto* http=&ctx_.http;auto repo=ctx_.update_repository,version=ctx_.installed_version(),platform=ctx_.update_platform;
    ctx_.exec.async<util::Result<app::UpdateRelease>>([http,repo,version,platform]{return app::check_update(*http,repo,version,platform);},[this](auto r){busy_=false;if(!r){status_=r.error;return;}release_=std::move(*r);ctx_.update_release=release_;status_=release_->available?(ctx_.update_platform=="webos-migration"?"New Webzy app is ready to install":"Webzy "+release_->version+" is available"):"You're up to date";confirm_=release_->available&&bool(ctx_.install_update);focus_=0;},life_);
}
void UpdateScreen::install(){
    if(busy_||submitted_||!release_||!release_->available||!ctx_.install_update)return;
#ifdef WEBZY_TV_LAUNCHER
    if(ctx_.launcher_bridge){
        const auto launcher=app::launcher_management_status(ctx_.storage,ctx_.now_epoch());
        if(launcher.busy||app::launcher_management_pending(ctx_.storage,ctx_.now_epoch())){confirm_=false;status_="Launcher operation pending. Wait for it to complete before updating Webzy.";return;}
    }
#endif
    busy_=true;confirm_=false;status_="Downloading, verifying and requesting installation…";
    auto* http=&ctx_.http;auto repo=ctx_.update_repository,version=release_->version;auto installer=ctx_.install_update;auto platform=ctx_.update_platform;
    ctx_.exec.async<util::Result<bool>>([http,repo,version,installer,platform]{auto p=app::update_package(*http,repo,version,platform);if(!p)return util::Result<bool>::fail(p.error);return installer(*p);},[this](auto r){busy_=false;submitted_=bool(r);if(submitted_)ctx_.update_install_submitted=true;if(r&&*r&&(ctx_.update_platform=="linux-x86_64"||ctx_.update_platform=="windows-x86_64")){ctx_.restart_after_update=true;ctx_.quit=true;}status_=r?(*r?(ctx_.update_platform=="linux-x86_64"?"Update installed. Restarting Webzy…":"Installer helper started. Waiting for verified installation and relaunch."):"Installer status unknown. Check the installed version before retrying."):r.error;},life_);
}
void UpdateScreen::on_key(Key k){
    if(k==Key::Back){if(confirm_){if(startup_){ctx_.nav.pop();return;}confirm_=false;focus_=0;return;}if(!busy_)ctx_.nav.pop();return;}
    if(busy_||submitted_)return;
    if(k==Key::Left||k==Key::Up)focus_=0;
    if((k==Key::Right||k==Key::Down)&&ctx_.install_update&&release_&&release_->available)focus_=1;
    if(k!=Key::Ok)return;
    if(confirm_){if(focus_==1)install();else if(startup_)ctx_.nav.pop();else confirm_=false;return;}
    if(focus_==1&&ctx_.install_update&&release_&&release_->available){confirm_=true;focus_=0;}else if(!ctx_.update_repository.empty())check();
}
void UpdateScreen::draw(IRenderer& r){
    const bool migration=ctx_.update_platform=="webos-migration";
    draw_background(r);draw_header(r,migration?"Move to the new Webzy":"Software update","Webzy "+ctx_.installed_version());
    r.fill_round_rect({80,170,1760,740},24,theme::kPanel);
    r.draw_text(status_,120,215,40,theme::kText,Align::Left,1680);
    if(ctx_.update_repository.empty()){r.draw_text("Updates are disabled until the GitHub repository is configured in the build.",120,300,30,theme::kTextDim,Align::Left,1680);return;}
    r.draw_text(migration?"Install the new Webzy app with its new application ID.":"Repository: "+ctx_.update_repository,120,285,27,theme::kTextDim,Align::Left,1680);
    if(migration)r.draw_text("Keep this app until the new app launches and your settings and playback work.",120,320,26,theme::kTextDim,Align::Left,1680);
    if(release_&&!release_->notes.empty()){
        constexpr int top=350, bottom=688, font=26, step=34;
        constexpr int max_lines=1+(bottom-top-font)/step;
        int y=top;
        for(const auto& l:wrap_server_notice(r,release_->notes,font,1650,max_lines)){
            r.draw_text(l,120,y,font,theme::kTextDim);y+=step;
        }
    }
    if(busy_||submitted_)return;
    if(confirm_)r.draw_text(migration?"Install and open the new Webzy app?":"Install this release and relaunch Webzy?",120,700,32,theme::kText);
    Rect a{120,790,440,76};draw_button(r,a,confirm_?"No":"Check again",focus_==0);add_hit(a,0);
    if(release_&&release_->available&&!ctx_.install_update)r.draw_text(ctx_.update_platform=="windows-x86_64"?"Install Webzy in a dedicated writable portable folder to enable updates.":"This build does not include an update installer.",120,700,28,theme::kTextDim,Align::Left,1680);
    if(release_&&release_->available&&ctx_.install_update){Rect b{580,790,500,76};draw_button(r,b,confirm_?"Yes":"Install update",focus_==1);add_hit(b,1);}
}
}
