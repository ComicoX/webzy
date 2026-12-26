#include <limits>
#include "preview_fixture.h"
// End-to-end flows: the real App, real screens, real Plex client; fake network and renderer.
#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <memory>
#include <thread>

#include "app/app.h"
#include "app/quality_display.h"
#include "app/home_shelves.h"
#ifdef WEBZY_TV_LAUNCHER
#include "app/launcher_management.h"
#endif
#include "app/preferred_versions.h"
#include "app/preferred_provider.h"
#include "plex/parse.h"
#include "provider/merged.h"
#include "provider/upcoming.h"
#include "emby/live_tv.h"
#include "plex/media_versions.h"
#include "plex/preplay_tracks.h"
#include "platform/desktop_instance.h"
#include "platform/internal_containers.h"
#include "screens/screens.h"
#include "seerr/client.h"
#include "check.h"
#include "fake_http.h"
#include "fixtures.h"
#include "null_renderer.h"
#include "ui/wall_clock.h"
#include "ui/saver_animation.h"
#include "playback/mock_engine.h"
#include "util/log.h"
#include <fstream>
#include <iterator>
#include "util/strutil.h"
#include "ui/widgets.h"
#include "ui/theme.h"

using ui::Key;

namespace {

// Mock engine that can also hand out a (blank) video frame, like the desktop mpv engine.
struct FrameEngine : webzy::MockPlaybackEngine {
    using MockPlaybackEngine::MockPlaybackEngine;
    bool frames = false;
    bool pending_seek = false;
    bool use_presentation_clock=false;
    std::optional<int64_t> presentation_clock;
    std::optional<int64_t> subtitle_position_ms() const override {
        if(use_presentation_clock)return progress_valid()&&!seek_pending()?presentation_clock:std::nullopt;
        return MockPlaybackEngine::subtitle_position_ms();
    }
    bool valid_progress = true, buffering_now = false;
    bool progress_valid() const override { return valid_progress&&!interrupted; }
    bool buffering() const override { return buffering_now || MockPlaybackEngine::buffering(); }
    bool software_decode = false;
    bool local_gain=false;int boost=100;
    bool client_subtitles=true;
    bool supports_client_subtitles() const override {return client_subtitles;}
    std::vector<std::string> details;
    std::vector<std::string> playback_details() override {return details;}
    webzy::PlaybackStatistics statistics;
    mutable int statistics_queries=0;
    webzy::PlaybackStatistics playback_statistics() const override {++statistics_queries;return statistics;}
    std::string subtitle_rendering_method() override {return "Local test renderer";}
    bool handles_transcoded_audio_gain() const override {return local_gain;}
    void set_presentation_preferences(int,int value) override {boost=value;}
    webzy::SubtitleStyle appearance;int appearance_size=100,appearance_calls=0,loads=0;
    void set_subtitle_style(const webzy::SubtitleStyle& s,int size) override {appearance=s;appearance_size=size;++appearance_calls;}
    bool using_software_video_decode() const override {return software_decode;}
    int seek_calls=0;
    void seek_ms(int64_t p) override { ++seek_calls; MockPlaybackEngine::seek_ms(p); }
    bool seek_pending() const override { return pending_seek; }
    std::string last_url;
    bool reject_next_original=false;
    bool interrupted=false,interrupted_paused=false,transport_failure=false;
    webzy::PlaybackState state() const override {return interrupted?webzy::PlaybackState::Error:MockPlaybackEngine::state();}
    bool transient_network_failure() const override {return interrupted&&transport_failure;}
    bool recovery_paused() const override {return interrupted_paused;}
    void stop() override {interrupted=false;MockPlaybackEngine::stop();}
    bool load(const webzy::PlaybackSource& src) override { last_url = src.url; interrupted=false; ++loads; if(reject_next_original&&!src.hls){reject_next_original=false;return false;} return webzy::MockPlaybackEngine::load(src); }
    std::vector<uint8_t> px = std::vector<uint8_t>(16 * 9 * 4, 0);
    bool video_frame(webzy::VideoFrame& f) override {
        if (!frames) return false;
        f = {px.data(), 16, 9, 16 * 4};
        return true;
    }
};

struct Rig {
    FakeHttp http;
    NullRenderer r;
    app::MemoryStorage storage;
    FrameEngine player{0};
    util::Executor exec{0};  // inline work, results delivered on tick()
    std::unique_ptr<app::App> app;

    explicit Rig(app::Storage* override_storage = nullptr) {
        http.on("POST", "/api/v2/pins", 201, R"({"id":777,"code":"AB12"})");
        http.on("GET", "/pins/777", 200, R"({"id":777,"authToken":null})");
        http.on("GET", "/resources", 200, kResources);
        http.on("GET", "/home/users", 200, R"({"users":[]})");
        http.on("GET", "/identity", 200, R"({"MediaContainer":{"machineIdentifier":"srv-1"}})");
        http.on("GET", "/library/sections", 200, kSections);
        http.on("GET", "discover.provider.plex.tv/library/sections", 404, "not found");
        http.on("GET", "/library/sections/1/all", 200, kMovies);
        http.on("GET", "/hubs?", 200, kHubs);
        http.on("GET", "/hubs/search", 200, kSearch);
        http.on("GET", "/library/metadata/101", 200, kMetadata);
        http.on("POST", "/:/timeline", 200, "");
        http.on("GET", "/:/scrobble", 200, "");
        http.on("GET", "/photo/:/transcode", 200, "IMG");
        plex::ClientIdentity id;
        app = std::make_unique<app::App>(exec, http, r, override_storage ? *override_storage : storage, player, id);
    }
    void tick(int ms = 0) { app->tick(ms); }
    void key(Key k) { app->on_key(k); tick(0); }
    void frame() { app->draw(); }
    bool shows(const std::string& s) { frame(); return r.has(s); }
    bool shows_part(const std::string& s) { frame(); return r.has_part(s); }
    void sign_in() {
        app->start(); tick();
        http.on("GET", "/pins/777", 200, R"({"id":777,"authToken":"tok-xyz"})");
        tick(2000); tick(); key(Key::Green); tick(); tick();
        if(dynamic_cast<screens::ProfileMatchScreen*>(app->top()))key(Key::Green);
        for(int i=0;i<6;++i)tick();
    }
};

// A second catalog with colliding IDs is sufficient to exercise isolation; no Emby API yet.
struct OtherCatalog : provider::Catalog {
    provider::Scope identity;std::string title="Other provider";
    explicit OtherCatalog(provider::Scope s):identity(std::move(s)){}
    const provider::Scope& scope()const override{return identity;}
    provider::Capabilities capabilities()const override{return 0;}
    const std::string& name()const override{return title;}
    util::Result<std::vector<provider::Library>> libraries()override{return util::Result<std::vector<provider::Library>>::ok({{"1","Other","movie",identity}});}
    util::Result<provider::Page> library_page(const provider::Ref&,int,int,const util::Params&,net::Cancelled)override{return util::Result<provider::Page>::fail("not implemented");}
    std::optional<provider::Page> cached_page(const provider::Ref&,int,const util::Params&)const override{return {};}
    util::Result<provider::MediaItem> item(const provider::Ref&,net::Cancelled)override{return util::Result<provider::MediaItem>::fail("not implemented");}
    util::Result<std::vector<provider::MediaItem>> child_items(const provider::Ref&,net::Cancelled)override{return util::Result<std::vector<provider::MediaItem>>::ok({});}
    util::Result<std::vector<provider::Hub>> home_hubs(int)override{return util::Result<std::vector<provider::Hub>>::ok({});}
    util::Result<std::vector<provider::MediaItem>> continue_watching(int)override{return util::Result<std::vector<provider::MediaItem>>::ok({});}
    util::Result<std::vector<provider::Hub>> search(const std::string&,int,net::Cancelled)override{return util::Result<std::vector<provider::Hub>>::ok({});}
    std::string artwork_url(const provider::Ref&,const std::string&,int,int)const override{return {};}
};
void test_episode_subtitle_format() {
    plex::MediaItem episode;
    episode.type = "episode";
    episode.parent_index = 2;
    episode.index = 5;
    episode.title = "Episode Title";
    CHECK(screens::item_subtitle(episode) == "S2E5  Episode Title", "episode subtitle preserves season, episode and title");
    episode.parent_index = 0;
    episode.index = 12;
    episode.title.clear();
    episode.index_known = true;
    CHECK(screens::item_subtitle(episode) == "S0E12  Episode 12", "special episode subtitle preserves fallback title");
}

void test_provider_isolation(){
    Rig t;t.sign_in();auto& c=t.app->context();auto plex=c.catalog();
    CHECK(plex&&plex->scope().valid()&&plex->scope()==c.auth.scope(),"Plex catalog bound to saved account/server");if(!plex)return;
    auto own=plex->scope();auto other=own;other.kind=provider::Kind::Emby;auto user=own;user.user+="-other";auto server=own;server.server+="-other";
    auto emby=std::make_shared<OtherCatalog>(other);CHECK(c.providers.connect(emby)&&c.catalog()==plex&&c.catalog(provider::Kind::Emby)==emby,"provider slots coexist");
    CHECK(!emby->supports(provider::Capability::WatchTogether)&&plex->supports(provider::Capability::WatchTogether),"capabilities independent");
    auto libs=plex->libraries();CHECK(libs&&!libs->empty()&&libs->front().source==own,"libraries carry origin");if(!libs||libs->empty())return;
    auto ref=libs->front().ref();auto page=plex->library_page(ref,0,50);CHECK(page&&!page->items.empty()&&page->items.front().source==own&&plex->cached_page(ref,50),"scoped page and cache");if(!page||page->items.empty())return;
    auto item=plex->item(page->items.front().ref());CHECK(item&&item->source==own,"metadata carries origin");if(!item)return;
    for(auto scope:{other,user,server}){
        auto bad=ref;bad.scope=scope;auto foreign=*item;foreign.source=scope;auto before=t.http.log.size();
        CHECK(bad.key()!=ref.key()&&!plex->library_page(bad,0,50)&&!plex->cached_page(bad,50),"foreign library denied before cache lookup");
        CHECK(!plex->item(foreign.ref())&&!plex->child_items(foreign.ref())&&plex->artwork_url(foreign.ref(),foreign.thumb,200,300).empty(),"foreign metadata and artwork refused");
        CHECK(c.server->direct_play_url(foreign).empty()&&!c.server->transcode_decision(foreign,{})&&t.http.log.size()==before,"foreign media cannot generate Plex requests");
    }
    auto foreign=*item;foreign.source=other;watch_together::Copy copy{own.server,foreign,{}};
    CHECK(!copy.playback_item()&&!watch_together::describe(copy),"foreign media excluded from Plex rooms");
    auto n=t.player.loads;t.app->context().nav.push(std::make_unique<screens::PlayerScreen>(c,foreign,0));t.tick();CHECK(t.player.loads==n,"foreign media rejected before engine load");c.nav.pop();
    auto legacy=util::Json::array();legacy.push(util::Json::string(own.server));legacy.push(util::Json::string(c.auth.profile_uuid));legacy.push(util::Json::string(ref.id));
    auto root=util::Json::object(),values=util::Json::object();values.set("layout",util::Json::string("list"));root.set(legacy.dump(),values);app::write_library_preferences(t.storage,root);
    CHECK(app::load_library_preferences(t.storage,ref,c.auth.profile_uuid).get("layout").as_string()=="list"&&!app::library_preferences(t.storage).find(legacy.dump()),"legacy Plex library preference migrated");
    auto bad=ref;bad.scope=other;CHECK(app::load_library_preferences(t.storage,bad,c.auth.profile_uuid).is_null(),"other provider cannot inherit library preferences");
    auto replacement=std::make_shared<OtherCatalog>(other);c.providers.connect(replacement);CHECK(!c.providers.current(emby)&&c.providers.current(replacement),"old worker handle not current after replacement");
    t.storage.write("emby-auth.json","independent");CHECK(app::load_auth(t.storage).scope()==own,"Plex scope persists across restart");c.sign_out_plex();
    CHECK(!c.catalog()&&c.catalog(provider::Kind::Emby)==replacement&&t.storage.read("emby-auth.json").value_or("")=="independent","Plex sign-out preserves independent provider");
    FakeHttp http;NullRenderer renderer;util::Executor exec(0);ui::ImageCache cache(exec,http,renderer);http.on("GET","image",200,"IMG");
    const std::string url="http://local/image";cache.get_scoped(own,url);exec.drain_main();cache.get_scoped(other,url);exec.drain_main();
    CHECK(cache.get_scoped(own,url)!=cache.get_scoped(other,url)&&http.log.size()==2&&!http.log.back().follow_redirects,"same artwork URL isolated by provider");
    CHECK(ui::ImageCache::disk_artwork_key(own,url)!=ui::ImageCache::disk_artwork_key(other,url)&&ui::ImageCache::disk_artwork_key(own,url)!=ui::ImageCache::disk_artwork_key(user,url),"disk artwork scoped by provider and user");
    const int own_texture=cache.get_scoped(own,url);
    CHECK(cache.get_scoped(own,url,512)==own_texture,"ready same-scope artwork remains visible during new-size decode");
    CHECK(cache.get_scoped(user,url,512)==0,"artwork fallback never crosses user scope");
    exec.drain_main();
    CHECK(cache.get_scoped(own,url,512)!=own_texture,"requested-size texture replaces temporary fallback");
}

#ifdef WEBZY_TV_LAUNCHER
void test_launcher_bridge(){
    Rig t;auto& c=t.app->context();c.launcher_bridge=true;c.launcher_pid=123;
    c.now_epoch=[] {return int64_t(1700000000);};
    t.http.on("GET","/livetv/dvrs",200,kDvrs);t.http.on("GET","/media/providers",200,kProviders);
    t.http.on("GET","/lineups/plex/channels",200,kChannels);t.http.on("GET","/tv.plex.providers.epg.cloud:3/grid",200,kGrid);
    t.http.on("POST","/tune",200,kTune);t.http.on("GET","/transcode/universal/decision",200,"{}");
    t.http.on("GET","/:/timeline",200,"");t.http.on("GET","/media/subscriptions?",200,kRules);
    t.http.on("GET","/media/subscriptions/scheduled",200,kGrabs);
    t.sign_in();auto settle=[&]{for(int i=0;i<8;++i)t.tick(250);};settle();
    auto status=[&]{return util::parse_json(t.storage.read("glasshouse-status.json").value_or("{}"));};
    auto command=[&](const std::string& action,const std::string& req,const std::string& scope="",const std::string& id=""){
        auto j=util::Json::object();j.set("version",util::Json::integer(1));j.set("expires",util::Json::integer(1700000060));j.set("action",util::Json::string(action));j.set("requestId",util::Json::string(req));j.set("scope",util::Json::string(scope));j.set("id",util::Json::string(id));t.storage.write("glasshouse-command.json",j.dump());settle();};
    auto snapshot=t.storage.read("glasshouse-home.json");
    CHECK(snapshot&&snapshot->find("continueWatching")!=std::string::npos&&snapshot->find("tok-xyz")==std::string::npos,"bridge publishes token-free local home");
    CHECK(status()->get("ready").as_bool(),"bridge announces ready profile");
    auto published=util::parse_json(snapshot.value_or("{}"));
    CHECK(published&&published->get("continueReady").as_bool()&&published->get("continueWatching").size()>0,"bridge publishes real continue watching independently");
    CHECK(published&&published->get("recentReady").as_bool(),"bridge reports recent row readiness");
    app::publish_launcher_home(t.storage,c.auth,{}, {},1700000001,{},false,true);
    auto partial=util::parse_json(t.storage.read("glasshouse-home.json").value_or("{}"));
    CHECK(partial&&published&&partial->get("continueWatching").size()==published->get("continueWatching").size(),"partial update preserves successful profile row");
    CHECK(!app::parse_launcher_command(R"({"version":2,"expires":1700000060,"action":"live","requestId":"x"})",1700000000),"bridge rejects incompatible versions");
    CHECK(!app::parse_launcher_command(R"({"version":1,"expires":1699999999,"action":"live","requestId":"x"})",1700000000),"bridge rejects expired commands");
    CHECK(!app::parse_launcher_command(R"({"version":1,"expires":1700000060,"action":"open","requestId":"x","scope":"s","id":"../101"})",1700000000),"bridge rejects nonlocal media keys");
    command("liveService","wrong","wrong");CHECK(status()->get("lastCommandResult").as_string()=="scopeMismatch","bridge rejects stale profile scope");
    app::remember_live_channel(t.storage,c.auth,"10");
    auto other=c.auth;other.profile_uuid="other";CHECK(app::last_live_channel(t.storage,other).empty(),"last channel scoped to profile");
    c.live_service_enabled=true;command("liveService","manual");CHECK(status()->get("liveActive").as_bool()&&status()->get("channel").as_string()=="10","bridge resumes saved live channel");
    int tunes=t.http.count("/tune");
    for(const auto* action:{"live","guide","channelUp","channelDown","liveManual","refresh"}){command(action,action);CHECK(status()->get("lastCommandId").as_string()=="manual"&&t.http.count("/tune")==tunes,"legacy automatic and remote commands ignored");}
    command("open","open",app::launcher_scope(c.auth),"101");CHECK(status()->get("lastCommandResult").as_string()=="accepted"&&!status()->get("liveActive").as_bool(),"bridge opens local detail and exits live");
    CHECK(!t.storage.read("glasshouse-command.json"),"mailbox consumed");
    Rig standalone;standalone.sign_in();standalone.tick(250);CHECK(!standalone.storage.read("glasshouse-status.json")&&!standalone.storage.read("glasshouse-home.json"),"standalone desktop has no bridge dependency");
}

void test_live_service_mode(){
    Rig t;auto& c=t.app->context();c.launcher_bridge=true;c.now_epoch=[] {return int64_t(1700000000);};
    t.http.on("GET","/livetv/dvrs",200,kDvrs);t.http.on("GET","/media/providers",200,kProviders);
    t.http.on("GET","/lineups/plex/channels",200,kChannels);t.http.on("GET","/tv.plex.providers.epg.cloud:3/grid",200,kGrid);
    t.http.on("POST","/tune",200,kTune);t.http.on("GET","/transcode/universal/decision",200,"{}");
    t.http.on("GET","/:/timeline",200,"");t.http.on("GET","/media/subscriptions?",200,kRules);
    t.http.on("GET","/media/subscriptions/scheduled",200,kGrabs);
    auto settle=[&]{for(int i=0;i<10;++i)t.tick(250);};
    t.sign_in();settle();CHECK(dynamic_cast<screens::HomeScreen*>(t.app->top()),"ordinary Webzy still starts at Home");
    app::remember_live_channel(t.storage,c.auth,"10");c.live_service_enabled=true;c.settings.ask_profile_at_launch=true;t.app->start();settle();
    auto* player=dynamic_cast<screens::LivePlayerScreen*>(t.app->top());
    CHECK(player&&player->service_mode()&&player->launcher_channel_id()=="10","opt-in cold start restores last channel despite optional profile picker");
    if(!player)return;
    int stopped=t.http.count("state=stopped"),tunes=t.http.count("/tune");
    t.key(Key::Back);t.key(Key::Back);CHECK(t.app->top()==player&&t.http.count("state=stopped")==stopped,"service Back never releases an active tuner");
    t.key(Key::Guide);settle();CHECK(t.shows("Now playing")&&t.http.count("/tune")==tunes,"service guide reuses tuner");
    t.key(Key::Back);CHECK(t.app->top()==player&&!t.shows("Now playing"),"Back closes only guide in service mode");
    t.key(Key::ChannelDown);settle();CHECK(player->launcher_active()&&player->launcher_channel_id()!="10"&&app::last_live_channel(t.storage,c.auth)==player->launcher_channel_id(),"service CH- changes channel");
    t.key(Key::ChannelUp);settle();CHECK(player->launcher_channel_id()=="10"&&app::last_live_channel(t.storage,c.auth)=="10","service CH+ and saved channel follow successful presentation");
    t.key(Key::Yellow);CHECK(t.shows("Quality")&&!t.shows("Browse Webzy"),"dedicated mode has ordinary options and no local browse action");
    t.key(Key::Back);CHECK(t.app->top()==player,"options Back retains dedicated playback");
    auto command=[&](const std::string& action,const std::string& request){
        auto j=util::Json::object();j.set("version",util::Json::integer(1));j.set("expires",util::Json::integer(1700000060));j.set("action",util::Json::string(action));j.set("requestId",util::Json::string(request));j.set("scope",util::Json::string(app::launcher_scope(c.auth)));t.storage.write("glasshouse-command.json",j.dump());settle();
    };
    const int before_suspend=t.http.count("state=stopped");
    command("suspendLive","service-suspend");
    CHECK(dynamic_cast<screens::HomeScreen*>(t.app->top())&&t.player.state()==webzy::PlaybackState::Idle&&t.http.count("state=stopped")>before_suspend,"external card suspension retires dedicated tuner");
    command("liveService","service-resume");
    player=dynamic_cast<screens::LivePlayerScreen*>(t.app->top());
    CHECK(player&&player->service_mode()&&player->launcher_channel_id()=="10","external app return retunes remembered channel");
    command("browse","service-browse-first");CHECK(dynamic_cast<screens::HomeScreen*>(t.app->top())&&t.player.state()==webzy::PlaybackState::Idle,"launcher browse releases tuner and restores Home");
    command("liveService","service-reenter");player=dynamic_cast<screens::LivePlayerScreen*>(t.app->top());
    CHECK(player&&player->service_mode()&&player->launcher_channel_id()=="10","trusted explicit Live TV action re-enters dedicated mode");
    command("browse","service-browse");CHECK(dynamic_cast<screens::HomeScreen*>(t.app->top()),"trusted browse action returns to ordinary Home");
    command("suspendLive","ignore-browsing");CHECK(dynamic_cast<screens::HomeScreen*>(t.app->top()),"lifecycle suspend does not close ordinary Webzy browsing");
    c.live_service_enabled=false;t.app->start();settle();CHECK(dynamic_cast<screens::ProfileScreen*>(t.app->top()),"ordinary startup still honors optional profile picker");
    c.settings.ask_profile_at_launch=false;t.app->start();settle();CHECK(dynamic_cast<screens::HomeScreen*>(t.app->top()),"disabled service does not auto tune");
    command("liveService","service-disabled");CHECK(dynamic_cast<screens::HomeScreen*>(t.app->top()),"disabled installation refuses service launch");
    command("browse","bar-only-browse");CHECK(dynamic_cast<screens::HomeScreen*>(t.app->top()),"bar-only browse still works");
    CHECK(app::launcher_live_configured(t.storage,c.auth),"successful DVR discovery records scoped Live TV availability");
    auto other=c.auth;other.profile_uuid="other";CHECK(!app::launcher_live_configured(t.storage,other),"DVR availability cannot cross profiles");
    CHECK(app::recent_launcher_live_setup(t.storage,c.auth,c.now_epoch())&&!app::recent_launcher_live_setup(t.storage,other,c.now_epoch())&&!app::recent_launcher_live_setup(t.storage,c.auth,c.now_epoch()+121),"temporary verification evidence is scoped and expires");
    t.storage.remove("last-live-channel.json");c.live_service_enabled=true;t.app->start();settle();
    CHECK(dynamic_cast<screens::LiveTvScreen*>(t.app->top())&&t.shows("Guide"),"missing saved channel leaves a usable guide");
    t.key(Key::Back);settle();CHECK(dynamic_cast<screens::LiveTvScreen*>(t.app->top()),"dedicated fallback guide Back cannot leave television mode");
    command("browse","fallback-browse");CHECK(dynamic_cast<screens::HomeScreen*>(t.app->top()),"launcher opens full app from fallback guide");
    // Queue explicit full-app launch before a cold startup: no tuner should start.
    c.settings.ask_profile_at_launch=true;app::remember_live_channel(t.storage,c.auth,"10");
    t.storage.write("glasshouse-command.json",R"({"version":1,"expires":1700000060,"action":"browse","requestId":"cold-browse"})");
    const int before=t.http.count("/tune");t.app->start();settle();
    CHECK(dynamic_cast<screens::ProfileScreen*>(t.app->top())&&t.http.count("/tune")==before,"cold explicit browse beats service startup and honors profile picker");
    Rig noTv;auto& nc=noTv.app->context();nc.launcher_bridge=true;nc.now_epoch=[] {return int64_t(1700000000);};
    noTv.http.on("GET","/livetv/dvrs",200,R"({"MediaContainer":{"size":0,"Dvr":[]}})");
    noTv.sign_in();for(int i=0;i<8;++i)noTv.tick(250);
    CHECK(!app::launcher_live_configured(noTv.storage,nc.auth),"empty DVR inventory does not make replacement available");
    nc.live_service_enabled=true;noTv.app->start();for(int i=0;i<8;++i)noTv.tick(250);
    CHECK(dynamic_cast<screens::HomeScreen*>(noTv.app->top())&&noTv.http.count("/tune")==0,"no DVR never cold-starts replacement playback");
}

void test_launcher_management_screen(){
    Rig t;t.sign_in();auto& c=t.app->context();c.now_epoch=[] {return int64_t(1700000000);};
    c.nav.push(std::make_unique<screens::SettingsScreen>(c));t.tick();t.frame();t.app->on_pointer_click(200,t.r.text_y("App information")+8);t.frame();
    CHECK(!t.shows("Webzy Launcher"),"desktop Settings excludes webOS launcher");t.key(Key::Back);
    c.launcher_bridge=true;c.identity.platform="webOS";c.nav.push(std::make_unique<screens::SettingsScreen>(c));t.tick();t.frame();t.app->on_pointer_click(200,t.r.text_y("App information")+8);t.frame();
    CHECK(t.shows("Webzy Launcher"),"webOS administrator Settings exposes launcher management");
    t.app->on_pointer_click(700,t.r.text_y("Webzy Launcher")+8);t.tick();CHECK(t.shows("Launcher management service unavailable"),"missing manager requires explicit bootstrap");
    auto publish=[&](bool enabled,bool busy,std::string version,std::string id,std::string message,int64_t updated,bool live_enabled=false,bool live_configured=false,bool mode_known=true){auto j=util::Json::object();j.set("protocol",util::Json::integer(1));j.set("updated",util::Json::integer(updated));j.set("installed",util::Json::string(version));j.set("enabled",util::Json::boolean(enabled));j.set("ready",util::Json::boolean(enabled));j.set("busy",util::Json::boolean(busy));if(mode_known){j.set("liveEnabled",util::Json::boolean(live_enabled));j.set("liveConfigured",util::Json::boolean(live_configured));}j.set("id",util::Json::string(id));j.set("message",util::Json::string(message));t.storage.write("launcher-manager-status.json",j.dump());};
    publish(false,false,"","","",1699999900);t.tick(500);t.tick(500);CHECK(t.shows("Launcher management service unavailable"),"stale manager status is not considered available");
    publish(false,false,"","","",1700000000);t.tick(500);t.tick(500);CHECK(t.shows("Install launcher"),"fresh manager offers optional installation");
    t.key(Key::Ok);CHECK(t.shows("Confirm launcher install?")&&!t.storage.read("launcher-manager-request.json"),"launcher install requires approval");
    t.key(Key::Ok);CHECK(!t.storage.read("launcher-manager-request.json"),"default cancel makes no request");
    t.key(Key::Ok);t.key(Key::Right);t.key(Key::Ok);
    auto request=t.storage.read("launcher-manager-request.json");auto j=util::parse_json(request.value_or(""));CHECK(j&&j->get("action").as_string()=="install"&&j->get("id").as_string().size()==32&&j->get("expires").as_int()==1700000120,"confirmed install submits bounded fixed action");
    const auto id=j?j->get("id").as_string():std::string{};
    publish(false,true,"",id,"Working",1700000000);t.tick(500);CHECK(!t.shows("Install launcher"),"busy manager cannot resubmit");
    t.storage.remove("launcher-manager-request.json");publish(true,false,"1.0.7",id,"Launcher install complete.",1700000000);t.tick(500);t.tick(500);
    CHECK(t.shows("Disable launcher")&&t.shows("Update / repair"),"completion exposes enable and repair actions");
    t.key(Key::Ok);t.key(Key::Right);t.key(Key::Ok);request=t.storage.read("launcher-manager-request.json");j=util::parse_json(request.value_or(""));CHECK(j&&j->get("action").as_string()=="disable","disable uses explicit confirmation");
    t.storage.write("launcher-mode","on");CHECK(app::launcher_mode(t.storage,false),"private mode survives missing installed marker");t.storage.write("launcher-mode","off");CHECK(!app::launcher_mode(t.storage,true),"disabled mode overrides legacy marker");
    CHECK(app::request_launcher_management(t.storage,c.now_epoch(),"execute").empty(),"manager request rejects arbitrary actions");
    t.storage.remove("launcher-manager-request.json");
    publish(true,false,"1.0.7",j?j->get("id").as_string():std::string{},"Manager ready",1700000000);t.tick(500);
    CHECK(t.shows("Enable Live TV replacement"),"replacement control visible even when cached setup is absent");
    auto choose_live=[&]{t.frame();t.app->on_pointer_click(1300,820);t.tick();t.key(Key::Right);t.key(Key::Ok);t.tick();};
    t.http.on("GET","/livetv/dvrs",200,R"({"MediaContainer":{"size":0,"Dvr":[]}})");
    choose_live();CHECK(t.shows_part("No Plex Live TV setup found")&&!t.storage.read("launcher-manager-request.json"),"confirmed enable reports missing setup without submitting");
    t.http.on("GET","/livetv/dvrs",503,"unavailable");
    choose_live();CHECK(t.shows_part("Could not verify Plex Live TV setup")&&!t.storage.read("launcher-manager-request.json"),"failed lookup is not proof of missing DVR");
    t.http.on("GET","/livetv/dvrs",200,kDvrs);
    choose_live();request=t.storage.read("launcher-manager-request.json");j=util::parse_json(request.value_or(""));
    CHECK(j&&j->get("action").as_string()=="live-enable"&&app::launcher_live_configured(t.storage,c.auth),"fresh DVR check enables despite stale manager availability");
    t.storage.remove("launcher-manager-request.json");
    publish(true,false,"1.0.7",j?j->get("id").as_string():std::string{},"Manager ready",1700000000);t.tick(500);
    t.http.on("GET","/livetv/dvrs",503,"unavailable");
    choose_live();request=t.storage.read("launcher-manager-request.json");j=util::parse_json(request.value_or(""));
    CHECK(j&&j->get("action").as_string()=="live-enable","recent successful scoped DVR verification survives temporary redundant check failure");
    t.storage.remove("launcher-manager-request.json");
    publish(true,false,"1.0.7",j?j->get("id").as_string():std::string{},"Manager ready",1700000000);t.tick(500);
    t.http.on("GET","/livetv/dvrs",403,"forbidden");choose_live();
    CHECK(t.shows_part("HTTP 403")&&!t.storage.read("launcher-manager-request.json")&&!app::launcher_live_configured(t.storage,c.auth),"authorization failure invalidates earlier verification");
    t.http.on("GET","/livetv/dvrs",200,kDvrs);choose_live();request=t.storage.read("launcher-manager-request.json");j=util::parse_json(request.value_or(""));
    t.storage.remove("launcher-manager-request.json");publish(true,false,"1.0.7",j?j->get("id").as_string():std::string{},"Enabled",1700000000,true,false);t.tick(500);
    t.storage.write("launcher-mode","on");
    const auto dvr_queries=t.http.count("/livetv/dvrs");
    CHECK(t.shows("Disable Live TV replacement"),"saved On remains visible even when setup is not reported");
    choose_live();request=t.storage.read("launcher-manager-request.json");j=util::parse_json(request.value_or(""));
    CHECK(j&&j->get("action").as_string()=="live-disable"&&t.http.count("/livetv/dvrs")==dvr_queries,"disable does not query DVR or require availability");
    t.storage.remove("launcher-manager-request.json");publish(true,false,"1.0.7",j?j->get("id").as_string():std::string{},"Disabled",1700000000,false,false,false);t.tick(500);
    CHECK(t.shows("Disable Live TV replacement"),"effective local On remains visible with older manager status");
    choose_live();CHECK(t.shows_part("Update the launcher manager")&&!t.storage.read("launcher-manager-request.json"),"old manager gives compatibility error rather than silently dropping a request");

}

#endif

void test_update_screen(){
    Rig t;auto& c=t.app->context();int installs=0; c.identity.version="1.0.1"; c.build_id="1.0.1-g123456789abc-dirty";
    c.install_update=[&](const app::UpdatePackage& p){++installs;CHECK(p.version=="1.0.1"&&p.sha256==std::string(64,'a'),"installer receives validated release");return util::Result<bool>::ok(true);};
    t.sign_in();CHECK(t.http.count("api.github.com")==0,"empty TV update repository avoids startup network");
    c.nav.push(std::make_unique<screens::SettingsScreen>(c));t.tick();t.frame();t.app->on_pointer_click(200,710);t.frame();
    CHECK(!t.shows("Check for updates")&&!t.shows("Check for updates at startup"),"Account excludes application updates");
    t.app->on_pointer_click(200,t.r.text_y("App information")+8);t.frame();
    CHECK(t.shows("Webzy 1.0.1-g123456789abc-dirty"),"settings shows full installed build ID");
    CHECK(t.shows("Check for updates")&&t.shows("Not configured"),"App information exposes unconfigured updater");
    t.key(Key::Down);t.key(Key::Ok);
    CHECK(!c.settings.auto_check_updates&&!app::load_settings(t.storage).auto_check_updates,"App information startup switch saves immediately");
    t.key(Key::Ok);CHECK(c.settings.auto_check_updates,"startup switch can be restored");
    t.key(Key::Up);
    t.app->on_pointer_click(700,t.r.text_y("Check for updates")+8);t.tick();t.tick();CHECK(t.shows("No update repository configured"),"disabled update screen is explicit");
    CHECK(t.http.count("api.github.com")==0&&installs==0,"disabled update screen does not request or install");t.key(Key::Back);
    c.update_repository="owner/webzy";
    t.http.on("GET","/releases/latest",200,R"({"tag_name":"v1.0.1","body":"- Test release\n- Second change"})");
    t.http.on("GET",".manifest.json",200,"{\"id\":\"io.github.comicox.webzy\",\"version\":\"1.0.1\",\"ipkUrl\":\"webzy.ipk\",\"ipkHash\":{\"sha256\":\""+std::string(64,'a')+"\"}}");
    t.frame();t.app->on_pointer_click(700,t.r.text_y("Check for updates")+8);t.tick();t.tick();
    CHECK(t.shows("Webzy 1.0.1 is available")&&t.shows("- Test release")&&t.shows("- Second change"),"update screen checks release and displays separate changelog lines");
    CHECK(t.shows("Yes")&&installs==0,"update install needs a separate confirmation");
    {
        const std::string ten="One\nTwo\nThree\nFour\nFive\nSix\nSeven\nEight\nNine\nTen";
        c.update_release->notes=ten;
        c.nav.push(std::make_unique<screens::UpdateScreen>(c,true));t.tick();
        CHECK(t.shows("Ten")&&!t.shows_part("...")&&t.shows("Yes"),"fitting release notes are not truncated");
        t.key(Key::Back);
        c.update_release->notes=ten+"\nEleven";
        c.nav.push(std::make_unique<screens::UpdateScreen>(c,true));t.tick();
        CHECK(t.shows("Ten...")&&!t.shows("Eleven")&&t.shows("Yes"),"overflow release notes show ellipsis and retain confirmation");
        t.key(Key::Back);
    }
    t.key(Key::Back);CHECK(installs==0&&t.http.count(".manifest.json")==0,"Back cancels update confirmation");
    t.key(Key::Right);t.key(Key::Ok);t.key(Key::Right);t.key(Key::Ok);t.tick();
    CHECK(installs==1&&t.shows_part("Installer helper started"),"confirmed update performs one verified handoff, not fake installed status");
    t.key(Key::Back);t.frame();t.app->on_pointer_click(700,t.r.text_y("Check for updates")+8);t.tick();t.tick();
    CHECK(t.shows_part("Update request already submitted")&&installs==1,"same process cannot submit another install");
    Rig disabled;auto& off=disabled.app->context();off.identity.version="1.0.1";off.update_repository="ComicoX/webzy";off.settings.auto_check_updates=false;off.save_settings();
    disabled.sign_in();CHECK(!app::load_settings(disabled.storage).auto_check_updates&&disabled.http.count("api.github.com")==0,"startup update opt-out persists and skips network");
    Rig prompt;auto& pc=prompt.app->context();pc.identity.version="1.0.1";pc.update_repository="ComicoX/webzy";pc.install_update=[](const app::UpdatePackage&){return util::Result<bool>::ok(true);};
    prompt.http.on("GET","/releases/latest",200,R"({"tag_name":"v1.0.2","body":"New release"})");
    prompt.sign_in();prompt.tick();CHECK(prompt.shows("Yes")&&prompt.shows("No")&&prompt.http.count(".manifest.json")==0,"startup asks before downloading");
    prompt.key(Key::Back);CHECK(prompt.http.count(".manifest.json")==0,"startup update can be declined");
    Rig tv_yes;auto& tc=tv_yes.app->context();int tv_installs=0;tc.identity.version="1.0.1";tc.update_repository="ComicoX/webzy";
    tc.install_update=[&](const app::UpdatePackage& p){++tv_installs;CHECK(p.url.ends_with("/webzy-1.0.2-webos-arm.ipk"),"TV startup selects versioned IPK");return util::Result<bool>::ok(true);};
    tv_yes.http.on("GET","/releases/latest",200,R"({"tag_name":"v1.0.2","body":"TV release"})");
    tv_yes.http.on("GET",".manifest.json",200,"{\"id\":\"io.github.comicox.webzy\",\"version\":\"1.0.2\",\"ipkUrl\":\"webzy-1.0.2-webos-arm.ipk\",\"ipkHash\":{\"sha256\":\""+std::string(64,'a')+"\"}}");
    tv_yes.sign_in();CHECK(tv_yes.shows("Yes")&&tv_installs==0,"TV startup prompts before installation");
    tv_yes.key(Key::Right);tv_yes.key(Key::Ok);CHECK(tv_installs==1&&tc.update_install_submitted&&!tv_yes.app->wants_quit(),"TV startup confirmation hands off installation and relaunch to helper");

    Rig yes;auto& yc=yes.app->context();int desktop_installs=0;yc.identity.version="1.0.2";yc.build_id="1.0.2-g123456789abc-dirty";yc.update_repository="ComicoX/webzy";yc.update_platform="linux-x86_64";
    yc.install_update=[&](const app::UpdatePackage& p){++desktop_installs;CHECK(p.url.ends_with("/webzy-linux-x86_64")&&p.version=="1.0.2","startup Yes uses correct desktop asset");return util::Result<bool>::ok(true);};
    yes.http.on("GET","/releases/latest",200,R"({"tag_name":"v1.0.2","body":"New release"})");
    yes.http.on("GET",".linux-x86_64.manifest.json",200,"{\"id\":\"io.github.comicox.webzy\",\"version\":\"1.0.2\",\"platform\":\"linux-x86_64\",\"file\":\"webzy-linux-x86_64\",\"sha256\":\""+std::string(64,'a')+"\"}");
    yes.sign_in();CHECK(yes.shows("Yes")&&desktop_installs==0,"startup confirmation requires explicit Yes");
    yes.key(Key::Right);yes.key(Key::Ok);CHECK(desktop_installs==1&&yc.restart_after_update&&yes.app->wants_quit(),"successful desktop installation requests normal shutdown and relaunch");
    Rig windows;auto& wc=windows.app->context();int windows_installs=0;wc.identity.version="1.0.1";wc.update_repository="ComicoX/webzy";wc.update_platform="windows-x86_64";
    wc.install_update=[&](const app::UpdatePackage& p){++windows_installs;CHECK(p.url.ends_with("/webzy-1.0.2-windows-x86_64.zip"),"Windows selects full bundle");return util::Result<bool>::ok(true);};
    windows.http.on("GET","/releases/latest",200,R"({"tag_name":"v1.0.2","assets":[{"name":"webzy-1.0.2-windows-x86_64.zip"},{"name":"io.github.comicox.webzy-1.0.2.windows-x86_64.manifest.json"}]})");
    windows.http.on("GET",".windows-x86_64.manifest.json",200,"{\"id\":\"io.github.comicox.webzy\",\"version\":\"1.0.2\",\"platform\":\"windows-x86_64\",\"file\":\"webzy-1.0.2-windows-x86_64.zip\",\"sha256\":\""+std::string(64,'a')+"\"}");
    windows.sign_in();CHECK(windows.shows("Yes")&&windows_installs==0,"Windows asks before installing");windows.key(Key::Right);windows.key(Key::Ok);CHECK(windows_installs==1&&wc.restart_after_update&&windows.app->wants_quit(),"Windows helper handoff requests normal shutdown");
    // A failed update must not restart, and a manual check must work with auto-check off.
    disabled.http.on("GET","/releases/latest",200,R"({"tag_name":"v1.0.2","body":"New release"})");
    off.update_platform="linux-x86_64";off.install_update=[](const app::UpdatePackage&){return util::Result<bool>::fail("Synthetic install failure");};
    disabled.http.on("GET",".linux-x86_64.manifest.json",200,"{\"id\":\"io.github.comicox.webzy\",\"version\":\"1.0.2\",\"platform\":\"linux-x86_64\",\"file\":\"webzy-linux-x86_64\",\"sha256\":\""+std::string(64,'a')+"\"}");
    off.nav.push(std::make_unique<screens::UpdateScreen>(off));disabled.tick();disabled.tick();
    CHECK(disabled.shows("Webzy 1.0.2 is available")&&disabled.http.count("api.github.com")==1,"manual check remains enabled when startup is off");
    disabled.key(Key::Right);disabled.key(Key::Ok);CHECK(disabled.shows("Synthetic install failure")&&!off.restart_after_update&&!disabled.app->wants_quit(),"failed desktop installation leaves current application running");
    Rig desktop;auto& dc=desktop.app->context();dc.identity.version="1.0.0";dc.update_repository="ComicoX/webzy";dc.update_platform="linux-x86_64";
    desktop.http.on("GET","/releases/latest",200,R"({"tag_name":"v1.0.1","body":"Desktop release"})");
    desktop.sign_in();CHECK(dc.update_release&&dc.update_release->available&&desktop.http.count("api.github.com")==1,"desktop checks at startup without installer");
    dc.nav.push(std::make_unique<screens::UpdateScreen>(dc));desktop.tick();desktop.tick();
    CHECK(desktop.shows("Webzy 1.0.1 is available")&&desktop.shows_part("This build does not include an update installer.")&&!desktop.shows("Install update"),"build without installer reports unavailable installation");
}

void test_sign_in_and_home() {
    Rig t;
    t.app->start();
    t.tick();
    CHECK(t.shows("AB12"), "login screen shows the PIN code");
    CHECK(t.shows("plex.tv/link"), "login screen says where to enter it");
    CHECK(t.storage.read("auth.json").has_value(), "client id persisted on first run");
    t.tick(2000); t.tick();
    CHECK(t.shows("AB12"), "still waiting while the PIN is unclaimed");

    t.http.on("GET", "/pins/777", 200, R"({"id":777,"authToken":"tok-xyz"})");
    t.tick(2000); t.tick(); CHECK(t.shows("Continue")&&t.shows("Emby"),"Plex linking waits for shared setup Continue"); t.key(Key::Green); t.tick(); t.tick();
    CHECK(t.shows("Profile management")&&t.shows("Plex profiles")&&!t.shows("Emby profiles"),"Plex-only setup includes profile management");
    t.key(Key::Green);for(int i=0;i<6;++i)t.tick();
    CHECK(t.shows("Continue Watching"), "home screen reached after the PIN is claimed");
    CHECK(!t.shows("Home Server"), "home hides the server name by default");
    CHECK(t.shows("Alpha") && t.shows("Show A") && t.shows("Show B"), "continue-watching titles");
    CHECK(!t.shows("Sign out"), "home navigation is collapsed by default");
    t.key(Key::Ok);
    CHECK(t.shows("Movies") && t.shows("TV Shows") && t.shows("Search") && t.shows("Discover") && t.shows("Watchlist") && !t.shows("Sign out"), "drawer lists library and catalog destinations");
    CHECK(!t.shows("Navigation"),"drawer heading removed");
    t.key(Key::Back);
    CHECK(!t.shows("Sign out"), "back closes the drawer without quitting");
    CHECK(t.shows("S1E2  Second"), "in-progress episode preferred and labelled");
    auto saved = util::parse_json(*t.storage.read("auth.json"));
    CHECK(saved && saved->get("token").as_string() == "tok-xyz" && saved->get("serverId").as_string() == "srv-1", "token and server saved");
    t.tick();  // deliver the image fetches started while drawing
    CHECK(t.r.created > 0, "poster images were fetched and turned into textures");
    CHECK(t.http.count("192-168-1-9.abc.plex.direct:32400/library/sections") >= 1, "local connection preferred");
    t.key(Key::Back);CHECK(t.shows("Exit Webzy?")&&!t.app->wants_quit(),"root back opens exit confirmation");
    t.app->on_pointer_click(960,600);
    CHECK(t.shows("Exit Webzy?"),"Gap between exit buttons has no action");
    t.key(Key::Ok);CHECK(!t.app->wants_quit()&&!t.shows("Exit Webzy?"),"exit defaults to cancel");
    t.key(Key::Back);t.key(Key::Right);t.key(Key::Ok);CHECK(t.app->wants_quit(),"explicit exit confirms shutdown");
}

void test_home_discovery(){
    Rig t;
    t.http.on("GET","/hubs?count=12",200,R"({"MediaContainer":{"Hub":[{"title":"Recently Added Movies","hubIdentifier":"movie.recentlyadded","Metadata":[{"ratingKey":"101","type":"movie","title":"Alpha"}]},{"title":"Recently Added TV","hubIdentifier":"tv.recentlyadded","Metadata":[{"ratingKey":"90","type":"show","title":"Show A"}]}]}})");
    t.sign_in();
    CHECK(t.shows("Continue Watching")&&!t.shows("Recently Added Movies"),"default Home displays only Continue Watching shelf");
    t.key(Key::Down);t.key(Key::Down);
    CHECK(t.shows("Recently Added Movies"),"down navigates to discovery");
    t.key(Key::Ok);t.tick();CHECK(t.shows("A film."),"discovery card opens movie detail");
    t.key(Key::Back);t.key(Key::Down);
    CHECK(t.shows("Recently Added TV"),"next hub scrolls into view");
    t.key(Key::Yellow);CHECK(!t.shows("Hide this shelf"),"home no longer opens shelf management");
    auto& ctx=t.app->context();ctx.nav.push(std::make_unique<screens::SettingsScreen>(ctx));t.tick();
    t.key(Key::Left);for(int i=0;i<3;++i)t.key(Key::Down);t.key(Key::Right);
    CHECK(t.shows("Home shelves"),"home recommendations managed in interface settings");
}

void test_dynamic_home_shelves(){
    using namespace app::home;
    app::MemoryStorage storage;
    app::PlaybackSettings prefs;
    const provider::Scope scope{provider::Kind::Plex,"server","profile"},other{provider::Kind::Plex,"other","profile"};
    const auto christmas=hub_key(scope.key(),"season.christmas"),autumn=hub_key(scope.key(),"season.autumn"),regular=hub_key(scope.key(),"regular");
    prefs.hidden_home_hubs={"season.christmas"};
    CHECK(!visible(prefs,christmas)&&visible(prefs,autumn),"legacy hidden seasonal row migrates without hiding new rows");
    set_visible(prefs,christmas,false);prefs.home_shelf_order={regular,christmas,autumn};
    prefs.home_shelf_order=merge_order(prefs.home_shelf_order,{autumn,regular});
    CHECK(prefs.home_shelf_order==std::vector<std::string>({autumn,christmas,regular}),"absent seasonal row retains ordering slot");
    const auto library=custom_key({scope,provider::Resource::Library,"1"},false),collection=custom_key({scope,provider::Resource::Item,"7"},true);
    CHECK(!visible(prefs,library)&&custom_ref(library,scope).valid()&&!custom_ref(library,other).valid()&&custom_ref(collection,scope).resource==provider::Resource::Item,"custom shelves opt in and use scoped identities");
    set_visible(prefs,library,true);app::save_profile_settings(storage,"a",prefs,false);
    auto saved=app::load_profile_settings(storage,"a");CHECK(visible(saved,library)&&!visible(saved,christmas)&&visible(app::load_profile_settings(storage,"b"),christmas),"shelf preferences persist per profile");
    Rig t;
    t.http.on("GET","/hubs/promoted",200,R"({"MediaContainer":{"Hub":[{"title":"Christmas movies","hubIdentifier":"season.christmas","Metadata":[{"ratingKey":"901","type":"movie","title":"Holiday film"}]},{"title":"Popular films","hubIdentifier":"regular","Metadata":[{"ratingKey":"902","type":"movie","title":"Popular film"}]}]}})");
    t.http.on("GET","/library/sections/1/collections",200,R"({"MediaContainer":{"totalSize":1,"Metadata":[{"ratingKey":"601","type":"collection","title":"Movie Night"}]}})");
    t.http.on("GET","/library/sections/2/collections",200,R"({"MediaContainer":{"totalSize":0,"Metadata":[]}})");
    t.sign_in();auto& ctx=t.app->context();auto* home=dynamic_cast<screens::HomeScreen*>(t.app->top());
    CHECK(home!=nullptr,"Home loads before shelf editor");if(!home)return;
    auto find=[&](const std::string& title){return std::find_if(ctx.home_shelves.begin(),ctx.home_shelves.end(),[&](const auto& entry){return entry.second==title;});};
    auto seasonal=find("Christmas movies");CHECK(seasonal!=ctx.home_shelves.end(),"Home inventory discovers provider seasonal shelf");if(seasonal==ctx.home_shelves.end())return;
    const auto key=seasonal->first;auto open_editor=[&]{ctx.nav.push(std::make_unique<screens::SettingsScreen>(ctx));t.tick();t.key(Key::Left);for(int i=0;i<3;++i)t.key(Key::Down);t.key(Key::Right);t.key(Key::Ok);for(int i=0;i<3;++i)t.tick();};
    open_editor();CHECK(t.shows("Home shelves")&&t.shows("Christmas movies")&&t.shows("Movie Night"),"editor lists actual recommendations and collection choices");
    auto toggle=[&](const std::string& title){t.frame();const int y=t.r.text_y(title);CHECK(y>=0,"visible editor row: "+title);if(y>=0){t.app->on_pointer_click(1250,y+20);t.tick();}};
    toggle("Christmas movies");t.key(Key::Back);CHECK(visible(ctx.settings,key),"Back discards draft hide");t.key(Key::Back);
    open_editor();toggle("Christmas movies");t.key(Key::Green);CHECK(!visible(ctx.settings,key),"Apply saves exact seasonal shelf visibility");t.key(Key::Back);
    t.http.on("GET","/hubs/promoted",200,R"({"MediaContainer":{"Hub":[{"title":"Autumn movies","hubIdentifier":"season.autumn","Metadata":[{"ratingKey":"903","type":"movie","title":"Autumn film"}]}]}})");
    home->refresh_home_media();for(int i=0;i<4;++i)t.tick();CHECK(find("Christmas movies")==ctx.home_shelves.end()&&find("Autumn movies")!=ctx.home_shelves.end(),"current shelf inventory drops departed seasonal rows and discovers new ones");
    CHECK(!visible(ctx.settings,key),"seasonal hide preference survives disappearance");
    t.http.on("GET","/hubs/promoted",200,R"({"MediaContainer":{"Hub":[{"title":"Christmas favourites","hubIdentifier":"season.christmas","Metadata":[{"ratingKey":"901","type":"movie","title":"Holiday film"}]}]}})");
    home->refresh_home_media();for(int i=0;i<4;++i)t.tick();auto returned=find("Christmas favourites");CHECK(returned!=ctx.home_shelves.end()&&returned->first==key&&!visible(ctx.settings,key),"renamed returning shelf retains stable hidden preference");
}

void test_arr_watchlist_status(){
    app::MemoryStorage storage;
    const arr::Connection sonarr{"https://arr.example/sonarr","test-key"};
    const arr::Connection radarr{"https://arr.example/radarr","other-key"};
    CHECK(arr::normalize_url("https://arr.example/sonarr/")==sonarr.url,"Arr reverse proxy base path normalized");
    CHECK(arr::normalize_url("192.168.1.10:8989")=="http://192.168.1.10:8989"&&arr::normalize_url("arr.example:7878/radarr/")=="http://arr.example:7878/radarr"&&arr::normalize_url("[fd00::1]:8989")=="http://[fd00::1]:8989","Arr adds HTTP to bare IPv4, hostname and IPv6 addresses without losing proxy paths");
    CHECK(!arr::normalize_url("https://user@arr.example")&&!arr::normalize_url("https://arr.example/../secret")&&!arr::normalize_url("ftp://arr.example")&&!arr::normalize_url("arr.example:99999")&&!arr::normalize_url("arr.example/../secret"),"Arr rejects userinfo, traversal, unsupported schemes and invalid ports");
    CHECK(app::load_settings(storage).hide_completed_arr,"completed Arr progress hidden on new installs");
    storage.write("settings.json",R"({"hideCompletedArr":"invalid"})");CHECK(app::load_settings(storage).hide_completed_arr,"invalid completed Arr preference defaults to hidden");
    auto preferences=app::load_settings(storage);preferences.hide_completed_arr=false;app::save_profile_settings(storage,"profile-a",preferences,true);
    CHECK(!app::load_profile_settings(storage,"profile-a").hide_completed_arr,"administrator completed Arr preference persists");
    preferences.hide_completed_arr=true;app::save_profile_settings(storage,"profile-b",preferences,false);
    CHECK(!app::load_profile_settings(storage,"profile-b").hide_completed_arr,"nonadministrator cannot override device Arr preference");
    const arr::Status completed{"Imported",1.,false}, importing{"Importing",1.,true}, missing{"Missing",0.,false}, unknown{"Monitored",{},false};
    CHECK(!completed.show_progress(true)&&completed.show_progress(false)&&importing.show_progress(true)&&missing.show_progress(true)&&unknown.show_progress(true),"only completed acquisitions are hidden, including when active import reaches 100 percent");
    CHECK(arr::save(storage,"profile-a",arr::Service::Sonarr,sonarr)&&arr::load(storage,"profile-a",arr::Service::Sonarr)==sonarr&&!arr::load(storage,"profile-b",arr::Service::Sonarr).configured(),"Arr configuration isolated by profile");
    FakeHttp http;
    http.on("GET","/sonarr/api/v5/series",200,R"([{"id":1,"tvdbId":42,"statistics":{"episodeCount":10,"episodeFileCount":2}},{"id":2,"tvdbId":43,"statistics":{"episodeCount":4,"episodeFileCount":3}}])");
    http.on("GET","/sonarr/api/v5/queue?",200,R"({"totalRecords":3,"records":[{"id":-1,"seriesId":1,"downloadId":"same","size":100,"sizeLeft":25,"status":"downloading"},{"id":2,"seriesId":1,"downloadId":"same","size":100,"sizeLeft":25,"status":"downloading"},{"id":3,"seriesId":1,"downloadId":"other","size":300,"sizeLeft":75,"status":"downloading"}]})");
    http.on("GET","/radarr/api/v3/movie",200,R"([{"id":3,"tmdbId":70,"imdbId":"tt123","hasFile":true}])");
    http.on("GET","/radarr/api/v3/queue?",200,R"({"totalRecords":0,"records":[]})");
    auto shows=arr::fetch(http,arr::Service::Sonarr,sonarr),movies=arr::fetch(http,arr::Service::Radarr,radarr);
    plex::MediaItem show;show.type="show";show.guids={"tvdb://42"};auto progress=shows.match(show);
    CHECK(progress&&progress->fraction==0.75&&progress->label=="Downloading 75%","Sonarr v5 queue groups repeated season-pack downloads");
    show.guids={"tvdb://43"};progress=shows.match(show);CHECK(progress&&progress->fraction==0.75&&progress->label=="1 missing · 3/4","Sonarr episode availability uses reported statistics");
    plex::MediaItem movie;movie.type="movie";movie.guids={"imdb://tt123"};auto imported=movies.match(movie);
    CHECK(imported&&imported->fraction==1.0&&imported->label=="Imported","Radarr v7 uses v3 movie API and actual imported status");
    movie.guids.clear();movie.title="Same title";CHECK(!movies.match(movie),"Arr never matches by title");
    CHECK(http.log.size()==4&&FakeHttp::header(http.log.front(),"X-Api-Key")==sonarr.key&&!http.log.front().follow_redirects&&http.log.front().url.find(sonarr.key)==std::string::npos,"Arr credentials scoped to request header without redirects");
    http.on("GET","/radarr/api/v3/queue?",503,"");CHECK(!arr::fetch(http,arr::Service::Radarr,radarr).available,"Arr failed requests cannot invent download status");
    http.on("GET","/sonarr/api/v5/queue?",200,R"({"totalRecords":2,"records":[{"id":1,"seriesId":1,"downloadId":"same","size":100,"sizeLeft":25,"status":"downloading"},{"id":2,"seriesId":1,"downloadId":"same","size":100,"sizeLeft":25,"trackedDownloadState":"importBlocked"}]})");
    shows=arr::fetch(http,arr::Service::Sonarr,sonarr);show.guids={"tvdb://42"};progress=shows.match(show);
    CHECK(progress&&progress->fraction==0.75&&progress->label=="Download issue","duplicated download bytes counted once but all episode import warnings retained");
    http.on("GET","/sonarr/api/v5/queue?",200,R"({"totalRecords":0,"records":[{"id":1,"seriesId":1,"status":"downloading"}]})");
    CHECK(!arr::fetch(http,arr::Service::Sonarr,sonarr).available,"queue rejects inconsistent record totals");
    std::string page1=R"({"totalRecords":101,"records":[)";
    for(int i=1;i<=100;++i){if(i>1)page1+=',';page1+="{\"id\":"+std::to_string(i)+"}";}
    page1+="]}";
    http.on("GET","/sonarr/api/v5/queue?page=1&",200,page1);
    http.on("GET","/sonarr/api/v5/queue?page=2&",200,R"({"totalRecords":100,"records":[]})");
    CHECK(!arr::fetch(http,arr::Service::Sonarr,sonarr).available,"queue rejects changed total between pages instead of displaying partial progress");
    int checks=0;
    CHECK(!arr::fetch(http,arr::Service::Sonarr,sonarr,[&]{return ++checks>=2;}).available,"Arr cancellation after HTTP response discards data");
    Rig t;t.sign_in();auto& ctx=t.app->context();
    const auto scope=ctx.selected_settings_profile();
    CHECK(!scope.empty()&&arr::save(t.storage,scope,arr::Service::Sonarr,sonarr),"Watchlist integration configured for selected profile");
    t.http.on("GET","/library/sections/watchlist/all",200,R"({"MediaContainer":{"totalSize":1,"Metadata":[{"ratingKey":"cloud-saved","type":"show","title":"Saved show","Guid":[{"id":"tvdb://42"}]}]}})");
    t.http.on("GET","/sonarr/api/v5/series",200,R"([{"id":1,"tvdbId":42,"statistics":{"episodeCount":10,"episodeFileCount":2}}])");
    t.http.on("GET","/sonarr/api/v5/queue?",200,R"({"totalRecords":1,"records":[{"id":1,"seriesId":1,"size":100,"sizeLeft":25,"status":"downloading"}]})");
    ctx.nav.push(std::make_unique<screens::LibraryScreen>(ctx,plex::Library{"","Watchlist","movie"},screens::LibraryScreen::SharedGroup::Watchlist));
    for(int i=0;i<6;++i)t.tick();
    CHECK(t.shows("Saved show")&&t.shows("Downloading 75%"),"Watchlist poster shows matching download status");
    t.http.on("GET","/sonarr/api/v5/series",200,R"([{"id":1,"tvdbId":42,"statistics":{"episodeCount":10,"episodeFileCount":10}}])");
    t.http.on("GET","/sonarr/api/v5/queue?",200,R"({"totalRecords":0,"records":[]})");
    for(int i=0;i<31;++i)t.tick(1000);
    for(int i=0;i<5;++i)t.tick();
    CHECK(t.shows("Saved show")&&!t.shows("10/10 episodes"),"completed series hidden by default in Watchlist");
    ctx.nav.push(std::make_unique<screens::SettingsScreen>(ctx));t.tick();t.key(Key::Left);
    for(int i=0;i<5;++i)t.key(Key::Down);
    t.key(Key::Right);t.frame();
    CHECK(t.r.has("Profiles")&&t.r.has("Activity")&&t.r.has("Connections")&&t.r.text_y("Profile management")<t.r.text_y("Ask profile at launch")&&t.r.text_y("Ask profile at launch")<t.r.text_y("Watch history"),"Account groups profiles, activity and connections in a logical order");
    bool account_clean=true;
    for(int i=0;i<12;++i){t.frame();account_clean=account_clean&&!t.r.has("Sonarr server")&&!t.r.has("Radarr server")&&!t.r.has("Seerr server")&&!t.r.has("Hide completed Sonarr/Radarr progress");t.key(Key::Down);}
    CHECK(account_clean&&t.shows("Sign out of Plex"),"Account keeps sign-out last and excludes all acquisition settings");
    t.key(Key::Left);t.key(Key::Down);t.key(Key::Right);t.frame();
    CHECK(t.r.has("Integrations")&&t.r.has("Sonarr · Configured")&&t.r.has("Radarr · Not configured")&&t.r.has("Seerr · Not configured")&&t.r.has("Display preferences"),"Integrations groups all three services and display preferences with honest configuration status");
    CHECK(t.r.text_y("Sonarr server")<t.r.text_y("Sonarr API key")&&t.r.text_y("Sonarr API key")<t.r.text_y("Radarr server")&&t.r.text_y("Radarr API key")<t.r.text_y("Seerr server")&&t.r.text_y("Seerr API key")<t.r.text_y("Hide completed Sonarr/Radarr progress"),"Integration rows follow service order and end with visibility toggle");
    CHECK(!t.r.has(sonarr.key)&&arr::load(t.storage,scope,arr::Service::Sonarr)==sonarr,"moving the settings preserves scoped credentials without displaying the key");
    t.key(Key::Down);t.key(Key::Ok);CHECK(t.app->top()->wants_text_input()&&t.shows("Sonarr API key")&&!t.shows(sonarr.key),"remote opens the masked integration key editor");
    t.key(Key::Back);CHECK(arr::load(t.storage,scope,arr::Service::Sonarr)==sonarr,"Back cancels integration editing without changing credentials");
    t.frame();const int hide_y=t.r.text_y("Hide completed Sonarr/Radarr progress");
    CHECK(hide_y>=0,"administrator can navigate to completed Arr visibility setting");
    if(hide_y>=0)t.app->on_pointer_click(700,hide_y+8);
    t.tick();CHECK(!ctx.settings.hide_completed_arr&&!ctx.stored_settings().hide_completed_arr,"completed progress toggle persists from Integrations settings");
    t.key(Key::Back);for(int i=0;i<6;++i)t.tick();
    CHECK(t.shows("10/10 episodes"),"completed series shown after disabling hide setting");
}

void test_upcoming_calendar(){
    namespace cal=provider::upcoming;
    cal::Event label_event;label_event.kind=cal::Kind::Episode;label_event.season=2;label_event.episode=3;
    CHECK(cal::label(label_event)=="S2 E3","calendar episode label preserves season and episode formatting");
    label_event.season=123;label_event.episode=456;
    CHECK(cal::label(label_event)=="S123 E456","calendar episode label supports multi-digit numbers");
    label_event.kind=cal::Kind::Digital;
    CHECK(cal::label(label_event)=="Digital release","calendar release label remains unchanged");
    const auto today=cal::today(),tomorrow=cal::plus_days(today,1),later=cal::plus_days(today,45),end=cal::plus_days(today,89);
    CHECK(cal::plus_days("2024-02-28",1)=="2024-02-29"&&cal::plus_days("2026-12-31",1)=="2027-01-01"&&!cal::in_range("2026-02-30",today,end),"calendar uses actual calendar days and validates dates");
    provider::MediaItem film;film.type="movie";film.title="Film";film.guids={"tmdb://123"};film.release_date=tomorrow;
    cal::Result merged;cal::add(merged,cal::release(film,"Plex"),today,end);auto digital=cal::release(film,"Radarr");digital.kind=cal::Kind::Digital;cal::add(merged,digital,today,end);
    auto cinema=cal::release(film,"Radarr");cinema.kind=cal::Kind::Theatrical;cal::add(merged,cinema,today,end);
    auto wrong=film;wrong.guids={"tmdb://456"};cal::add(merged,cal::release(wrong,"Seerr"),today,end);
    CHECK(merged.events.size()==3&&merged.events.front().sources.size()==2,"calendar merges exact release identity but keeps separate digital dates and same-name different titles");
    FakeHttp arr_http;const arr::Connection sonarr{"https://sonarr.example","key"};
    arr_http.on("GET","/api/v5/calendar?",200,"[{\"id\":7,\"seriesId\":1,\"seasonNumber\":2,\"episodeNumber\":3,\"title\":\"Airing soon\",\"airDate\":\""+tomorrow+"\",\"series\":{\"id\":1,\"title\":\"Series\",\"tvdbId\":42}}]");
    auto ar=cal::arr_dates(arr_http,arr::Service::Sonarr,sonarr,today,end,{});
    CHECK(ar.events.size()==1&&ar.events[0].season==2&&ar.events[0].episode==3&&!ar.events[0].media.ref().valid()&&arr_http.log.back().url.find("includeSubresources=Series")!=std::string::npos&&!arr_http.log.back().follow_redirects,"Sonarr v5 calendar requests correct subresources and never creates a playable reference");
    // Plex metadata provides upcoming episodes independently, even without any Arr or Seerr configuration.
    Rig t;t.sign_in();auto& ctx=t.app->context();const std::string show="0123456789abcdef01234567",season="0123456789abcdef01234568",ep="0123456789abcdef01234569";
    t.http.on("GET","discover.provider.plex.tv/library/sections/watchlist/all",200,"{\"MediaContainer\":{\"totalSize\":2,\"Metadata\":[{\"ratingKey\":\"future-movie\",\"type\":\"movie\",\"title\":\"Future movie\",\"originallyAvailableAt\":\""+tomorrow+"\"},{\"ratingKey\":\""+show+"\",\"type\":\"show\",\"title\":\"Saved upcoming series\",\"Guid\":[{\"id\":\"tvdb://42\"}]}]}}");
    t.http.on("GET","discover.provider.plex.tv/hubs/sections/home",200,"{\"MediaContainer\":{\"Hub\":[{\"title\":\"Coming soon\",\"Metadata\":[{\"ratingKey\":\"distant-movie\",\"type\":\"movie\",\"title\":\"Later movie\",\"originallyAvailableAt\":\""+later+"\"}]}]}}");
    t.http.on("GET","metadata.provider.plex.tv/library/metadata/"+show+"/children",200,"{\"MediaContainer\":{\"totalSize\":1,\"Metadata\":[{\"ratingKey\":\""+season+"\",\"parentRatingKey\":\""+show+"\",\"type\":\"season\",\"index\":2}]}}");
    t.http.on("GET","metadata.provider.plex.tv/library/metadata/"+season+"/children",200,"{\"MediaContainer\":{\"totalSize\":1,\"Metadata\":[{\"ratingKey\":\""+ep+"\",\"type\":\"episode\",\"index\":3,\"title\":\"Future episode\",\"originallyAvailableAt\":\""+tomorrow+"\"}]}}");
    ctx.nav.push(screens::upcoming_screen(ctx));for(int i=0;i<5;++i)t.tick();
    CHECK(t.shows("Upcoming")&&t.shows("Future movie")&&t.shows("Saved upcoming series")&&!t.shows("Later movie"),"Plex-only calendar shows future films and actual episode dates within default 30-day window");
    bool secure=false;for(const auto& rq:t.http.log)if(rq.url.find("metadata.provider.plex.tv/library/metadata/"+season+"/children")!=std::string::npos)secure=!rq.follow_redirects&&rq.https_only&&FakeHttp::header(rq,"X-Plex-Token")==ctx.auth.token;
    CHECK(secure&&t.http.count("/api/v5/calendar")==0&&t.http.count("/api/v3/calendar")==0,"Plex metadata calendar uses fixed HTTPS provider and no optional services");
    t.key(Key::Ok);CHECK(t.shows("Next 90 days")&&t.shows("Later movie"),"date range changes without another fetch");t.key(Key::Yellow);CHECK(t.shows("Future movie")&&!t.shows("Saved upcoming series"),"calendar movie filter excludes episodes");t.key(Key::Yellow);CHECK(t.shows("Saved upcoming series")&&!t.shows("Future movie"),"calendar TV filter excludes films");
    t.key(Key::Back);CHECK(t.player.loads==0,"calendar browsing does not start playback");
    FakeHttp eh;plex::ClientIdentity identity;emby::Session session{"https://emby.example.com/emby","srv","Emby","user","Viewer","token"};
    auto catalog=emby::connection(eh,identity,session);CHECK(bool(catalog),"calendar Emby connection created");if(catalog){
        eh.on("GET","/Shows/Upcoming?",200,"{\"TotalRecordCount\":1,\"Items\":[{\"Id\":\"ep3\",\"Type\":\"Episode\",\"Name\":\"Future Emby episode\",\"SeriesId\":\"series\",\"SeriesName\":\"Future Emby show\",\"IndexNumber\":3,\"ParentIndexNumber\":2,\"PremiereDate\":\""+tomorrow+"T00:00:00Z\"}]}");
        eh.on("GET","/Users/user/Items/series?",200,R"({"Id":"series","Type":"Series","Name":"Future Emby show","ProviderIds":{"Tvdb":"42"}})");
        eh.on("GET","/Users/user/Items?",200,R"({"TotalRecordCount":0,"Items":[]})");
        auto dates=cal::emby_dates(catalog,today,end,{});CHECK(dates.events.size()==1&&dates.events[0].media.ref().valid()&&dates.events[0].episode==3,"Emby upcoming episodes work independently with verified series navigation");
        if(!dates.events.empty()&&!ar.events.empty()){cal::Result both;cal::add(both,dates.events.front(),today,end);cal::add(both,ar.events.front(),today,end);CHECK(both.events.size()==1&&both.events.front().sources.size()==2&&both.events.front().media.ref().valid(),"Emby and Sonarr dates merge by exact series IDs and episode numbers");}
    }
    FakeHttp sh;const arr::Connection seerr{"https://seerr.example","key"};
    sh.on("GET","/discover/movies/upcoming?page=1",200,"{\"totalPages\":1,\"results\":[{\"id\":123,\"title\":\"Seerr upcoming film\",\"releaseDate\":\""+tomorrow+"\"}]}");
    sh.on("GET","/discover/tv/upcoming?page=1",200,R"({"totalPages":1,"results":[]})");sh.on("GET","/api/v1/media?",200,R"({"pageInfo":{"results":1},"results":[{"mediaType":"tv","tmdbId":42,"status":2}]})");
    sh.on("GET","/api/v1/tv/42",200,"{\"id\":42,\"name\":\"Seerr series\",\"nextEpisodeToAir\":{\"name\":\"Next episode\",\"seasonNumber\":2,\"episodeNumber\":4,\"airDate\":\""+tomorrow+"\"}}");
    auto dates=cal::seerr_dates(sh,seerr,today,end,{});CHECK(dates.events.size()==2&&!dates.incomplete,"Seerr supplies catalog movies and next episodes without Arr");
}

void test_watchlist_filters(){
    using namespace provider::watchlist;
    plex::MediaItem movie;movie.type="movie";movie.title="Movie";movie.rating_key="a";movie.guids={"tmdb://1"};movie.release_date="2020-01-01";
    const Local absent{true,false,0,0},present{true,true,0,100};
    CHECK(classify(movie,present,nullptr,{},"2026-01-01").matches("available"),"Watchlist available requires local inventory");
    arr::Entry imported;imported.status={"Imported",1.,false};
    CHECK(classify(movie,absent,&imported,{5,false},"2026-01-01").matches("missing"),"Arr import and Seerr availability do not grant playback");
    CHECK(classify(movie,{},nullptr,{},"2026-01-01").matches("unknown"),"unknown library inventory is not marked missing");
    CHECK(classify(movie,absent,nullptr,{2,true},"2026-01-01").matches("requested"),"pending Seerr request matches requested filter");
    movie.release_date="2030-01-01";CHECK(classify(movie,absent,nullptr,{},"2026-01-01").matches("upcoming"),"future dated movie matches upcoming");
    movie.release_date="2025-02-30";CHECK(classify(movie,absent,nullptr,{},"2026-01-01").matches("unknown"),"invalid dates do not produce release status");
    plex::MediaItem series=movie;series.type="show";series.rating_key="b";series.guids={"tvdb://42"};series.release_date="2020-01-01";
    arr::Entry partial;partial.expected_episodes=5;partial.status={"Downloading 25%",.25,true};partial.next_airing="2030-01-01T10:00:00Z";
    const auto state=classify(series,{true,true,2,100},&partial,{4,true},"2026-01-01");
    CHECK(state.matches("partial")&&state.matches("requested")&&state.matches("downloading")&&state.matches("upcoming")&&!state.matches("available")&&state.progress==.25,"overlapping acquisition filters retain actual download and partial states");
    FakeHttp http;const arr::Connection seerr_connection{"https://seerr.example","key"};
    http.on("GET","/api/v1/media?",200,R"({"pageInfo":{"results":2},"results":[{"mediaType":"tv","tmdbId":10,"tvdbId":42,"status":4,"requests":[{"status":2,"is4k":false}]},{"mediaType":"movie","tmdbId":1,"status":2}]})");
    const auto seerr_snapshot=seerr::fetch_media(http,seerr_connection);CHECK(seerr_snapshot.available&&seerr_snapshot.match(movie).requested&&seerr_snapshot.match(series).requested&&seerr_snapshot.match(series).status==4,"bulk Seerr snapshot matches type and external IDs, including partial requested shows");
    series.guids.push_back("tmdb://999");CHECK(!seerr_snapshot.match(series).requested,"conflicting Seerr identifiers rejected");
    http.on("GET","/api/v1/media?",200,R"({"pageInfo":{"results":2},"results":[{"mediaType":"movie","tmdbId":1,"status":2}]})");CHECK(!seerr::fetch_media(http,seerr_connection).available,"incomplete Seerr pages rejected");
    Rig t;t.sign_in();auto& ctx=t.app->context();
    const arr::Connection radarr{"https://arr.example","key"};
    CHECK(arr::save(t.storage,ctx.selected_settings_profile(),arr::Service::Radarr,radarr)&&arr::save(t.storage,ctx.selected_settings_profile(),arr::Service::Seerr,seerr_connection),"configure Watchlist test services");
    t.http.on("GET","/library/sections/1/all",200,R"({"MediaContainer":{"totalSize":1,"Metadata":[{"ratingKey":"101","type":"movie","title":"Local only","addedAt":100,"Guid":[{"id":"tmdb://11"}]}]}})");
    t.http.on("GET","/library/sections/watchlist/all",200,R"({"MediaContainer":{"totalSize":5,"Metadata":[{"ratingKey":"c1","type":"movie","title":"Available title","originallyAvailableAt":"2020-01-01","watchlistedAt":5,"Guid":[{"id":"tmdb://11"}]},{"ratingKey":"c2","type":"movie","title":"Downloading title","originallyAvailableAt":"2020-01-01","watchlistedAt":10,"Guid":[{"id":"tmdb://22"}]},{"ratingKey":"c3","type":"movie","title":"Requested title","originallyAvailableAt":"2020-01-01","Guid":[{"id":"tmdb://33"}]},{"ratingKey":"c4","type":"movie","title":"Upcoming title","originallyAvailableAt":"9999-12-31","Guid":[{"id":"tmdb://44"}]},{"ratingKey":"c5","type":"movie","title":"Missing title","originallyAvailableAt":"2020-01-01","Guid":[{"id":"tmdb://55"}]}]}})");
    t.http.on("GET","/api/v3/movie",200,R"([{"id":22,"tmdbId":22,"hasFile":false}])");
    t.http.on("GET","/api/v3/queue?",200,R"({"totalRecords":1,"records":[{"id":22,"movieId":22,"size":100,"sizeLeft":25,"status":"downloading"}]})");
    t.http.on("GET","/api/v1/media?",200,R"({"pageInfo":{"results":1},"results":[{"mediaType":"movie","tmdbId":33,"status":2}]})");
    ctx.nav.push(std::make_unique<screens::LibraryScreen>(ctx,plex::Library{"","Watchlist","movie"},screens::LibraryScreen::SharedGroup::Watchlist));
    for(int i=0;i<8;++i)t.tick();
    CHECK(t.shows("Available title")&&t.shows("Downloading title")&&t.shows("Requested title")&&t.shows("Upcoming title")&&t.shows("Missing title"),"All Watchlist titles retained by default");
    auto choose=[&](int value){t.key(Key::Yellow);t.key(Key::Down);t.key(Key::Right);for(int i=0;i<8;++i)t.key(Key::Up);for(int i=0;i<value;++i)t.key(Key::Down);t.key(Key::Ok);t.key(Key::Green);};
    choose(1);CHECK(t.shows("Available title")&&!t.shows("Downloading title"),"available filter displays only confirmed library matches");
    choose(3);CHECK(t.shows("Downloading title")&&!t.shows("Available title")&&t.shows("Downloading 75%"),"download filter retains actual queue bar and percentage");
    choose(4);CHECK(t.shows("Requested title")&&!t.shows("Downloading title"),"requested filter uses bulk Seerr data");
    choose(5);CHECK(t.shows("Upcoming title")&&!t.shows("Requested title"),"upcoming filter uses release date");
    choose(6);CHECK(t.shows("Missing title")&&!t.shows("Available title"),"missing filter excludes available and active acquisitions");
    choose(3);t.http.on("GET","/api/v3/queue?",200,R"({"totalRecords":0,"records":[]})");for(int i=0;i<35;++i)t.tick(1000);
    CHECK(t.shows("No matching titles")&&!t.shows("Downloading title"),"active filter recomputes when a queue finishes");
    t.http.on("GET","/api/v3/queue?",200,R"({"totalRecords":1,"records":[{"id":22,"movieId":22,"size":100,"sizeLeft":50,"status":"downloading"}]})");for(int i=0;i<35;++i)t.tick(1000);
    CHECK(t.shows("Downloading title")&&t.shows("Downloading 50%"),"empty filtered grid continues to poll underlying Watchlist");
    t.key(Key::Yellow);t.key(Key::Red);t.key(Key::Green);CHECK(t.shows("Available title")&&t.shows("Downloading title"),"reset restores entire Watchlist");
}

void test_seerr_requests(){
    const arr::Connection connection{"https://seerr.example/proxy","secret-test"};
    app::MemoryStorage storage;
    CHECK(arr::save(storage,"admin",arr::Service::Seerr,connection)&&arr::load(storage,"admin",arr::Service::Seerr)==connection&&!arr::load(storage,"guest",arr::Service::Seerr).configured()&&!arr::load(storage,"admin",arr::Service::Radarr).configured(),"Seerr credentials independently scoped and stored");
    FakeHttp http;plex::MediaItem movie;movie.type="movie";movie.title="A movie";movie.guids={"tmdb://123","imdb://tt1234567"};
    constexpr auto unknown=R"({"id":123,"externalIds":{"imdbId":"tt1234567"},"mediaInfo":null})";
    http.on("GET","/proxy/api/v1/movie/123",200,unknown);
    http.on("POST","/proxy/api/v1/request",201,R"({"id":44,"status":1})");
    auto d=seerr::fetch(http,connection,movie);CHECK(d.valid()&&d.requestable&&d.id==123,"movie matched by exact TMDB identity");
    CHECK(seerr::submit(http,connection,movie,123,{}).accepted,"Seerr submits confirmed movie request");
    const auto& post=http.log.back();auto body=util::parse_json(post.body);
    CHECK(post.method=="POST"&&post.url=="https://seerr.example/proxy/api/v1/request"&&FakeHttp::header(post,"X-Api-Key")==connection.key&&!post.follow_redirects&&post.https_only&&body&&body->get("mediaId").as_int()==123&&body->get("mediaType").as_string()=="movie"&&!body->get("is4k").as_bool()&&!body->find("userId")&&!body->find("ignoreQuota"),"request uses scoped origin and server defaults without permission overrides");
    http.on("GET","/proxy/api/v1/movie/123",200,R"({"id":123,"mediaInfo":{"tmdbId":123,"status":3}})");
    int posts=http.count("/api/v1/request");CHECK(!seerr::submit(http,connection,movie,123,{}).accepted&&http.count("/api/v1/request")==posts,"fresh processing status blocks duplicate POST");
    http.on("GET","/proxy/api/v1/movie/123",200,R"({"id":123,"mediaInfo":{"tmdbId":123,"status":1,"requests":[{"status":4,"is4k":false}]}})");
    auto failed=seerr::fetch(http,connection,movie);CHECK(failed.valid()&&failed.status==8&&!failed.requestable,"failed request visible and not retried automatically");
    http.on("GET","/proxy/api/v1/movie/123",200,R"({"id":123,"externalIds":{"imdbId":"tt999"}})");CHECK(!seerr::fetch(http,connection,movie).valid(),"conflicting catalog IDs rejected");
    http.on("GET","/proxy/api/v1/movie/123",200,unknown);movie.guids={"imdb://tt1234567"};
    http.on("GET","/search?query=imdb%3Att1234567",200,R"({"totalPages":1,"results":[{"id":123,"mediaType":"movie"}]})");CHECK(seerr::fetch(http,connection,movie).id==123,"IMDb fallback verifies external ID with exact details");
    plex::MediaItem show;show.type="show";show.guids={"tmdb://321"};show.title="A series";
    http.on("GET","/tv/321",200,R"({"id":321,"seasons":[{"seasonNumber":0},{"seasonNumber":1},{"seasonNumber":2},{"seasonNumber":3}],"mediaInfo":{"tmdbId":321,"status":4,"seasons":[{"seasonNumber":1,"status":5},{"seasonNumber":2,"status":3}]}})");
    auto tv=seerr::fetch(http,connection,show);CHECK(tv.valid()&&tv.seasons.size()==3&&!tv.seasons[0].requestable&&!tv.seasons[1].requestable&&tv.seasons[2].requestable,"only missing regular season is selectable");
    CHECK(!seerr::submit(http,connection,show,321,{1,3}).accepted&&http.count("/api/v1/request")==posts,"existing seasons cannot be requested again");
    CHECK(seerr::submit(http,connection,show,321,{3}).accepted,"single missing season request accepted");
    body=util::parse_json(http.log.back().body);CHECK(body&&body->get("mediaType").as_string()=="tv"&&body->get("seasons").size()==1&&body->get("seasons")[0].as_int()==3,"TV request serializes only confirmed season numbers");
    CHECK(!seerr::fetch(http,connection,show,[]{return true;}).valid(),"cancelled Seerr fetch discarded");
    Rig t;t.sign_in();auto& ctx=t.app->context();CHECK(arr::save(t.storage,ctx.selected_settings_profile(),arr::Service::Seerr,connection),"Seerr configured for admin");
    t.http.on("GET","/proxy/api/v1/movie/123",200,unknown);t.http.on("POST","/proxy/api/v1/request",201,R"({"id":44,"status":1})");movie.guids={"tmdb://123"};
    ctx.nav.push(screens::seerr_request_screen(ctx,movie));t.tick();t.tick();CHECK(t.shows("Request movie"),"Seerr screen exposes request action");
    t.key(Key::Ok);CHECK(t.shows("Confirm Seerr request"),"explicit confirmation shown");t.key(Key::Ok);CHECK(t.http.count("/api/v1/request")==0,"Cancel is focused by default");
    t.key(Key::Ok);t.key(Key::Right);t.key(Key::Ok);t.tick();CHECK(t.shows("Request submitted · pending approval")&&t.shows("Refresh to check the latest request status")&&t.http.count("/api/v1/request")==1,"confirmed action submits once and reports pending approval");
    t.key(Key::Back);
}
void test_arr_episode_details(){
    const arr::Connection sonarr{"https://arr.example/sonarr","test-key"};
    constexpr auto inventory=R"([{"id":1,"tvdbId":42,"statistics":{"episodeCount":4,"episodeFileCount":1},"seasons":[{"seasonNumber":1,"statistics":{"episodeCount":3,"episodeFileCount":1}}]}])";
    constexpr auto queue=R"({"totalRecords":1,"records":[{"id":1,"seriesId":1,"episodeIds":[13],"seasons":[{"seasonNumber":1}],"size":100,"sizeLeft":25,"status":"downloading"}]})";
    constexpr auto episodes=R"([{"id":11,"seriesId":1,"seasonNumber":1,"episodeNumber":1,"title":"Already here","hasFile":true},{"id":12,"seriesId":1,"seasonNumber":1,"episodeNumber":2,"title":"Not grabbed yet","overview":"Missing episode synopsis","hasFile":false,"monitored":true,"airDateUtc":"2020-01-02T00:00:00Z"},{"id":13,"seriesId":1,"seasonNumber":1,"episodeNumber":3,"title":"Active download","hasFile":false,"monitored":true,"airDateUtc":"2020-01-03T00:00:00Z"},{"id":14,"seriesId":1,"seasonNumber":2,"episodeNumber":1,"title":"New season debut","hasFile":false,"monitored":true,"airDateUtc":"2020-01-04T00:00:00Z"},{"id":15,"seriesId":1,"seasonNumber":2,"episodeNumber":2,"title":"Future episode","hasFile":false,"monitored":true,"airDateUtc":"9999-12-31T23:59:59Z"}])";
    auto install=[&](FakeHttp& http){http.on("GET","/sonarr/api/v5/series",200,inventory);http.on("GET","/sonarr/api/v5/queue?",200,queue);http.on("GET","/sonarr/api/v5/episode?seriesId=1",200,episodes);};
    FakeHttp http;install(http);plex::MediaItem show;show.type="show";show.guids={"tvdb://42"};show.rating_key="9700";show.title="Tracked show";
    auto snapshot=arr::fetch(http,arr::Service::Sonarr,sonarr,{},show);const auto* entry=snapshot.find(show);
    CHECK(entry&&entry->episodes_available&&entry->episodes.size()==4,"Sonarr v5 includes aired missing episodes but not future episodes");
    CHECK(entry&&entry->episodes.size()==4&&entry->episodes[1].status.fraction==0.0&&entry->episodes[2].status.fraction==0.75&&entry->episodes[2].status.label=="Downloading 75%"&&entry->seasons.at(1).fraction==0.75,"episodeIds and seasons map exact queue byte progress");
    plex::MediaItem season;season.type="season";season.rating_key="9701";season.index=1;season.index_known=true;
    plex::MediaItem local;local.type="episode";local.rating_key="9702";local.title="Already here";local.index=1;local.index_known=true;local.parent_index=1;local.parent_index_known=true;local.parent_rating_key="9701";
    auto merged=arr::merge_episodes({local},show,season,entry);
    CHECK(merged.size()==3&&merged[0].rating_key=="9702"&&merged[1].index==2&&merged[2].index==3&&merged[1].arr_placeholder&&!merged[1].playable()&&!merged[1].ref().valid(),"missing entries interleave with local episodes and have no playable provider identity");
    auto imported=local;imported.rating_key="9703";imported.index=2;merged.push_back(imported);merged=arr::merge_episodes(std::move(merged),show,season,entry);
    CHECK(merged.size()==3&&merged[1].rating_key=="9703"&&!merged[1].arr_placeholder,"real library episode replaces placeholder by number");
    http.on("GET","/sonarr/api/v5/episode?seriesId=1",200,R"([{"id":12,"seriesId":99,"seasonNumber":1,"episodeNumber":2,"hasFile":false}])");
    auto invalid=arr::fetch(http,arr::Service::Sonarr,sonarr,{},show);const auto* bad=invalid.find(show);CHECK(bad&&!bad->episodes_available,"mismatched episode series rejected");
    Rig t;t.sign_in();auto& ctx=t.app->context();install(t.http);
    CHECK(arr::save(t.storage,ctx.selected_settings_profile(),arr::Service::Sonarr,sonarr),"Arr details configured");
    t.http.on("GET","/library/metadata/9700?",200,R"({"MediaContainer":{"Metadata":[{"ratingKey":"9700","type":"show","title":"Tracked show","Guid":[{"id":"tvdb://42"}]}]}})");
    t.http.on("GET","/library/metadata/9700/children",200,R"({"MediaContainer":{"Metadata":[{"ratingKey":"9701","type":"season","title":"Season 1","index":1}]}})");
    t.http.on("GET","/library/metadata/9700/allLeaves",200,R"({"MediaContainer":{"Metadata":[{"ratingKey":"9702","type":"episode","title":"Already here","index":1,"parentIndex":1,"parentRatingKey":"9701","grandparentRatingKey":"9700"}]}})");
    t.http.on("GET","/library/metadata/9701?",200,R"({"MediaContainer":{"Metadata":[{"ratingKey":"9701","type":"season","title":"Season 1","index":1,"parentRatingKey":"9700"}]}})");
    t.http.on("GET","/library/metadata/9702?",200,R"({"MediaContainer":{"Metadata":[{"ratingKey":"9702","type":"episode","title":"Already here","index":1,"parentIndex":1,"parentRatingKey":"9701","grandparentRatingKey":"9700"}]}})");
    ctx.nav.push(std::make_unique<screens::DetailScreen>(ctx,show));for(int i=0;i<8;++i)t.tick();
    CHECK(t.shows("Downloading 75%")&&t.shows("Season 2"),"show details report download status and a season not yet in Plex");
    t.frame();CHECK(std::any_of(t.r.rounded.begin(),t.r.rounded.end(),[](const auto& pair){const auto& [r,c]=pair;return r.h==8&&r.w==186&&c.r==ui::theme::kAccent.r&&c.g==ui::theme::kAccent.g;}),"show details render filled acquisition bar");
    t.key(Key::Ok);for(int i=0;i<8;++i)t.tick();
    CHECK(t.shows("E2  Not grabbed yet")&&t.shows("E3  Active download")&&t.shows("Missing · not grabbed"),"existing season shows missing and downloading cards in correct slots");
    t.frame();CHECK(std::count(t.r.texts.begin(),t.r.texts.end(),"Not available")==2&&std::count_if(t.r.rounded.begin(),t.r.rounded.end(),[](const auto& pair){const auto& c=pair.second;return c.r==ui::theme::kUnavailableCard.r&&c.g==ui::theme::kUnavailableCard.g&&c.b==ui::theme::kUnavailableCard.b&&c.a==ui::theme::kUnavailableCard.a;})==2,"only the two non-playable episode cards receive greyed-out styling and explicit availability labels");
    CHECK(!t.shows("Imported"),"completed episode status hidden by default");
    ctx.settings.hide_completed_arr=false;t.frame();CHECK(t.r.has("Imported"),"completed local episode status shown when opted in");ctx.settings.hide_completed_arr=true;
    t.key(Key::Right);CHECK(t.shows("Missing episode synopsis")&&!t.shows("Play"),"missing episode selection displays synopsis without playback controls");
    const auto requests=t.http.log.size();const int loads=t.player.loads;t.key(Key::Ok);t.tick();CHECK(t.player.loads==loads&&t.http.log.size()==requests,"missing episode OK never queries a fabricated Plex key or starts playback");
    t.key(Key::Back);for(int i=0;i<6;++i)t.tick();t.key(Key::Right);t.key(Key::Ok);for(int i=0;i<4;++i)t.tick();
    CHECK(t.shows("E1  New season debut")&&!t.shows("Future episode"),"new season placeholder opens its actual aired episode");
}

void test_new_detail_shelves(){
    Rig t;t.sign_in();auto& ctx=t.app->context();
    t.http.on("GET","/library/metadata/701?",200,R"({"MediaContainer":{"Metadata":[{"ratingKey":"701","type":"movie","title":"Shelf Movie","summary":"Shelf synopsis","Role":[{"id":12,"tag":"A Person","role":"Lead"}],"Extras":{"Metadata":[{"ratingKey":"702","type":"clip","title":"Bonus clip"}]}}]}})");
    t.http.on("GET","/library/metadata/701/related",200,R"({"MediaContainer":{"Hub":[{"Metadata":[{"ratingKey":"703","type":"show","title":"Related series"}]}]}})");
    t.http.on("GET","/library/sections/1/all?actor=12",200,R"({"MediaContainer":{"Metadata":[{"ratingKey":"704","type":"movie","title":"Person movie"}]}})");
    t.http.on("GET","/library/sections/2/all?actor=12",200,R"({"MediaContainer":{"Metadata":[{"ratingKey":"705","type":"show","title":"Person show"}]}})");
    plex::MediaItem preview;preview.type="movie";preview.rating_key="701";preview.title="Shelf Movie";
    ctx.nav.push(std::make_unique<screens::DetailScreen>(ctx,preview));t.tick();t.tick();t.tick();
    CHECK(t.shows("Cast & Crew")&&t.shows("A Person")&&t.shows("Shelf synopsis"),"movie detail shows cast shelf with description");
    t.key(Key::Down);t.key(Key::Ok);t.tick();t.tick();
    CHECK(t.shows("Person movie")&&t.shows("Person show"),"selecting cast opens filtered movie and show grid");
    t.key(Key::Back);t.tick();t.key(Key::Down);
    CHECK(t.shows("Extras")&&t.shows("Bonus clip"),"Down scrolls from cast to extras");
    t.key(Key::Down);CHECK(t.shows("Related Movies & TV Shows")&&t.shows("Related series"),"Down scrolls to related media shelf");
    t.key(Key::Up);t.key(Key::Up);t.key(Key::Up);CHECK(t.shows("Shelf synopsis"),"Up returns to movie overview");
}

void test_episode_secondary_shelves(){
    Rig t;t.sign_in();auto& ctx=t.app->context();
    auto page=[](const std::string& list){return R"({"MediaContainer":{"Metadata":[)"+list+"]}}";};
    std::string people,extras,related,episodes;
    for(int i=1;i<=12;++i){
        const auto n=std::to_string(i),key=std::to_string(7800+i);
        if(i>1){people+=",";extras+=",";related+=",";episodes+=",";}
        people+=R"({"id":)"+n+R"(,"tag":"Actor )"+n+R"("})";
        extras+=R"({"ratingKey":")"+std::to_string(7900+i)+R"(","type":"clip","title":"Extra )"+n+R"("})";
        related+=R"({"ratingKey":")"+std::to_string(8000+i)+R"(","type":"movie","title":"Related )"+n+R"("})";
        auto ep=R"({"ratingKey":")"+key+R"(","type":"episode","title":"Episode )"+n+R"(","grandparentRatingKey":"7770","parentRatingKey":"7771","parentIndex":1,"index":)"+n+R"(,"duration":1200000})";
        episodes+=ep;t.http.on("GET","/library/metadata/"+key+"?",200,page(ep));
    }
    t.http.on("GET","/library/metadata/7770?",200,page(R"({"ratingKey":"7770","type":"show","title":"Shelf show","Role":[)"+people+R"(],"Extras":{"Metadata":[)"+extras+"]}}"));
    t.http.on("GET","/library/metadata/7770/children",200,page(R"({"ratingKey":"7771","type":"season","title":"Season 1","index":1})"));
    t.http.on("GET","/library/metadata/7770/allLeaves",200,page(episodes));
    t.http.on("GET","/library/metadata/7770/related",200,R"({"MediaContainer":{"Hub":[{"Metadata":[)"+related+"]}]}}");
    plex::MediaItem preview;preview.type="episode";preview.rating_key="7801";preview.grandparent_rating_key="7770";preview.parent_rating_key="7771";
    ctx.nav.push(std::make_unique<screens::DetailScreen>(ctx,preview));for(int i=0;i<5;++i)t.tick();
    CHECK(t.shows("E5  Episode 5")&&!t.shows("E6  Episode 6"),"episode row fits five landscape cards");
    t.key(Key::Down);
    for(int i=0;i<5;++i)t.key(Key::Right);
    CHECK(t.shows("E6  Episode 6")&&!t.shows("E1  Episode 1"),"episode row scrolls when focus crosses its visible edge");
    t.key(Key::Left);CHECK(t.shows("E6  Episode 6")&&!t.shows("E1  Episode 1"),"moving within visible episode row does not shift viewport");
    for(int i=0;i<4;++i)t.key(Key::Left);
    t.key(Key::Down);
    CHECK(t.shows("Cast & Crew")&&t.shows("Actor 10")&&!t.shows("Actor 11"),"episode browser fits ten cast cards using series fallback");
    t.key(Key::Down);CHECK(t.shows("Extras")&&t.shows("Extra 5")&&!t.shows("Extra 6"),"episode browser fits five extras");
    t.key(Key::Down);CHECK(t.shows("Related Movies & TV Shows")&&t.shows("Related 10")&&!t.shows("Related 11"),"episode browser fits ten related posters");
    t.key(Key::Up);t.key(Key::Up);t.key(Key::Up);CHECK(t.shows("Episodes")&&t.r.text_y("Episodes")==705,"Up returns to fixed episode overview");
}

void test_show_resume_selection(){
    Rig t;t.sign_in();auto& ctx=t.app->context();
    t.http.on("GET","/library/metadata/800?",200,R"({"MediaContainer":{"Metadata":[{"ratingKey":"800","type":"show","title":"Resume series","summary":"Series synopsis","leafCount":4,"Role":[{"id":"1","tag":"Lead actor"}]}]}})");
    t.http.on("GET","/library/metadata/800/children",200,R"({"MediaContainer":{"Metadata":[{"ratingKey":"810","type":"season","title":"Season 1","index":1,"leafCount":2},{"ratingKey":"820","type":"season","title":"Season 2","index":2,"leafCount":2}]}})");
    t.http.on("GET","/library/metadata/800/allLeaves",200,R"({"MediaContainer":{"Metadata":[{"ratingKey":"811","type":"episode","title":"Earlier unwatched","parentRatingKey":"810","parentIndex":1,"index":1,"summary":"Earlier synopsis"},{"ratingKey":"822","type":"episode","title":"Started episode","parentRatingKey":"820","parentIndex":2,"index":2,"viewOffset":120000,"lastViewedAt":50,"summary":"Resume target","Media":[{"Part":[{"key":"/library/parts/822/file.mkv"}]}]}]}})");
    t.http.on("GET","/library/metadata/820?",200,R"({"MediaContainer":{"Metadata":[{"ratingKey":"820","type":"season","title":"Season 2","index":2}]}})");
    t.http.on("GET","/library/metadata/820/children",200,R"({"MediaContainer":{"Metadata":[{"ratingKey":"821","type":"episode","title":"Other episode","parentIndex":2,"index":1},{"ratingKey":"822","type":"episode","title":"Started episode","parentIndex":2,"index":2,"viewOffset":120000,"lastViewedAt":50}]}})");
    t.http.on("GET","/library/metadata/822?",200,R"({"MediaContainer":{"Metadata":[{"ratingKey":"822","type":"episode","title":"Started episode","summary":"Resume target","duration":1200000,"viewOffset":120000,"Media":[{"Part":[{"key":"/library/parts/822/file.mkv"}]}]}]}})");
    plex::MediaItem preview;preview.type="show";preview.rating_key="800";preview.title="Resume series";
    ctx.nav.push(std::make_unique<screens::DetailScreen>(ctx,preview));t.tick();
    CHECK(t.shows("Seasons")&&!t.shows("Cast & Crew"),"show reserves seasons shelf instead of flashing cast while loading");
    t.tick();CHECK(t.shows("Seasons")&&!t.shows("Cast & Crew"),"hydrated cast stays hidden until season data is ready");t.tick();t.tick();
    CHECK(t.shows("Season 2")&&t.shows("Series synopsis")&&!t.shows("Episodes"),"show opens overview with seasons, not episode browser");
    t.key(Key::Up);t.key(Key::Ok);
    CHECK(t.shows("Are you sure you want to mark this season as watched?")&&!t.shows("Series"),"overview exposes season action instead of series action");
    const auto before=t.http.count("/:/scrobble");t.key(Key::Ok);
    CHECK(t.http.count("/:/scrobble")==before,"No is focused by default and cancels mark watched");
    t.key(Key::Ok);
    CHECK(t.shows("Are you sure you want to mark this season as watched?")&&t.shows("Season 2"),"season watched action belongs to overview and targets highlighted season");
    t.key(Key::Right);t.key(Key::Ok);t.tick();t.tick();t.tick();
    CHECK(t.http.count("/:/scrobble")==before+1&&t.http.count("key=820")>=1,"confirming season marks season by its own rating key");
    t.http.on("PUT","/:/rate",200,"");
    t.key(Key::Right);t.key(Key::Ok);t.key(Key::Ok);CHECK(t.shows("Your rating — show"),"overview offers series rating separately from season watched action");
    for(int i=0;i<6;++i)t.key(Key::Right);
    t.key(Key::Down);t.key(Key::Ok);t.tick();
    CHECK(t.http.count("key=800&rating=7")==1,"series rating targets exact show key");
    t.key(Key::Ok);t.key(Key::Down);t.key(Key::Ok);CHECK(t.shows("Your rating — season"),"selected season has its own rating action");
    for(int i=0;i<5;++i)t.key(Key::Right);
    t.key(Key::Down);t.key(Key::Ok);t.tick();
    CHECK(t.http.count("key=820&rating=6")==1,"season rating targets highlighted season key");
    t.key(Key::Down);t.key(Key::Ok);t.tick();t.tick();t.tick();
    CHECK(t.shows("Season 2")&&t.shows("E2  Started episode"),"entering preferred season opens top tabs and episode cards");
    CHECK(t.shows("Resume target"),"episode browser preselects in-progress episode");
    t.key(Key::Up);t.key(Key::Right);t.key(Key::Right);t.key(Key::Ok);
    CHECK(t.shows("Are you sure you want to mark this episode as watched?"),"episode watched confirmation uses episode type");
    t.key(Key::Back);t.key(Key::Right);
    CHECK(t.shows("More")&&!t.shows("Mark season watched"),"episode browser adds rating without adding a season watched action");
    t.key(Key::Ok);t.key(Key::Ok);CHECK(t.shows("Your rating — episode"),"episode rating picker is available");
    for(int i=0;i<8;++i)t.key(Key::Right);
    t.key(Key::Down);t.key(Key::Ok);t.tick();
    CHECK(t.http.count("key=822&rating=9")==1,"episode rating targets selected episode key");
    t.key(Key::Left);CHECK(t.shows("Mark episode watched")&&!t.shows("Mark season watched"),"watched action remains episode-only");
    t.key(Key::Ok);CHECK(t.shows("Are you sure you want to mark this episode as watched?"),"watched action still confirms episode type");t.key(Key::Back);
    t.key(Key::Down);t.key(Key::Ok);t.tick();t.tick();
    CHECK(t.player.last_url.find("/822/")!=std::string::npos,"OK on focused episode resumes playback directly");
}

void test_continue_watching_episode_navigation(){
    Rig t;
    auto episode=[](const std::string& id,int season,int index,int offset){return std::string(R"({"ratingKey":")")+id+R"(","type":"episode","title":"Episode )"+id+R"(","grandparentTitle":"Show A","grandparentRatingKey":"90","parentRatingKey":")"+(season==1?"910":"920")+R"(","parentIndex":)"+std::to_string(season)+R"(,"index":)"+std::to_string(index)+R"(,"duration":1200000,"viewOffset":)"+std::to_string(offset)+R"(,"Media":[{"Part":[{"key":"/library/parts/)"+id+R"(/file.mkv","container":"mkv"}]}]})";};
    auto page=[](std::string items){return R"({"MediaContainer":{"Metadata":[)"+items+"]}}";};
    auto first=episode("201",1,1,0),current=episode("202",1,2,5000),last=episode("203",2,1,0);
    first.insert(first.size()-1,",\"viewCount\":1,\"summary\":\"First synopsis\"");
    t.http.on("GET","/library/metadata/90/children",200,page(R"({"ratingKey":"910","type":"season","title":"Season 1","index":1},{"ratingKey":"920","type":"season","title":"Season 2","index":2})"));
    t.http.on("GET","/library/metadata/90/allLeaves",200,page(last+","+current+","+first));
    t.http.on("GET","/library/metadata/910?",200,page(R"({"ratingKey":"910","type":"season","title":"Season 1","index":1})"));
    t.http.on("GET","/library/metadata/920?",200,page(R"({"ratingKey":"920","type":"season","title":"Season 2","index":2})"));
    t.http.on("GET","/library/metadata/910/children",200,page(first+","+current));
    t.http.on("GET","/library/metadata/920/children",200,page(last));
    t.http.on("GET","/library/metadata/201",200,page(first));
    auto hydrated=current;hydrated.insert(hydrated.size()-1,",\"Role\":[{\"id\":\"1\",\"tag\":\"Episode actor\"}]");
    t.http.on("GET","/library/metadata/202",200,page(hydrated));
    t.http.on("GET","/library/metadata/203",200,page(last));
    t.sign_in();t.key(Key::Down);t.app->on_key(Key::Ok);
    CHECK(t.shows("Seasons")&&t.shows("Episodes")&&!t.shows("Cast & Crew"),"Continue Watching reserves tabs and episode shelf before metadata arrives");
    const int tabs_y=t.r.text_y("Seasons"),episodes_y=t.r.text_y("Episodes");
    CHECK(tabs_y==88&&episodes_y==705,"episode browser reserves final row coordinates immediately");
    t.tick();CHECK(t.shows("Seasons")&&t.shows("Episodes")&&!t.shows("Cast & Crew")&&!t.shows("Episode actor"),"episode metadata cannot promote cast while season tabs load");
    CHECK(t.r.text_y("Seasons")==tabs_y&&t.r.text_y("Episodes")==episodes_y,"row coordinates stay fixed during episode metadata hydration");t.tick();t.tick();
    t.frame();CHECK(t.r.text_y("Seasons")==tabs_y&&t.r.text_y("Episodes")==episodes_y,"row coordinates stay fixed after season hydration");
    CHECK(t.shows("Seasons")&&t.shows("Resume from 0:05"),"Continue Watching keeps resume and exposes seasons");
    CHECK(t.shows("Episodes")&&t.shows("E2  Episode 202"),"current season opens episode shelf in same screen");
    CHECK(t.shows("\xE2\x9C\x93")&&!t.shows("Watched"),"watched episode uses thumbnail checkmark, not text");
    t.key(Key::Up);t.key(Key::Right);t.tick();t.tick();
    CHECK(t.shows("E1  Episode 203"),"can choose another season from Continue Watching");
    t.key(Key::Left);t.tick();t.tick();t.key(Key::Down);t.key(Key::Down);
    t.key(Key::Left);CHECK(t.shows("Episode 201")&&t.shows_part("S1E1")&&t.shows("First synopsis")&&t.player.state()==webzy::PlaybackState::Idle,"moving episode focus changes displayed episode without playing");
    t.key(Key::Right);CHECK(t.shows("Episode 202")&&t.shows_part("S1E2"),"moving back restores selected episode metadata");
    t.key(Key::Ok);t.tick();t.tick();
    CHECK(t.player.last_url.find("/202/")!=std::string::npos&&t.player.position_ms()==5000,"resume still starts original episode at saved offset");
    t.key(Key::Down);for(int i=0;i<5;++i)t.key(Key::Right);
    CHECK(t.shows("Previous episode"),"previous episode is remote focusable");
    t.key(Key::Right);CHECK(t.shows("Next episode"),"next episode is remote focusable");
    const int stopped=t.http.count("state=stopped");
    t.http.on("GET","/library/metadata/203",503,"unavailable");
    t.key(Key::Ok);t.tick();t.tick();
    CHECK(t.shows("Could not load episode")&&t.player.last_url.find("/202/")!=std::string::npos&&t.http.count("state=stopped")==stopped,"failed next metadata leaves original playback running");
    t.http.on("GET","/library/metadata/203",200,page(last));
    t.frame();t.app->on_pointer_click(1120,1010);t.tick();t.tick();
    CHECK(t.player.last_url.find("/203/")!=std::string::npos&&t.player.position_ms()==0,"pointer next crosses season boundary and starts at zero");
    CHECK(t.http.count("state=stopped")==stopped+1&&t.http.count("/:/scrobble")==0,"switch reports old episode stopped without marking it watched early");
    t.key(Key::Down);for(int i=0;i<5;++i)t.key(Key::Right);
    CHECK(t.shows("Previous episode"),"last episode has previous action");
    t.key(Key::Right);CHECK(t.shows("Play queue")&&!t.shows("Next episode"),"last episode has queue but no next action");t.key(Key::Left);
    t.key(Key::Ok);t.tick();t.tick();CHECK(t.player.last_url.find("/202/")!=std::string::npos,"previous crosses back to earlier season");
    t.key(Key::Down);for(int i=0;i<5;++i)t.key(Key::Right);t.key(Key::Ok);t.tick();t.tick();
    CHECK(t.player.last_url.find("/201/")!=std::string::npos,"previous selects preceding episode within season");
    t.key(Key::Down);for(int i=0;i<5;++i)t.key(Key::Right);CHECK(t.shows("Next episode"),"first episode has no previous action before next");
    t.key(Key::Right);CHECK(t.shows("Play queue"),"queue is remote focusable after next");
    t.key(Key::Back);CHECK(!t.shows("Seasons"),"first Back dismisses focused player controls");
    t.key(Key::Back);t.tick();CHECK(t.shows("Seasons"),"episode switches replace player instead of stacking screens");
    t.frame();t.app->on_pointer_move(100,820);CHECK(t.shows("Episode 201"),"pointer hover changes episode synopsis in place");
    t.frame();t.app->on_pointer_click(460,820);t.tick();t.tick();
    CHECK(t.player.last_url.find("/202/")!=std::string::npos,"single click on another episode starts the selected episode without opening another details view");
}

void test_cinema_experience(){
    const std::string movie=R"({"ratingKey":"8800","type":"movie","title":"Cinema movie","duration":100000,"Media":[{"id":"a","duration":100000,"Part":[{"id":8801,"key":"/library/parts/8801/file.mp4"}]},{"id":"b","duration":100000,"Part":[{"id":8802,"key":"/library/parts/8802/file.mp4"}]}]})";
    const std::string trailer=R"({"ratingKey":"8810","type":"clip","subtype":"trailer","extraType":1,"title":"Trailer","duration":10000,"Media":[{"id":"81","videoCodec":"h264","Part":[{"key":"/services/iva/assets/8810/video.mp4?format=mp4"}]},{"id":"82","videoCodec":"h264","Part":[{"key":"/services/iva/assets/8810/video.mp4?format=mp4&bitrate=750"}]}]})";
    const std::string preroll=R"({"ratingKey":"8820","type":"clip","title":"Pre-roll","duration":2000,"Media":[{"Part":[{"key":"/library/parts/8820/file.mp4"}]}]})";
    const std::string unrelated=R"({"ratingKey":"8821","type":"clip","subtype":"behindTheScenes","extraType":2,"title":"Other extra","Media":[{"Part":[{"key":"/library/parts/8821/file.mp4"}]}]})";
    const std::string bad=R"({"ratingKey":"8822","type":"clip","subtype":"trailer","title":"Untrusted URL","Media":[{"Part":[{"key":"https://invalid.example/file.mp4"}]}]})";
    const std::string movie_related=R"({"MediaContainer":{"Hub":[{"title":"Related","Metadata":[{"ratingKey":"8800","type":"movie","title":"Completed movie"},{"ratingKey":"8830","type":"movie","title":"Another movie"},{"ratingKey":"8831","type":"show","title":"Other series"}]}]}})";
    const std::string series_related=R"({"MediaContainer":{"Hub":[{"title":"Related","Metadata":[{"ratingKey":"8840","type":"show","title":"Another series"}]}]}})";
    const std::string first=R"({"ratingKey":"8851","type":"episode","title":"Season finale","grandparentRatingKey":"8850","grandparentTitle":"Cinema series","parentIndex":1,"index":8,"duration":12000,"Media":[{"Part":[{"key":"/library/parts/8851/file.mp4"}]}]})";
    const std::string last=R"({"ratingKey":"8852","type":"episode","title":"Series finale","grandparentRatingKey":"8850","grandparentTitle":"Cinema series","parentIndex":2,"index":10,"duration":12000,"Media":[{"Part":[{"key":"/library/parts/8852/file.mp4"}]}]})";
    auto page=[](const std::string& entries){return "{\"MediaContainer\":{\"Metadata\":["+entries+"]}}";};
    const auto item=plex::parse_item(*util::parse_json(movie));
    auto settle=[](Rig& t){for(int i=0;i<8;++i)t.tick();};
    auto eof=[&](Rig& t){t.player.seek_ms(t.player.duration_ms()-1);t.tick(1);settle(t);};
    auto setup=[&](Rig& t){
        t.sign_in();
        t.http.on("GET","/library/metadata/8800?",200,page(movie));
        t.http.on("GET","/library/metadata/8800/related",200,movie_related);
        t.http.on("GET","/library/metadata/8850/allLeaves",200,page(last+","+first));
        t.http.on("GET","/library/metadata/8850/related",200,series_related);
        t.http.on("POST","/playQueues",200,page(movie));
        t.http.on("POST","includeExternalMedia=1",200,page(bad+","+trailer+","+preroll+","+unrelated+","+movie));
    };
    auto open=[&](Rig& t,plex::MediaItem i,int64_t at=0){auto& c=t.app->context();c.nav.push(std::make_unique<screens::PlayerScreen>(c,std::move(i),at));settle(t);};
    {
        app::MemoryStorage storage;
        auto st=app::load_settings(storage);
        CHECK(!st.cinema_trailers&&!st.cinema_prerolls&&st.cinema_trailer_count==2&&st.post_play_recommendations,"cinema playback defaults Off, post-play defaults On");
        st.cinema_trailers=true;st.cinema_prerolls=true;st.cinema_trailer_count=4;st.post_play_recommendations=false;
        app::save_settings(storage,st);auto restored=app::load_settings(storage);
        CHECK(restored.cinema_trailers&&restored.cinema_prerolls&&restored.cinema_trailer_count==4&&!restored.post_play_recommendations,"cinema settings persist independently");
        restored.cinema_trailers=false;app::save_settings(storage,restored);auto disabled=app::load_settings(storage);
        CHECK(!disabled.cinema_trailers&&disabled.cinema_prerolls&&disabled.cinema_trailer_count==4,"disabling master retains child preferences without enabling cinema on reload");
        storage.write("settings.json",R"({"cinemaTrailers":false,"cinemaPrerolls":true})");auto legacy=app::load_settings(storage);
        CHECK(legacy.cinema_trailers&&legacy.cinema_prerolls&&legacy.cinema_trailer_count==0,"legacy pre-roll-only settings migrate to grouped mode");
    }
    {
        Rig t;setup(t);auto& c=t.app->context();c.nav.push(std::make_unique<screens::SettingsScreen>(c));
        for(int i=0;i<30;++i)t.key(Key::Down);
        CHECK(t.shows("Cinema mode")&&t.shows("Post-play recommendations")&&!t.shows("Number of trailers")&&!t.shows("Cinema pre-rolls"),"disabled cinema hides dependent rows, leaves post-play visible");
        t.key(Key::Up);t.key(Key::Up);t.key(Key::Up);t.key(Key::Ok);t.key(Key::Down);t.key(Key::Down); // skip network test, picture size and post-play rows
        CHECK(c.settings.cinema_trailers&&t.shows("Number of trailers")&&t.shows("Cinema pre-rolls"),"enabling cinema reveals grouped options");
        t.key(Key::Ok);t.key(Key::Up);t.key(Key::Up);t.key(Key::Ok);
        CHECK(!c.settings.cinema_trailers&&c.settings.cinema_prerolls&&!t.shows("Cinema pre-rolls"),"disabling cinema hides but preserves pre-roll option");
        t.key(Key::Back);open(t,item);
        CHECK(t.http.count("/playQueues")==0&&t.player.last_url.find("/8801/")!=std::string::npos,"master Off suppresses pre-roll even if stored On");
    }
    {
        Rig t;setup(t);auto srv=t.app->context().server;
        auto none=srv->cinema_prefix("srv-1","8800",0,false);CHECK(none&&none->empty()&&t.http.count("/playQueues")==0,"disabled cinema never creates a play queue");
        auto both=srv->cinema_prefix("srv-1","8800",2,true);CHECK(both&&both->size()==2&&(*both)[0].rating_key=="8810"&&(*both)[1].rating_key=="8820","cinema queue preserves valid server clips in order, rejects untrusted or unrelated clips");
        CHECK(both&&both->front().parts.size()==1&&both->front().media_index==0&&both->front().versions.size()==2,"multi-encode trailer chooses one complete source");
        CHECK(t.http.count("includeExternalMedia=1")==1&&t.http.count("own=1")==1&&FakeHttp::header(t.http.log.back(),"X-Plex-Features")=="external-media","cinema queue explicitly requests external trailers");
        auto trailers=srv->cinema_prefix("srv-1","8800",1,false);CHECK(trailers&&trailers->size()==1&&trailers->front().rating_key=="8810","trailers only excludes server pre-rolls");
        auto rolls=srv->cinema_prefix("srv-1","8800",0,true);CHECK(rolls&&rolls->size()==1&&rolls->front().rating_key=="8820"&&t.http.count("extrasPrefixCount=0")==1,"pre-roll only requests zero trailers");
        t.http.on("POST","/playQueues",200,page(trailer));CHECK(!srv->cinema_prefix("srv-1","8800",2,true),"queue without the exact requested main movie is rejected");
    }
    {
        Rig t;setup(t);open(t,item);
        CHECK(t.player.last_url.find("/8801/")!=std::string::npos&&t.http.count("/playQueues")==0,"movie starts directly when cinema disabled");
        eof(t);
        CHECK(t.shows("MOVIE COMPLETE")&&t.shows("Another movie")&&!t.shows("Other series")&&t.player.state()==webzy::PlaybackState::Idle,"movie completion recommends actual related movies without starting playback");
        CHECK(t.http.count("state=stopped")==1&&t.http.count("/:/scrobble")==1,"post-play retires and marks main movie once");
        t.http.on("GET","/library/metadata/8830?",200,page(R"({"ratingKey":"8830","type":"movie","title":"Another movie","duration":10000,"Media":[{"Part":[{"key":"/library/parts/8830/file.mp4"}]}]})"));
        t.key(Key::Ok);settle(t);CHECK(t.shows("Another movie")&&t.shows("Play")&&t.player.state()==webzy::PlaybackState::Idle,"recommendation opens details instead of autoplaying");
    }
    {
        Rig t;setup(t);
        std::string entries;
        for(int i=0;i<8;++i){if(i)entries+=",";entries+=R"({"ratingKey":")"+std::to_string(8900+i)+R"(","type":"movie","title":"Recommended )"+std::to_string(i)+R"("})";}
        t.http.on("GET","/library/metadata/8800/related",200,R"({"MediaContainer":{"Hub":[{"title":"Related","Metadata":[)"+entries+"]}]}}");
        open(t,item);eof(t);
        for(int i=0;i<5;++i)t.key(Key::Right);
        CHECK(t.shows("Recommended 1")&&t.shows("Recommended 5")&&!t.shows("Recommended 6"),"post-play shelf scrolls to the sixth recommendation");
        t.key(Key::Up);
        CHECK(t.shows("Recommended 1")&&t.shows("Recommended 5")&&!t.shows("Recommended 6"),"Done focus does not move recommendation shelf");
        t.key(Key::Down);
        CHECK(t.shows("Recommended 1")&&!t.shows("Recommended 0"),"Down restores previous recommendation and shelf position");
        t.http.on("GET","/library/metadata/8905?",200,page(R"({"ratingKey":"8905","type":"movie","title":"Selected recommendation"})"));
        t.key(Key::Ok);settle(t);
        CHECK(t.shows("Selected recommendation"),"return from Done retains exact selected title");
    }
    {
        Rig t;setup(t);t.app->context().settings.post_play_recommendations=false;open(t,item);eof(t);
        CHECK(!t.shows("MOVIE COMPLETE")&&t.http.count("/library/metadata/8800/related")==0,"post-play can be disabled independently");
    }
    {
        Rig t;setup(t);open(t,item);t.key(Key::Back);settle(t);
        CHECK(!t.shows("MOVIE COMPLETE")&&t.http.count("/library/metadata/8800/related")==0,"early exit never presents recommendations");
    }
    {
        Rig t;setup(t);open(t,item);t.http.on("POST","state=stopped",200,R"({"MediaContainer":{"terminationCode":2001,"terminationText":"Stop after movie"}})");eof(t);
        CHECK(t.shows("Stop after movie")&&!t.shows("MOVIE COMPLETE")&&t.http.count("/:/scrobble")==0,"administrator termination takes priority over post-play");
    }
    {
        Rig t;setup(t);t.app->context().settings.autoplay_next=false;open(t,plex::parse_item(*util::parse_json(first)));eof(t);
        CHECK(!t.shows("SERIES COMPLETE")&&t.http.count("/library/metadata/8850/related")==0,"intermediate season finale does not trigger series recommendations even when autoplay Off");
        open(t,plex::parse_item(*util::parse_json(last)));eof(t);
        CHECK(t.shows("SERIES COMPLETE")&&t.shows("Cinema series")&&t.shows("Another series")&&t.http.count("/library/metadata/8850/related")==1,"last episode of last season recommends related shows independently of autoplay");
        t.key(Key::Up);t.key(Key::Ok);CHECK(!t.shows("SERIES COMPLETE"),"Done closes post-play");
    }
    {
        Rig t;setup(t);t.http.on("GET","/library/metadata/8850/allLeaves",200,"{\"MediaContainer\":{\"totalSize\":10,\"Metadata\":["+last+"]}}");open(t,plex::parse_item(*util::parse_json(last)));eof(t);
        CHECK(!t.shows("SERIES COMPLETE")&&t.http.count("/library/metadata/8850/related")==0,"truncated episode list cannot establish series finale");
    }
    {
        Rig t;setup(t);auto& s=t.app->context().settings;s.cinema_trailers=true;s.cinema_prerolls=true;s.autoplay_next=false;
        auto selected=plex::select_media_version(item,1);CHECK(selected.has_value(),"cinema fixture has selectable alternate version");open(t,*selected);
        CHECK(t.player.last_url.find("/services/iva/assets/8810/")!=std::string::npos&&t.shows("Skip to movie"),"enabled cinema starts server trailer and offers Skip to movie");
        eof(t);CHECK(t.player.last_url.find("/8820/")!=std::string::npos,"cinema trailer advances to pre-roll even if episode autoplay disabled");
        eof(t);CHECK(t.player.last_url.find("/8802/")!=std::string::npos&&t.player.position_ms()==0&&t.http.count("/:/scrobble")==0&&t.http.count("/playQueues")==1,"pre-roll advances to original selected movie version without scrobbling clips or re-queuing cinema");
        eof(t);CHECK(t.shows("MOVIE COMPLETE")&&t.http.count("/:/scrobble")==1,"only completed main movie is marked watched and recommended");
    }
    {
        Rig t;setup(t);auto& s=t.app->context().settings;s.cinema_trailers=true;open(t,item);
        CHECK(t.shows("Skip to movie")&&t.r.has_glass_prompt(),"cinema skip uses the same translucent slate geometry as marker prompts");
        t.tick(4100);settle(t);
        CHECK(!t.shows("Skip to movie"),"cinema skip disappears with playback controls");
        t.key(Key::Up);CHECK(t.shows("Skip to movie"),"revealing playback controls reveals cinema skip");
        t.key(Key::Up);t.key(Key::Up);
        CHECK(!t.shows("Skip to movie"),"hiding controls manually also hides focused cinema skip");
        t.key(Key::Up);t.key(Key::Up);t.key(Key::Ok);settle(t);
        CHECK(t.player.last_url.find("/8801/")!=std::string::npos,"revealed skip remains remote actionable");
    }
    {
        Rig t;setup(t);auto& s=t.app->context().settings;s.cinema_trailers=true;s.cinema_prerolls=true;open(t,item);t.key(Key::Up);t.key(Key::Ok);settle(t);
        CHECK(t.player.last_url.find("/8801/")!=std::string::npos&&t.http.count("/:/scrobble")==0,"remote Skip to movie bypasses all remaining cinema extras");
        t.key(Key::Back);open(t,item,15000);
        CHECK(t.player.last_url.find("/8801/")!=std::string::npos&&t.player.position_ms()==15000&&t.http.count("/playQueues")==1,"resuming never requests cinema trailers");
    }
    {
        Rig t;setup(t);t.app->context().settings.cinema_trailers=true;t.app->context().settings.cinema_prerolls=true;t.app->context().settings.cinema_trailer_count=0;t.http.on("POST","/playQueues",503,"unavailable");open(t,item);
        CHECK(t.player.last_url.find("/8801/")!=std::string::npos,"unavailable cinema queue does not block movie playback");
    }
    {
        Rig t;setup(t);t.app->context().settings.cinema_trailers=true;t.app->context().settings.cinema_prerolls=true;t.app->context().settings.cinema_trailer_count=0;open(t,item);CHECK(t.player.last_url.find("/8820/")!=std::string::npos,"pre-roll only plays configured prefix");
        t.http.on("POST","state=stopped",200,R"({"MediaContainer":{"terminationCode":2001,"terminationText":"Stop before movie"}})");eof(t);
        CHECK(t.shows("Stop before movie")&&t.player.last_url.find("/8820/")!=std::string::npos,"remote termination on pre-roll prevents launching movie");
    }
    {
        Rig t;setup(t);auto& c=t.app->context();auto with_extra=movie;with_extra.pop_back();with_extra+=",\"Extras\":{\"Metadata\":["+trailer+"]}}";
        t.http.on("GET","/library/metadata/8800?",200,page(with_extra));
        c.nav.push(std::make_unique<screens::DetailScreen>(c,item));settle(t);
        for(int i=0;i<3;++i)t.key(Key::Right);
        t.key(Key::Ok);
        CHECK(t.shows("More actions")&&t.shows("Watch Trailer"),"manual Watch Trailer is in More for movie with advertised trailer");
        t.key(Key::Down);t.key(Key::Ok);settle(t);
        CHECK(t.player.last_url.find("/services/iva/assets/8810/")!=std::string::npos&&t.http.count("/playQueues")==0&&!t.shows("Skip to movie"),"manual trailer plays alone with cinema disabled");
        eof(t);CHECK(!t.shows("MOVIE COMPLETE")&&t.http.count("/:/scrobble")==0&&t.shows("Cinema movie"),"manual trailer returns to details and never marks movie watched");
    }
}

void test_episode_queue_and_autoplay(){
    const std::string first=R"({"ratingKey":"901","type":"episode","title":"First in queue","grandparentTitle":"Queue show","grandparentRatingKey":"900","parentIndex":1,"index":8,"duration":120000,"Media":[{"Part":[{"key":"/library/parts/901/file.mkv"}]}],"Marker":[{"type":"credits","startTimeOffset":110000,"endTimeOffset":120000,"final":1}]})";
    const std::string next=R"({"ratingKey":"902","type":"episode","title":"Next season","grandparentTitle":"Queue show","grandparentRatingKey":"900","parentIndex":2,"index":1,"duration":120000,"viewOffset":42000,"Media":[{"Part":[{"key":"/library/parts/902/file.mkv"}]}]})";
    const auto item=plex::parse_item(*util::parse_json(first));
    const auto last=plex::parse_item(*util::parse_json(next));
    auto page=[](const std::string& items){return R"({"MediaContainer":{"Metadata":[)"+items+"]}}";};
    auto open=[&](Rig& t,bool enabled,int seconds,bool end=false,int64_t at=0){
        t.sign_in();auto& c=t.app->context();c.settings.autoplay_next=enabled;c.settings.autoplay_countdown=seconds;
        t.http.on("GET","/library/metadata/900/allLeaves",200,page(next+","+first+","+next));
        t.http.on("GET","/library/metadata/901",200,page(first));t.http.on("GET","/library/metadata/902",200,page(next));
        c.nav.push(std::make_unique<screens::PlayerScreen>(c,end?last:item,at));for(int i=0;i<6;++i)t.tick();
    };
    auto eof=[](Rig& t){t.player.seek_ms(t.player.duration_ms()-1);t.tick(1);for(int i=0;i<5;++i)t.tick();};
    for(int seconds:{0,5,10,15,30}){
        Rig t;open(t,true,seconds);eof(t);
        if(seconds){
            CHECK(t.shows("UP NEXT")&&t.shows("Next season")&&t.shows("Playing in "+std::to_string(seconds)+" seconds"),"Up Next shows selected countdown and cross-season episode");
            CHECK(t.player.state()==webzy::PlaybackState::Idle&&t.http.count("state=stopped")==1&&t.http.count("/:/scrobble")==1,"outgoing session stops and is marked watched once before countdown");
            t.tick(seconds*1000-1);CHECK(t.player.last_url.find("/901/")!=std::string::npos,"countdown does not advance early");
            t.tick(1);for(int i=0;i<5;++i)t.tick();
        }else CHECK(!t.shows("UP NEXT"),"instant setting bypasses countdown");
        CHECK(t.player.last_url.find("/902/")!=std::string::npos&&t.player.position_ms()==0&&t.player.state()==webzy::PlaybackState::Playing,"autoplay starts next episode at zero, not saved offset");
        CHECK(t.http.count("state=stopped")==1,"autoplay retires old session exactly once");
        eof(t);CHECK(!t.shows("UP NEXT")&&t.player.state()==webzy::PlaybackState::Idle,"queue end does not autoplay or wrap");
    }
    {
        Rig t;open(t,true,30);eof(t);t.key(Key::Right);t.key(Key::Ok);t.tick(31000);
        CHECK(!t.shows("UP NEXT")&&t.player.last_url.find("/901/")!=std::string::npos&&t.player.state()==webzy::PlaybackState::Idle,"remote Cancel prevents autoplay");
    }
    {
        Rig t;open(t,true,30);eof(t);t.frame();t.app->on_pointer_click(270,890);for(int i=0;i<5;++i)t.tick();
        CHECK(t.player.last_url.find("/902/")!=std::string::npos,"pointer Play now bypasses remaining countdown");
    }
    {
        Rig t;open(t,false,0);eof(t);t.tick(31000);
        CHECK(!t.shows("UP NEXT")&&t.player.state()==webzy::PlaybackState::Idle&&t.player.last_url.find("/901/")!=std::string::npos,"disabled autoplay never advances");
    }
    {
        Rig t;open(t,true,0);t.http.on("POST","/:/timeline",200,R"({"MediaContainer":{"terminationCode":2001,"terminationText":"Stop before next"}})");eof(t);
        CHECK(t.shows("Stop before next")&&!t.shows("UP NEXT")&&t.player.last_url.find("/901/")!=std::string::npos&&t.http.count("/:/scrobble")==0,"termination at EOF wins over instant autoplay");
    }
    {
        Rig t;open(t,true,0);t.http.on("POST","state=stopped",200,R"({"MediaContainer":{"terminationCode":2001,"terminationText":"Stop on retirement"}})");eof(t);
        CHECK(t.shows("Stop on retirement")&&t.player.last_url.find("/901/")!=std::string::npos&&t.http.count("/:/scrobble")==0,"termination on retired timeline also prevents autoplay");
    }
    {
        Rig t;open(t,true,5,false,110000);t.tick();CHECK(t.shows("Skip credits"),"final credit marker is available");t.key(Key::Ok);for(int i=0;i<5;++i)t.tick();
        CHECK(t.shows("UP NEXT")&&t.http.count("/:/scrobble")==1,"final credits completion enters Up Next");
        t.http.on("GET","/library/metadata/902",503,"unavailable");t.tick(5000);t.tick();t.tick();
        CHECK(t.shows("Could not load episode")&&t.player.state()==webzy::PlaybackState::Idle,"failed autoplay hydration shows error without retry loop");
        auto requests=t.http.count("/library/metadata/902");t.tick(30000);CHECK(t.http.count("/library/metadata/902")==requests,"failed autoplay does not retry automatically");t.key(Key::Back);
    }
    {
        Rig t;open(t,true,10);t.key(Key::Down);for(int i=0;i<6;++i)t.key(Key::Right);t.key(Key::Ok);
        CHECK(t.shows("Play queue")&&t.shows("First in queue")&&t.shows("Next season")&&t.shows_part("Now playing"),"queue shows sorted deduplicated show episodes and current identity");
        t.key(Key::Back);CHECK(!t.shows_part("Now playing"),"Back closes queue without interrupting playback");
        t.key(Key::Ok);t.key(Key::Down);t.key(Key::Ok);for(int i=0;i<5;++i)t.tick();
        CHECK(t.player.last_url.find("/902/")!=std::string::npos&&t.player.position_ms()==0,"queue selection plays chosen episode across seasons");
    }
    {
        Rig t;t.sign_in();auto& c=t.app->context();c.nav.push(std::make_unique<screens::SettingsScreen>(c));t.tick();
        for(int i=0;i<8;++i)t.key(Key::Down);
        CHECK(t.shows("Autoplay next episode"),"autoplay toggle in Playback settings");t.key(Key::Ok);
        CHECK(!t.app->context().stored_settings().autoplay_next,"autoplay toggle persists");t.key(Key::Down);t.key(Key::Ok);
        CHECK(t.shows("Instant")&&t.shows("5 seconds")&&t.shows("10 seconds")&&t.shows("15 seconds")&&t.shows("30 seconds"),"all countdown options exposed");
        t.key(Key::Down);t.key(Key::Down);t.key(Key::Ok);CHECK(t.app->context().stored_settings().autoplay_countdown==30,"countdown persists selection");
        t.key(Key::Ok);t.key(Key::Up);t.key(Key::Back);CHECK(t.app->context().stored_settings().autoplay_countdown==30,"cancel retains saved countdown");
        for(int seconds:{0,5,10,15,30}){c.settings.autoplay_countdown=seconds;c.save_settings();CHECK(t.app->context().stored_settings().autoplay_countdown==seconds,"all supported countdowns round-trip");}
        c.settings.autoplay_countdown=17;c.save_settings();CHECK(t.app->context().stored_settings().autoplay_countdown==10,"invalid stored countdown falls back to default");
    }
}

void test_collection_playlist_visibility(){
    Rig t;t.sign_in();auto& c=t.app->context();
    CHECK(!c.settings.show_collections&&!c.settings.show_playlists,"both navigation entries hidden by default");
    t.key(Key::Ok);CHECK(!t.shows("Playlists"),"playlist drawer entry hidden on first launch");
    for(int i=0;i<20;++i)t.key(Key::Down);
    t.key(Key::Ok);CHECK(t.shows("Settings"),"settings accessible with both navigation entries hidden");
    t.key(Key::Left);for(int i=0;i<3;++i)t.key(Key::Down);t.key(Key::Right);
    for(int i=0;i<3;++i)t.key(Key::Down);
    t.key(Key::Ok);
    CHECK(c.settings.show_collections&&!c.settings.show_playlists,"remote enables collections independently");
    t.frame();const int enable_y=t.r.text_y("Show Playlists");
    if(enable_y>=0)t.app->on_pointer_click(700,enable_y+10);
    const auto enabled=t.app->context().stored_settings();
    CHECK(enabled.show_collections&&enabled.show_playlists,"pointer enables playlists and both settings persist");
    t.key(Key::Back);t.key(Key::Ok);CHECK(t.shows("Playlists"),"playlist drawer entry visible after enabling");
    for(int i=0;i<20;++i)t.key(Key::Down);
    t.key(Key::Ok);CHECK(t.shows("Settings"),"settings opens from drawer");
    t.key(Key::Left);for(int i=0;i<3;++i)t.key(Key::Down);t.key(Key::Right);
    for(int i=0;i<3;++i)t.key(Key::Down);
    CHECK(t.shows("Show Collections")&&t.shows("Show Playlists"),"independent controls in Interface");
    t.key(Key::Ok);
    CHECK(!c.settings.show_collections&&c.settings.show_playlists,"remote hides collections only");
    t.frame();const int y=t.r.text_y("Show Playlists");
    if(y>=0)t.app->on_pointer_click(700,y+10);
    auto saved=t.app->context().stored_settings();
    CHECK(!saved.show_collections&&!saved.show_playlists,"pointer hides playlists and both settings persist");
    t.key(Key::Back);t.key(Key::Ok);
    CHECK(t.shows("Settings")&&!t.shows("Playlists"),"hidden playlist absent from drawer");
    t.key(Key::Ok);CHECK(t.shows("Video quality"),"drawer keeps Settings focused after visibility changes");
    t.key(Key::Back);t.key(Key::Ok);for(int i=0;i<20;++i)t.key(Key::Up);
    for(int i=0;i<3;++i)t.key(Key::Down);
    t.key(Key::Ok);t.tick();
    CHECK(t.shows("Filters / sort")&&!t.shows("Collections"),"hidden collections leaves normal library filters");
    t.frame();t.app->on_pointer_click(1100,125);t.tick();
    CHECK(t.shows("Filters / sort")&&!t.shows("Collections"),"hidden collection control has no pointer hit");
    t.key(Key::Up);t.key(Key::Left);t.key(Key::Ok);
    CHECK(t.shows("Sort")&&t.http.count("/library/sections/1/collections")==0,"remote cannot focus hidden collections; filters still open");
    t.key(Key::Back);t.key(Key::Back);t.key(Key::Ok);for(int i=0;i<20;++i)t.key(Key::Down);t.key(Key::Ok);
    t.key(Key::Left);for(int i=0;i<3;++i)t.key(Key::Down);t.key(Key::Right);
    for(int i=0;i<4;++i)t.key(Key::Down);
    t.key(Key::Ok);
    CHECK(!c.settings.show_collections&&c.settings.show_playlists,"restore playlists independently");
    t.key(Key::Up);t.key(Key::Ok);
    saved=t.app->context().stored_settings();
    CHECK(saved.show_collections&&saved.show_playlists,"restore both visibility settings");
    t.key(Key::Back);t.key(Key::Ok);CHECK(t.shows("Playlists"),"playlist entry returns without restart");
    for(int i=0;i<20;++i)t.key(Key::Up);
    for(int i=0;i<3;++i)t.key(Key::Down);
    t.key(Key::Ok);t.tick();
    CHECK(t.shows("Collections"),"collection button returns without restart");
}

void test_collections_and_playlists(){
    using Group=plex::PlexServer::Group;
    auto page=[](const std::string& entries,int total,int offset){
        return R"({"MediaContainer":{"totalSize":)"+std::to_string(total)+",\"offset\":"+std::to_string(offset)+",\"Metadata\":["+entries+"]}}";
    };
    const std::string movie=R"({"ratingKey":"801","type":"movie","title":"Playlist Movie","year":2024,"duration":120000,"playlistItemID":100,"Media":[{"Part":[{"key":"/library/parts/801/file.mkv"}]}]})";
    const std::string episode=R"({"ratingKey":"802","type":"episode","title":"Playlist Episode","grandparentTitle":"Playlist Show","grandparentRatingKey":"800","parentIndex":2,"index":3,"duration":120000,"viewOffset":42000,"playlistItemID":101,"Media":[{"Part":[{"key":"/library/parts/802/file.mkv"}]}]})";
    std::string repeated=movie;repeated.replace(repeated.find("100,"),4,"102,");
    {
        Rig t;t.app->context().settings.show_collections=true;t.app->context().save_settings();t.sign_in();
        t.http.on("GET","/library/sections/1/collections",200,page(R"({"ratingKey":601,"type":"collection","title":"Movie Night","thumb":"/library/collections/601/composite/1","leafCount":2})",1,0));
        t.http.on("GET","/library/collections/601/items?X-Plex-Container-Start=0",200,page(R"({"ratingKey":"101","type":"movie","title":"Alpha"})",2,0));
        t.http.on("GET","/library/collections/601/items?X-Plex-Container-Start=1",200,page(R"({"ratingKey":"90","type":"show","title":"Show A"})",2,1));
        t.key(Key::Ok);for(int i=0;i<3;++i)t.key(Key::Down);t.key(Key::Ok);t.tick();
        CHECK(t.shows("Collections")&&t.shows("Filters / sort"),"library retains filters alongside Collections");
        t.key(Key::Up);t.key(Key::Left);t.key(Key::Ok);t.tick();
        CHECK(t.shows("Movie Night")&&t.shows("Movies · Collections"),"remote opens library-scoped collections");
        t.frame();t.app->on_pointer_click(180,280);t.tick();
        CHECK(t.shows("Movie Night")&&t.shows("Alpha")&&t.shows("Show A")&&t.http.count("/library/collections/601/items?")==2,"collection contents follow server order and paging");
        t.key(Key::Ok);t.tick();CHECK(t.shows("A film."),"collection member opens normal movie details");
        t.key(Key::Back);t.tick();CHECK(t.shows("Movie Night")&&t.shows("Alpha"),"Back restores collection contents");
        t.key(Key::Back);t.tick();CHECK(t.shows("Movies · Collections"),"Back restores library collection list");
    }
    auto open_playlist=[&](Rig& t,int seconds){
        auto& c=t.app->context();c.settings.show_playlists=true;c.save_settings();t.sign_in();c.settings.autoplay_next=true;c.settings.autoplay_countdown=seconds;
        t.http.on("GET","/playlists?playlistType=video",200,page(R"({"ratingKey":"701","type":"playlist","title":"Weekend Mix","playlistType":"video","composite":"/playlists/701/composite/1","leafCount":3},{"ratingKey":"702","type":"playlist","title":"Music only","playlistType":"audio"})",2,0));
        t.http.on("GET","/playlists/701/items?X-Plex-Container-Start=0",200,page(movie+","+episode,3,0));
        t.http.on("GET","/playlists/701/items?X-Plex-Container-Start=2",200,page(repeated,3,2));
        t.http.on("GET","/library/metadata/801",200,page(movie,1,0));
        t.http.on("GET","/library/metadata/802",200,page(episode,1,0));
        t.key(Key::Ok);for(int i=0;i<5;++i)t.key(Key::Down);t.key(Key::Ok);t.tick();
        CHECK(t.shows("Playlists")&&t.shows("Weekend Mix")&&!t.shows("Music only"),"drawer opens only video playlists");
        t.key(Key::Ok);t.tick();
        CHECK(t.shows("Play all")&&t.shows("Playlist Movie")&&t.shows("Playlist Show")&&t.shows("3 items"),"playlist contents preserve server order including repeated titles");
        CHECK(t.http.count("/playlists/701/items?")==2,"playlist snapshot loads all reported pages");
    };
    auto settle=[](Rig& t){for(int i=0;i<6;++i)t.tick();};
    auto eof=[&](Rig& t){t.player.seek_ms(t.player.duration_ms()-1);t.tick(1);settle(t);};
    {
        Rig t;open_playlist(t,5);const int leaf_requests=t.http.count("/allLeaves");
        t.key(Key::Up);t.key(Key::Ok);settle(t);
        CHECK(t.player.last_url.find("/801/")!=std::string::npos&&t.player.state()==webzy::PlaybackState::Playing,"Play all starts first playlist entry");
        eof(t);CHECK(t.shows("UP NEXT")&&t.shows("Playlist Episode")&&t.shows("Weekend Mix")&&t.shows("Playing in 5 seconds"),"movie completion offers playlist episode rather than same-show sequence");
        t.key(Key::Ok);settle(t);
        CHECK(t.player.last_url.find("/802/")!=std::string::npos&&t.player.position_ms()==0&&t.http.count("/allLeaves")==leaf_requests,"playlist uses exact server order and overrides episode neighbors");
        t.key(Key::Down);for(int i=0;i<7;++i)t.key(Key::Right);t.key(Key::Ok);
        CHECK(t.shows("Play queue")&&t.shows("Weekend Mix")&&t.shows("Playlist Episode")&&t.shows_part("Now playing"),"mixed playlist queue shows active entry");
        t.key(Key::Down);t.key(Key::Ok);settle(t);
        CHECK(t.player.last_url.find("/801/")!=std::string::npos,"queue selection plays repeated movie at its later position");
        t.key(Key::Down);for(int i=0;i<5;++i)t.key(Key::Right);
        CHECK(t.shows("Previous item"),"playlist uses generic neighbor controls");
        t.key(Key::Ok);settle(t);CHECK(t.player.last_url.find("/802/")!=std::string::npos,"Previous item selects exact earlier occurrence");
        eof(t);t.tick(5000);settle(t);CHECK(t.player.last_url.find("/801/")!=std::string::npos,"countdown advances from episode to repeated movie");
        eof(t);CHECK(t.player.state()==webzy::PlaybackState::Idle&&!t.shows("UP NEXT")&&t.shows("Weekend Mix"),"last repeated movie does not wrap playlist to first occurrence");
    }
    {
        Rig t;open_playlist(t,0);t.key(Key::Ok);settle(t);
        t.http.on("POST","/:/timeline",200,R"({"MediaContainer":{"terminationCode":2001,"terminationText":"Playlist stop"}})");eof(t);
        CHECK(t.shows("Playlist stop")&&t.player.last_url.find("/801/")!=std::string::npos&&!t.shows("UP NEXT"),"administrator termination prevents playlist autoplay");
    }
    {
        Rig t;open_playlist(t,0);t.frame();t.app->on_pointer_click(650,280);settle(t);
        CHECK(t.player.last_url.find("/801/")!=std::string::npos,"pointer starts selected repeated playlist entry");
        eof(t);CHECK(t.player.state()==webzy::PlaybackState::Idle&&!t.shows("UP NEXT"),"selected last entry has no successor");
    }
    {
        FakeHttp http;plex::PlexServer srv(http,plex::ClientIdentity{},"https://pms.example","server-token");
        http.on("GET","/library/sections/1/collections",200,page(movie,1,0));
        http.on("GET","/library/sections/1/all",200,page(R"({"ratingKey":"601","type":"collection","title":"Typed collection"})",1,0));
        auto groups=srv.group_items(Group::Collections,"1");
        CHECK(groups&&groups->size()==1&&groups->front().rating_key=="601"&&http.count("type=18")==1,"collection listing falls back to typed library metadata instead of treating movies as collections");
        http.on("GET","/library/collections/601/items",404,"");http.on("GET","/library/metadata/601/children",200,page(movie,1,0));
        auto collection=srv.group_items(Group::CollectionItems,"601");CHECK(collection&&collection->size()==1,"collection legacy children fallback");
        http.on("GET","/playlists/701/items",200,R"({"MediaContainer":{"totalSize":2,"Metadata":[{"ratingKey":"801","type":"movie","playlistItemID":"100"}]}})");
        auto repeated_page=srv.group_items(Group::PlaylistItems,"701");CHECK(!repeated_page,"repeated playlist page fails rather than inventing entries");
        auto count=http.log.size();auto cancelled=srv.group_items(Group::Playlists,"",[]{return true;});CHECK(!cancelled&&http.log.size()==count,"cancelled group fetch does not start network request");
        auto parsed=plex::parse_item(*util::parse_json(R"({"type":"playlist","ratingKey":701,"playlistType":"video","composite":"/playlists/701/composite/1"})"));
        CHECK(parsed.rating_key=="701"&&parsed.thumb=="/playlists/701/composite/1"&&parsed.playlist_type=="video","playlist composite and identity parsed");
    }
}

void test_playlist_management(){
    namespace pl=provider::playlist;using A=pl::Action;using Group=plex::PlexServer::Group;
    auto page=[](const std::string& items,int n){return std::string(R"({"MediaContainer":{"offset":0,"totalSize":)")+std::to_string(n)+",\"Metadata\":["+items+"]}}";};
    const std::string list=R"({"type":"playlist","ratingKey":"701","title":"Weekend","playlistType":"video","smart":0})";
    const std::string item=R"({"type":"movie","ratingKey":"801","title":"Movie","playlistItemID":"100"})";
    const std::string repeated=R"({"type":"movie","ratingKey":"801","title":"Movie","playlistItemID":"101"})";
    const provider::Scope scope{provider::Kind::Plex,"pms","viewer"};
    FakeHttp http;plex::PlexServer server(http,plex::ClientIdentity{},"https://pms.example","server-token","Plex",scope);
    http.on("GET","/playlists?",200,page(list,1));http.on("GET","/playlists/701/items?",200,page(item+","+repeated,2));
    http.on("GET","/library/metadata/801",200,page(item,1));
    http.on("POST","/playlists?",200,"{}");http.on("PUT","/playlists/701",200,"{}");http.on("DELETE","/playlists/701",200,"{}");
    pl::Edit e;e.media={scope,provider::Resource::Item,"801"};e.playlist={scope,provider::Resource::Item,"701"};e.name="Movie night & friends";
    e.action=A::Create;CHECK(server.edit_playlist(e)&&http.log.back().method=="POST"&&http.log.back().url.find("smart=0")!=std::string::npos&&http.log.back().url.find("%26")!=std::string::npos&&http.log.back().url.find("metadata%2F801")!=std::string::npos,"Plex creates a regular video playlist with the exact source item and escaped title");
    e.action=A::Add;CHECK(server.edit_playlist(e)&&http.log.back().url.find("/playlists/701/items?uri=")!=std::string::npos,"Plex append uses playlist items endpoint");
    e.action=A::Rename;CHECK(server.edit_playlist(e)&&http.log.back().url.find("/playlists/701?title.value=")!=std::string::npos&&http.log.back().url.find("title.locked=1")!=std::string::npos,"Plex renames exact playlist");
    auto entries=server.group_items(Group::PlaylistItems,"701");CHECK(entries&&entries->size()==2,"Plex edit snapshot contains repeated media");if(!entries)return;
    e.expected=*entries;e.index=1;e.action=A::MoveUp;CHECK(server.edit_playlist(e)&&http.log.back().url.ends_with("/items/101/move"),"Plex moves exact second entry to beginning");
    e.index=0;e.action=A::MoveDown;CHECK(server.edit_playlist(e)&&http.log.back().url.ends_with("/items/100/move?after=101"),"Plex moves entry after its successor");
    e.index=1;e.action=A::Remove;CHECK(server.edit_playlist(e)&&http.log.back().method=="DELETE"&&http.log.back().url.ends_with("/items/101"),"Plex removal uses entry identity rather than media key");
    http.on("GET","/playlists/701/items?",200,page(repeated+","+item,2));CHECK(!server.edit_playlist(e)&&http.log.back().method=="GET","changed playlist snapshot prevents stale mutation");
    http.on("GET","/playlists?",200,page(R"({"type":"playlist","ratingKey":"701","title":"Smart","playlistType":"video","smart":true})",1));e.action=A::Delete;CHECK(!server.edit_playlist(e)&&http.log.back().method=="GET","smart playlist is read-only");
    http.on("GET","/playlists?",200,page(R"({"type":"playlist","ratingKey":"701","playlistType":"video"})",1));CHECK(!server.edit_playlist(e)&&http.log.back().method=="GET","unknown smart status refuses mutation");
    http.on("GET","/playlists?",200,page(list,1));CHECK(server.edit_playlist(e)&&http.log.back().method=="DELETE"&&http.log.back().url.ends_with("/playlists/701"),"Plex deletes playlist without deleting media");
    e.playlist.scope.user="other";auto n=http.log.size();CHECK(!server.edit_playlist(e)&&http.log.size()==n,"foreign playlist scope refused before network");
    e.action=A::Create;e.name=" ";CHECK(!server.edit_playlist(e)&&http.log.size()==n,"blank playlist name refused");
    // Emby uses the separate playlist entry identity and zero-based destination index.
    FakeHttp eh;emby::Session session{"https://emby.example/emby","emby-srv","Emby","viewer","Viewer","token",true};auto cat=emby::connection(eh,plex::ClientIdentity{},session);
    CHECK(cat,"Emby playlist test connection");if(!cat)return;
    eh.on("GET","IncludeItemTypes=Playlist",200,R"({"Items":[{"Id":"list","Type":"Playlist","MediaType":"Video","Name":"Weekend"}],"TotalRecordCount":1})");
    eh.on("GET","/Users/viewer/Items/801",200,R"({"Id":"801","Type":"Movie","Name":"Movie"})");
    eh.on("GET","/Users/viewer/Items/list",200,R"({"Id":"list","Type":"Playlist","MediaType":"Video","Name":"Weekend","Overview":"Preserve"})");
    eh.on("GET","/Playlists/list/Items",200,R"({"Items":[{"Id":"801","Type":"Movie","PlaylistItemId":"entry-a"},{"Id":"801","Type":"Movie","PlaylistItemId":"entry-b"}],"TotalRecordCount":2})");
    eh.on("POST","/Playlists",200,"{}");eh.on("DELETE","/Playlists",204,"");eh.on("POST","/Items/list",204,"");eh.on("DELETE","/Items/list",204,"");
    e={};e.media={session.scope(),provider::Resource::Item,"801"};e.playlist={session.scope(),provider::Resource::Item,"list"};e.name="New name";e.action=A::Create;
    CHECK(emby::edit_playlist(*cat,e)&&eh.log.back().url.find("MediaType=Video")!=std::string::npos,"Emby creates video playlist with seed item");
    e.action=A::Add;CHECK(emby::edit_playlist(*cat,e)&&eh.log.back().url.find("/Playlists/list/Items?")!=std::string::npos,"Emby append uses scoped playlist");
    auto emby_entries=emby::browse(*cat,emby::Browse::PlaylistItems,"list");CHECK(emby_entries&&emby_entries->size()==2,"Emby edit snapshot preserves duplicates");if(!emby_entries)return;
    e.expected=*emby_entries;e.index=1;e.action=A::MoveUp;CHECK(emby::edit_playlist(*cat,e)&&eh.log.back().url.ends_with("/Items/entry-b/Move/0"),"Emby move uses entry ID and index");
    e.action=A::Remove;CHECK(emby::edit_playlist(*cat,e)&&eh.log.back().method=="DELETE"&&eh.log.back().url.ends_with("EntryIds=entry-b"),"Emby removes only selected duplicate occurrence");
    e.action=A::Rename;CHECK(emby::edit_playlist(*cat,e)&&eh.log.back().body.find("Preserve")!=std::string::npos&&eh.log.back().body.find("New name")!=std::string::npos,"Emby rename preserves existing metadata");
    eh.on("GET","/Users/viewer/Items/list",200,R"({"Id":"list","Type":"Movie","Name":"Wrong type"})");e.action=A::Delete;CHECK(!emby::edit_playlist(*cat,e)&&eh.log.back().method=="GET","Emby refuses generic deletion if fresh type is not a video playlist");
    eh.on("GET","/Users/viewer/Items/list",200,R"({"Id":"list","Type":"Playlist","MediaType":"Video"})");CHECK(emby::edit_playlist(*cat,e)&&eh.log.back().method=="DELETE"&&eh.log.back().url.ends_with("/Items/list"),"Emby deletes verified playlist only");
    // Real screen flow: choose a seed, enter a name, cancel a removal, then confirm.
    Rig rig;rig.sign_in();auto& c=rig.app->context();
    rig.http.on("GET","/playlists?",200,page(list,1));rig.http.on("GET","/playlists/701/items?",200,page(item+","+repeated,2));rig.http.on("GET","/library/metadata/801",200,page(item,1));rig.http.on("POST","/playlists?",200,"{}");rig.http.on("DELETE","/playlists/701/items/101",200,"{}");
    auto seed=plex::parse_item(*util::parse_json(item));seed.source=c.server->scope();c.nav.push(screens::playlist_editor(c,seed,true));rig.tick();rig.tick();
    rig.http.on("POST","/playlists?",503,"");
    rig.key(Key::Ok);rig.app->on_text("Unconfirmed");rig.key(Key::Green);
    for(int i=0;i<4;++i)rig.tick();
    auto creates=[&]{return std::count_if(rig.http.log.begin(),rig.http.log.end(),[](const auto& req){
        return req.method=="POST"&&req.url.find("/playlists?")!=std::string::npos;
    });};
    CHECK(rig.shows_part("Playlist update not confirmed")&&creates()==1,"Uncertain playlist creation refreshes without automatic resubmission");
    rig.key(Key::Green);rig.tick();
    CHECK(creates()==1,"Refreshing the playlist list does not repeat the mutation");
    rig.http.on("POST","/playlists?",200,"{}");
    CHECK(rig.shows("Create new playlist")||rig.shows("+  Create new playlist"),"playlist chooser offers creation");rig.key(Key::Ok);rig.app->top()->on_text("Weekend favorites");rig.key(Key::Green);for(int i=0;i<4;++i)rig.tick();CHECK(rig.shows("Playlist created"),"playlist name editor submits and refreshes");rig.key(Key::Back);
    auto target=plex::parse_item(*util::parse_json(list));target.source=c.server->scope();c.nav.push(screens::playlist_editor(c,target,false));rig.tick();rig.tick();
    rig.key(Key::Down);rig.key(Key::Down);rig.key(Key::Down);rig.key(Key::Ok);rig.key(Key::Down);rig.key(Key::Ok);CHECK(rig.shows("Remove this entry from the playlist?"),"entry removal opens confirmation");
    auto deletes=[&]{return std::count_if(rig.http.log.begin(),rig.http.log.end(),[](const auto& req){return req.method=="DELETE"&&req.url.find("/playlists/701/items/101")!=std::string::npos;});};
    rig.key(Key::Ok);CHECK(deletes()==0,"Cancel is focused by default and sends no mutation");rig.key(Key::Ok);rig.key(Key::Down);rig.key(Key::Ok);rig.key(Key::Right);rig.key(Key::Ok);for(int i=0;i<4;++i)rig.tick();CHECK(deletes()==1,"confirmed removal sends exactly one entry DELETE");
}

void test_shared_ui_polish(){
    NullRenderer r;
    auto lines=ui::wrap_text(r,"șșșșșș",10,25,2);
    CHECK(lines==std::vector<std::string>({"șș","ș..."}),"shared text wrapping preserves UTF-8 and fits ellipsis");
    CHECK(ui::wrap_text(r,"First\n\nLast",10,100,3)==std::vector<std::string>({"First","","Last"}),"synopsis preserves explicit paragraphs");
    CHECK(ui::wrap_text(r,"abc",20,0,3).empty()&&ui::wrap_text(r,"abc",20,10,0).empty(),"invalid text area is empty");
    ui::draw_card(r,{100,100,220,330},0,"Épisode","Subtitle",false);
    const auto normal=r.text_y("Épisode");
    CHECK(r.has("É"),"placeholder uses a complete UTF-8 character");
    r.clear(ui::theme::kBg);ui::draw_card(r,{100,100,220,330},0,"Épisode","Subtitle",true);
    CHECK(normal==r.text_y("Épisode"),"card title baseline remains stable when focus changes");
    r.clear(ui::theme::kBg);ui::draw_title_block(r,"A very long title with more than one word",{100,100,280,78},60);
    CHECK(r.texts.size()==2&&std::all_of(r.text_boxes.begin(),r.text_boxes.end(),[](auto box){return box.y>=100&&box.y+box.h<=178&&box.w<=280;}),"long heading fits reserved block");
    r.clear(ui::theme::kBg);ui::draw_scrollbar(r,{100,200,5,300},50,10,40);
    CHECK(r.rounded.size()==2&&r.rounded.back().first.y+r.rounded.back().first.h==500,"scroll indicator reaches bottom at last viewport");
    r.clear(ui::theme::kBg);ui::draw_scrollbar(r,{100,200,5,300},5,10,0);
    CHECK(r.rounded.empty(),"no scroll indicator when all entries fit");
    ui::draw_header(r,std::string(200,'A'),std::string(200,'B'));
    CHECK(r.text_boxes.size()==2&&r.text_boxes[0].w+r.text_boxes[1].w+48<=ui::kScreenW-2*ui::kMargin,"header labels cannot overlap");
    CHECK(!r.scanlines.empty()&&r.scanlines.back().first.y<100,"header rule does not cross toolbar buttons");
}

void test_stop_notice_layout(){
    NullRenderer r;
    auto lines=ui::wrap_server_notice(r,"Întreținere\nReveniți mâine",32,1400,7);
    CHECK(lines==std::vector<std::string>({"Întreținere","Reveniți mâine"}),"stop notice retains Unicode and explicit newlines");
    auto long_word=ui::wrap_server_notice(r,"șșșșșș",10,20,7);
    CHECK(long_word==std::vector<std::string>({"șș","șș","șș"}),"long notice word wraps on UTF-8 boundaries");
    auto clipped=ui::wrap_server_notice(r,"șșșșșșș",10,25,1);
    CHECK(clipped==std::vector<std::string>({"ș..."})&&r.text_width(clipped[0],10)<=25,"notice ellipsis fits without splitting UTF-8");
    auto words=ui::wrap_server_notice(r,"one two three",10,35,7);
    CHECK(words==std::vector<std::string>({"one two","three"}),"notice wraps ordinary words at spaces");
    auto blank=ui::wrap_server_notice(r,"First\n\nLast",10,100,7);
    CHECK(blank==std::vector<std::string>({"First","","Last"}),"notice preserves blank lines");
}

void test_network_playback_recovery(){
    for(int quality:{0,1}){
        Rig t;t.sign_in();auto& c=t.app->context();c.settings.quality=quality;
        t.http.on("GET","/transcode/universal/decision",200,"{}");
        auto item=plex::parse_item(*util::parse_json(R"({"ratingKey":"991","type":"movie","title":"Recovery test","duration":120000,"Media":[{"Part":[{"id":991,"key":"/library/parts/991/file.mkv"}]}]})"));
        c.nav.push(std::make_unique<screens::PlayerScreen>(c,item,10000));for(int i=0;i<5;++i)t.tick();
        t.tick(3000);t.tick();t.player.pause();t.tick();const auto loads=t.player.loads;const auto at=t.player.position_ms();
        t.player.transport_failure=true;t.player.interrupted_paused=true;t.player.interrupted=true;
        for(int i=0;i<10;++i)t.tick();
        CHECK(t.player.loads==loads+1&&t.player.state()==webzy::PlaybackState::Paused,"explicit transport failure opens one replacement session preserving pause");
        if(!quality)CHECK(t.player.position_ms()==at,"Direct Play recovery resumes confirmed position");
        CHECK(t.http.count("state=stopped")==1&&t.http.count("/:/scrobble")==0,"recovery retires old session without marking watched");
        t.player.interrupted=true;for(int i=0;i<8;++i)t.tick();
        CHECK(t.player.loads==loads+1&&t.player.state()==webzy::PlaybackState::Idle,"recovery is bounded and repeated failures do not loop");
    }
    Rig t;t.sign_in();auto& c=t.app->context();
    auto item=plex::parse_item(*util::parse_json(R"({"ratingKey":"991","type":"movie","title":"Recovery termination","duration":120000,"Media":[{"Part":[{"id":991,"key":"/library/parts/991/file.mkv"}]}]})"));
    c.nav.push(std::make_unique<screens::PlayerScreen>(c,item,10000));for(int i=0;i<5;++i)t.tick();
    auto loads=t.player.loads;t.player.transport_failure=true;t.player.interrupted=true;
    t.http.on("POST","/:/timeline",200,R"({"MediaContainer":{"terminationCode":2001,"terminationText":"Stop recovery"}})");
    for(int i=0;i<5;++i)t.tick();
    CHECK(t.player.loads==loads&&t.shows("Stop recovery"),"administrator stop takes precedence over recovery");
    Rig retired;retired.sign_in();auto& r=retired.app->context();
    r.nav.push(std::make_unique<screens::PlayerScreen>(r,item,10000));for(int i=0;i<5;++i)retired.tick();
    auto old_loads=retired.player.loads;retired.player.transport_failure=true;retired.player.interrupted=true;
    retired.http.on("POST","state=stopped",200,R"({"MediaContainer":{"terminationCode":2001,"terminationText":"Stop retirement"}})");
    for(int i=0;i<8;++i)retired.tick();
    CHECK(retired.player.loads==old_loads&&retired.shows("Stop retirement"),"administrator stop on retirement prevents recovery");
    Rig decoder;decoder.sign_in();auto& d=decoder.app->context();
    d.nav.push(std::make_unique<screens::PlayerScreen>(d,item,10000));for(int i=0;i<5;++i)decoder.tick();
    old_loads=decoder.player.loads;decoder.player.interrupted=true;
    for(int i=0;i<8;++i)decoder.tick();
    CHECK(decoder.player.loads==old_loads&&decoder.player.state()==webzy::PlaybackState::Idle,"decoder failure is not misclassified as recoverable network interruption");
}

void test_plex_server_stop(){
    for(int quality:{0,1}){
        Rig t;t.sign_in();auto& c=t.app->context();c.settings.quality=quality;
        t.http.on("GET","/transcode/universal/decision",200,"{}");
        auto item=plex::parse_item(*util::parse_json(R"({"ratingKey":"991","type":"movie","title":"Stop test","duration":120000,"Media":[{"Part":[{"id":991,"key":"/library/parts/991/file.mkv"}]}]})"));
        c.nav.push(std::make_unique<screens::PlayerScreen>(c,item,10000));for(int i=0;i<5;++i)t.tick();
        CHECK(t.player.state()==webzy::PlaybackState::Playing,"server stop fixture starts playback");
        t.http.on("POST","/:/timeline",200,R"({"MediaContainer":{"terminationCode":2001,"terminationText":"Server maintenance\r\nÎntreținere: șțăâî"}})");
        t.tick(1999);t.tick();
        CHECK(t.player.state()==webzy::PlaybackState::Playing,"no stop before next heartbeat");
        t.tick(1);t.tick();
        CHECK(t.player.state()==webzy::PlaybackState::Idle,"server stop halts VOD engine at two-second heartbeat without input");
        CHECK(t.shows("Playback stopped by Plex")&&t.shows("Server maintenance")&&t.shows("Întreținere: șțăâî"),"server reason visible on VOD with accents and line breaks");
        auto reports=t.http.count("/:/timeline");
        t.tick(30000);t.key(Key::PlayPause);
        CHECK(t.http.count("/:/timeline")==reports&&t.player.state()==webzy::PlaybackState::Idle,"terminated playback cannot resume or heartbeat");
        CHECK(t.http.count("state=stopped")==1&&t.http.count("/:/scrobble")==0,"termination reports stopped without forced watched status");
        if(quality){
            auto start=t.player.last_url.find("&session=");
            auto end=t.player.last_url.find('&',start+1);
            auto sid=start==std::string::npos?std::string{}:t.player.last_url.substr(start+9,end-(start+9));
            CHECK(!sid.empty()&&t.http.count("/transcode/universal/stop?session="+sid)==1,"terminated transcode is released by its actual transcoder session ID");
        }
        if(quality){t.frame();t.app->on_pointer_click(960,820);t.tick();}else t.key(Key::Ok);
        CHECK(!t.shows("Playback stopped by Plex"),"acknowledgment returns to previous screen");
    }
    for(int quality:{0,1}){
        Rig t;t.sign_in();auto& c=t.app->context();c.settings.quality=quality;
        t.http.on("GET","/transcode/universal/decision",200,"{}");
        auto item=plex::parse_item(*util::parse_json(R"({"ratingKey":"991","type":"movie","title":"EOF stop test","duration":120000,"Media":[{"Part":[{"id":991,"key":"/library/parts/991/file.mkv"}]}]})"));
        c.nav.push(std::make_unique<screens::PlayerScreen>(c,item,10000));for(int i=0;i<5;++i)t.tick();
        t.http.on("POST","/:/timeline",503,R"(<MediaContainer terminationCode="2001" terminationText="Maintenance &amp; upgrades"/>)");
        t.player.seek_ms(t.player.duration_ms()-100);t.tick(100);t.tick();
        CHECK(t.player.state()==webzy::PlaybackState::Idle&&t.shows("Maintenance & upgrades"),"XML termination wins over EOF and retains administrator reason");
        CHECK(t.http.count("/:/scrobble")==0,"termination at EOF does not mark watched");
        t.tick(20000);CHECK(t.shows("Maintenance & upgrades"),"EOF termination reason remains until acknowledged");
        t.key(Key::Ok);CHECK(!t.shows("Playback stopped by Plex"),"EOF termination can be acknowledged");
    }
    Rig t;t.sign_in();auto& c=t.app->context();
    t.http.on("GET","/transcode/universal/decision",200,"{}");
    plex::TuneResult tune;tune.rating_key="991";tune.session_path="/livetv/sessions/test";tune.session_id="live-stop";
    c.nav.push(std::make_unique<screens::LivePlayerScreen>(c,tune,plex::Program{},plex::Channel{},std::nullopt));
    for(int i=0;i<5;++i)t.tick();
    CHECK(t.player.state()==webzy::PlaybackState::Playing,"live server stop fixture starts");
    t.http.on("GET","/:/timeline",200,R"(<MediaContainer terminationCode="2001" terminationText="Tuner needed&#10;Reveniți &amp; așteptați"/>)");
    t.tick(2000);t.tick();
    CHECK(t.player.state()==webzy::PlaybackState::Idle&&t.shows("Tuner needed")&&t.shows("Reveniți & așteptați"),"live termination stops and displays multiline XML reason with Unicode");
    CHECK(t.http.count("state=stopped")==1,"live termination releases tuner once");
    t.key(Key::Back);CHECK(!t.shows("Playback stopped by Plex"),"live notice Back returns");
    CHECK(t.http.count("state=stopped")==1,"dismissal does not release tuner twice");
}

void test_plex_session_lifecycle(){
    const auto item=plex::parse_item(*util::parse_json(R"({"ratingKey":"991","type":"movie","title":"Session test","duration":120000,"Media":[{"id":991,"Part":[{"id":991,"key":"/library/parts/991/file.mkv"}]}]})"));
    auto last_timeline=[](const Rig& t)->const net::HttpRequest* {
        for(auto it=t.http.log.rbegin();it!=t.http.log.rend();++it)if(it->url.find("/:/timeline")!=std::string::npos)return &*it;
        return nullptr;
    };
    auto reported=[&](const Rig& t,const std::string& field){auto r=last_timeline(t);return r&&r->url.find(field)!=std::string::npos;};
    auto session=[&](const Rig& t){auto r=last_timeline(t);return r?FakeHttp::header(*r,"X-Plex-Session-Identifier"):std::string{};};
    for(int quality:{0,1}){
        Rig t;t.sign_in();auto& c=t.app->context();c.settings.quality=quality;
        t.http.on("GET","/transcode/universal/decision",200,"{}");
        t.http.on("GET","/transcode/universal/stop",200,"");
        t.player.valid_progress=false;t.player.buffering_now=true;
        c.nav.push(std::make_unique<screens::PlayerScreen>(c,item,10000));for(int i=0;i<5;++i)t.tick();
        CHECK(reported(t,"state=buffering")&&reported(t,"time=10000"),"startup reports buffering at requested resume position without a valid clock");
        auto first=session(t);CHECK(!first.empty(),"startup timeline has a playback session identifier");
        t.player.valid_progress=true;t.player.buffering_now=false;t.tick(100);t.tick();
        CHECK(reported(t,"state=playing")&&reported(t,"time=10100")&&session(t)==first,"first confirmed playback immediately reports playing and actual clock on same session");
        t.player.buffering_now=true;t.tick();t.tick();CHECK(reported(t,"state=buffering"),"buffering transition reports immediately without waiting for heartbeat");
        t.player.buffering_now=false;t.tick();t.tick();CHECK(reported(t,"state=playing"),"buffering recovery reports playing immediately");
        t.key(Key::PlayPause);t.tick();CHECK(reported(t,"state=paused"),"pause reports immediately");
        t.key(Key::PlayPause);t.tick();CHECK(reported(t,"state=playing"),"resume reports immediately");
        const auto stopped=t.http.count("state=stopped");
        t.player.valid_progress=false;t.player.seek_ms(119999);t.key(Key::Back);t.tick();
        CHECK(t.http.count("state=stopped")==stopped+1&&session(t)==first,"exit reports stopped for current session even if clock invalid");
        CHECK(reported(t,"time=10100")&&t.http.count("/:/scrobble")==0,"invalid clock cannot overwrite last confirmed progress or mark watched");
        CHECK(t.http.count("/transcode/universal/stop")==quality,"normal VOD exit releases transcode only when present");
        if(quality)CHECK(t.http.count("/transcode/universal/stop?session="+first)==1,"normal VOD exit releases exact transcoder once");
    }
    {
        Rig resume;resume.sign_in();auto& c=resume.app->context();c.settings.quality=0;
        resume.player.pending_seek=true;resume.player.buffering_now=true;
        c.nav.push(std::make_unique<screens::PlayerScreen>(c,item,10000));for(int i=0;i<5;++i)resume.tick();
        resume.player.seek_ms(250);resume.tick(2000);resume.tick();
        CHECK(reported(resume,"time=10000"),"first presentation during pending initial seek preserves requested resume on timeline");
        resume.key(Key::Back);resume.tick();
        CHECK(reported(resume,"state=stopped")&&reported(resume,"time=10000"),"exit during initial seek preserves resume without reporting unconfirmed clock");
    }
    Rig t;t.sign_in();auto& c=t.app->context();c.settings.quality=1;
    t.http.on("GET","/transcode/universal/decision",200,"{}");t.http.on("GET","/transcode/universal/stop",200,"");
    c.nav.push(std::make_unique<screens::PlayerScreen>(c,item,10000));for(int i=0;i<5;++i)t.tick();
    auto sid=session(t);t.key(Key::Yellow);t.key(Key::Up);t.key(Key::Ok);t.tick();t.tick();
    CHECK(t.http.count("/transcode/universal/stop?session="+sid)==1,"quality change releases old VOD transcoder exactly once");
    CHECK(session(t)!=sid&&!session(t).empty(),"replacement playback uses a fresh timeline identity");
    t.key(Key::Back);
    c.settings.quality=1;
    const auto abandoned=t.http.count("/transcode/universal/stop");
    c.nav.push(std::make_unique<screens::PlayerScreen>(c,item,10000));t.tick();t.tick();
    CHECK(t.player.state()==webzy::PlaybackState::Idle,"transcode decision pending before engine load");
    t.app->on_key(Key::Back);t.tick();t.tick();
    CHECK(t.player.state()==webzy::PlaybackState::Idle&&t.http.count("/transcode/universal/stop")==abandoned+1,"late transcode decision is released without loading closed player");
    plex::TuneResult tune;tune.rating_key="991";tune.session_path="/livetv/sessions/test";tune.session_id="live-lifecycle";
    t.http.on("GET","/:/timeline",200,"");t.player.valid_progress=false;t.player.buffering_now=true;
    c.nav.push(std::make_unique<screens::LivePlayerScreen>(c,tune,plex::Program{},plex::Channel{},std::nullopt));for(int i=0;i<5;++i)t.tick();
    CHECK(reported(t,"state=buffering")&&session(t)==tune.session_id,"live startup reports buffering with tuner identity");
    t.player.valid_progress=true;t.player.buffering_now=false;t.tick(100);t.tick();
    CHECK(reported(t,"state=playing")&&reported(t,"time=100&"),"live buffering recovery reports actual position immediately");
    auto beats=t.http.count("/:/timeline");
    for(int i=0;i<10;++i){t.player.buffering_now=true;t.tick(100);t.player.buffering_now=false;t.tick(100);}
    t.tick();CHECK(t.http.count("/:/timeline")<=beats+2&&reported(t,"state=playing"),"brief live queue stalls do not flood Plex timeline; heartbeat remains active");
    t.player.buffering_now=true;t.tick(1300);t.tick();CHECK(reported(t,"state=buffering"),"sustained live buffering is still reported");
    t.player.buffering_now=false;t.tick(100);t.tick();CHECK(reported(t,"state=playing"),"live buffering recovery reported immediately");
    const auto confirmed=t.player.position_ms();
    t.player.valid_progress=false;t.player.seek_ms(999999);t.key(Key::Back);t.tick();
    CHECK(reported(t,"state=stopped")&&reported(t,"time="+std::to_string(confirmed)+"&"),"live exit preserves last confirmed position");
}

void test_plex_skip_markers(){
    Rig t;t.sign_in();auto& c=t.app->context();
    const std::string media=R"({"ratingKey":"991","type":"episode","title":"Marker test","duration":120000,"Media":[{"Part":[{"id":991,"key":"/library/parts/991/file.mkv"}]}]})";
    auto with_markers=media;with_markers.pop_back();with_markers+=R"(,"Marker":[{"type":"intro","startTimeOffset":1000,"endTimeOffset":10000},{"type":"credits","startTimeOffset":90000,"endTimeOffset":100000},{"type":"credits","startTimeOffset":110000,"endTimeOffset":120000,"final":1}]})";
    t.http.on("GET","/library/metadata/991?",200,"{\"MediaContainer\":{\"Metadata\":["+with_markers+"]}}");
    auto item=plex::parse_item(*util::parse_json(media));
    auto open=[&](int64_t at){c.nav.push(std::make_unique<screens::PlayerScreen>(c,item,at));t.tick();t.tick();t.tick();};
    open(0);
    CHECK(!t.shows("Skip intro"),"intro button not shown before marker");
    t.tick(1000);CHECK(t.shows("Skip intro"),"refreshed Plex marker shows intro button");
    CHECK(t.r.has_glass_prompt(),"focused intro prompt uses translucent slate instead of opaque white");
    t.player.pending_seek=true;t.tick();CHECK(!t.shows("Skip intro"),"skip prompt hidden while seek is pending");
    t.player.pending_seek=false;t.tick();
    t.key(Key::Down);CHECK(t.shows("Pause")&&t.shows("Skip intro"),"Down reaches normal player controls while prompt is visible");
    t.key(Key::Up);t.key(Key::Up);
    auto calls=t.player.seek_calls;t.key(Key::Ok);
    CHECK(t.player.seek_calls==calls+1&&t.player.position_ms()==10000&&!t.shows("Skip intro"),"remote OK skips intro exactly once");
    t.tick(80000);CHECK(t.shows("Skip credits"),"credits button visible during first credit segment");
    CHECK(t.r.has_glass_prompt(),"credits prompt uses same glass surface");
    t.frame();t.app->on_pointer_click(1700,575);t.tick();
    CHECK(t.player.position_ms()==100000&&!t.shows("Skip credits"),"pointer skips only first credits segment, preserving extra scene");
    t.tick(10000);CHECK(t.shows("Skip credits"),"final credits prompt appears after extra scene");
    const auto watched=t.http.count("/:/scrobble");t.key(Key::Ok);t.tick();
    CHECK(t.player.state()==webzy::PlaybackState::Idle&&t.http.count("/:/scrobble")==watched+1,"explicit final credits skip finishes and marks watched");
    c.nav.push(std::make_unique<screens::SettingsScreen>(c));t.tick();
    CHECK(t.shows("Skip intro")&&t.shows("Skip credits"),"Playback settings expose both marker preferences");
    t.key(Key::Down);t.key(Key::Down);t.key(Key::Ok);t.key(Key::Up);t.key(Key::Ok);CHECK(!t.app->context().stored_settings().skip_intro&&t.app->context().stored_settings().skip_credits,"settings toggle intro independently");
    t.key(Key::Down);t.key(Key::Ok);t.key(Key::Up);t.key(Key::Ok);CHECK(!t.app->context().stored_settings().skip_credits,"settings toggle credits independently");
    t.key(Key::Back);open(2000);CHECK(!t.shows("Skip intro"),"disabled intro hidden inside marker");
    t.tick(90000);CHECK(!t.shows("Skip credits"),"disabled credits hidden inside marker");
    t.key(Key::Back);
    c.settings.skip_intro=true;c.settings.skip_credits=true;
    c.settings.quality=1;
    t.http.on("GET","/transcode/universal/decision",200,"{}");
    open(2000);t.tick();
    CHECK(t.shows("Skip intro")&&t.player.last_url.find("offset=2")!=std::string::npos,"transcoded resume uses full item position for marker");
    t.key(Key::Ok);t.tick();t.tick();
    CHECK(t.player.last_url.find("offset=10")!=std::string::npos&&!t.shows("Skip intro"),"transcoded intro skip restarts at Plex marker end");
    t.key(Key::Back);c.settings.quality=0;
    c.settings.skip_intro=2;c.settings.skip_credits=2;
    open(0);auto auto_calls=t.player.seek_calls;t.tick(1000);CHECK(t.shows("Watch intro")&&t.player.seek_calls==auto_calls,"automatic intro offers five-second cancellation");t.tick(4999);CHECK(t.player.seek_calls==auto_calls,"automatic intro does not skip early");t.tick(1);
    CHECK(t.player.position_ms()==10000&&t.player.seek_calls==auto_calls+1,"automatic intro skips once");
    t.tick(80000);CHECK(t.shows("Watch credits"),"automatic credits offers cancellation");t.tick(5000);CHECK(t.player.position_ms()==100000,"automatic mid credits preserves extra scene");
    t.tick(); // deliver seek acknowledgement before advancing to next marker
    auto auto_watched=t.http.count("/:/scrobble");t.tick(10000);t.tick(5000);
    CHECK(t.player.state()==webzy::PlaybackState::Idle&&t.http.count("/:/scrobble")==auto_watched+1,"automatic final credits marks watched and exits");
    open(1000);CHECK(t.shows("Watch intro"),"automatic prompt is focused on resume inside marker");t.key(Key::Ok);t.tick(5000);CHECK(t.player.position_ms()<10000&&!t.shows("Watch intro"),"watch intro cancels automatic skip");t.key(Key::Back);
    c.settings.skip_intro=3;item.index=1;item.index_known=true;open(1000);CHECK(t.shows("Skip intro"),"season premiere uses manual prompt");t.tick(5000);CHECK(t.player.position_ms()<10000&&!t.shows("Skip intro"),"manual prompt expires without seeking");t.key(Key::Back);
    item.index=2;open(1000);CHECK(t.shows("Watch intro"),"later episodes use automatic prompt");t.tick(5000);CHECK(t.player.position_ms()==10000,"later episode intro automatically skips");t.key(Key::Back);
    c.settings.skip_intro=1;c.settings.skip_credits=1;
    t.http.on("GET","/library/metadata/991?",200,"{\"MediaContainer\":{\"Metadata\":["+media+"]}}");
    open(2000);CHECK(!t.shows("Skip intro"),"missing markers do not invent intro skip");t.key(Key::Back);
}

void test_home_recent_dedup_and_drawer(){
    Rig t;
    t.http.on("GET","/hubs?count=12",200,R"({"MediaContainer":{"Hub":[{"title":"Recently Added Movies","hubIdentifier":"movie.recentlyadded","Metadata":[{"ratingKey":"101","type":"movie","title":"Alpha"},{"ratingKey":"101","type":"movie","title":"Duplicate movie"}]},{"title":"Recently Added TV","hubIdentifier":"tv.recentlyadded","Metadata":[{"ratingKey":"90","type":"show","title":"Show A"},{"ratingKey":"204","type":"episode","grandparentRatingKey":"90","title":"Duplicate episode"}]}]}})");
    t.sign_in();t.key(Key::Down);t.key(Key::Down);
    CHECK(!t.shows("Duplicate movie")&&!t.shows("View details  >"),"Home removes duplicate recent movies and big details button");
    t.key(Key::Down);CHECK(!t.shows("Duplicate episode"),"Home deduplicates recent episodes against their show");
    t.key(Key::Left);CHECK(t.shows("Settings")&&t.shows("Search"),"Left from first card opens drawer");
    t.key(Key::Right);CHECK(!t.shows("Settings"),"Right closes drawer and returns to card navigation");
}

void test_home_layout_and_profiles(){
    Rig t;
    t.http.on("GET","/hubs?count=12",200,R"({"MediaContainer":{"Hub":[{"title":"Recommended","hubIdentifier":"recommend","Metadata":[{"ratingKey":"999","type":"movie","title":"Recommended title"}]},{"title":"Recently Added Movies","hubIdentifier":"movie.recentlyadded","Metadata":[{"ratingKey":"101","type":"movie","title":"Recent A"}]},{"title":"Recently Added Movies","hubIdentifier":"other.recent","Metadata":[{"ratingKey":"102","type":"movie","title":"Recent B"}]}]}})");
    t.sign_in();auto& ctx=t.app->context();
    CHECK(ctx.settings.home_rows==1&&t.shows("Continue Watching")&&!t.shows("Recently Added Movies"),"default one Home shelf");
    ctx.settings.home_rows=2;ctx.save_settings();t.frame();
    CHECK(t.r.has("Continue Watching")&&t.r.has("Recently Added Movies")&&!t.r.has("Recommended"),"recent shelf immediately follows continue watching");
    ctx.settings.home_rows=3;ctx.save_settings();t.frame();
    CHECK(t.r.has("Continue Watching")&&t.r.has("Recently Added Movies")&&t.r.has("Recommended")&&std::count(t.r.texts.begin(),t.r.texts.end(),"Recently Added Movies")==1,"three rows deduplicate shelves and preserve priority");
    CHECK(!t.r.has("CONTINUE WATCHING")&&t.app->context().stored_settings().home_rows==3,"three rows hide preview and persist");
    t.http.on("GET","/home/users",200,kHomeUsers);ctx.auth.profile_uuid="u-admin";ctx.settings.admin_profile=ctx.plex_settings_profile("u-admin");ctx.save_settings();
    ctx.nav.push(std::make_unique<screens::SettingsScreen>(ctx));t.tick();t.key(Key::Left);for(int i=0;i<5;++i)t.key(Key::Down);t.key(Key::Right);t.key(Key::Ok);t.tick();
    CHECK(t.shows("Profile management")&&t.shows("Kids")&&t.shows("Visible"),"settings loads profile visibility choices");
    t.key(Key::Down);t.key(Key::Ok);t.key(Key::Green);CHECK(t.app->context().stored_settings().hidden_profiles==std::vector<std::string>{ctx.plex_settings_profile("u-kid")},"profile hide persists by scoped identity");
    t.key(Key::Back);ctx.nav.push(std::make_unique<screens::ProfileScreen>(ctx,false));t.tick();t.tick();
    CHECK(t.shows("Cosmin")&&!t.shows("Kids"),"hidden profile excluded from picker");
    t.key(Key::Back);
    ctx.nav.push(std::make_unique<screens::SettingsScreen>(ctx));t.tick();t.key(Key::Left);for(int i=0;i<5;++i)t.key(Key::Down);t.key(Key::Right);t.key(Key::Ok);t.tick();t.key(Key::Down);t.key(Key::Ok);t.key(Key::Green);
    CHECK(t.app->context().stored_settings().hidden_profiles.empty(),"restore hidden profile persists");
}
void test_desktop_instance(){
#ifndef WEBZY_WEBOS
    auto dir=std::filesystem::temp_directory_path()/ ("webzy-instance-test-"+std::to_string(platform::process_id()));
    std::filesystem::remove_all(dir);
    {platform::DesktopInstance first, second;CHECK(first.start(dir.string())==platform::DesktopInstance::Result::Owner,"first desktop instance owns lock");CHECK(second.start(dir.string())==platform::DesktopInstance::Result::Activated,"second launch notifies owner");CHECK(first.activation_requested()&&!first.activation_requested(),"activation delivered once");}
    {platform::DesktopInstance third;CHECK(third.start(dir.string())==platform::DesktopInstance::Result::Owner,"desktop lock released on exit");}
    std::filesystem::remove_all(dir);
#endif
}

// A browsing probe makes wake input and underlying frame preservation observable.
class SaverProbe final : public ui::Screen {
public:
    explicit SaverProbe(ui::AppContext& c,bool allowed=true):Screen(c),allowed_(allowed){}
    bool allows_screensaver()const override{return allowed_;}
    bool wants_text_input()const override{return true;}
    void on_key(Key)override{++keys;}
    void on_key_up(Key)override{++releases;}
    void on_text(const std::string&)override{++texts;}
    void on_pointer_move(int,int)override{++moves;}
    bool on_pointer_click(int,int)override{++clicks;return true;}
    void on_scroll(int)override{++scrolls;}
    void draw(ui::IRenderer& r)override{r.clear(ui::theme::kBg);r.draw_text("Browsing probe",80,80,40,ui::theme::kText);}
    int keys=0,releases=0,texts=0,moves=0,clicks=0,scrolls=0;
private:
    bool allowed_;
};
void test_wall_clock(){
    std::tm local{};local.tm_min=5;
    CHECK(ui::wall_clock_text(local,24)=="00:05"&&ui::wall_clock_text(local,12)=="12:05 AM","midnight formats correctly");
    local.tm_hour=12;
    CHECK(ui::wall_clock_text(local,24)=="12:05"&&ui::wall_clock_text(local,12)=="12:05 PM","noon formats correctly");
    local.tm_hour=23;
    CHECK(ui::wall_clock_text(local,24)=="23:05"&&ui::wall_clock_text(local,12)=="11:05 PM"&&ui::wall_clock_text(local,0).empty(),"evening and Off formats");
    app::MemoryStorage storage;
    CHECK(app::load_settings(storage).clock_format==24,"clock defaults to 24-hour");
    for(int value:{0,12,24}){auto settings=app::PlaybackSettings{};settings.clock_format=value;app::save_profile_settings(storage,"a",settings,false);CHECK(app::load_profile_settings(storage,"a").clock_format==value&&app::load_profile_settings(storage,"b").clock_format==24,"clock format is personal");}
    for(const auto* raw:{R"({"clockFormat":1})",R"({"clockFormat":12.5})",R"({"clockFormat":"12"})"}){storage.write("settings.json",raw);CHECK(app::load_settings(storage).clock_format==24,"invalid clock format falls back to default");}
    CHECK(ui::saver::image_opacity(0)==0&&ui::saver::image_opacity(750)==0.5&&ui::saver::image_opacity(1500)==1&&ui::saver::image_opacity(19250)==0.5&&ui::saver::image_opacity(20000)==0,"artwork easing reaches exact black and full endpoints");
    CHECK(ui::saver::caption_opacity(1000)==0&&ui::saver::caption_opacity(1750)==128&&ui::saver::caption_opacity(2500)==255&&ui::saver::caption_opacity(19000)==0,"caption easing is delayed and ends before artwork");
    CHECK(ui::saver::artwork_zoom(0)==1.0&&ui::saver::artwork_zoom(750)==1.0&&ui::saver::artwork_zoom(1500)==1.0&&ui::saver::artwork_zoom(11500)==1.05&&ui::saver::artwork_zoom(20000)>1.05&&ui::saver::artwork_zoom(40000)>ui::saver::artwork_zoom(20000),"zoom holds during fade-in and continues at a steady rate past 105 percent without a target");
    for(bool portrait:{false,true}){
        const auto dst=ui::saver::artwork_viewport(portrait);
        const int tw=portrait?801:1920,th=portrait?1201:1080;
        auto previous=ui::saver::artwork_fractional_crop(tw,th,dst,1.0);
        auto previous_blend=ui::saver::artwork_crop_blend(tw,th,dst,1.0);
        auto mixed=[](int a,int b,double f){return a+(b-a)*f;};
        double last_zoom=1.0;bool monotonic=true,legacy=true,subpixel=false;
        for(int elapsed=0;elapsed<=2*ui::saver::slide_ms;elapsed+=16){
            const double zoom=ui::saver::artwork_zoom(elapsed);
            const auto crop=ui::saver::artwork_fractional_crop(tw,th,dst,zoom);
            const auto blend=ui::saver::artwork_crop_blend(tw,th,dst,zoom);
            monotonic=monotonic&&zoom>=last_zoom&&crop.w<=previous.w&&crop.h<=previous.h&&crop.w>0&&crop.h>0&&crop.x>=0&&crop.y>=0&&crop.x+crop.w<=tw+1e-9&&crop.y+crop.h<=th+1e-9&&std::abs(2*crop.x+crop.w-tw)<1e-9&&std::abs(2*crop.y+crop.h-th)<1e-9;
            if(elapsed>ui::saver::fade_ms){
                monotonic=monotonic&&crop.w<previous.w&&crop.h<previous.h;
                subpixel=subpixel||(previous.w-crop.w>0&&previous.w-crop.w<1);
            }
            for(const auto rc:{blend.first,blend.second})legacy=legacy&&rc.w>0&&rc.h>0&&rc.x>=0&&rc.y>=0&&2*rc.x+rc.w==tw&&2*rc.y+rc.h==th;
            const double width=mixed(blend.first.w,blend.second.w,blend.fraction),height=mixed(blend.first.h,blend.second.h,blend.fraction);
            const double prev_width=mixed(previous_blend.first.w,previous_blend.second.w,previous_blend.fraction),prev_height=mixed(previous_blend.first.h,previous_blend.second.h,previous_blend.fraction);
            legacy=legacy&&blend.fraction>=0&&blend.fraction<1&&std::abs(width-crop.w)<=1.01&&std::abs(height-crop.h)<=1.01&&prev_width-width>=-1e-9&&prev_width-width<0.5&&prev_height-height>=-1e-9&&prev_height-height<0.5;
            previous=crop;previous_blend=blend;last_zoom=zoom;
        }
        const auto old_limit=ui::saver::artwork_fractional_crop(tw,th,dst,1.05);
        CHECK(monotonic&&subpixel&&last_zoom>1.05&&previous.w<old_limit.w&&previous.h<old_limit.h&&dst.x>=0&&dst.y==0&&dst.x+dst.w<=ui::kScreenW&&dst.h==ui::kScreenH,"every animated frame advances a fractional centered crop without integer stalls in a fixed viewport");
        CHECK(legacy,"legacy SDL interpolates bounded symmetric crops continuously without pixel-sized jumps");
        CHECK(ui::saver::artwork_fractional_crop(tw,th,dst,std::numeric_limits<double>::quiet_NaN()).w==ui::saver::artwork_fractional_crop(tw,th,dst,1.0).w,"invalid zoom falls back to original scale");
    }
    NullRenderer r;std::vector<ui::Rect> positions;
    for(unsigned corner=0;corner<4;++corner){
        r.clear(ui::theme::kBg);ui::draw_saver_caption(r,"23:05","Movie",corner);
        CHECK(r.has("23:05")&&r.has("Movie")&&r.rounded.empty(),"caption is text-only without a floating box");
        const auto rc=r.last_text_box("23:05"),title=r.last_text_box("Movie");
        CHECK(rc.x>=ui::kMargin&&rc.x<=ui::kScreenW-ui::kMargin&&rc.y>=ui::kMargin&&title.y+title.h<=ui::kScreenH-ui::kMargin,"caption is within safe canvas");
        CHECK(rc.h==64&&title.h==28&&title.y>rc.y+rc.h,"clock and title have a clear compact hierarchy");positions.push_back(rc);
    }
    CHECK(positions.size()==4&&positions[0].x!=positions[1].x&&positions[0].y!=positions[2].y&&positions[2].x!=positions[3].x,"caption visits all four corners");
    r.clear(ui::theme::kBg);ui::draw_saver_caption(r,"","Movie",0);CHECK(r.has("Movie")&&!r.has("23:05"),"Off keeps title");
    r.clear(ui::theme::kBg);ui::draw_playback_wall_clock(r,1700000000,24);CHECK(r.has(ui::wall_clock_text(1700000000,24))&&r.last_text_box(ui::wall_clock_text(1700000000,24)).y==48&&r.last_text_box(ui::wall_clock_text(1700000000,24)).h==24&&r.last_text_box(ui::wall_clock_text(1700000000,24)).x==ui::kScreenW-ui::kMargin&&r.rounded.empty(),"playback clock is at upper right");
    r.clear(ui::theme::kBg);ui::draw_playback_wall_clock(r,1700000000,0);CHECK(r.texts.empty()&&r.rounded.empty(),"Off hides playback clock completely");
}
void test_library_screensaver(){
    app::MemoryStorage storage;
    CHECK(app::load_settings(storage).screensaver_minutes==5,"screensaver defaults to five minutes for existing/new installs");
    for(int value:{0,1,3,5,10,15}){auto settings=app::PlaybackSettings{};settings.screensaver_minutes=value;app::save_profile_settings(storage,"a",settings,false);CHECK(app::load_profile_settings(storage,"a").screensaver_minutes==value&&app::load_profile_settings(storage,"b").screensaver_minutes==5,"screensaver timeout persists independently per profile");}
    storage.write("settings.json",R"({"screensaverMinutes":1.5})");CHECK(app::load_settings(storage).screensaver_minutes==5,"invalid fractional saver timeout defaults to five minutes");
    storage.write("settings.json",R"({"screensaverMinutes":7})");CHECK(app::load_settings(storage).screensaver_minutes==5,"unknown saver timeout defaults to five minutes");

    Rig t;t.sign_in();auto& c=t.app->context();
    c.now_epoch=[] {return int64_t(1700000000);};
    t.http.on("GET","/library/sections/1/all",200,R"({"MediaContainer":{"totalSize":1,"Metadata":[{"ratingKey":"301","type":"movie","title":"Saver movie","art":"/library/metadata/301/art/1"}]}})");
    t.http.on("GET","/library/sections/2/all",200,R"({"MediaContainer":{"totalSize":1,"Metadata":[{"ratingKey":"302","type":"show","title":"Saver show","thumb":"/library/metadata/302/thumb/1"}]}})");
    auto probe=std::make_unique<SaverProbe>(c);auto* p=probe.get();c.nav.push(std::move(probe));t.tick();
    CHECK(t.shows("Browsing probe"),"normal browsing is shown before inactivity");
    t.tick(299999);CHECK(t.shows("Browsing probe"),"default saver does not start before five minutes");
    t.tick(1);CHECK(!t.shows("Browsing probe")&&t.app->top()==p,"saver starts at five minutes without replacing browsing screen");
    CHECK(t.r.drawn_textures.empty()&&t.r.texts.empty()&&t.r.rounded.empty(),"initial artwork loading displays pure black, including clock");
    t.tick();t.frame();t.tick();t.frame();
    CHECK(t.r.drawn_textures.empty()&&t.r.texts.empty(),"loaded image starts at fully black before fading in");
    t.tick(750);t.frame();
    CHECK(t.r.drawn_textures.size()==1&&!t.r.fullscreen_fills.empty()&&t.r.fullscreen_fills.back().a==160&&t.r.texts.empty(),"artwork fades in before caption");
    const int first_width=t.r.drawn_textures.empty()?0:t.r.drawn_textures.front().w;
    const bool movie=first_width>1000;
    CHECK(t.r.drawn_zooms.size()==1&&t.r.drawn_zooms.front()==1.0&&first_width==(movie?1920:720),"fade-in holds the original artwork scale");
    const auto clock=ui::wall_clock_text(c.now_epoch(),24);
    t.tick(1000);t.frame();
    CHECK(t.r.last_text_alpha(clock)==128&&t.r.last_text_alpha(movie?"Saver movie":"Saver show")==128,"clock and actual artwork title fade in together");
    t.tick(750);t.frame();
    CHECK(t.r.has(movie?"Saver movie":"Saver show")&&t.r.last_text_alpha(clock)==255,"caption describes displayed image and shows full-opacity local time");
    const int first_caption_x=t.r.last_text_box(clock).x;
    double last_zoom=ui::saver::artwork_zoom(2500);bool smooth=true;
    // Sample consecutive rendered frames across the hold and fade-out phases,
    // not only the midpoint and endpoint where a repeated jump can be missed.
    for(int elapsed=2500;elapsed<18250;){
        const int step=std::min(17,18250-elapsed);elapsed+=step;t.tick(step);t.frame();
        if(t.r.drawn_textures.size()!=1||t.r.drawn_zooms.size()!=1){smooth=false;continue;}
        const auto rect=t.r.drawn_textures.front();const double zoom=t.r.drawn_zooms.front();
        smooth=smooth&&rect.w==first_width&&rect.h==1080&&rect.x==(ui::kScreenW-rect.w)/2&&zoom>last_zoom&&std::abs((zoom-last_zoom)-ui::saver::zoom_per_second*step/1000.0)<1e-12&&zoom==ui::saver::artwork_zoom(elapsed);
        last_zoom=zoom;
    }
    CHECK(smooth&&last_zoom>1.05,"consecutive frames advance one slow zoom without destination jumps or restarts");
    CHECK(t.r.last_text_alpha(clock)==128&&t.r.drawn_textures.size()==1,"clock fades out before artwork");
    t.tick(1000);t.frame();
    CHECK(t.r.texts.empty()&&!t.r.fullscreen_fills.empty()&&t.r.fullscreen_fills.back().a==160&&t.r.drawn_textures.size()==1&&t.r.drawn_zooms.size()==1&&t.r.drawn_zooms.front()>last_zoom,"artwork continues zooming through fade-out with no caption");
    t.tick(750);t.frame();
    CHECK(t.r.drawn_textures.empty()&&t.r.texts.empty()&&t.r.fullscreen_fills.empty(),"transition starts completely black");
    t.tick(999);t.frame();
    CHECK(t.r.drawn_textures.empty()&&t.r.texts.empty(),"black gap cannot show prefetched artwork early");
    t.tick(1);t.frame();t.tick();t.frame();
    t.tick(2500);t.frame();
    CHECK(t.r.drawn_textures.size()==1&&(t.r.drawn_textures.front().w>1000)!=movie&&t.r.drawn_zooms.size()==1&&t.r.drawn_zooms.front()==ui::saver::artwork_zoom(2500),"next artwork starts its own zoom only after black");
    CHECK(t.r.has(movie?"Saver show":"Saver movie")&&t.r.last_text_box(clock).x!=first_caption_x,"caption follows new artwork and moves to another corner while hidden");
    c.settings.clock_format=0;t.frame();CHECK(!t.r.has(clock)&&t.r.has(movie?"Saver show":"Saver movie"),"clock Off preserves artwork title");
    t.app->on_key_down(Key::Ok,false);t.app->on_key_down(Key::Ok,true);t.app->on_key_up(Key::Ok);
    CHECK(t.shows("Browsing probe")&&p->keys==0&&p->releases==0&&t.app->top()==p,"wake key, repeat and release do not activate underlying card");
    t.app->on_key_down(Key::Ok,false);CHECK(p->keys==1,"next deliberate input reaches restored screen");
    c.settings.screensaver_minutes=1;t.tick();t.tick(59000);t.app->on_pointer_move(10,10);t.tick(59000);
    CHECK(t.shows("Browsing probe")&&p->moves==1,"pointer movement resets idle timeout");t.tick(1000);
    t.app->on_pointer_click(10,10);CHECK(t.shows("Browsing probe")&&p->clicks==0,"pointer click dismisses without activating underlying card");
    t.tick(60000);t.app->on_scroll(1);CHECK(t.shows("Browsing probe")&&p->scrolls==0,"wheel dismisses saver without scrolling underlying page");
    t.tick(60000);t.app->on_text("a");CHECK(t.shows("Browsing probe")&&p->texts==0,"first text event dismisses without modifying search");
    t.app->on_text("b");CHECK(p->texts==1,"subsequent text reaches editor");
    c.settings.screensaver_minutes=0;t.tick(900000);CHECK(t.shows("Browsing probe"),"Off prevents saver even after fifteen minutes");
    c.settings.screensaver_minutes=1;webzy::PlaybackSource playing;playing.url="http://media/file";t.player.load(playing);t.player.play();t.tick(900000);
    CHECK(t.shows("Browsing probe"),"active playback suppresses the saver");t.player.pause();t.tick(900000);CHECK(t.shows("Browsing probe"),"paused playback remains protected");t.player.stop();
    t.tick(60000);c.providers.disconnect(provider::Kind::Plex);t.tick();CHECK(t.shows("Browsing probe"),"disconnect cancels saver and discards late artwork");
    c.nav.push(std::make_unique<SaverProbe>(c,false));t.tick(900000);CHECK(t.shows("Browsing probe"),"non-browsing screen is not covered");
}
void test_screensaver_settings_menu(){
    Rig t;t.sign_in();auto& c=t.app->context();c.nav.push(std::make_unique<screens::SettingsScreen>(c));t.tick();
    t.key(Key::Left);for(int i=0;i<3;++i)t.key(Key::Down);t.key(Key::Right);
    for(int i=0;i<12;++i)t.key(Key::Down);
    t.key(Key::Up);t.key(Key::Up); // Clock and advanced statistics follow Screensaver.
    CHECK(t.shows("Screensaver")&&t.shows("5 minutes"),"Interface exposes five-minute saver default");
    t.key(Key::Ok);CHECK(t.shows("Off")&&t.shows("1 minute")&&t.shows("3 minutes")&&t.shows("5 minutes")&&t.shows("10 minutes")&&t.shows("15 minutes"),"all requested screensaver choices are in a selection menu");
    t.key(Key::Up);t.key(Key::Ok);CHECK(c.settings.screensaver_minutes==3&&c.stored_settings().screensaver_minutes==3,"selecting a timeout persists it");
    t.key(Key::Ok);t.key(Key::Up);t.key(Key::Up);t.key(Key::Back);CHECK(c.settings.screensaver_minutes==3,"Back cancels screensaver choice");
    t.key(Key::Ok);t.key(Key::Up);t.key(Key::Up);t.key(Key::Ok);CHECK(c.settings.screensaver_minutes==0&&c.stored_settings().screensaver_minutes==0,"Off persists through existing profile settings");
    t.frame();const int saver_y=t.r.text_y("Screensaver");
    CHECK(std::any_of(t.r.rounded.begin(),t.r.rounded.end(),[&](const auto& entry){return entry.first.w==490&&entry.first.h==62&&entry.first.y==saver_y-14;}),"screensaver Off is still rendered as a choice field");
    t.key(Key::Down);CHECK(t.shows("Clock format")&&t.shows("24-hour"),"clock setting follows saver timeout");
    t.key(Key::Ok);CHECK(t.shows("Off")&&t.shows("12-hour")&&t.shows("24-hour"),"all clock choices are available");
    t.key(Key::Up);t.key(Key::Ok);CHECK(c.settings.clock_format==12&&c.stored_settings().clock_format==12,"12-hour setting persists");
    t.key(Key::Ok);t.key(Key::Up);t.key(Key::Back);CHECK(c.settings.clock_format==12,"Back cancels clock format selection");
    t.key(Key::Ok);t.key(Key::Up);t.key(Key::Ok);CHECK(c.settings.clock_format==0&&c.stored_settings().clock_format==0,"Off persists for both clocks");
}

void test_home_rows_dropdown(){
    Rig t;t.sign_in();auto& c=t.app->context();c.nav.push(std::make_unique<screens::SettingsScreen>(c));t.tick();
    t.key(Key::Left);for(int i=0;i<3;++i)t.key(Key::Down);t.key(Key::Right);t.key(Key::Down);
    CHECK(t.shows("Home rows")&&t.shows("1 row · With preview"),"Home layout starts beside the shelf editor with the saved default");
    t.key(Key::Ok);
    CHECK(t.shows("1 row · With preview")&&t.shows("2 rows · With preview")&&t.shows("3 rows · No preview"),"Home rows opens all three choices together");
    CHECK(c.settings.home_rows==1&&c.stored_settings().home_rows==1,"opening choice menu never changes Home rows");
    const int saved_y=t.r.last_text_box("Selected").y;
    CHECK(saved_y==t.r.last_text_box("1 row · With preview").y+4,"saved choice is marked separately");
    t.key(Key::Down);CHECK(c.settings.home_rows==1&&t.shows("Selected")&&t.r.last_text_box("Selected").y==saved_y,"moving choice focus does not change saved value or marker");
    t.key(Key::Back);CHECK(!t.shows("OK: Select   ·   Back: Cancel")&&c.settings.home_rows==1,"Escape / Back cancels without saving or leaving Settings");
    t.key(Key::Ok);t.key(Key::Down);t.key(Key::Ok);
    CHECK(c.settings.home_rows==2&&c.stored_settings().home_rows==2,"OK saves two rows");
    t.key(Key::Ok);t.frame();CHECK(t.r.last_text_box("Selected").y==t.r.last_text_box("2 rows · With preview").y+4,"reopening marks saved two-row choice");
    const int third_y=t.r.last_text_box("3 rows · No preview").y;
    t.app->on_pointer_click(800,third_y+10);t.tick();
    CHECK(c.settings.home_rows==3&&c.stored_settings().home_rows==3,"pointer directly selects three rows");
    t.key(Key::Ok);t.key(Key::Up);t.key(Key::Up);t.key(Key::Ok);
    CHECK(c.settings.home_rows==1&&c.stored_settings().home_rows==1,"can select one row again without cycling");
    CHECK(!c.settings.show_playlists&&!c.settings.show_collections&&!c.settings.advanced_playback_statistics&&!c.settings.playback_bookmarks,"layout editor preserves independent optional defaults");
}

void test_settings_contextual_help(){
    Rig t;t.sign_in();auto& ctx=t.app->context();
    ctx.nav.push(std::make_unique<screens::SettingsScreen>(ctx));t.tick();
    CHECK(t.shows_part("Original plays the file")&&!t.shows_part("OK: Change"),"focused setting shows description without navigation footer");
    t.key(Key::Left);
    CHECK(!t.shows_part("Original plays the file")&&!t.shows_part("Open category"),"category focus hides setting description and navigation footer");
    t.key(Key::Down);
    CHECK(!t.shows_part("Preferred audio track")&&t.shows("Audio language"),"changing category keeps option descriptions hidden");
    t.key(Key::Ok);
    CHECK(t.shows_part("Preferred audio track"),"entering category restores focused option description");
    t.key(Key::Down);
    CHECK(t.shows_part("Adjust software PCM volume amplification")&&!t.shows_part("Preferred audio track"),"description follows focused option");
    t.frame();t.app->on_pointer_move(200,280);
    CHECK(!t.shows_part("Adjust software PCM volume amplification"),"pointer category focus hides retained setting description");
    t.app->on_pointer_move(800,280);
    CHECK(t.shows_part("Preferred audio track"),"pointer option focus restores its description");
}

void test_audio_boost_dropdown(){
    Rig t;t.sign_in();auto& ctx=t.app->context();ctx.nav.push(std::make_unique<screens::SettingsScreen>(ctx));t.tick();
    t.key(Key::Left);t.key(Key::Down);t.key(Key::Right);t.key(Key::Down);t.key(Key::Ok);
    CHECK(t.shows("100%")&&t.shows("150%")&&t.shows("200%"),"Audio boost uses a dropdown with selectable levels");
    t.key(Key::Down);t.key(Key::Down);t.key(Key::Ok);
    CHECK(t.app->context().stored_settings().audio_boost==150,"Audio boost dropdown saves chosen value");
    t.key(Key::Ok);t.key(Key::Down);t.key(Key::Back);
    CHECK(t.app->context().stored_settings().audio_boost==150,"Back cancels uncommitted boost selection");
    t.key(Key::Down);CHECK(t.shows("Allow app audio downmix"),"audio settings expose downmix toggle");
    CHECK(t.shows_part("On uses mpv")&&!t.shows_part("On uses stereo PCM"),"desktop audio settings describe desktop only");
    ctx.identity.platform="webOS";
    CHECK(t.shows_part("On uses stereo PCM")&&!t.shows_part("On uses mpv"),"TV audio settings describe TV only");
    ctx.identity.platform="Linux";
    t.key(Key::Ok);CHECK(!t.app->context().stored_settings().allow_audio_downmix,"downmix toggle persists off");
    t.key(Key::Ok);CHECK(t.app->context().stored_settings().allow_audio_downmix,"downmix toggle persists on");
}

void test_cloud_home_shelves(){
    std::chrono::steady_clock::time_point now{};
    Rig t;
    t.app->context().steady_now = [&]{ return now; };
    t.http.on("GET","discover.provider.plex.tv/hubs/sections/home",200,R"({"MediaContainer":{"Hub":[{"title":"Trending movies","hubIdentifier":"trending","Metadata":[{"ratingKey":"cloud-a","type":"movie","title":"Cloud movie"}]},{"title":"Followers’ Favorites","hubIdentifier":"followersFavorites","Metadata":[{"ratingKey":"social-a","type":"movie","title":"Social movie"}]}]}})");
    t.http.on("GET","discover.provider.plex.tv/library/sections/watchlist/all",200,R"({"MediaContainer":{"Metadata":[{"ratingKey":"cloud-b","type":"show","title":"Cloud show"}]}})");
    t.http.on("GET","discover.provider.plex.tv/library/metadata/cloud-a",200,R"({"MediaContainer":{"Metadata":[{"ratingKey":"cloud-a","type":"movie","title":"Cloud movie","summary":"Unowned movie synopsis","watchlisted":false}]}})");
    t.sign_in();t.tick();
    t.key(Key::Down);t.key(Key::Down);t.key(Key::Down);
    CHECK(t.shows("Trending movies")&&t.shows("Cloud movie"),"Discover shelf visible after local recently added");
    CHECK(std::none_of(t.app->context().home_shelves.begin(),t.app->context().home_shelves.end(),[](const auto& h){return h.first.find("followersFavorites")!=std::string::npos;}),"Followers Favorites excluded from Home shelves and visibility options");
    t.key(Key::Ok);t.tick();
    CHECK(t.shows("Unowned movie synopsis")&&t.shows("Add to Watchlist"),"home cloud title opens hydrated cloud detail");
    CHECK(t.http.count("discover.provider.plex.tv/library/metadata/cloud-a")==1,"cloud home item uses provider metadata");
    t.key(Key::Back);t.key(Key::Down);
    CHECK(t.http.count("discover.provider.plex.tv/hubs/sections/home")==1,"returning Home reuses scoped Discover shelves");
    CHECK(!t.shows("Your Watchlist")&&!t.shows("Cloud show"),"Watchlist excluded from home shelves");
    const std::string endpoint="discover.provider.plex.tv/hubs/sections/home";
    t.http.fail(endpoint);
    now+=std::chrono::minutes(5);
    for(int i=0;i<8;++i)t.tick();
    CHECK(t.http.count(endpoint)==2&&t.shows("Cloud movie"),"Transient failure preserves Home shelves without a retry loop");
    now+=std::chrono::seconds(30);
    t.http.on("GET",endpoint,200,R"({"MediaContainer":{"Hub":[{"title":"Trending movies","hubIdentifier":"trending","Metadata":[{"ratingKey":"next","type":"movie","title":"New arrival"}]}]}})");
    t.tick();t.tick();
    CHECK(t.http.count(endpoint)==3&&t.shows("New arrival"),"Home automatically refreshes after retry delay");
    now+=std::chrono::minutes(5);
    t.http.on("GET",endpoint,401,"");
    t.tick();t.tick();
    CHECK(!t.shows("New arrival"),"Authorization failure removes cloud shelves");
}

void test_cloud_catalog_and_relay(){
    Rig t;t.sign_in();auto& ctx=t.app->context();
    ctx.party_transport=[](){return std::unique_ptr<net::ITransport>{};};
    CHECK(!t.shows("Watch Together"),"no relay hides Watch Together");
    ctx.nav.push(std::make_unique<screens::SettingsScreen>(ctx));t.tick();
    t.key(Key::Left);for(int i=0;i<4;++i)t.key(Key::Down);t.key(Key::Right);
    t.key(Key::Ok);
    CHECK(t.app->top()->wants_text_input(),"relay editor supports desktop text input");
    t.app->top()->on_text("relay.example");t.key(Key::Green);
    CHECK(ctx.party_relay=="wss://relay.example/v1/ws"&&t.app->context().stored_settings().relay_configured,"bare host normalizes and persists");
    t.key(Key::Back);t.key(Key::Ok);CHECK(t.shows("Watch Together"),"configured relay enables navigation");t.key(Key::Back);
    ctx.set_desktop_fullscreen=[](bool){return true;};ctx.settings.desktop_onscreen_keyboard=false;
    ctx.nav.push(std::make_unique<screens::SettingsScreen>(ctx));t.tick();t.key(Key::Left);for(int i=0;i<4;++i)t.key(Key::Down);t.key(Key::Right);t.key(Key::Ok);
    CHECK(t.shows("relay.example")&&!t.shows("q")&&t.shows("Save")&&t.shows("Clear"),"saved relay is simplified and keyboard preference respected");
    t.app->top()->on_text("https://replacement.example/base/");t.key(Key::Green);
    CHECK(ctx.party_relay=="wss://replacement.example/base/v1/ws","typing replaces existing address and HTTPS normalizes");
    t.key(Key::Ok);t.app->top()->on_text(std::string(513,'a'));t.key(Key::Green);
    CHECK(t.app->top()->wants_text_input()&&ctx.party_relay=="wss://replacement.example/base/v1/ws","oversized paste cannot silently save a truncated relay");
    t.app->top()->on_text("http://invalid");t.key(Key::Green);
    CHECK(t.app->top()->wants_text_input()&&ctx.party_relay=="wss://replacement.example/base/v1/ws","invalid relay rejected");
    t.key(Key::Back);t.key(Key::Ok);t.app->top()->on_text("another.example");t.key(Key::Back);
    CHECK(ctx.party_relay=="wss://replacement.example/base/v1/ws","Back discards relay edits");
    ctx.settings.desktop_onscreen_keyboard=true;t.key(Key::Ok);
    CHECK(t.shows("q")&&t.shows("Delete")&&t.shows("Save"),"enabled keyboard shows QWERTY and editing actions");
    t.frame();t.app->on_pointer_click(960,820);t.key(Key::Green);t.key(Key::Back);
    CHECK(ctx.party_relay.empty()&&!t.shows("Watch Together"),"clear and save disables room access");
    t.http.on("GET","discover.provider.plex.tv/hubs/sections/home",200,R"({"MediaContainer":{"Hub":[{"title":"Trending now","Metadata":[{"ratingKey":"cloud-a","type":"movie","title":"Cloud title","Guid":[{"id":"imdb://tt123"}]}]}]}})");
    t.http.on("GET","discover.provider.plex.tv/library/metadata/cloud-a",200,R"({"MediaContainer":{"Metadata":[{"ratingKey":"cloud-a","type":"movie","title":"Cloud title","Summary":[{"tag":"Cloud description"}],"contentRating":"PG-13","year":2024,"duration":6000000,"Genre":[{"tag":"Drama"}],"watchlisted":false,"Guid":[{"id":"imdb://tt123"}]}]}})");
    t.http.on("PUT","/actions/addToWatchlist",200,"");
    t.http.on("PUT","/actions/removeFromWatchlist",204,"");
    ctx.nav.push(std::make_unique<screens::CatalogScreen>(ctx,false));t.tick();t.tick();
    CHECK(t.shows("Discover")&&t.shows("Cloud title")&&t.shows("Trending now"),"Discover displays cloud recommendation");
    t.tick(400);t.tick();CHECK(t.shows("Cloud description")&&t.shows_part("PG-13"),"focused cloud title hydrates preview metadata");
    t.key(Key::Ok);t.tick();CHECK(t.shows("Add to Watchlist")&&!t.shows("Remove from Watchlist")&&t.shows("Cloud description")&&t.shows_part("100 min")&&t.shows_part("Drama"),"cloud detail shows full metadata and one Watchlist action");t.key(Key::Ok);
    CHECK(t.http.count("/actions/addToWatchlist")==1&&t.shows("Added to Watchlist")&&t.shows("Remove from Watchlist")&&!t.shows("Add to Watchlist"),"cloud detail adds title and toggles action");
    t.key(Key::Ok);CHECK(t.http.count("/actions/removeFromWatchlist")==1&&t.shows("Add to Watchlist"),"same action removes title");
    t.key(Key::Back);t.key(Key::Back);
    t.http.on("GET","discover.provider.plex.tv/library/sections/watchlist/all",200,R"({"MediaContainer":{"Metadata":[{"ratingKey":"cloud-a","type":"movie","title":"Cloud title"}]}})");
    ctx.nav.push(std::make_unique<screens::CatalogScreen>(ctx,true));t.tick();t.tick();
    CHECK(t.shows("Watchlist")&&t.shows("Cloud title"),"Watchlist displays cloud title");
    t.key(Key::Ok);t.tick();CHECK(t.shows("Remove from Watchlist")&&t.shows("Cloud description"),"Watchlist detail hydrates and shows removal action");
    CHECK(std::none_of(t.http.log.begin(),t.http.log.end(),[](const auto& r){return r.url.find("/library/metadata/cloud-a")!=std::string::npos&&!r.url.starts_with("https://discover.provider.plex.tv/");}),"cloud keys never queried as local metadata");
}

void test_discover_filters(){
    Rig t;t.sign_in();auto& ctx=t.app->context();
    t.http.on("GET","discover.provider.plex.tv/hubs/sections/home",200,R"({"MediaContainer":{"Hub":[{"title":"Recommended","Metadata":[{"ratingKey":"m1","type":"movie","title":"Movie Z","Genre":[{"tag":"Drama"}],"year":2020},{"ratingKey":"s1","type":"show","title":"Series A","Genre":[{"tag":"Comedy"}],"year":2024}]}]}})");
    ctx.nav.push(std::make_unique<screens::CatalogScreen>(ctx,false));t.tick();
    CHECK(t.shows("Filters / Sort"),"Discover filters available before shelf results arrive");
    t.key(Key::Yellow);CHECK(t.shows("Genre")&&t.shows_part("Comedy"),"initial genre choices independent of shelf hydration");t.key(Key::Back);t.tick();t.tick();
    CHECK(t.shows("Movie Z")&&t.shows("Series A"),"unfiltered Discover displays both types");
    t.key(Key::Up);t.key(Key::Ok);CHECK(t.shows("Type")&&t.shows_part("TV shows")&&t.shows_part("Comedy"),"Discover filters accessible from keyboard");
    t.key(Key::Down);t.key(Key::Down);t.key(Key::Ok);for(int i=0;i<4;++i)t.tick();
    CHECK(t.shows("Results")&&t.shows("Series A")&&!t.shows("Movie Z")&&!t.shows("Recommended"),"Discover type filter replaces shelves with poster results");
    t.key(Key::Yellow);t.key(Key::Up);t.key(Key::Up);t.key(Key::Ok);
    CHECK(t.shows("Movie Z")&&t.shows("Series A"),"reset restores original catalog");
    t.key(Key::Yellow);t.key(Key::Right);for(int i=0;i<5;++i)t.key(Key::Down);t.key(Key::Ok);for(int i=0;i<4;++i)t.tick();
    CHECK(t.shows("Series A")&&!t.shows("Movie Z"),"Discover genre filter applies to returned metadata");
}

void test_home_drawer_refresh(){
    Rig t;
    t.http.on("GET","/hubs/promoted",200,R"({"MediaContainer":{"Hub":[{"title":"Christmas movies","hubIdentifier":"season.christmas","Metadata":[{"ratingKey":"901","type":"movie","title":"Holiday film"}]}]}})");
    t.sign_in();
    auto* home=dynamic_cast<screens::HomeScreen*>(t.app->top());
    CHECK(home,"Home opens before drawer refresh");
    if(!home)return;
    for(int i=0;i<8&&!t.shows("Christmas movies");++i)t.key(Key::Down);
    CHECK(t.shows("Christmas movies"),"Seasonal shelf is reachable by remote");
    t.key(Key::Left);
    CHECK(t.shows("Search"),"Left opens drawer on seasonal shelf");
    home->refresh_home_media();
    for(int i=0;i<4;++i)t.tick();
    t.key(Key::Back);
    CHECK(t.shows("Christmas movies")&&t.shows("1 / 1"),"Drawer returns to focused shelf after asynchronous refresh");
}

void test_repeated_plex_page(){
    Rig t;t.sign_in();auto& ctx=t.app->context();
    const std::string path="/library/sections/42/all";
    t.http.on("GET",path,200,R"({"MediaContainer":{"totalSize":500,"Metadata":[{"ratingKey":"101","type":"movie","title":"First film"}]}})");
    ctx.nav.push(std::make_unique<screens::LibraryScreen>(ctx,plex::Library{"42","Movies","movie"}));
    for(int i=0;i<8;++i)t.tick();
    CHECK(t.http.count(path)==2&&t.shows_part("Plex returned repeated items")&&t.shows("First film"),
          "A repeated Plex page stops prefetch and leaves the original library usable");
}

void test_home_partial_focus(){
    for (int rows : {1,2,3}) {
        Rig t;
        t.http.on("GET","/hubs/promoted",200,R"({"MediaContainer":{"Hub":[{"title":"Films","hubIdentifier":"films","Metadata":[{"ratingKey":"901","type":"movie","title":"Other"}]}]}})");
        t.http.on("GET","/library/sections/1/all",200,R"({"MediaContainer":{"Metadata":[{"ratingKey":"801","type":"movie","title":"First"},{"ratingKey":"802","type":"movie","title":"Keep"}]}})");
        t.sign_in();
        auto& ctx=t.app->context();
        ctx.settings.home_rows=rows;
        auto* home=dynamic_cast<screens::HomeScreen*>(t.app->top());
        CHECK(home,"Home opens with a Recently Added fallback");
        if(!home)return;
        home->focus_hit(20001);
        CHECK(t.shows("2 / 2"),"Second fallback card selected");
        t.http.on("GET","/library/sections/1/all",200,R"({"MediaContainer":{"Metadata":[{"ratingKey":"802","type":"movie","title":"Keep"},{"ratingKey":"801","type":"movie","title":"First"}]}})");
        home->refresh_home_media();
        t.tick();
        CHECK(t.shows("2 / 2"),"Partial promoted response keeps the fallback and its column");
        t.tick();t.tick();
        CHECK(t.shows("1 / 2")&&!t.shows("1 / 1"),"Reordered fallback keeps exactly one focused card");
        t.key(Key::Left);
        ctx.settings.show_playlists=false;
        for(int i=0;i<18;++i)t.key(Key::Down);
        ctx.settings.show_playlists=true;
        t.key(Key::Ok);
        CHECK(dynamic_cast<screens::SettingsScreen*>(t.app->top()),"A drawer insertion preserves Settings activation");
        const auto key=app::home::custom_key({ctx.catalog()->scope(),provider::Resource::Library,"1"},false);
        ctx.settings.home_shelf_order={key};
        app::home::set_visible(ctx.settings,key,true);
        t.key(Key::Back);t.tick();t.tick();
        home->focus_hit(20001);
        CHECK(t.shows("2 / 2"),"Custom shelf is selectable");
        t.frame();t.app->on_pointer_click(100,60);t.tick();t.key(Key::Ok);
        CHECK(dynamic_cast<screens::SettingsScreen*>(t.app->top()),"Return to Settings from a custom shelf");
        app::home::set_visible(ctx.settings,key,false);
        t.key(Key::Back);t.tick();t.tick();
        CHECK(t.shows("2 / 2")&&t.shows_part("Recently Added"),"Hiding a custom shelf preserves the scoped item on another row");
    }
}

void test_library_page_retry(){
    Rig t;t.sign_in();auto& ctx=t.app->context();
    const std::string path="/library/sections/42/all";
    t.http.on("GET",path,200,R"({"MediaContainer":{"totalSize":3,"Metadata":[{"ratingKey":"101","type":"movie","title":"First"},{"ratingKey":"102","type":"movie","title":"Keep"}]}})");
    t.http.fail("X-Plex-Container-Start=2&");
    ctx.nav.push(std::make_unique<screens::LibraryScreen>(ctx,plex::Library{"42","Movies","movie"}));
    for(int i=0;i<6;++i)t.tick();
    CHECK(t.http.count(path)==2&&t.shows("Retry · Green")&&t.shows("Keep"),"Partial library waits for Retry");
    t.http.on("GET","X-Plex-Container-Start=2&",200,R"({"MediaContainer":{"totalSize":3,"Metadata":[{"ratingKey":"103","type":"movie","title":"Last"}]}})");
    t.key(Key::Right);t.key(Key::Green);t.key(Key::Ok);
    for(int i=0;i<5;++i)t.tick();
    CHECK(t.http.count(path)==3&&t.shows("Keep")&&t.shows("Last")&&!t.shows("Retry · Green"),"Retry resumes the failed offset and stops at the end");
    t.key(Key::Back);
    t.http.fail("/library/sections/43/all");
    ctx.nav.push(std::make_unique<screens::LibraryScreen>(ctx,plex::Library{"43","Other","movie"}));
    t.tick();t.tick();
    CHECK(t.shows("Retry · Green"),"Empty failed page offers Retry");
    t.app->on_key(Key::Ok); // Leave before the retry callback runs.
    net::Cancelled stopped;
    for(const auto& req:t.http.log)if(req.url.find("/library/sections/43/all")!=std::string::npos)stopped=req.cancelled;
    CHECK(t.http.count("/library/sections/43/all")==2&&stopped&&!stopped(),"Library request has a live cancellation token");
    t.key(Key::Back);
    CHECK(stopped&&stopped(),"Back cancels library work");
}

void test_discover_sorted_retry(){
    Rig t;t.sign_in();auto& ctx=t.app->context();
    t.http.on("GET","discover.provider.plex.tv/hubs/sections/home",200,R"({"MediaContainer":{"Hub":[]}})");
    t.http.on("GET","discover.provider.plex.tv/library/sections",200,R"({"MediaContainer":{"Directory":[{"key":"movies","type":"movie","title":"Movies"}]}})");
    const std::string path="/library/sections/movies/all?X-Plex-Container-Start=";
    t.http.on("GET",path+"0",200,R"({"MediaContainer":{"totalSize":5,"Metadata":[{"ratingKey":"b","type":"movie","title":"Beta","editionTitle":"Extended"},{"ratingKey":"d","type":"movie","title":"Delta"}]}})");
    t.http.fail(path+"2");
    ctx.nav.push(std::make_unique<screens::CatalogScreen>(ctx,false));t.tick();t.tick();
    t.key(Key::Yellow);t.key(Key::Right);t.key(Key::Right);t.key(Key::Down);t.key(Key::Ok);
    for(int i=0;i<8;++i)t.tick();
    CHECK(t.shows("Retry · Green")&&t.shows("Delta")&&t.http.count(path)==2,"Sorted partial grid keeps its results");
    t.http.on("GET",path+"2",200,R"({"MediaContainer":{"totalSize":5,"Metadata":[{"ratingKey":"d","type":"movie","title":"Delta"},{"ratingKey":"a","type":"movie","title":"Alpha"},{"ratingKey":"c","type":"movie","title":"Beta","editionTitle":"Theatrical"}]}})");
    t.key(Key::Right);t.frame();t.app->on_pointer_click(1300,140);
    for(int i=0;i<6;++i)t.tick();
    t.frame();
    std::vector<std::string> cards;
    for(const auto& text:t.r.texts)if(text=="Alpha"||text.starts_with("Beta")||text=="Delta")cards.push_back(text.substr(0,4));
    CHECK(cards==std::vector<std::string>({"Alph","Beta","Beta","Delt"})&&t.http.count(path)==3,"Sorted retry inserts earlier titles, keeps both editions and discards repeated IDs");
    net::Cancelled stopped;
    for(const auto& req:t.http.log)if(req.url.find(path+"2")!=std::string::npos)stopped=req.cancelled;
    CHECK(stopped&&!stopped(),"Discover page has a live cancellation token");
    t.key(Key::Ok);
    CHECK(t.http.count("/library/metadata/d?")>0,"Sorted insertions preserve the selected title");
    t.key(Key::Back);t.key(Key::Back);
    CHECK(stopped&&stopped(),"Back cancels Discover work");
    const std::string initial="discover.provider.plex.tv/hubs/sections/home";
    t.http.fail(initial);
    ctx.nav.push(std::make_unique<screens::CatalogScreen>(ctx,false));t.tick();t.tick();
    CHECK(t.shows("Retry · Green"),"Discover initially unavailable offers Retry");
    t.app->on_key(Key::Ok);
    stopped=t.http.log.back().cancelled;
    CHECK(stopped&&!stopped(),"Discover retry starts before its response is delivered");
    t.key(Key::Back);
    CHECK(stopped&&stopped()&&dynamic_cast<screens::HomeScreen*>(t.app->top()),"Back retires a pending Discover retry");
}

void test_discover_retry(){
    Rig t;t.sign_in();auto& ctx=t.app->context();
    t.http.on("GET","discover.provider.plex.tv/hubs/sections/home",200,R"({"MediaContainer":{"Hub":[{"title":"Films","key":"/hubs/retry","Metadata":[{"ratingKey":"m1","type":"movie","title":"First movie"}]}]}})");
    const std::string page="/hubs/retry?X-Plex-Container-Start=1";
    t.http.fail(page);
    ctx.nav.push(std::make_unique<screens::CatalogScreen>(ctx,false));t.tick();t.tick();
    t.key(Key::Yellow);t.key(Key::Down);t.key(Key::Ok);
    for(int i=0;i<8;++i)t.tick();
    CHECK(t.http.count(page)==1&&t.shows_part("reapply filters"),"Failed fallback page waits for explicit retry");
    t.http.on("GET",page,200,R"({"MediaContainer":{"totalSize":2,"Metadata":[{"ratingKey":"m2","type":"movie","title":"Recovered film"}]}})");
    t.key(Key::Yellow);t.key(Key::Ok);
    for(int i=0;i<8;++i)t.tick();
    CHECK(t.http.count(page)==2&&t.shows("Recovered film")&&t.shows("First movie"),"Reapplying filters retries the failed offset and retains loaded results");
}

void test_discover_pagination(){
    Rig t;t.sign_in();auto& ctx=t.app->context();
    t.http.on("GET","discover.provider.plex.tv/hubs/sections/home",200,R"({"MediaContainer":{"Hub":[{"title":"First shelf","hubIdentifier":"first","key":"/hubs/first","Metadata":[{"ratingKey":"m1","type":"movie","title":"First movie"}]},{"title":"Deferred shelf","hubIdentifier":"deferred","key":"/hubs/deferred"}]}})");
    t.http.on("GET","/hubs/first?X-Plex-Container-Start=1",200,R"({"MediaContainer":{"totalSize":2,"Metadata":[{"ratingKey":"m2","type":"movie","title":"Second movie"}]}})");
    t.http.on("GET","/hubs/deferred?X-Plex-Container-Start=0",200,R"({"MediaContainer":{"totalSize":1,"Metadata":[{"ratingKey":"m2","type":"movie","title":"Second movie"}]}})");
    ctx.nav.push(std::make_unique<screens::CatalogScreen>(ctx,false));t.tick();t.tick();
    t.key(Key::Yellow);t.key(Key::Down);t.key(Key::Ok);for(int i=0;i<8;++i)t.tick();
    CHECK(t.shows("Results")&&t.shows("First movie")&&t.shows("Second movie"),"filtered Discover appends provider pages in poster grid");
    CHECK(std::count(t.r.texts.begin(),t.r.texts.end(),"Second movie")==1,"filtered Discover deduplicates repeated titles across shelves");
    CHECK(t.http.count("/hubs/first?X-Plex-Container-Start=1")==1,"filtered Discover stops requesting exhausted pages");
}

void test_discover_catalog_genre_pages(){
    Rig t;t.sign_in();auto& ctx=t.app->context();
    t.http.on("GET","discover.provider.plex.tv/hubs/sections/home",200,R"({"MediaContainer":{"Hub":[]}})");
    t.http.on("GET","discover.provider.plex.tv/library/sections",200,R"({"MediaContainer":{"Directory":[{"key":"movies","type":"movie","title":"Movies"}]}})");
    t.http.on("GET","/library/sections/movies/genre",200,R"({"MediaContainer":{"Directory":[{"key":"42","title":"Crime"}]}})");
    auto page=[](int start,int end){auto root=util::Json::object(),mc=util::Json::object(),items=util::Json::array();
        for(int i=start;i<end;++i){auto item=util::Json::object(),genres=util::Json::array(),genre=util::Json::object();genre.set("tag",util::Json::string("Crime"));genres.push(std::move(genre));if(i!=35)item.set("Genre",std::move(genres));item.set("ratingKey",util::Json::string("crime-"+std::to_string(i)));item.set("title",util::Json::string("Crime film "+std::to_string(i)));item.set("type",util::Json::string("movie"));items.push(std::move(item));}mc.set("Metadata",std::move(items));mc.set("totalSize",util::Json::integer(40));root.set("MediaContainer",std::move(mc));return root.dump();};
    t.http.on("GET","/library/sections/movies/all?X-Plex-Container-Start=0&",200,page(0,25));
    t.http.on("GET","/library/sections/movies/all?X-Plex-Container-Start=25&",200,page(25,40));
    ctx.nav.push(std::make_unique<screens::CatalogScreen>(ctx,false));t.tick();t.tick();
    t.key(Key::Yellow);t.key(Key::Right);for(int i=0;i<6;++i)t.key(Key::Down);t.key(Key::Ok);
    for(int i=0;i<6;++i)t.tick();
    CHECK(t.shows("Crime film 0"),"genre browse finds catalog titles outside recommendation shelves");
    CHECK(t.http.count("genre=42")==1,"Crime filter uses provider-advertised genre ID");
    for(int i=0;i<5;++i){t.key(Key::Down);t.tick();t.tick();}
    CHECK(t.shows("Crime film 35"),"scrolling reaches second catalog page and keeps server-filtered titles with thin genre metadata");
    CHECK(t.http.count("/library/sections/movies/all?X-Plex-Container-Start=25&")==1,"genre catalog prefetches next page once");
    for(int i=0;i<5;++i)t.tick();
    CHECK(t.http.count("/library/sections/movies/all?X-Plex-Container-Start=40&")==0,"catalog stops at advertised total");
}

void test_discover_filtered_catalog_isolation(){
    Rig t;t.sign_in();auto& ctx=t.app->context();
    t.http.on("GET","discover.provider.plex.tv/hubs/sections/home",200,R"({"MediaContainer":{"Hub":[{"title":"Recommended","Metadata":[{"ratingKey":"rec","type":"movie","title":"Recommendation only"}]}]}})");
    t.http.on("GET","discover.provider.plex.tv/library/sections",200,R"({"MediaContainer":{"Directory":{"key":"movies","type":"movie","title":"Movies"}}})");
    t.http.on("GET","/library/sections/movies/all?X-Plex-Container-Start=0&",200,R"({"MediaContainer":{"totalSize":3,"Metadata":[{"ratingKey":"a","title":"Catalog A","type":"movie"}]}})");
    t.http.on("GET","/library/sections/movies/all?X-Plex-Container-Start=1&",200,R"({"MediaContainer":{"totalSize":3,"Metadata":[{"ratingKey":"a","title":"Catalog A","type":"movie"}]}})");
    t.http.on("GET","/library/sections/movies/all?X-Plex-Container-Start=2&",200,R"({"MediaContainer":{"totalSize":3,"Metadata":[{"ratingKey":"b","title":"Catalog B","type":"movie"}]}})");
    ctx.nav.push(std::make_unique<screens::CatalogScreen>(ctx,false));t.tick();t.tick();
    CHECK(t.shows("Recommended")&&t.shows("Recommendation only"),"unfiltered Discover preserves recommendation shelves");
    t.key(Key::Yellow);t.key(Key::Down);t.key(Key::Ok);for(int i=0;i<10;++i)t.tick();
    CHECK(t.shows("Results")&&t.shows("Catalog A")&&t.shows("Catalog B")&&!t.shows("Recommended")&&!t.shows("Recommendation only"),"filtered Discover uses only authoritative paged catalog when available");
    CHECK(t.http.count("/library/sections/movies/all?X-Plex-Container-Start=2&")==1,"duplicate-only page does not end catalog pagination early");
    CHECK(std::count(t.r.texts.begin(),t.r.texts.end(),"Catalog A")==1,"duplicate-only page does not add another card");
    t.http.on("GET","/library/sections/movies/all?X-Plex-Container-Start=0&",200,R"({"MediaContainer":{"totalSize":0,"Metadata":[]}})");
    t.key(Key::Yellow);t.key(Key::Ok);for(int i=0;i<8;++i)t.tick();
    CHECK(t.shows("Results")&&t.shows("No matching titles")&&!t.shows("Recommendation only"),"empty authoritative catalog does not substitute recommendations");
    t.key(Key::Down);t.key(Key::Ok);CHECK(t.shows("Type")&&t.shows("Genre"),"empty catalog retains filter focus");
    t.key(Key::Up);t.key(Key::Ok);for(int i=0;i<4;++i)t.tick();
    CHECK(t.shows("Recommended")&&t.shows("Recommendation only")&&!t.shows("Results"),"clearing last filter restores original recommendation view");
}

void test_catalog_local_match(){
    Rig t;t.sign_in();auto& ctx=t.app->context();
    t.http.on("GET","discover.provider.plex.tv/library/metadata/cloud-match",200,R"({"MediaContainer":{"Metadata":[{"ratingKey":"cloud-match","title":"Alpha","type":"movie","Guid":[{"id":"imdb://tt999"}],"watchlisted":true}]}})");
    t.http.on("GET","/library/all?guid=",200,R"({"MediaContainer":{"Metadata":[{"ratingKey":"101","title":"Alpha","type":"movie","Guid":[{"id":"imdb://tt999"}]}]}})");
    plex::MediaItem cloud;cloud.rating_key="cloud-match";cloud.type="movie";cloud.title="Alpha";
    ctx.nav.push(std::make_unique<screens::CatalogScreen>(ctx,cloud));t.tick();t.tick();t.tick();
    CHECK(t.shows("Resume from 2:00")&&t.shows("A film."),"matching cloud title automatically opens playable library details");
    t.key(Key::Right);CHECK(t.shows("Start over"),"start over icon exposes its focused label");
    t.http.on("PUT","/actions/addToWatchlist",200,"");t.http.on("PUT","/actions/removeFromWatchlist",204,"");
    t.key(Key::Right);t.key(Key::Right);
    CHECK(t.shows("More")&&!t.shows("Remove from Watchlist"),"owned movie has More rather than a standalone Watchlist control");
    t.key(Key::Ok);CHECK(t.shows("Rate")&&t.shows("Remove from Watchlist"),"owned movie More offers the current Watchlist action");
    t.key(Key::Down);t.key(Key::Ok);t.tick();
    CHECK(t.http.count("/actions/removeFromWatchlist")==1&&t.http.count("ratingKey=cloud-match")>=1,"Watchlist removal uses the matched cloud identity");
    t.key(Key::Ok);CHECK(t.shows("Add to Watchlist"),"More updates to Add after successful removal");
    t.frame();t.app->on_pointer_click(960,590);t.tick();
    CHECK(t.http.count("/actions/addToWatchlist")==1,"pointer adds owned movie to Watchlist from More");
    t.key(Key::Back);CHECK(t.shows("Continue Watching"),"back from auto-matched search detail returns directly to prior screen");
}

void test_catalog_guid_fallback(){
    Rig t;t.sign_in();auto& ctx=t.app->context();
    t.http.on("GET","discover.provider.plex.tv/library/metadata/5d776b00ad5437001f79c901",200,R"({"MediaContainer":{"Metadata":{"ratingKey":"5d776b00ad5437001f79c901","title":"Alpha","type":"movie","Guid":{"id":"imdb://tt999"},"watchlisted":false}}})");
    t.http.on("GET","/library/all?guid=",200,R"({"MediaContainer":{"Metadata":[]}})");
    t.http.on("GET","/library/metadata/101",200,R"({"MediaContainer":{"Metadata":[{"ratingKey":"101","title":"Alpha","type":"movie","guid":"plex://movie/5d776b00ad5437001f79c901","summary":"Verified library copy","duration":6000000,"Media":[{"Part":[{"key":"/library/parts/55/file.mkv"}]}]}]}})");
    plex::MediaItem cloud;cloud.rating_key="5d776b00ad5437001f79c901";cloud.type="movie";cloud.title="Alpha";
    ctx.nav.push(std::make_unique<screens::CatalogScreen>(ctx,cloud));t.tick();t.tick();t.tick();
    CHECK(t.shows("Play")&&t.shows("Verified library copy"),"title search fetches local metadata and verifies primary Plex GUID");
    CHECK(t.http.count("/library/metadata/101")>=2,"local candidate hydrated before choosing it");
    t.key(Key::Back);
    t.http.on("GET","/library/metadata/101",200,kMetadata); // Same title but no identity match.
    ctx.nav.push(std::make_unique<screens::CatalogScreen>(ctx,cloud));t.tick();t.tick();
    CHECK(t.shows("Add to Watchlist")&&!t.shows("Play"),"title alone does not falsely match a different library movie");
}

void test_detail_and_playback() {
    Rig t;
    t.sign_in();
    t.key(Key::Down);    // focus continue-watching row
    t.key(Key::Right);   // movie "Alpha" (second card)
    t.key(Key::Ok);      // open detail
    t.tick();
    CHECK(t.shows("Alpha") && t.shows("A film."), "detail shows title and summary");
    CHECK(t.shows("Resume from 2:00"), "resume button for a partly watched movie");
    t.key(Key::Right);CHECK(t.shows("Start over"),"restart icon label on focus");t.key(Key::Left);

    t.key(Key::Ok);      // Resume
    CHECK(t.player.position_ms() == 120000, "playback starts at the resume point");
    CHECK(t.player.state() == webzy::PlaybackState::Playing, "player is playing");
    t.tick(1000);
    CHECK(t.player.position_ms() == 121000, "mock clock advances with ticks");
    CHECK(t.shows("PLAYING"), "overlay visible on start");
    auto& clock_context=t.app->context();clock_context.now_epoch=[] {return int64_t(1700000000);};
    t.frame();CHECK(t.shows(ui::wall_clock_text(1700000000,24)),"Plex player shows current device wall time");
    clock_context.settings.clock_format=12;t.frame();CHECK(t.shows(ui::wall_clock_text(1700000000,12)),"player uses shared 12-hour setting");
    clock_context.settings.clock_format=0;t.frame();CHECK(!t.shows(ui::wall_clock_text(1700000000,12))&&!t.shows(ui::wall_clock_text(1700000000,24)),"player clock Off respected");
    clock_context.settings.clock_format=24;
    t.key(Key::Up);CHECK(!t.shows(ui::wall_clock_text(1700000000,24)),"hiding Plex controls hides wall clock");
    t.key(Key::Up);CHECK(t.shows(ui::wall_clock_text(1700000000,24)),"revealing Plex controls restores wall clock");
    CHECK(t.http.count("/:/timeline") >= 1, "progress reported");
    bool saw_playing = false;
    for (auto& rq : t.http.log) if (rq.url.find("/:/timeline") != std::string::npos && rq.url.find("state=playing") != std::string::npos && rq.url.find("ratingKey=101") != std::string::npos) saw_playing = true;
    CHECK(saw_playing, "timeline playing report for ratingKey 101");

    t.key(Key::Right);
    CHECK(t.player.position_ms() == 151000, "Right seeks forward 30 s");
    for(int i=0;i<40;++i) t.app->on_key(Key::Right,true);
    CHECK(t.player.position_ms()==151000,"held remote seek does not repeat");
    t.player.pending_seek=true;
    t.key(Key::Right);
    CHECK(t.player.position_ms()==151000,"new seek ignored while previous seek pending");
    t.player.pending_seek=false;
    t.key(Key::Left);
    CHECK(t.player.position_ms() == 141000, "Left seeks back 10 s");
    t.key(Key::Ok);
    CHECK(t.player.state() == webzy::PlaybackState::Paused && t.shows("PAUSED"), "OK pauses");

    const int before = t.http.count("state=stopped");
    t.key(Key::Back);
    CHECK(t.http.count("state=stopped") == before + 1, "stopped reported on exit");
    CHECK(t.http.count("/:/scrobble") == 0, "not marked watched when stopped early");
    CHECK(t.shows("Alpha"), "back on the detail screen");
    t.key(Key::Back);
    CHECK(t.shows("Continue Watching"), "back on home");

    // Playing to the end marks the item watched.
    t.key(Key::Ok); t.tick();            // focus is still on "Alpha" in the continue-watching row
    t.key(Key::Right); t.key(Key::Ok);   // "Start over"
    CHECK(t.player.position_ms() == 0, "start over begins at 0");
    t.tick(1000);
    t.player.seek_ms(t.player.duration_ms() - 200);
    t.tick(500); t.tick(); // deliver the asynchronous final timeline before checking normal completion
    CHECK(t.http.count("/:/scrobble") >= 1, "finishing playback marks the item watched");
    CHECK(t.shows("Alpha") && !t.shows("PLAYING"), "returned to detail after the end");
}

void test_library_paging() {
    Rig t;
    t.sign_in();
    t.key(Key::Ok); for(int i=0;i<3;++i)t.key(Key::Down);   // Movies in drawer
    t.key(Key::Ok);
    t.tick(); t.tick();
    CHECK(t.shows("Movies") && t.shows("57 items"), "library header with total");
    CHECK(t.shows("Alpha") && t.shows("Beta"), "library items drawn");
    CHECK(t.http.count("X-Plex-Container-Start=2") >= 1, "next page requested when focus is near the end");
    t.key(Key::Up);t.key(Key::Ok);CHECK(t.shows("Sort")&&t.shows("Watch status"),"library filter button reachable with navigation keys");
    t.key(Key::Down);t.key(Key::Right);t.key(Key::Down);t.key(Key::Ok);t.key(Key::Green);t.tick();
    CHECK(t.http.count("unwatched=1")>=1,"keyboard filter selection changes server request");
    t.key(Key::Back);
    CHECK(t.shows("Continue Watching"), "Back returns to home");
}

void test_advanced_library_filters() {
    Rig t;t.sign_in();auto& c=t.app->context();
    auto select_profile=[&](const std::string& profile){c.auth.profile_uuid=profile;auto old=c.server;c.bind_plex(std::make_shared<plex::PlexServer>(t.http,c.identity,old->base_url(),"srvtok",old->name(),c.auth.scope()));};
    select_profile("profile-a");
    t.http.on("GET","/library/sections/1/genre",200,R"({"MediaContainer":{"Directory":[{"key":"57","title":"Comedy"}]}})");
    t.http.on("GET","/library/sections/1/year",200,R"({"MediaContainer":{"Directory":[{"key":2024,"title":"2024"}]}})");
    t.http.on("GET","/library/sections/1/all?",200,R"({"MediaContainer":{"size":1,"totalSize":1,"Metadata":[{"ratingKey":"101","type":"movie","title":"Alpha"}]}})");
    auto enter=[&](const std::string& id="1"){c.nav.push(std::make_unique<screens::LibraryScreen>(c,plex::Library{id,"Movies","movie"}));t.tick();t.tick();};
    enter();t.key(Key::Yellow);
    CHECK(t.shows("Filters & Sort")&&t.shows("0 active filters")&&t.shows("Apply filters")&&t.shows("Reset filters"),"advanced filter panel is visible");
    c.identity.platform="Linux";
    CHECK(!t.shows_part("Red: reset"),"desktop filter footer hides TV remote hints");
    c.identity.platform="webOS";
    CHECK(t.shows("Back: cancel   Red: reset   Green: apply"),"TV filter footer retains remote hints");
    c.identity.platform="Linux";
    t.key(Key::Down);t.key(Key::Right);t.key(Key::Down);t.key(Key::Ok);
    t.key(Key::Left);t.key(Key::Down);t.key(Key::Right);t.key(Key::Down);t.key(Key::Ok);
    CHECK(t.shows("2 active filters")&&t.http.count("unwatched=1")==0&&t.http.count("genre=57")==0,"draft combines categories without changing library requests");
    t.frame();const int year_y=t.r.text_y("Release year");CHECK(year_y>=0,"release year category visible");
    if(year_y>=0)t.app->on_pointer_click(350,year_y+8);
    t.tick();
    CHECK(t.shows("2024"),"server year choice loaded");
    t.frame();const int value_y=t.r.text_y("2024");if(value_y>=0)t.app->on_pointer_click(1100,value_y+8);t.tick();
    CHECK(t.shows("3 active filters"),"pointer adds third filter");
    t.frame();t.app->on_pointer_click(1490,906);t.tick();t.tick();
    CHECK(t.http.count("unwatched=1&genre=57&year=2024")>=1&&t.shows("Filters / sort (3)"),"Apply sends all filters and displays count");
    auto saved=t.storage.read("library-preferences.json");
    CHECK(saved&&saved->find("profile-a")!=std::string::npos&&saved->find("tok-xyz")==std::string::npos,"library preferences are scoped and credential-free");
    t.key(Key::Yellow);t.key(Key::Red);CHECK(t.shows("0 active filters"),"reset clears draft");t.key(Key::Back);
    CHECK(t.shows("Filters / sort (3)")&&t.storage.read("library-preferences.json")==saved,"Back discards reset without persisting");
    t.key(Key::Yellow);for(int i=0;i<14;++i)t.key(Key::Down);
    CHECK(t.shows("View")&&t.shows("List"),"scroll reaches list view category");
    t.key(Key::Right);t.key(Key::Down);t.key(Key::Ok);t.key(Key::Green);t.tick();
    t.frame();CHECK(t.r.text_y("Alpha")==192,"list view draws a compact first row");
    t.key(Key::Back);enter();t.frame();CHECK(t.r.text_y("Alpha")==192&&t.shows("Filters / sort (3)"),"library re-entry restores filters and list view");
    t.key(Key::Back);select_profile("profile-b");enter();CHECK(t.shows("Filters / sort")&&!t.shows("Filters / sort (3)"),"other profile has independent defaults");
    t.key(Key::Back);select_profile("profile-a");enter("2");CHECK(t.shows("Filters / sort")&&!t.shows("Filters / sort (3)"),"another library has independent defaults");
    t.key(Key::Back);enter();t.key(Key::Yellow);t.key(Key::Red);t.key(Key::Green);t.tick();CHECK(t.shows("Filters / sort"),"applying reset clears persisted filters");
}

void test_search() {
    Rig t;
    t.sign_in();
    t.key(Key::Ok); t.key(Key::Ok);     // Open drawer, select Search
    CHECK(t.shows("Search") && t.shows("Type to search"), "search screen opens");
    t.key(Key::Ok);                    // 'a'
    t.key(Key::Down); t.key(Key::Right); t.key(Key::Ok);   // row 1, col 1 = 'l'
    for (int i = 0; i < 4; ++i) t.key(Key::Right);
    t.key(Key::Ok);                    // 'p'
    CHECK(t.shows("alp"), "typed query shown");
    t.tick(300);
    CHECK(t.http.count("/hubs/search") == 0, "search waits for typing to pause");
    t.tick(400); t.tick();
    CHECK(t.http.count("/hubs/search?query=alp") == 1 && t.http.count("discover.provider.plex.tv/library/search?")==1, "one debounced search per source");
    CHECK(t.shows("Alpha"), "result drawn");
    t.key(Key::Back);
    CHECK(t.shows("Continue Watching"), "Back returns to home");
}

void test_search_input_boundaries(){
    Rig t;t.sign_in();auto& ctx=t.app->context();
    ctx.set_desktop_fullscreen=[](bool){return true;};ctx.settings.desktop_onscreen_keyboard=false;
    ctx.nav.push(std::make_unique<screens::SearchScreen>(ctx));t.tick();
    auto* search=t.app->top();
    const std::string prefix(159,'a');
    ctx.quit=true;
    t.key(Key::Up);
    CHECK(t.shows("Exit Webzy?"),"Exit prompt can cover a text field");
    t.app->on_text("hidden");
    t.app->on_text_enter(false);
    CHECK(!t.shows("Exit Webzy?")&&t.shows("Type to search"),"Exit prompt consumes typing and Enter selects Cancel");
    t.key(Key::Digit0);t.key(Key::Digit7);
    CHECK(t.shows("07"),"Remote digits enter search text including leading zero");
    search->on_text("\b\b");
    search->on_text(prefix+"🎬");
    CHECK(t.shows(prefix),"Search drops a partial UTF-8 character at the byte limit");
    search->on_text("\bȘ");
    CHECK(t.shows(std::string(158,'a')+"Ș"),"Search accepts a complete character at the limit");
    search->on_text(std::string(159,'\b'));
    CHECK(t.shows("Type to search"),"Backspace removes whole characters");
}

void test_unified_keyboard_search(){
    Rig t;t.sign_in();auto& ctx=t.app->context();
    ctx.set_desktop_fullscreen=[](bool){return true;};ctx.settings.desktop_onscreen_keyboard=false;
    t.http.on("GET","discover.provider.plex.tv/library/search",200,R"({"MediaContainer":{"SearchResults":[{"SearchResult":[{"Metadata":{"ratingKey":"cloud-only","type":"movie","title":"Unowned film","Guid":[{"id":"imdb://tt4321"}],"watchlisted":false}}]}]}})");
    t.http.on("GET","discover.provider.plex.tv/library/metadata/cloud-only",200,R"({"MediaContainer":{"Metadata":{"ratingKey":"cloud-only","type":"movie","title":"Unowned film","summary":"Full cloud synopsis","contentRating":"R","watchlisted":false,"Guid":[{"id":"imdb://tt4321"}]}}})");
    ctx.nav.push(std::make_unique<screens::SearchScreen>(ctx));t.tick();
    CHECK(t.app->top()->wants_text_input()&&!t.shows("SPC"),"physical keyboard enabled with virtual keyboard hidden");
    t.app->top()->on_text("alpx");t.app->top()->on_text("\b");t.tick(700);t.tick();
    CHECK(t.shows("alp")&&t.shows("Alpha")&&t.shows("Unowned film"),"typed and pasted search combines local and cloud");
    t.key(Key::Green); // focus results
    // Select unowned result by pointer on its row, rather than assuming fixture local count.
    t.frame();
    for(int i=0;i<6&&!t.shows("Full cloud synopsis");++i){
        if(t.shows("Title details"))break;
        t.key(Key::Down);
    }
    t.key(Key::Ok);t.tick();CHECK(t.shows("Full cloud synopsis")&&t.shows_part("R")&&t.shows("Add to Watchlist"),"unowned search result opens cloud details");
}

void test_offline_plex_restart(){
    Rig t;t.sign_in();auto& ctx=t.app->context();CHECK(ctx.auth.known_server&&ctx.plex_route=="Local","first connection saves authorized endpoints");
    auto stored=app::load_auth(t.storage);CHECK(stored.known_server&&stored.known_server->access_token=="srvtok","server credential persisted for active profile");
    t.http.fail("plex.tv");t.http.fail("discover.provider.plex.tv");int resources=t.http.count("/resources");
    t.app.reset();t.app=std::make_unique<app::App>(t.exec,t.http,t.r,t.storage,t.player,plex::ClientIdentity{});t.app->start();for(int i=0;i<5;++i)t.tick();
    CHECK(t.shows("Continue Watching")&&t.shows_part("Plex cloud unavailable")&&t.app->context().plex_route=="Local"&&t.http.count("/resources")==resources,"offline restart reaches local home without cloud resources");
    auto& offline=t.app->context();offline.nav.push(std::make_unique<screens::SearchScreen>(offline));t.tick();t.app->top()->on_text("alp");t.tick(700);t.tick();CHECK(t.shows("Alpha"),"local search still returns results offline");
    t.key(Key::Back);t.key(Key::Down);t.key(Key::Right);t.key(Key::Ok);t.tick();CHECK(t.shows("Resume from 2:00"),"offline local metadata loads");
    t.key(Key::Ok);t.tick(1000);CHECK(t.player.state()==webzy::PlaybackState::Playing&&t.player.last_url.starts_with(offline.server->base_url()+"/")&&t.http.count("/:/timeline")>0,"offline playback and progress stay on selected local PMS");
    t.key(Key::Back);t.key(Key::Back);
    // Existing settings editor works for an authorized PMS, including replacement and cancel.
    offline.set_desktop_fullscreen=[](bool){return true;};offline.settings.desktop_onscreen_keyboard=false;
    offline.nav.push(std::make_unique<screens::SettingsScreen>(offline));t.tick();t.key(Key::Left);for(int i=0;i<5;++i)t.key(Key::Down);t.key(Key::Right);for(int i=0;i<4;++i)t.key(Key::Down);t.key(Key::Ok);
    CHECK(t.shows("Plex server address")&&t.app->top()->wants_text_input(),"manual endpoint uses physical keyboard preference");
    t.app->top()->on_text("192.168.1.9");t.key(Key::Back);CHECK(offline.auth.manual_endpoint.empty(),"manual endpoint cancel leaves saved connection unchanged");
    t.key(Key::Ok);t.app->top()->on_text("192.168.1.9");
    t.http.on("GET","http://192.168.1.9:32400/identity",200,R"({"MediaContainer":{"machineIdentifier":"srv-1"}})");t.http.on("GET","http://192.168.1.9:32400/library/sections",200,kSections);
    t.key(Key::Green);for(int i=0;i<5;++i)t.tick();CHECK(offline.auth.manual_endpoint=="http://192.168.1.9:32400"&&offline.server&&offline.server->base_url()==offline.auth.manual_endpoint,"manual endpoint saves and reconnects locally");
    offline.sign_out_plex();CHECK(!app::load_auth(t.storage).known_server,"sign out removes cached PMS token");
}

void emby_fixture(Rig& t){
    t.http.on("GET","/emby/System/Info/Public",200,R"({"Id":"emby-srv","ServerName":"Emby test","Version":"4.9.0.0"})");
    t.http.on("POST","/emby/Users/AuthenticateByName",200,R"({"ServerId":"emby-srv","User":{"Id":"emby-user","Name":"Viewer","Policy":{"IsAdministrator":true}},"AccessToken":"emby-token"})");
    t.http.on("GET","/emby/Users/emby-user",200,R"({"Id":"emby-user","Name":"Viewer","Policy":{"IsAdministrator":true}})");
    t.http.on("POST","/emby/Sessions/Logout",204,"");
}
void emby_library_fixture(Rig& t){
    // Later rules override the broad user-identity fixture. Item IDs deliberately collide with Plex.
    t.http.on("GET","/emby/Users/emby-user/Views",200,R"({"Items":[{"Id":"1","Name":"Emby Movies","CollectionType":"movies"},{"Id":"2","Name":"Emby Series","CollectionType":"tvshows"},{"Id":"3","Name":"Music","CollectionType":"music"},{"Id":"4","Name":"Live TV","Type":"LiveTv"}]})");
    t.http.on("GET","/emby/Users/guest/Views",200,R"({"Items":[]})");
    t.http.on("GET","ParentId=1&",200,R"({"Items":[{"Id":"101","Type":"Movie","Name":"Emby Alpha","ProductionYear":2025,"RunTimeTicks":72000000000,"UserData":{"PlaybackPositionTicks":1200000000},"ImageTags":{"Primary":"abc"}}],"TotalRecordCount":1})");
    t.http.on("GET","ParentId=2&",200,R"({"Items":[{"Id":"200","Type":"Series","Name":"Emby Show","ImageTags":{"Primary":"s"}}],"TotalRecordCount":1})");
    t.http.on("GET","/emby/Users/emby-user/Items/101",200,R"({"Id":"101","Type":"Movie","Name":"Emby Alpha","Overview":"Movie synopsis","ImageTags":{"Primary":"abc"},"BackdropImageTags":["b"],"Genres":["Drama"],"People":[{"Name":"Actor A","Type":"Actor","Id":"actor1"}],"RunTimeTicks":72000000000,"UserData":{"PlaybackPositionTicks":1200000000}})");
    t.http.on("GET","/emby/Users/emby-user/Items/200",200,R"({"Id":"200","Type":"Series","Name":"Emby Show","Overview":"Series synopsis"})");
    t.http.on("GET","ParentId=200&",200,R"({"Items":[{"Id":"201","Type":"Season","Name":"Season 1","IndexNumber":1,"SeriesId":"200","SeriesName":"Emby Show"}],"TotalRecordCount":1})");
    t.http.on("GET","/emby/Users/emby-user/Items/201",200,R"({"Id":"201","Type":"Season","Name":"Season 1","IndexNumber":1,"SeriesId":"200","SeriesName":"Emby Show"})");
    t.http.on("GET","ParentId=201&",200,R"({"Items":[{"Id":"202","Type":"Episode","Name":"Pilot","IndexNumber":1,"ParentIndexNumber":1,"SeriesId":"200","SeriesName":"Emby Show","SeasonId":"201","UserData":{"Played":true}}],"TotalRecordCount":1})");
    t.http.on("GET","/emby/Users/emby-user/Items/202",200,R"({"Id":"202","Type":"Episode","Name":"Pilot","Overview":"Episode synopsis","IndexNumber":1,"ParentIndexNumber":1,"SeriesId":"200","SeriesName":"Emby Show","SeasonId":"201","UserData":{"Played":true}})");
    t.http.on("GET","/emby/Items/101/Images/",200,"IMG");
    t.http.on("GET","/emby/Items/101/PlaybackInfo",200,R"({"PlaySessionId":"play-movie","MediaSources":[{"Id":"movie-source","Protocol":"File","Container":"mkv","SupportsDirectStream":true,"RunTimeTicks":72000000000,"Path":"/private/movies/alpha.mkv","DirectStreamUrl":"https://untrusted.example/stream"}]})");
    t.http.on("GET","/emby/Items/202/PlaybackInfo",200,R"({"PlaySessionId":"play-episode","MediaSources":[{"Id":"episode-source","Protocol":"File","Container":"mp4","SupportsDirectPlay":true,"RunTimeTicks":60000000000}]})");
}
void open_home_destination(Rig& t,const std::string& title){
    t.frame();t.app->on_pointer_click(100,65);t.tick();t.frame();
    const int y=t.r.text_y(title);CHECK(y>=0,"home destination exists: "+title);
    if(y>=0)t.app->on_pointer_click(120,y+8);
    t.tick();t.tick();
}
void open_emby_account(Rig& t){
    open_home_destination(t,"Settings");t.frame();t.app->on_pointer_click(200,710);t.tick();t.frame();
    for(int i=0;i<10&&!t.shows("Emby account");++i)t.key(Key::Down);
    const int y=t.r.text_y("Emby account");CHECK(y>=0,"Emby account settings visible");if(y>=0)t.app->on_pointer_click(700,y+8);t.tick();t.tick();
}
void test_emby_screensaver(){
    Rig t;emby_fixture(t);emby_library_fixture(t);auto& c=t.app->context();
    auto session=emby::Session{"https://emby.example.com/emby","emby-srv","Emby test","emby-user","Viewer","emby-token"};
    c.emby_profiles.put(session,true);c.emby_profiles.standalone_selected=session.scope().key();c.emby_profiles.save(t.storage);
    t.http.on("GET","ParentId=1&",200,R"({"Items":[{"Id":"401","Type":"Movie","Name":"Emby saver movie","BackdropImageTags":["bg"]}],"TotalRecordCount":1})");
    t.http.on("GET","ParentId=2&",200,R"({"Items":[],"TotalRecordCount":0})");
    t.http.on("GET","/emby/Items/401/Images/Backdrop/0",200,"IMG");
    t.app->start();for(int i=0;i<8;++i)t.tick();
    CHECK(c.catalog(provider::Kind::Emby)&&!c.catalog(),"standalone Emby is independent of Plex");
    c.settings.screensaver_minutes=1;c.nav.push(std::make_unique<SaverProbe>(c));t.tick();t.tick(60000);t.tick();t.frame();t.tick();t.frame();
    t.tick(2500);t.frame();
    CHECK(!t.r.has("Browsing probe")&&t.r.drawn_textures.size()==1&&t.r.drawn_textures.front().w==1920&&t.r.drawn_zooms.size()==1&&t.r.drawn_zooms.front()>1.0,"Emby-only library backdrop fills and slowly zooms the saver");
    CHECK(t.r.has("Emby saver movie"),"Emby-only artwork caption uses actual title");
    bool scoped=false;for(const auto& req:t.http.log)if(req.url.find("/emby/Items/401/Images/Backdrop/0?")!=std::string::npos&&req.url.find("MaxWidth=1920")!=std::string::npos)scoped=FakeHttp::header(req,"X-Emby-Token")=="emby-token"&&!req.follow_redirects;
    CHECK(scoped,"saver uses the scoped Emby artwork token without redirects");
    t.tick(17500);t.frame();CHECK(t.r.drawn_textures.empty()&&t.r.texts.empty()&&t.r.rounded.empty(),"one artwork alternates with fully black frames without caption or clock");
    t.tick(9999);t.frame();CHECK(t.r.drawn_textures.empty()&&t.r.texts.empty(),"single-image rest interval remains entirely black");
    t.tick(1);t.frame();t.tick(2500);t.frame();CHECK(t.r.drawn_textures.size()==1&&t.r.has("Emby saver movie")&&t.r.has(ui::wall_clock_text(c.now_epoch(),24)),"single artwork and caption return after black interval");
    t.app->on_key(Key::Back);CHECK(t.shows("Browsing probe"),"Emby saver dismisses without navigating back");
    t.http.on("GET","ParentId=1&",200,R"({"Items":[],"TotalRecordCount":0})");
    t.tick(60000);t.tick();t.frame();CHECK(t.r.drawn_textures.empty()&&t.r.texts.empty()&&t.r.rounded.empty(),"empty library falls back to pure black without clock or external images");
    t.app->on_pointer_move(10,10);CHECK(t.shows("Browsing probe"),"pointer motion dismisses black fallback");
}
void test_emby_library(){
    Rig t;emby_fixture(t);emby_library_fixture(t);auto& c=t.app->context();
    auto s=emby::Session{"https://emby.example.com/emby","emby-srv","Emby test","emby-user","Viewer","emby-token"};
    c.emby_profiles.put(s,true);c.emby_profiles.standalone_selected=s.scope().key();c.emby_profiles.save(t.storage);
    t.app->start();for(int i=0;i<5;++i)t.tick();CHECK(dynamic_cast<screens::HomeScreen*>(t.app->top()),"Emby-only uses shared home");
    auto cat=c.catalog(provider::Kind::Emby);CHECK(cat&&cat->scope()==s.scope(),"Emby catalog bound to selected user");if(!cat)return;
    auto libs=cat->libraries();CHECK(libs&&libs->size()==2&&(*libs)[0].source==s.scope(),"library references scoped");if(!libs||libs->empty())return;
    auto ref=(*libs)[0].ref();auto page=cat->library_page(ref,0,60);CHECK(page&&page->items.size()==1&&page->items[0].duration_ms==7200000&&page->items[0].view_offset_ms==120000,"Emby metadata converts ticks to milliseconds");
    provider::MediaItem ep;ep.source={provider::Kind::Plex,"pms","viewer"};ep.rating_key="202";ep.type="episode";ep.index=1;ep.parent_index=1;ep.episode_numbers_known=true;
    auto match=provider::matching_episode(*cat,{s.scope(),provider::Resource::Item,"200"},ep);
    CHECK(match&&*match&&(**match).id=="202"&&(**match).scope==s.scope(),"episode matching uses the verified series and known numbers");
    ep.index=99;match=provider::matching_episode(*cat,{s.scope(),provider::Resource::Item,"200"},ep);CHECK(match&&!*match,"missing episode has no alternative");
    provider::MediaItem pa;pa.source=ep.source;pa.rating_key="101";pa.type="movie";pa.title="Alpha";pa.guids={"imdb://tt123","tmdb://1"};
    auto ea=pa;ea.source=s.scope();ea.guids={"imdb://tt123","tmdb://2"};
    CHECK(provider::merge_libraries({pa},{ea}).items.size()==2,"conflicting external IDs remain separate");
    ea.guids=pa.guids;auto edition=pa;edition.rating_key="other-edition";edition.edition_title="Extended";
    CHECK(provider::merge_libraries({pa,edition},{ea}).items.size()==3,"ambiguous editions do not collapse into one entry");
    ea.guids.clear();CHECK(provider::merge_libraries({pa},{ea}).items.size()==2,"same title and local ID alone do not merge");
    const auto requests=t.http.log.size();auto other=ref;other.scope.user="guest";CHECK(!cat->library_page(other,0,60)&&!cat->item({s.scope(),provider::Resource::Item,"../101"})&&t.http.log.size()==requests,"foreign and malformed refs rejected before network");
    if(page&&!page->items.empty()) {auto item=page->items[0];CHECK(cat->artwork_url(item.ref(),"https://evil.example/x",10,10).empty()&&cat->artwork_url(item.ref(),"/Items/101/Images/Primary?api_key=evil",10,10).empty(),"artwork rejects arbitrary destinations and query strings");}
    t.frame();t.app->on_pointer_click(100,65);t.tick();t.frame();
    CHECK(t.r.has("Movies")&&t.r.has("TV Shows")&&t.r.has("Watchlist")&&!t.r.has("Emby Movies · Emby")&&!t.r.has("Emby Series · Emby")&&!t.r.has("Live TV")&&!t.r.has("Live TV · Emby"),"Emby navigation is shared and excludes unconfigured Live TV");
    t.key(Key::Back);
    open_home_destination(t,"Movies");CHECK(t.shows("Emby Alpha"),"shared library grid renders Emby title");t.tick();t.frame();t.tick();t.frame();
    bool art=false;for(const auto& req:t.http.log)if(req.url.find("/emby/Items/101/Images/")!=std::string::npos)art=FakeHttp::header(req,"X-Emby-Token")=="emby-token"&&!req.follow_redirects&&req.https_only&&req.url.find("emby-token")==std::string::npos;CHECK(art,"Emby artwork uses scoped token header without redirect or URL token");
    t.key(Key::Ok);t.tick();CHECK(t.shows("Movie synopsis")&&t.shows_part("Actor A")&&t.shows("Resume from 2:00"),"movie details hydrated with cast and resume");
    t.key(Key::Ok);t.tick();CHECK(t.player.loads==1&&t.player.state()==webzy::PlaybackState::Playing&&t.player.position_ms()==120000&&t.player.last_url.starts_with(s.endpoint+"/Videos/101/stream?")&&t.player.last_url.find("MediaSourceId=movie-source")!=std::string::npos&&t.player.last_url.find("Static=true")!=std::string::npos&&t.player.last_url.find("api_key=emby-token")!=std::string::npos&&t.http.count("/library/metadata/101")==0,"Emby resumes original file on its own server");
    t.key(Key::PlayPause);CHECK(t.player.state()==webzy::PlaybackState::Paused,"Emby pause");
    t.app->on_key_down(Key::Right,false);CHECK(t.player.seek_calls==0,"Emby seek preview does not seek before release");t.app->on_key_up(Key::Right);CHECK(t.player.seek_calls==1&&t.player.position_ms()==150000,"Emby seek commits on release");
    t.key(Key::PlayPause);CHECK(t.player.state()==webzy::PlaybackState::Playing,"Emby resume playback");
    t.key(Key::Back);CHECK(t.player.state()==webzy::PlaybackState::Idle,"Emby Back stops the engine");
    // Queue a preparation but leave before the executor delivers it.
    t.app->on_key(Key::Ok);t.app->on_key(Key::Back);t.tick();CHECK(t.player.loads==1&&t.player.state()==webzy::PlaybackState::Idle,"cancelled Emby launch cannot load a late result");
    t.tick();
    t.key(Key::Right);t.key(Key::Ok);t.tick();CHECK(t.player.loads==2&&t.player.position_ms()==0,"Emby Start over uses zero");t.key(Key::Back);
    for(const auto& req:t.http.log)if(req.url.find("/PlaybackInfo")!=std::string::npos)CHECK(FakeHttp::header(req,"X-Emby-Token")=="emby-token"&&!req.follow_redirects&&req.https_only&&req.url.find("emby-token")==std::string::npos,"Emby playback info uses authenticated same-origin request");
    t.key(Key::Back);t.key(Key::Back);t.tick();open_home_destination(t,"TV Shows");CHECK(t.shows("Emby Show"),"series library browse");t.key(Key::Ok);t.tick();CHECK(t.shows("Season 1"),"series seasons visible");t.key(Key::Ok);for(int i=0;i<5;++i)t.tick();CHECK(t.shows("Pilot")&&t.shows("Episode synopsis"),"shared episode browser hydrates selected episode");t.frame();CHECK(t.r.green_badges>0,"episode watched indicator displayed");t.key(Key::Ok);t.tick();CHECK(t.player.loads==3&&t.player.last_url.find("/Videos/202/stream?")!=std::string::npos,"Emby episode starts with its scoped source");
    c.providers.disconnect(provider::Kind::Emby);t.tick();CHECK(t.player.state()==webzy::PlaybackState::Idle&&t.shows("Playback failed"),"disconnect stops active Emby playback");t.key(Key::Back);t.frame();CHECK(t.shows("Item connection unavailable")&&!t.shows("Episode synopsis"),"revoked connection hides old detail immediately");
    // Refuse stale/foreign references and incompatible media before engine load.
    const auto calls=t.http.log.size();auto foreign=provider::Ref{s.scope(),provider::Resource::Item,"101"};foreign.scope.user="guest";
    CHECK(!emby::prepare_direct(*cat,foreign,true)&&t.http.log.size()==calls,"foreign playback reference rejected before network");
    t.http.on("GET","/emby/Items/101/PlaybackInfo",200,R"({"MediaSources":[{"Id":"remote-source","Protocol":"Http","Container":"mkv","SupportsDirectStream":true,"IsRemote":true,"DirectStreamUrl":"https://untrusted.example/video"}]})");
    CHECK(!emby::prepare_direct(*cat,{s.scope(),provider::Resource::Item,"101"},true),"remote media source not opened from server-provided URL");
    c.nav.push(screens::emby_player(c,{s.scope(),provider::Resource::Item,"101"},true));t.tick();CHECK(t.player.loads==3&&t.shows("Playback failed"),"revoked connection cannot start playback");t.key(Key::Back);
    // A paged library advances by actual returned item count and never conflates
    // two providers with identical IDs. Server-side filters are explicitly mapped.
    t.http.on("GET","ParentId=1&",200,R"({"Items":[{"Id":"101","Type":"Movie","Name":"First"}],"TotalRecordCount":2})");
    t.http.on("GET","StartIndex=1&",200,R"({"Items":[{"Id":"102","Type":"Movie","Name":"Second","GenreItems":[{"Name":"Comedy","Id":2}]}],"TotalRecordCount":2})");
    auto second=cat->library_page(ref,1,1,{{"sort","titleSort:desc"},{"unwatched","1"}});CHECK(second&&second->total==2&&second->items.size()==1&&second->items[0].rating_key=="102"&&second->items[0].genres==std::vector<std::string>{"Comedy"},"paged library maps second-page metadata");
    CHECK(t.http.log.back().url.find("SortOrder=Descending")!=std::string::npos&&t.http.log.back().url.find("IsPlayed=false")!=std::string::npos,"Emby filters translated to server query");
    t.http.on("GET","ParentId=200&",200,R"({"Items":[{"Id":"210","Type":"Season","Name":"Season 10","IndexNumber":10},{"Id":"201","Type":"Season","Name":"Season 1","IndexNumber":1},{"Id":"220","Type":"Season","Name":"Specials","IndexNumber":0}],"TotalRecordCount":3})");
    auto seasons=cat->child_items({s.scope(),provider::Resource::Item,"200"});CHECK(seasons&&seasons->size()==3&&(*seasons)[0].index==0&&(*seasons)[1].index==1&&(*seasons)[2].index==10,"season ordering uses numeric indexes and preserves specials");
    t.http.on("GET","ParentId=1&",200,R"({"Items":[{"Id":"101","Type":"Movie","DateCreated":"2025-01-02T00:00:00.1234567Z","UserData":{"LastPlayedDate":"2025-01-02T00:00:01Z"}},{"Id":"102","Type":"Movie","DateCreated":"2025-02-29T00:00:00Z"},{"Id":"103","Type":"Movie","DateCreated":"2025-01-02T00:00:00.Z"}],"TotalRecordCount":3})");
    auto dates=cat->library_page(ref,0,60);CHECK(dates&&dates->items.size()==3&&dates->items[0].added_at==1735776000&&dates->items[0].last_viewed_at==1735776001&&dates->items[1].added_at==0&&dates->items[2].added_at==0,"portable Emby UTC timestamps and invalid dates");
    t.http.on("GET","/Items/Filters",200,R"({"Genres":["Comedy","Drama"],"OfficialRatings":["PG-13"]})");
    auto choices=emby::filter_choices(*cat,ref,"genre");CHECK(choices&&choices->size()==2&&choices->front().first=="Comedy","Emby filter choices use the server filter response");
    t.http.on("GET","/Playlists/list/Items",200,R"({"Items":[{"Id":"101","Type":"Movie","PlaylistItemId":"a"},{"Id":"101","Type":"Movie","PlaylistItemId":"b"}],"TotalRecordCount":2})");
    auto playlist=emby::browse(*cat,emby::Browse::PlaylistItems,"list");CHECK(playlist&&playlist->size()==2&&playlist->front().rating_key==playlist->back().rating_key,"Emby playlist preserves repeated media at separate positions");
    // API failures must not look like a successful empty library or leak Plex access.
    t.http.on("GET","ParentId=1&",200,R"({"Items":[],"TotalRecordCount":3})");CHECK(!cat->library_page(ref,0,60),"incomplete page fails explicitly");
    t.http.on("GET","/emby/Users/emby-user/Items/101",200,R"({"Id":"999","Type":"Movie"})");CHECK(!cat->item({s.scope(),provider::Resource::Item,"101"}),"metadata ID mismatch rejected");
    Rig mixed;emby_fixture(mixed);emby_library_fixture(mixed);mixed.sign_in();auto& mc=mixed.app->context();mc.emby_profiles.put(s);mc.emby_profiles.links[emby::plex_profile_key(mc.auth,mc.auth.profile_uuid)]=s.scope().key();CHECK(mc.bind_emby(s),"matched profile binds catalog");mixed.http.on("GET","/library/sections/1/all",200,R"({"MediaContainer":{"size":2,"totalSize":2,"Metadata":[{"ratingKey":"101","type":"movie","title":"Alpha","Guid":[{"id":"imdb://tt123"}]},{"ratingKey":"102","type":"movie","title":"Beta"}]}})");
    mixed.http.on("GET","ParentId=1&",200,R"({"Items":[{"Id":"101","Type":"Movie","Name":"Emby Alpha","ProviderIds":{"Imdb":"tt123"}},{"Id":"102","Type":"Movie","Name":"Only Emby","ProviderIds":{"Tmdb":"995"}}],"TotalRecordCount":2})");
    mixed.http.on("GET","/library/metadata/101",200,kMetaStreams);
    mixed.http.on("GET","/emby/Users/emby-user/Items/101",200,R"({"Id":"101","Type":"Movie","Name":"Emby Alpha","MediaSources":[{"Id":"movie-source","Protocol":"File","DefaultAudioStreamIndex":2,"MediaStreams":[{"Type":"Video","Width":3840,"Height":2160},{"Type":"Audio","Index":1,"Codec":"aac","Channels":2},{"Type":"Audio","Index":2,"Codec":"truehd","Channels":8}]}]})");
    mixed.http.on("GET","/library/sections/watchlist/all",200,R"({"MediaContainer":{"totalSize":1,"Metadata":[{"ratingKey":"cloud-saved","type":"movie","title":"Plex saved"}]}})");
    mixed.http.on("GET","IsFavorite=true",200,R"({"Items":[{"Id":"fav-saved","Type":"Movie","Name":"Emby saved","UserData":{"IsFavorite":true}}],"TotalRecordCount":1})");
    open_home_destination(mixed,"Watchlist");CHECK(mixed.shows("Plex saved")&&mixed.shows("Emby saved"),"shared Watchlist contains both providers without treating cloud IDs as local ones");mixed.key(Key::Back);mixed.tick();
    mc.settings.show_playlists=true;mc.settings.show_collections=true;
    mixed.http.on("GET","/playlists?",200,R"({"MediaContainer":{"totalSize":1,"Metadata":[{"ratingKey":"plex-list","type":"playlist","playlistType":"video","title":"Plex queue"}]}})");
    mixed.http.on("GET","IncludeItemTypes=Playlist",200,R"({"Items":[{"Id":"emby-list","Type":"Playlist","MediaType":"Video","Name":"Emby queue"}],"TotalRecordCount":1})");
    mixed.http.on("GET","/library/sections/1/collections",200,R"({"MediaContainer":{"totalSize":1,"Metadata":[{"ratingKey":"plex-set","type":"collection","title":"Plex set"}]}})");
    mixed.http.on("GET","/library/sections/2/collections",200,R"({"MediaContainer":{"totalSize":0,"Metadata":[]}})");
    mixed.http.on("GET","IncludeItemTypes=BoxSet",200,R"({"Items":[{"Id":"emby-set","Type":"BoxSet","Name":"Emby set"}],"TotalRecordCount":1})");
    open_home_destination(mixed,"Playlists");CHECK(mixed.shows("Plex queue")&&mixed.shows("Emby queue"),"shared playlists include both providers");mixed.key(Key::Back);mixed.tick();
    open_home_destination(mixed,"Collections");CHECK(mixed.shows("Plex set")&&mixed.shows("Emby set"),"shared collections include both providers");mixed.key(Key::Back);mixed.tick();
    mc.settings.show_playlists=false;mc.settings.show_collections=false;
    open_home_destination(mixed,"Movies");CHECK(mixed.shows("Alpha")&&mixed.shows("Beta")&&mixed.shows("Only Emby")&&!mixed.shows("Emby Alpha"),"merged grid keeps Plex metadata and distinct scoped local IDs");
    const auto negotiations=mixed.http.count("/PlaybackInfo");
    mixed.key(Key::Ok);mixed.tick();mixed.key(Key::Ok);mixed.tick();CHECK(mixed.shows("Play from")&&mixed.shows_part("Plex")&&mixed.shows_part("Emby"),"Ask offers both playback sources");
    CHECK(mixed.shows_part("Plex · 1080p · HEVC · E-AC3 6 ch")&&mixed.shows_part("Emby · 4K · Dolby TrueHD 8 ch"),"Ask shows actual resolution and default audio codec for both sources");
    CHECK(mixed.http.count("/PlaybackInfo")==negotiations&&mixed.player.loads==0,"source picker reads metadata without negotiating or starting playback");
    mixed.http.on("GET","/emby/Users/emby-user/Items/101",200,R"({"Id":"101","Type":"Movie","Name":"Emby Alpha","RunTimeTicks":72000000000,"UserData":{"PlaybackPositionTicks":3100000000}})");
    mixed.key(Key::Down);mixed.key(Key::Ok);mixed.tick();CHECK(mixed.player.loads==1&&mixed.player.last_url.starts_with(s.endpoint+"/Videos/101/")&&mixed.player.position_ms()==310000,"choosing Emby uses Emby resume, not Plex");mixed.key(Key::Back);mixed.tick();
    mc.settings.shared_content_preference=2;mc.save_settings();CHECK(mixed.app->context().stored_settings().shared_content_preference==2,"source preference persists");mixed.key(Key::Ok);mixed.tick();CHECK(mixed.player.loads==2&&mixed.player.last_url.starts_with(s.endpoint+"/Videos/101/"),"Emby preference selects Emby");mixed.key(Key::Back);mixed.tick();
    mc.settings.quality=1;const int before=mixed.player.loads;mixed.key(Key::Ok);mixed.tick();CHECK(mixed.player.loads==before&&mixed.shows_part("No compatible Emby stream"),"unavailable transcoding does not silently play another source or ignore quality");mixed.key(Key::Back);mixed.tick();mc.settings.quality=0;
    mc.settings.shared_content_preference=1;mixed.key(Key::Ok);mixed.tick();CHECK(dynamic_cast<screens::PlayerScreen*>(mixed.app->top()),"Plex preference starts regular Plex player");
    mc.providers.disconnect(provider::Kind::Emby);
    CHECK(!mc.catalog(provider::Kind::Emby),"unmatched profile has no Emby connection");
}
void test_emby_stream_controls(){
    Rig t;emby_fixture(t);emby_library_fixture(t);auto& c=t.app->context();
    const auto session=emby::Session{"https://emby.example.com/emby","emby-srv","Emby test","emby-user","Viewer","emby-token"};
    c.emby_profiles.put(session,true);c.emby_profiles.standalone_selected=session.scope().key();c.emby_profiles.save(t.storage);
    t.app->start();for(int i=0;i<5;++i)t.tick();
    auto cat=c.catalog(provider::Kind::Emby);CHECK(bool(cat),"Emby stream test has active profile");if(!cat)return;
    provider::Ref ref{session.scope(),provider::Resource::Item,"101"};
    t.http.on("GET","/emby/Items/101/PlaybackInfo",200,R"({"PlaySessionId":"stream-test","MediaSources":[{"Id":"movie-source","Protocol":"File","Container":"mkv","SupportsDirectPlay":true,"SupportsDirectStream":true,"SupportsTranscoding":true,"RunTimeTicks":72000000000,"DefaultAudioStreamIndex":1,"Chapters":[{"MarkerType":"IntroStart","StartPositionTicks":50000000},{"MarkerType":"IntroEnd","StartPositionTicks":300000000}],"MediaStreams":[{"Index":1,"Type":"Audio","Codec":"aac","DisplayTitle":"English audio"},{"Index":4,"Type":"Audio","Codec":"ac3","DisplayTitle":"Romanian audio"},{"Index":6,"Type":"Subtitle","Codec":"srt","DisplayTitle":"English subtitles"},{"Index":8,"Type":"Subtitle","Codec":"pgs","DisplayTitle":"Bitmap subtitles"},{"Index":9,"Type":"Subtitle","Codec":"srt","IsExternal":true,"IsTextSubtitleStream":true,"DisplayTitle":"External subtitles"}]}]})");
    t.http.on("DELETE","/Videos/ActiveEncodings",204,"");
    emby::PlaybackOptions opt;opt.native=true;
    auto direct=emby::prepare_playback(*cat,ref,true,opt);
    CHECK(direct&&!direct->source.hls&&direct->source.start_ms==120000&&direct->source.preferred_audio_index==1&&direct->source.preferred_subtitle_index==-2,"original Emby file uses resume and explicit default track indexes");
    CHECK(direct&&direct->item.markers.size()==1&&direct->item.markers.front().start_ms==5000&&direct->item.markers.front().end_ms==30000,"Emby reads source-relative intro markers in milliseconds");
    t.http.on("GET","/emby/Users/emby-user/Items/101",200,R"({"Id":"101","Type":"Movie","RunTimeTicks":72000000000,"UserData":{"PlaybackPositionTicks":1200000000},"Chapters":[{"MarkerType":"IntroStart","StartPositionTicks":0},{"MarkerType":"IntroEnd","StartPositionTicks":10000000},{"MarkerType":"IntroEnd","StartPositionTicks":20000000},{"MarkerType":"CommercialsEnd","StartPositionTicks":30000000},{"MarkerType":"CommercialsStart","StartPositionTicks":40000000},{"MarkerType":"CommercialsEnd","StartPositionTicks":50000000},{"MarkerType":"CommercialsStart","StartPositionTicks":60000000},{"MarkerType":"CreditsEnd","StartPositionTicks":70000000},{"MarkerType":"CreditsStart","StartPositionTicks":80000000},{"MarkerType":"CreditsEnd","StartPositionTicks":90000000},{"MarkerType":"CreditsStart","StartPositionTicks":71000000000}]})");
    const auto marked=cat->item(ref);
    using MarkerKind=provider::PlaybackMarker::Kind;
    CHECK(marked&&marked->markers.size()==4,"Emby ignores unmatched ends and incomplete commercials without duplicating consumed starts");
    if(marked&&marked->markers.size()==4){
        const auto& m=marked->markers;
        CHECK(m[0].kind==MarkerKind::Intro&&m[0].start_ms==0&&m[0].end_ms==1000&&!m[0].final,"Emby retains zero-position intro start");
        CHECK(m[1].kind==MarkerKind::Commercial&&m[1].start_ms==4000&&m[1].end_ms==5000&&!m[1].final,"Emby retains paired commercial");
        CHECK(m[2].kind==MarkerKind::Credits&&m[2].start_ms==8000&&m[2].end_ms==9000&&!m[2].final,"Emby paired non-final credits stay non-final");
        CHECK(m[3].kind==MarkerKind::Credits&&m[3].start_ms==7100000&&m[3].end_ms==7200000&&m[3].final,"Emby unpaired final credits extend to duration");
    }
    t.http.on("GET","/emby/Users/emby-user/Items/101",200,R"({"Id":"101","Type":"Movie","RunTimeTicks":72000000000,"UserData":{"PlaybackPositionTicks":1200000000},"Chapters":[{"MarkerType":"CreditsStart","StartPositionTicks":72000000000}]})");
    const auto at_end=cat->item(ref);
    CHECK(at_end&&at_end->markers.empty(),"Emby credits starting at duration do not produce a zero-length marker");
    t.http.on("GET","/emby/Users/emby-user/Items/101",200,R"({"Id":"101","Type":"Movie","Name":"Emby Alpha","Overview":"Movie synopsis","ImageTags":{"Primary":"abc"},"BackdropImageTags":["b"],"Genres":["Drama"],"People":[{"Name":"Actor A","Type":"Actor","Id":"actor1"}],"RunTimeTicks":72000000000,"UserData":{"PlaybackPositionTicks":1200000000}})");
    CHECK(emby::remote_socket_url(*cat).starts_with("wss://emby.example.com/embywebsocket?")&&emby::command_integer(util::Json::string("12345"))==12345&&!emby::command_integer(util::Json::string("12x")),"Emby remote endpoint remains scoped and command numbers are strict");
    t.http.on("GET","/Videos/101/movie-source/Subtitles/9/Stream.srt",200,"1\n00:02:00,000 --> 00:02:02,000\nExternal cue\n\n");
    opt.media_source_id="movie-source";opt.subtitle_index=9;opt.transcode=false;
    auto external=emby::prepare_playback(*cat,ref,true,opt);
    CHECK(external&&!external->source.hls&&external->source.preferred_subtitle_index==-2&&external->external_cues.size()==1&&external->external_cues[0].start==120000,"Emby authenticated external text stays local without transcoding");
    opt.media_source_id="missing-source";CHECK(!emby::prepare_playback(*cat,ref,true,opt),"Emby refuses missing explicit source rather than switching versions");
    opt.media_source_id.clear();opt.transcode=true;
    opt.audio_index=4;opt.subtitle_index=6;
    auto text=emby::prepare_playback(*cat,ref,true,opt);
    CHECK(text&&!text->source.hls&&text->source.preferred_audio_index==4&&text->source.preferred_subtitle_index==6,"embedded native text track can stay local");
    opt.subtitle_index=8;
    auto bitmap=emby::prepare_playback(*cat,ref,true,opt);
    CHECK(bitmap&&bitmap->source.hls&&bitmap->offset_ms==120000&&bitmap->source.start_ms==0&&bitmap->source.url.find("SubtitleMethod=Encode")!=std::string::npos&&bitmap->source.url.find("SubtitleStreamIndex=8")!=std::string::npos,"native bitmap subtitles request server rendering");
    opt.transcode=false;CHECK(!emby::prepare_playback(*cat,ref,true,opt),"server rendering respects transcoding permission");
    opt.transcode=true;opt.subtitle_index=-2;opt.quality_kbps=4000;opt.max_width=1280;opt.max_height=720;opt.position_ms=170000;
    auto hls=emby::prepare_playback(*cat,ref,true,opt);
    CHECK(hls&&hls->source.hls&&hls->offset_ms==170000&&hls->source.url.find("StartTimeTicks=1700000000")!=std::string::npos&&hls->source.url.find("AudioStreamIndex=4")!=std::string::npos&&hls->source.url.find("MaxWidth=1280")!=std::string::npos&&hls->source.url.find("EnableAutoStreamCopy=false")!=std::string::npos,"quality limit and selected audio go to HLS with exact offset");
    opt.quality_kbps=0;opt.force_hls=true;opt.max_width=opt.max_height=0;
    auto remux=emby::prepare_playback(*cat,ref,true,opt);
    CHECK(remux&&remux->source.hls&&remux->remux_requested&&remux->source.url.find("EnableAutoStreamCopy=true")!=std::string::npos,"original-quality HLS can request compatible stream copy");
    opt.audio_index=33;CHECK(!emby::prepare_playback(*cat,ref,true,opt),"unknown track index is rejected rather than substituted");
    // Explicitly rejected original playback must not be sent as Static=true.
    t.http.on("GET","/emby/Items/202/PlaybackInfo",200,R"({"PlaySessionId":"stream-remux","MediaSources":[{"Id":"remux-source","Protocol":"File","Container":"mkv","SupportsDirectPlay":false,"SupportsDirectStream":true,"SupportsTranscoding":false}]})");
    const provider::Ref remux_ref{session.scope(),provider::Resource::Item,"202"};emby::PlaybackOptions copy_opt;
    auto copy_only=emby::prepare_playback(*cat,remux_ref,false,copy_opt);
    CHECK(copy_only&&copy_only->source.hls&&copy_only->remux_requested,"explicit Direct Play rejection uses eligible server remux");
    copy_opt.direct_stream=false;CHECK(!emby::prepare_playback(*cat,remux_ref,false,copy_opt),"copy-only source respects Direct Stream permission");
    copy_opt.direct_stream=true;copy_opt.force_encode=true;CHECK(!emby::prepare_playback(*cat,remux_ref,false,copy_opt),"forced encoding does not silently request copy-only stream");

    using Clock=app::SleepTimer::Clock;Clock::time_point now{};c.sleep_now=[&]{return now;};
    c.settings.allow_sleep_timer=true;c.settings.quality=0;
    c.nav.push(screens::emby_player(c,ref,true));t.tick();t.tick();
    CHECK(t.player.state()==webzy::PlaybackState::Playing&&t.shows("Direct Play")&&t.shows("PLAYING"),"Emby uses shared playback header and mode label");
    t.key(Key::Green);CHECK(t.shows("Playback information")&&!t.shows("Live statistics")&&t.player.statistics_queries==0,"Emby ordinary Info remains with advanced statistics Off");t.key(Key::Back);
    c.settings.advanced_playback_statistics=true;
    t.player.statistics.buffered_seconds=12.5;t.player.statistics.decoder_dropped_frames=2;
    t.key(Key::Green);CHECK(t.shows("Live statistics")&&t.shows("12.5 s (est.)")&&t.shows("Decoder drops"),"Emby uses the shared diagnostics panel");
    t.key(Key::Back);CHECK(!t.shows("Live statistics")&&t.player.state()==webzy::PlaybackState::Playing,"Emby Back dismisses Info without closing the stream");
    t.key(Key::Down);for(int i=0;i<4;++i)t.key(Key::Right);
    CHECK(t.shows("Sleep timer"),"Emby timer follows Quality in the shared action row");t.key(Key::Ok);
    CHECK(t.shows_part("End of current movie or episode")&&t.shows_part("15 minutes"),"Emby uses the shared sleep menu");t.key(Key::Down);t.key(Key::Ok);
    CHECK(c.sleep_timer.choice()==15&&t.shows("Sleep timer · 15:00"),"Emby arms and displays timer");
    t.key(Key::Yellow);CHECK(t.shows_part("80 Mbps (4K)")&&t.shows_part("Romanian audio")&&t.shows_part("Subtitle appearance"),"Emby options share quality, audio and subtitle UI");t.key(Key::Down);t.key(Key::Ok);t.tick();
    CHECK(t.player.last_url.find("MaxWidth=3840")!=std::string::npos&&t.player.last_url.find("MaxHeight=2160")!=std::string::npos&&(t.player.last_url.find("VideoBitRate=79808000")!=std::string::npos||t.player.last_url.find("VideoBitRate=79616000")!=std::string::npos),"Emby applies 80 Mbps 4K limit, reserving audio bitrate");
    CHECK(t.player.last_url.find("/master.m3u8?")!=std::string::npos&&t.player.last_url.find("StartTimeTicks=1200000000")!=std::string::npos&&c.sleep_timer.choice()==15,"quality change preserves Emby position and timer");
    t.key(Key::Up);t.app->on_key_down(Key::Right,false);CHECK(t.player.seek_calls==0&&t.shows("SEEK PREVIEW"),"HLS seeks preview before release");t.app->on_key_up(Key::Right);t.tick();
    CHECK(t.player.last_url.find("StartTimeTicks=1500000000")!=std::string::npos&&t.http.count("/Videos/ActiveEncodings")==1&&c.sleep_timer.choice()==15,"HLS seek replaces stream at released offset and retires prior encoding");
    t.key(Key::Yellow);t.key(Key::Right);t.key(Key::Down);t.key(Key::Ok);t.tick();
    CHECK(t.player.last_url.find("AudioStreamIndex=4")!=std::string::npos&&t.player.last_url.find("StartTimeTicks=1500000000")!=std::string::npos,"Emby audio selection preserves HLS offset");
    t.key(Key::Yellow);t.key(Key::Right);t.key(Key::Right);t.key(Key::Down);t.key(Key::Down);t.key(Key::Down);t.key(Key::Ok);t.tick();
    CHECK(t.player.last_url.find("SubtitleStreamIndex=6")!=std::string::npos&&t.player.last_url.find("SubtitleMethod=Encode")!=std::string::npos,"Emby HLS subtitle selection requests burn-in");
    auto pause=util::parse_json(R"({"MessageType":"Playstate","Data":{"Command":"Pause"}})");
    CHECK(pause&&t.app->top()->emby_remote(*pause)&&t.player.state()==webzy::PlaybackState::Paused,"Emby remote pause uses the existing player after stream changes");
    now+=std::chrono::minutes(15)-std::chrono::seconds(1);t.tick();CHECK(t.shows("Sleep timer · 0:01"),"timer counts down during Emby pause");
    const auto cleanup=t.http.count("/Videos/ActiveEncodings");int standby=0;
    c.request_tv_power_off=[&]{++standby;CHECK(t.player.state()==webzy::PlaybackState::Idle&&t.http.count("/Videos/ActiveEncodings")==cleanup+1,"Emby standby happens after exact encoding cleanup");return util::Result<bool>::ok(true);};
    c.sleep_timer.set_turn_off_tv(true);now+=std::chrono::seconds(1);for(int i=0;i<6;++i)t.tick();
    CHECK(standby==1&&!c.sleep_timer.active()&&t.player.state()==webzy::PlaybackState::Idle,"Emby sleep expiry stops playback and requests standby once");
    for(const auto& req:t.http.log)if(req.url.find("/Videos/ActiveEncodings")!=std::string::npos)CHECK(req.method=="DELETE"&&req.url.find("PlaySessionId=")!=std::string::npos&&FakeHttp::header(req,"X-Emby-Token")==session.token&&!req.follow_redirects,"Emby encoding cleanup is authenticated and session-scoped");
    c.settings.allow_sleep_timer=false;c.settings.quality=0;c.nav.push(screens::emby_player(c,ref,true));t.tick();t.tick();t.key(Key::Down);for(int i=0;i<4;++i)t.key(Key::Right);CHECK(t.shows("Info")&&!t.shows("Sleep timer"),"disabled timer remains hidden in Emby");
    t.key(Key::Yellow);t.key(Key::Right);t.key(Key::Right);t.key(Key::Up);t.key(Key::Up);t.key(Key::Ok);CHECK(t.shows("Subtitle timing"),"Emby uses shared subtitle timing panel");t.key(Key::Ok);CHECK(t.player.last_subtitle_delay==-250,"local subtitle timing uses same 250ms step");t.key(Key::Back);
    t.key(Key::Yellow);t.key(Key::Right);t.key(Key::Right);t.key(Key::Up);t.key(Key::Ok);CHECK(t.shows("Subtitle appearance"),"Emby opens shared subtitle appearance panel");t.key(Key::Right);CHECK(t.player.appearance_size==125&&t.app->context().stored_settings().subtitle_size==125,"Emby subtitle style updates engine and settings");t.key(Key::Back);t.key(Key::Back);
}
void test_emby_standalone_playback_settings(){
    Rig t;emby_fixture(t);emby_library_fixture(t);auto& c=t.app->context();
    const emby::Session session{"https://emby.example.com/emby","emby-srv","Emby test","emby-user","Viewer","emby-token"};
    c.emby_profiles.put(session,true);c.emby_profiles.standalone_selected=session.scope().key();c.emby_profiles.save(t.storage);
    t.app->start();for(int i=0;i<5;++i)t.tick();
    CHECK(c.catalog(provider::Kind::Emby)&&!c.catalog()&&!c.server,"standalone Emby playback has no Plex server");
    if(!c.catalog(provider::Kind::Emby))return;
    const provider::Ref ref{session.scope(),provider::Resource::Item,"101"};
    t.http.on("GET","/emby/Items/101/PlaybackInfo",200,R"({"PlaySessionId":"standalone","MediaSources":[{"Id":"movie-source","Protocol":"File","Container":"mkv","SupportsDirectPlay":true,"SupportsDirectStream":true,"SupportsTranscoding":true,"RunTimeTicks":72000000000}]})");
    t.http.on("DELETE","/Videos/ActiveEncodings",204,"");
    auto verify_em = [&](size_t first){
        for(size_t i=first;i<t.http.log.size();++i)CHECK(t.http.log[i].url.starts_with(session.endpoint+"/"),"standalone playback makes only Emby requests");
    };
    for(int quality=0;quality<int(app::quality_options().size());++quality)for(int mask=0;mask<8;++mask){
        c.settings.quality=quality;c.settings.allow_direct_play=(mask&1)!=0;c.settings.allow_direct_stream=(mask&2)!=0;c.settings.allow_server_transcoding=(mask&4)!=0;
        const bool direct=quality==0&&c.settings.allow_direct_play;
        const bool playable=direct||c.settings.allow_server_transcoding;
        const auto first=t.http.log.size();const int loads=t.player.loads;
        c.nav.push(screens::emby_player(c,ref,true));for(int i=0;i<3;++i)t.tick();
        CHECK(t.player.loads==loads+(playable?1:0),"Emby-only quality and delivery permissions respected");
        if(playable){CHECK(t.player.state()==webzy::PlaybackState::Playing&&t.player.last_url.starts_with(session.endpoint+"/Videos/101/"),"Emby-only playback remains on Emby");CHECK((t.player.last_url.find("Static=true")!=std::string::npos)==direct,"Emby-only selects correct delivery mode");}
        else CHECK(t.shows_part("No compatible")&&t.player.state()==webzy::PlaybackState::Idle,"incompatible settings give Emby error without fallback");
        c.nav.pop();t.tick();t.tick();verify_em(first);
    }
    c.settings.quality=0;c.settings.allow_direct_play=true;c.settings.allow_direct_stream=true;c.settings.allow_server_transcoding=true;
    auto first=t.http.log.size();int loads=t.player.loads;t.player.reject_next_original=true;
    c.nav.push(screens::emby_player(c,ref,true));for(int i=0;i<5;++i)t.tick();
    CHECK(t.player.loads==loads+2&&t.player.state()==webzy::PlaybackState::Playing&&t.player.last_url.starts_with(session.endpoint+"/Videos/101/master.m3u8?")&&t.player.last_url.find("EnableAutoStreamCopy=true")!=std::string::npos,"failed original retries only on Emby with permitted stream copy");
    c.nav.pop();t.tick();t.tick();verify_em(first);
    t.http.on("GET","/emby/Items/101/PlaybackInfo",500,"unavailable");first=t.http.log.size();loads=t.player.loads;
    c.nav.push(screens::emby_player(c,ref,true));for(int i=0;i<3;++i)t.tick();
    CHECK(t.player.loads==loads&&t.shows("Playback failed"),"failed Emby negotiation does not launch a different provider");
    c.nav.pop();t.tick();verify_em(first);
}
void test_emby_network_recovery(){
    Rig t;emby_fixture(t);emby_library_fixture(t);auto& c=t.app->context();
    const emby::Session session{"https://emby.example.com/emby","emby-srv","Emby test","emby-user","Viewer","emby-token"};
    c.emby_profiles.put(session,true);c.emby_profiles.standalone_selected=session.scope().key();c.emby_profiles.save(t.storage);
    t.http.on("POST","/Sessions/Playing",204,"");t.app->start();for(int i=0;i<5;++i)t.tick();
    if(!c.catalog(provider::Kind::Emby)){CHECK(false,"Emby recovery catalog");return;}
    const provider::Ref ref{session.scope(),provider::Resource::Item,"101"};
    c.nav.push(screens::emby_player(c,ref,true));for(int i=0;i<5;++i)t.tick();
    t.tick(3000);t.player.pause();t.tick();const auto at=t.player.position_ms();const auto loads=t.player.loads;
    const auto first=t.http.log.size();t.player.transport_failure=true;t.player.interrupted_paused=true;t.player.interrupted=true;
    for(int i=0;i<8;++i)t.tick();
    CHECK(t.player.loads==loads+1&&t.player.state()==webzy::PlaybackState::Paused&&t.player.position_ms()==at&&t.player.last_url.find("Static=true")!=std::string::npos,"Emby transport recovery retains original-file route, confirmed position and pause");
    for(size_t i=first;i<t.http.log.size();++i)CHECK(t.http.log[i].url.starts_with(session.endpoint+"/"),"Emby recovery stays on selected server");
    t.player.interrupted=true;for(int i=0;i<5;++i)t.tick();
    CHECK(t.player.loads==loads+1&&t.player.state()==webzy::PlaybackState::Idle,"Emby network recovery is bounded");
}

void test_emby_lifecycle_chapters(){
    Rig t;emby_fixture(t);emby_library_fixture(t);auto& c=t.app->context();
    const emby::Session session{"https://emby.example.com/emby","emby-srv","Emby test","emby-user","Viewer","emby-token"};
    c.emby_profiles.put(session,true);c.emby_profiles.standalone_selected=session.scope().key();c.emby_profiles.save(t.storage);
    t.http.on("POST","/Sessions/Playing",204,"");
    t.http.on("GET","/emby/Users/emby-user/Items/101",200,R"({"Id":"101","Type":"Movie","Name":"Emby Alpha","RunTimeTicks":72000000000,"UserData":{"PlaybackPositionTicks":1200000000},"Chapters":[{"Name":"Opening","StartPositionTicks":0,"ImageTag":"c0"},{"Name":"Journey","StartPositionTicks":2000000000,"ImageTag":"c1"},{"Name":"Arrival","StartPositionTicks":3000000000,"ImageTag":"c2"},{"Name":"Intro marker","MarkerType":"IntroStart","StartPositionTicks":300000000}]})");
    t.http.on("GET","/Videos/101/index.bif",200,test_bif({0,20,40,120,150,200,300}));
    t.http.on("POST","/PlayedItems/101",200,"{}");t.http.on("DELETE","/PlayedItems/101",204,"");
    t.app->start();for(int i=0;i<5;++i)t.tick();auto cat=c.catalog(provider::Kind::Emby);if(!cat){CHECK(false,"Emby lifecycle catalog");return;}
    const provider::Ref ref{session.scope(),provider::Resource::Item,"101"};
    CHECK(emby::set_watched(*cat,ref,true)&&emby::set_watched(*cat,ref,false),"Emby watched mutations use selected account");
    auto foreign=ref;foreign.scope.user="guest";CHECK(!emby::set_watched(*cat,foreign,true),"foreign watched mutation rejected");
    c.nav.push(screens::emby_player(c,ref,true));for(int i=0;i<3;++i)t.tick();
    auto reports=[&](const std::string& path){std::vector<util::Json> out;for(const auto& req:t.http.log)if(req.url.ends_with(path)){auto j=util::parse_json(req.body);if(j)out.push_back(*j);CHECK(req.method=="POST"&&FakeHttp::header(req,"X-Emby-Token")==session.token&&!req.follow_redirects,"scoped lifecycle request");}return out;};
    auto starts=reports("/Sessions/Playing");CHECK(starts.size()==1&&starts[0].get("PositionTicks").as_int()==1200000000&&starts[0].get("PlaySessionId").as_string()=="play-movie","Emby start uses actual resume and session identity");
    c.now_epoch=[] {return int64_t(1700000000);};
    t.frame();CHECK(t.r.last_text_box(ui::wall_clock_text(1700000000,24)).y==48,"Emby VOD uses the same upper-right clock");
    c.settings.clock_format=0;t.frame();CHECK(!t.r.has(ui::wall_clock_text(1700000000,24)),"Emby clock respects Off");c.settings.clock_format=24;
    t.tick(10000);auto progress=reports("/Sessions/Playing/Progress");CHECK(!progress.empty()&&progress.back().get("PositionTicks").as_int()==1300000000,"Emby heartbeat reports elapsed position");
    t.key(Key::PlayPause);progress=reports("/Sessions/Playing/Progress");CHECK(!progress.empty()&&progress.back().get("IsPaused").as_bool(),"Emby pause reported immediately");
    t.key(Key::Up);t.app->on_key_down(Key::Right,false);for(int i=0;i<4;++i){t.frame();t.tick();}t.frame();
    CHECK(t.player.seek_calls==0&&t.http.count("/Videos/101/index.bif")==1,"Emby preview fetched once without seeking");
    for(const auto& req:t.http.log)if(req.url.find("/index.bif")!=std::string::npos)CHECK(req.url.find("Width=320")!=std::string::npos&&FakeHttp::header(req,"X-Emby-Token")==session.token&&!req.follow_redirects,"authenticated bounded Emby BIF");
    t.app->on_key_up(Key::Right);t.tick();CHECK(t.player.seek_calls==1,"Emby seek commits on release");
    t.key(Key::Down);t.key(Key::Down);CHECK(t.shows("Journey")&&!t.shows("Intro marker"),"Emby chapter shelf excludes nonchapter markers");
    t.key(Key::Right);t.key(Key::Ok);CHECK(t.player.position_ms()==200000,"Emby chapter seeks to actual timestamp");
    auto last=t.player.position_ms();c.nav.pop();t.tick();auto stops=reports("/Sessions/Playing/Stopped");CHECK(stops.size()==1&&stops[0].get("PositionTicks").as_int()==last*10000&&stops[0].get("ItemId").as_string()=="101","Emby stop reports final confirmed position once");
    t.http.on("GET","ParentId=200&Recursive=true",200,R"({"Items":[{"Id":"203","Type":"Episode","Name":"Next season","IndexNumber":1,"ParentIndexNumber":2,"SeriesId":"200","SeriesName":"Emby Show"},{"Id":"202","Type":"Episode","Name":"Pilot","IndexNumber":1,"ParentIndexNumber":1,"SeriesId":"200","SeriesName":"Emby Show"}],"TotalRecordCount":2})");
    t.http.on("GET","/emby/Users/emby-user/Items/203",200,R"({"Id":"203","Type":"Episode","Name":"Next season","IndexNumber":1,"ParentIndexNumber":2,"SeriesId":"200","SeriesName":"Emby Show"})");
    t.http.on("GET","/emby/Items/203/PlaybackInfo",200,R"({"PlaySessionId":"play-next","MediaSources":[{"Id":"next-source","Protocol":"File","Container":"mp4","SupportsDirectPlay":true,"RunTimeTicks":60000000000}]})");
    c.settings.autoplay_next=true;c.settings.autoplay_countdown=5;c.nav.push(screens::emby_player(c,{session.scope(),provider::Resource::Item,"202"},false));for(int i=0;i<4;++i)t.tick();
    t.tick(6000000);CHECK(t.shows("UP NEXT")&&t.shows("Next season"),"Emby autoplay advances across seasons");t.key(Key::Ok);for(int i=0;i<3;++i)t.tick();
    CHECK(t.player.last_url.find("/Videos/203/")!=std::string::npos&&t.player.position_ms()==0,"Emby next episode starts from zero without Plex");
    c.nav.pop();t.tick();
    size_t stop_at=0,start_at=0;for(size_t i=0;i<t.http.log.size();++i){const auto& req=t.http.log[i];if(req.url.ends_with("/Sessions/Playing/Stopped")&&req.body.find("play-episode")!=std::string::npos)stop_at=i;if(req.url.ends_with("/Sessions/Playing")&&req.body.find("play-next")!=std::string::npos)start_at=i;}
    CHECK(stop_at>0&&start_at>stop_at,"outgoing Emby stop precedes next session start");
}
void test_unified_provider_home_search(){
    const auto s=emby::Session{"https://emby.example.com/emby","emby-srv","Emby test","emby-user","Viewer","emby-token"};
    auto fixture=[](Rig& t){
        emby_fixture(t);emby_library_fixture(t);
        t.http.on("GET","Items/Latest?IncludeItemTypes=Movie",200,R"([{"Id":"recent-e","Type":"Movie","Name":"Emby Recent","ProviderIds":{"Imdb":"tt222"}},{"Id":"recent-only","Type":"Movie","Name":"New Emby Movie"}])");
        t.http.on("GET","Items/Latest?IncludeItemTypes=Episode",200,R"([{"Id":"200","Type":"Series","Name":"Emby Show"}])");
        t.http.on("GET","Filters=IsResumable",200,R"({"Items":[{"Id":"shared-e","Type":"Movie","Name":"Emby Alpha","ProviderIds":{"Imdb":"tt123"},"RunTimeTicks":60000000000,"UserData":{"PlaybackPositionTicks":1200000000,"LastPlayedDate":"2025-01-02T00:00:00Z"}},{"Id":"101","Type":"Movie","Name":"Only Emby Resume","UserData":{"PlaybackPositionTicks":500000000}}],"TotalRecordCount":2})");
        t.http.on("GET","SearchTerm=alp",200,R"({"Items":[{"Id":"shared-e","Type":"Movie","Name":"Emby Alpha","ProviderIds":{"Imdb":"tt123"}},{"Id":"101","Type":"Movie","Name":"Only Emby Result","ProviderIds":{"Tmdb":"555"}}],"TotalRecordCount":2})");
        t.http.on("GET","/hubs?",200,R"({"MediaContainer":{"Hub":[{"title":"Continue Watching","hubIdentifier":"home.continue","Metadata":[{"ratingKey":"101","type":"movie","title":"Alpha","viewOffset":120000,"duration":6000000,"lastViewedAt":1736000000,"Guid":[{"id":"imdb://tt123"}]}]}]}})");
        t.http.on("GET","/hubs/promoted",200,R"({"MediaContainer":{"Hub":[{"title":"Recently Added Movies","hubIdentifier":"movie.recentlyadded","Metadata":[{"ratingKey":"103","type":"movie","title":"Plex Recent","Guid":[{"id":"imdb://tt222"}]}]}]}})");
        t.http.on("GET","/hubs/search",200,R"({"MediaContainer":{"Hub":[{"title":"Movies","hubIdentifier":"movie","Metadata":[{"ratingKey":"101","type":"movie","title":"Alpha","Guid":[{"id":"imdb://tt123"}]}]}]}})");
        t.http.on("GET","discover.provider.plex.tv/library/search",200,R"({"MediaContainer":{"SearchResults":[{"SearchResult":[{"Metadata":{"ratingKey":"cloud-alpha","type":"movie","title":"Cloud Alpha","Guid":[{"id":"imdb://tt123"}]}},{"Metadata":{"ratingKey":"cloud-emby","type":"movie","title":"Cloud Emby","Guid":[{"id":"tmdb://555"}]}},{"Metadata":{"ratingKey":"cloud-only","type":"movie","title":"Cloud Only"}}]}]}})");
    };
    Rig mixed;fixture(mixed);mixed.sign_in();auto& c=mixed.app->context();c.settings.home_rows=3;
    c.emby_profiles.put(s);c.emby_profiles.links[emby::plex_profile_key(c.auth,c.auth.profile_uuid)]=s.scope().key();CHECK(c.bind_emby(s),"bind Emby for unified home");
    for(int i=0;i<5;++i)mixed.tick();
    mixed.frame();
    CHECK(mixed.shows("Continue Watching")&&mixed.shows("Alpha")&&mixed.shows("Only Emby Resume")&&!mixed.shows("Emby Alpha"),"unified continue watching uses Plex primary and retains scoped ID collision");
    CHECK(mixed.shows("Recently Added Movies")&&mixed.shows("Plex Recent")&&mixed.shows("New Emby Movie")&&!mixed.shows("Emby Recent"),"unified recent movies merge shared external ID");
    CHECK(mixed.shows("Recently Added TV Shows")&&mixed.shows("Emby Show"),"grouped latest TV shelf");
    mixed.key(Key::Right);mixed.key(Key::Ok);mixed.tick();mixed.key(Key::Ok);mixed.tick();CHECK(mixed.shows("Play from"),"Home shared title offers source selection");
    mixed.key(Key::Back);mixed.key(Key::Back);mixed.tick();
    c.set_desktop_fullscreen=[](bool){return true;};c.settings.desktop_onscreen_keyboard=false;
    c.nav.push(std::make_unique<screens::SearchScreen>(c));mixed.tick();mixed.app->top()->on_text("alp");mixed.tick(700);mixed.tick();
    CHECK(mixed.shows("Alpha")&&mixed.shows("Only Emby Result")&&mixed.shows("Cloud Only")&&!mixed.shows("Emby Alpha")&&!mixed.shows("Cloud Alpha")&&!mixed.shows("Cloud Emby"),"search combines local providers and deduplicates Discover");
    mixed.key(Key::Ok);mixed.tick();mixed.key(Key::Ok);mixed.tick();CHECK(mixed.shows("Play from"),"search shared title offers source selection");
    mixed.key(Key::Back);mixed.key(Key::Back);mixed.tick();
    c.providers.disconnect(provider::Kind::Emby);mixed.frame();mixed.tick(700);mixed.tick();CHECK(!mixed.shows("Only Emby Result")&&mixed.shows("Alpha"),"disconnect clears Emby search results");
    mixed.key(Key::Back);mixed.tick();CHECK(!mixed.shows("Only Emby Resume")&&!mixed.shows("New Emby Movie"),"disconnect clears Emby home results");
    CHECK(c.bind_emby(s),"Restore Emby for pending Watchlist request");
    mixed.http.on("GET","IsFavorite=true",200,R"({"Items":[{"Id":"fav","Type":"Movie","Name":"Private Emby favorite"}],"TotalRecordCount":1})");
    mixed.http.on("GET","/library/sections/watchlist/all",200,R"({"MediaContainer":{"Metadata":[{"ratingKey":"mine","type":"movie","title":"Plex favorite"}]}})");
    c.nav.push(std::make_unique<screens::LibraryScreen>(c,plex::Library{"","Watchlist","movie"},screens::LibraryScreen::SharedGroup::Watchlist));
    mixed.tick();
    c.providers.disconnect(provider::Kind::Emby);
    for(int i=0;i<4;++i)mixed.tick();
    CHECK(mixed.http.count("IsFavorite=true")>0&&mixed.shows("Plex favorite")&&!mixed.shows("Private Emby favorite"),
          "Emby disconnect during Watchlist load keeps Plex available");
    mixed.key(Key::Back);
    Rig only;fixture(only);auto& ec=only.app->context();ec.settings.home_rows=3;ec.save_settings();ec.emby_profiles.put(s,true);ec.emby_profiles.standalone_selected=s.scope().key();ec.emby_profiles.save(only.storage);only.app->start();for(int i=0;i<8;++i)only.tick();
    CHECK(only.shows("Continue Watching")&&only.shows("Emby Alpha")&&only.shows("New Emby Movie")&&only.shows("Emby Show"),"Emby-only Home has real resume and latest shelves");
    open_home_destination(only,"Search");only.app->top()->on_text("alp");only.tick(700);only.tick();CHECK(only.shows("Emby Alpha")&&only.shows("Only Emby Result")&&!only.shows("Cloud Only")&&only.http.count("/hubs/search")==0,"Emby-only search without Plex");
    for(const auto& req:only.http.log)if(req.url.find("SearchTerm=alp")!=std::string::npos)CHECK(FakeHttp::header(req,"X-Emby-Token")=="emby-token"&&!req.follow_redirects&&req.https_only&&req.url.find("emby-token")==std::string::npos,"Emby search authenticated only in headers");
    mixed.http.fail("SearchTerm=alp");CHECK(c.bind_emby(s),"rebind Emby");c.nav.push(std::make_unique<screens::SearchScreen>(c));mixed.tick();mixed.app->top()->on_text("alp");mixed.tick(700);mixed.tick();CHECK(mixed.shows("Alpha")&&mixed.shows_part("Some sources unavailable"),"failed Emby search preserves Plex results");
}
void test_emby_keyboard_enter(){
    Rig t;auto& c=t.app->context();c.set_desktop_fullscreen=[](bool){return true;};
    c.settings.desktop_onscreen_keyboard=false; // initial setup still forces the virtual keyboard
    t.app->start();t.tick();t.key(Key::Ok);
    auto enter=[&](bool repeat=false){t.app->on_text_enter(repeat);t.tick();};
    auto editing=[&]{return t.app->top()->wants_text_input()&&t.shows("Done");};
    auto focus=[&](int x,int y){t.frame();t.app->on_pointer_move(x,y);};
    auto control=[&](int index){focus(430+index*178+20,755);enter();};
    CHECK(editing()&&t.shows("Shift"),"setup opens virtual keyboard even with desktop preference off");
    enter();t.key(Key::Down);enter();CHECK(editing()&&t.shows("1q"),"desktop Enter appends focused keys without closing editor");
    enter(true);CHECK(t.shows("1q"),"held Enter does not repeat virtual key activation");
    control(0);focus(450,525);enter();CHECK(editing()&&t.shows("1qQ"),"Enter activates Shift and uppercase letters");
    control(1);focus(450,455);enter();CHECK(editing()&&t.shows("1qQ!"),"Enter activates Symbols and symbol keys");
    control(2);focus(556,455);enter();CHECK(editing()&&t.shows("1qQ! @"),"Enter activates Space");
    control(3);CHECK(editing()&&t.shows("1qQ! "),"Enter activates Delete without submitting");
    control(4);CHECK(editing()&&!t.shows_part("1qQ!"),"Enter activates Clear without submitting");
    t.app->top()->on_text("https://emby.example.com");control(5);
    CHECK(!t.app->top()->wants_text_input()&&t.shows("https://emby.example.com"),"Enter on Done commits the field");
    enter(true);CHECK(!t.app->top()->wants_text_input(),"held Done does not reopen field");
    t.key(Key::Down);t.key(Key::Ok);t.app->top()->on_text("Viewer");t.key(Key::Green);
    CHECK(!t.app->top()->wants_text_input()&&t.shows("Viewer"),"Green still explicitly commits virtual editor");
    t.key(Key::Ok);t.app->top()->on_text("Discard");t.key(Key::Back);
    CHECK(t.shows("Viewer")&&!t.shows("Discard"),"Back discards virtual keyboard edits");
    t.key(Key::Down);t.key(Key::Ok);enter();enter();
    CHECK(editing()&&t.shows("**"),"Enter edits masked password instead of closing it");
    t.key(Key::Back);CHECK(t.http.count("AuthenticateByName")==0,"field activation never signs in");

    // Account editor follows the desktop preference and supports physical typing in either mode.
    c.nav.push(std::make_unique<screens::EmbyAccountScreen>(c));t.tick();t.key(Key::Ok);
    CHECK(editing()&&!t.shows("Shift"),"account editor respects hidden virtual keyboard preference");
    t.app->top()->on_text("https://physical.example");enter();
    CHECK(!t.app->top()->wants_text_input()&&t.shows("https://physical.example"),"physical-only Enter still commits text");
    c.settings.desktop_onscreen_keyboard=true;t.key(Key::Down);t.key(Key::Ok);
    CHECK(editing()&&t.shows("Shift"),"account editor shows enabled virtual keyboard");
    enter();t.key(Key::Right);enter();CHECK(editing()&&t.shows("12"),"account virtual keyboard Enter activates focus");
    focus(450,455);t.app->on_pointer_click(450,455);
    CHECK(editing()&&t.shows("121"),"pointer still activates the virtual key");
    control(5);CHECK(!t.app->top()->wants_text_input()&&t.shows("121"),"account Done commits input");
}
void test_emby_authentication(){
    CHECK(emby::normalize_address("http://192.168.1.10:8096/")==std::optional<std::string>("http://192.168.1.10:8096/emby"),"Emby LAN URL normalized");
    CHECK(emby::normalize_address("https://example.com/media/emby/")==std::optional<std::string>("https://example.com/media/emby"),"Emby reverse proxy URL normalized");
    for(auto invalid:{"ftp://example.com","https://user@host","https://host/../emby","https://host?token=foo","http://host:0","https://host/%2femby","http://host\\bad","https://host/./emby"})CHECK(!emby::normalize_address(invalid),"unsafe Emby URL rejected");
    Rig t;emby_fixture(t);t.http.fail("plex.tv");t.app->start();t.tick();
    CHECK(t.shows("Emby")&&t.shows("Sign in to Plex")&&t.shows("Allow insecure connections"),"Shared setup accessible without Plex cloud");
    auto& c=t.app->context();c.set_desktop_fullscreen=[](bool){return true;};c.settings.desktop_onscreen_keyboard=false;
    auto edit=[&](const std::string& value){t.key(Key::Ok);CHECK(t.app->top()->wants_text_input(),"Emby field accepts physical keyboard");CHECK(t.shows("Shift")&&t.shows("Symbols"),"Initial setup always shows virtual keyboard");t.app->top()->on_text(value);t.key(Key::Green);};
    edit("https://emby.example.com");t.key(Key::Down);edit("Viewer");t.key(Key::Down);t.key(Key::Ok);t.app->top()->on_text("private-test-password");
    CHECK(!t.shows_part("private-test-password")&&t.shows_part("********"),"Emby password is masked");t.key(Key::Green);for(int i=0;i<3;++i)t.key(Key::Down);t.key(Key::Ok);t.tick();
    auto saved=emby::Profiles::load(t.storage,c.auth);CHECK(saved.selected(c.auth)&&saved.selected(c.auth)->session.token=="emby-token"&&c.catalog(provider::Kind::Emby)&&!c.server,"Emby-only authenticated connection");
    CHECK(t.storage.read("emby-auth.json")&&t.storage.read("emby-auth.json")->find("private-test-password")==std::string::npos&&!app::load_auth(t.storage).token.size(),"Emby password never persisted or mixed with Plex");
    bool auth_request=false;for(const auto& req:t.http.log)if(req.url.find("AuthenticateByName")!=std::string::npos){auto j=util::parse_json(req.body);auth_request=req.method=="POST"&&req.https_only&&!req.follow_redirects&&req.max_body_bytes>0&&j&&j->get("Pw").as_string()=="private-test-password"&&FakeHttp::header(req,"X-Emby-Authorization").find("DeviceId=")!=std::string::npos&&FakeHttp::header(req,"X-Emby-Token").empty();}
    CHECK(auth_request,"Emby login uses bounded redirect-free authenticated API request");
    CHECK(c.catalog(provider::Kind::Emby)!=nullptr,"Emby catalog is available after authentication");
    t.key(Key::Ok);t.tick();CHECK(t.shows("Profile management")&&t.shows("Emby profiles")&&!t.shows("Plex profiles"),"Emby-only setup manages accounts without Plex");
    t.key(Key::Green);t.tick();t.key(Key::Ok);for(int i=0;i<4;++i)t.tick();CHECK(dynamic_cast<screens::HomeScreen*>(t.app->top())&&c.settings_admin()&&!c.server,"Emby-only setup assigns first administrator and opens Home");
    int pins=t.http.count("/pins"),logins=t.http.count("AuthenticateByName");t.app.reset();t.app=std::make_unique<app::App>(t.exec,t.http,t.r,t.storage,t.player,plex::ClientIdentity{});t.app->start();t.tick();
    CHECK(dynamic_cast<screens::HomeScreen*>(t.app->top())&&t.http.count("/pins")==pins&&t.http.count("AuthenticateByName")==logins,"Emby-only restart restores token without PIN or password");
    open_emby_account(t);CHECK(t.shows("Emby account")&&t.shows("Connected"),"Emby account management remains accessible");
    t.http.on("GET","/emby/System/Info/Public",200,R"({"Id":"different","ServerName":"Wrong"})");auto before=t.http.count("/emby/Users/emby-user");t.key(Key::Ok);t.tick();CHECK(t.shows("Saved Emby server identity does not match.")&&t.http.count("/emby/Users/emby-user")==before&&!t.app->context().catalog(provider::Kind::Emby),"Emby token never sent to mismatched server");
    emby_fixture(t);t.key(Key::Ok);t.tick();CHECK(t.shows("Connected"),"Emby reconnect restores correct server");
    t.key(Key::Down);t.key(Key::Ok);t.key(Key::Ok);CHECK(t.app->context().emby_auth.valid(),"Emby signout cancellation");t.key(Key::Ok);t.key(Key::Right);t.key(Key::Ok);t.tick();CHECK(!t.storage.read("emby-auth.json")&&t.http.count("/Sessions/Logout")==1,"Emby signout revokes token and clears local session");
    // Both connections: Plex is unchanged by Emby signout and vice versa.
    Rig both;emby_fixture(both);both.sign_in();auto& ctx=both.app->context();auto plex=ctx.server;auto plex_auth=both.storage.read("auth.json");
    ctx.settings.emby_allow_insecure=true;ctx.save_settings();auto login=emby::authenticate(both.http,ctx.identity,"http://192.168.1.10:8096","Viewer","",true);
    CHECK(login,"Emby authentication independent of Plex");
    if(login){ctx.emby_profiles.put(*login);ctx.emby_profiles.links[emby::plex_profile_key(ctx.auth,ctx.auth.profile_uuid)]=login->scope().key();ctx.emby_profiles.save(both.storage);CHECK(ctx.bind_emby(*login),"matched providers independently connected");}
    auto saved_profiles=ctx.emby_profiles;ctx.sign_out_plex();CHECK(!ctx.server&&!ctx.catalog(provider::Kind::Emby)&&!emby::Profiles::load(both.storage,ctx.auth).entries.empty(),"Plex signout preserves stored Emby credentials but ends matched access");
    if(plex_auth)both.storage.write("auth.json",*plex_auth);
    saved_profiles.save(both.storage);both.app.reset();both.app=std::make_unique<app::App>(both.exec,both.http,both.r,both.storage,both.player,plex::ClientIdentity{});both.app->start();for(int i=0;i<5;++i)both.tick();auto& restored=both.app->context();CHECK(restored.server&&restored.catalog(provider::Kind::Emby),"both matched providers restored simultaneously");
    both.http.on("GET","/home/users",200,R"({"users":[]})");restored.nav.push(std::make_unique<screens::SettingsScreen>(restored));both.tick();both.key(Key::Left);for(int i=0;i<5;++i)both.key(Key::Down);both.key(Key::Right);for(int i=0;i<7;++i)both.key(Key::Down);CHECK(both.shows("Emby account"),"Emby account available in Settings");both.key(Key::Ok);both.tick();CHECK(both.shows("Profile management"),"settings opens profile matching");for(int i=0;i<3;++i)both.key(Key::Down);both.key(Key::Ok);CHECK(both.shows("Emby test"),"saved Emby account accessible");both.key(Key::Down);both.key(Key::Ok);both.key(Key::Right);both.key(Key::Ok);both.tick();CHECK(restored.server&&restored.auth.token==app::load_auth(both.storage).token&&!restored.catalog(provider::Kind::Emby),"Emby signout preserves Plex session");
    // Failed login, redirects and expired saved credentials.
    both.http.on("POST","AuthenticateByName",401,"");CHECK(!emby::authenticate(both.http,restored.identity,"https://emby.example.com","Viewer","bad"),"invalid credentials rejected");
    both.http.on("GET","/System/Info/Public",302,"");int auths=both.http.count("AuthenticateByName");CHECK(!emby::authenticate(both.http,restored.identity,"https://emby.example.com","Viewer","bad")&&both.http.count("AuthenticateByName")==auths,"redirect refused before sending credentials");
    emby_fixture(both);if(login){saved_profiles.save(both.storage);both.http.on("GET","/emby/Users/emby-user",401,"");both.app.reset();both.app=std::make_unique<app::App>(both.exec,both.http,both.r,both.storage,both.player,plex::ClientIdentity{});both.app->start();for(int i=0;i<5;++i)both.tick();CHECK(both.app->context().server&&!both.app->context().emby_auth.valid()&&!both.storage.read("emby-auth.json"),"revoked Emby token cleared without affecting Plex");}
}

void test_emby_profile_matching(){
    Rig t;emby_fixture(t);t.sign_in();auto& c=t.app->context();
    c.auth.profile_uuid="u-admin";c.settings.admin_profile=c.plex_settings_profile("u-admin");c.save_settings();c.save_auth();
    t.http.on("GET","/home/users",200,kHomeUsers);
    t.http.on("POST","/home/users/u-admin/switch",200,R"({"authToken":"admin-token"})");
    t.http.on("POST","/home/users/u-kid/switch?pin=1234",200,R"({"authToken":"kid-token"})");
    auto a=emby::Session{"https://emby.example.com/emby","emby-srv","Emby test","emby-user","Viewer","emby-token"};
    auto b=emby::Session{"https://emby.example.com/emby","emby-srv","Emby test","other-user","Guest","other-token"};
    t.http.on("GET","/emby/Users/other-user",200,R"({"Id":"other-user","Name":"Guest"})");
    CHECK(c.emby_profiles.put(a,true)&&c.emby_profiles.put(b),"multiple exact Emby identities can be stored, including an initially standalone user");
    CHECK(!c.bind_emby(a),"unmatched Plex profile cannot bind a saved Emby session");
    c.nav.push(std::make_unique<screens::ProfileMatchScreen>(c,false));t.tick();t.tick();
    CHECK(t.shows("Profile management")&&t.shows("Plex only")&&t.shows("Emby-only profiles")&&t.shows("Admin"),"matching starts with explicit no-access defaults");
    t.key(Key::Right);t.key(Key::Left);t.key(Key::Ok);t.key(Key::Down);t.key(Key::Ok);t.key(Key::Down); // admin linked, kid stays Plex-only
    CHECK(t.shows("Linked to Cosmin"),"linked Emby account is marked and disabled");
    t.key(Key::Down); // linked Emby row
    t.key(Key::Ok);t.key(Key::Right);t.key(Key::Ok); // cannot enable standalone or make linked user administrator
    t.frame();t.app->on_pointer_click(1770,380);t.tick(); // disabled Admin cell
    t.key(Key::Down);t.key(Key::Ok); // Guest becomes a standalone profile
    t.key(Key::Green);t.tick();t.tick();
    CHECK(c.catalog(provider::Kind::Emby)&&c.catalog(provider::Kind::Emby)->scope()==a.scope(),"save matching activates only selected Plex profile's Emby user");
    auto persisted=emby::Profiles::load(t.storage,c.auth);CHECK(persisted.selected(c.auth)&&persisted.selected(c.auth)->session.scope()==a.scope()&&persisted.find(b.scope().key())&&persisted.find(b.scope().key())->standalone,"exact mappings and standalone choice persist");
    CHECK(persisted.find(a.scope().key())&&!persisted.find(a.scope().key())->standalone&&app::load_settings(t.storage).admin_profile==c.plex_settings_profile("u-admin"),"linked Emby account loses standalone eligibility and cannot become administrator");
    auto previous=c.catalog(provider::Kind::Emby);
    c.nav.push(std::make_unique<screens::ProfileScreen>(c,false));t.tick();t.tick();CHECK(!t.shows_part("Emby only")&&!t.shows_part("Plex + Emby")&&!t.shows_part("Plex only")&&t.shows("Guest"),"explicit standalone user appears beside Plex profiles");
    t.key(Key::Right);t.key(Key::Ok);CHECK(t.shows_part("Enter PIN"),"Plex PIN still protects profile selection");
    t.key(Key::Ok);t.key(Key::Right);t.key(Key::Ok);t.key(Key::Right);t.key(Key::Ok);t.key(Key::Down);t.key(Key::Left);t.key(Key::Left);t.key(Key::Ok);for(int i=0;i<5;++i)t.tick();
    CHECK(c.auth.profile_uuid=="u-kid"&&!c.catalog(provider::Kind::Emby)&&!c.providers.current(previous),"switching to unmatched profile immediately removes old Emby access");
    c.nav.push(std::make_unique<screens::ProfileMatchScreen>(c,false));t.tick();t.tick();CHECK(t.shows("Only an administrator can manage profiles.")&&!t.shows("Viewer"),"unmatched nonadmin cannot assign saved users");t.key(Key::Back);
    c.nav.push(std::make_unique<screens::ProfileScreen>(c,false));t.tick();t.tick();t.key(Key::Right);t.key(Key::Ok);for(int i=0;i<4;++i)t.tick();
    CHECK(c.standalone_emby()&&!c.server&&!c.catalog()&&c.catalog(provider::Kind::Emby)&&c.catalog(provider::Kind::Emby)->scope()==b.scope(),"standalone profile disconnects Plex and uses only its own Emby session");
    t.app.reset();t.app=std::make_unique<app::App>(t.exec,t.http,t.r,t.storage,t.player,plex::ClientIdentity{});t.app->start();for(int i=0;i<5;++i)t.tick();auto& r=t.app->context();
    CHECK(r.standalone_emby()&&!r.server&&r.catalog(provider::Kind::Emby)&&r.catalog(provider::Kind::Emby)->scope()==b.scope(),"Emby-only selection persists across restart even with Plex credentials");
    t.http.on("GET","/emby/Users/other-user",401,"");t.app.reset();t.app=std::make_unique<app::App>(t.exec,t.http,t.r,t.storage,t.player,plex::ClientIdentity{});t.app->start();for(int i=0;i<5;++i)t.tick();auto& revoked=t.app->context();
    CHECK(revoked.standalone_emby()&&!revoked.server&&!revoked.catalog(provider::Kind::Emby)&&!revoked.emby_profiles.find(b.scope().key())&&revoked.emby_profiles.find(a.scope().key()),"revoked standalone token never falls through to saved Plex or other Emby account");
    auto changed=revoked.auth;changed.account_scope=app::random_client_id();changed.profile_uuid="u-admin";auto state=revoked.emby_profiles;state.standalone_selected.clear();CHECK(!state.selected(changed),"different Plex account namespace cannot inherit a link");
}

void test_emby_name_matching(){
    CHECK(util::lowercase_trimmed("Alice")==util::lowercase_trimmed("aLiCE"),"ASCII case-insensitive profile matching");
    CHECK(util::lowercase_trimmed("ȘTEFAN")==util::lowercase_trimmed("Ștefan"),"ASCII lowercase preserves accented characters");
    CHECK(util::lowercase_trimmed("ȘTEFAN")!=util::lowercase_trimmed("ștefan"),"non-ASCII case is unchanged");
    CHECK(util::lowercase_trimmed(" STRAẞE ")!=util::lowercase_trimmed("strasse"),"no character expansion during lowercase conversion");
    CHECK(util::lowercase_trimmed(" \tALICE\r\n")==util::lowercase_trimmed("alice"),"ASCII whitespace trimmed");
    CHECK(util::lowercase_trimmed("Ștefan")!=util::lowercase_trimmed("Stefan"),"different accented names remain distinct");
    CHECK(util::lowercase_trimmed(" \t ").empty(),"blank names are not matchable");
    CHECK(util::lowercase_trimmed(std::string_view("a\0b",3)).empty(),"embedded NUL is not a matchable name");
    Rig t;emby_fixture(t);t.sign_in();auto& c=t.app->context();
    c.auth.profile_uuid="u-admin";c.settings.admin_profile=c.plex_settings_profile("u-admin");c.save_settings();c.save_auth();t.http.on("GET","/home/users",200,kHomeUsers);
    const auto admin=emby::plex_profile_key(c.auth,"u-admin"),kid=emby::plex_profile_key(c.auth,"u-kid");
    auto a=emby::Session{"https://emby.example.com/emby","emby-srv","Emby test","emby-user","  cOSMIN  ","emby-token"};
    auto b=emby::Session{"https://emby.example.com/emby","emby-srv","Emby test","kid-a","Kids","kid-token"};
    auto d=emby::Session{"https://emby.example.com/emby","emby-srv","Emby test","kid-b","kids","other-token"};
    c.emby_profiles.put(a);c.emby_profiles.put(b);c.emby_profiles.put(d);
    // Re-signing in creates a different local namespace; old mappings must not
    // suppress a new suggestion, nor grant access before confirmation.
    auto old=c.auth;old.account_scope=app::random_client_id();
    const auto old_admin=emby::plex_profile_key(old,"u-admin");
    t.http.on("GET","/emby/Users/emby-user",200,R"({"Id":"emby-user","Name":"  cOSMIN  "})");
    c.emby_profiles.links[old_admin]=a.scope().key();
    c.nav.push(std::make_unique<screens::ProfileMatchScreen>(c,false));t.tick();t.tick();
    CHECK(t.shows("Suggested match")&&t.shows("Plex only")&&!c.emby_profiles.selected(c.auth)&&!c.catalog(provider::Kind::Emby),"unique normalized name suggested without granting access; duplicate name unmatched");
    t.key(Key::Back);CHECK(!c.emby_profiles.links.contains(admin),"cancel discards suggested links");
    c.nav.push(std::make_unique<screens::ProfileMatchScreen>(c,false));t.tick();t.tick();t.key(Key::Green);t.tick();
    auto saved=emby::Profiles::load(t.storage,c.auth);
    CHECK(saved.linked(admin)==a.scope().key()&&saved.linked(kid).empty()&&saved.linked(old_admin)==a.scope().key(),"confirm saves only unambiguous exact identity; previous namespace remains isolated");
    c.nav.push(std::make_unique<screens::ProfileMatchScreen>(c,false));t.tick();t.tick();
    t.key(Key::Ok);t.key(Key::Up);t.key(Key::Ok);t.key(Key::Green);t.tick();saved=emby::Profiles::load(t.storage,c.auth);
    CHECK(saved.links.contains(admin)&&saved.links.at(admin).empty()&&!c.catalog(provider::Kind::Emby),"explicit Plex-only choice persists");
    c.nav.push(std::make_unique<screens::ProfileMatchScreen>(c,false));t.tick();t.tick();CHECK(!t.shows("Suggested match"),"saved Plex-only choice never silently rematched");
    for(int i=0;i<6;++i)t.key(Key::Down);
    t.key(Key::Ok);
    CHECK(t.shows("Suggested match")&&!c.catalog(provider::Kind::Emby),"explicit Auto-match reconsiders Plex-only choice without granting access");
    t.key(Key::Back);CHECK(c.emby_profiles.links.at(admin).empty(),"cancel Auto-match preserves saved choice");
    c.nav.push(std::make_unique<screens::ProfileMatchScreen>(c,false));t.tick();t.tick();
    for(int i=0;i<6;++i)t.key(Key::Down);
    t.key(Key::Ok);t.key(Key::Green);t.tick();
    CHECK(c.emby_profiles.linked(admin)==a.scope().key()&&c.emby_profiles.linked(kid).empty(),"confirmed Auto-match restores unique link only");
    // A real initial dual-provider login with differently cased server names,
    // including the stale mapping left by a previous Plex login.
    Rig dual;emby_fixture(dual);auto& dc=dual.app->context();
    auto initial_user=a;initial_user.user_name="COSMIN";
    dc.emby_profiles.put(initial_user);dc.emby_profiles.links[old_admin]=initial_user.scope().key();dc.emby_profiles.save(dual.storage);
    dual.http.on("POST","/emby/Users/AuthenticateByName",200,R"({"ServerId":"emby-srv","User":{"Id":"emby-user","Name":"COSMIN"},"AccessToken":"emby-token"})");
    dual.http.on("GET","/home/users",200,kHomeUsers);
    dual.app->start();dual.tick();
    auto edit=[&](const std::string& value){dual.key(Key::Ok);dual.app->top()->on_text(value);dual.key(Key::Green);};
    edit("https://emby.example.com");dual.key(Key::Down);edit("COSMIN");dual.key(Key::Down);edit("pw");
    dual.http.on("GET","/pins/777",200,R"({"id":777,"authToken":"tok-xyz"})");dual.tick(2000);dual.tick();
    for(int i=0;i<3;++i)dual.key(Key::Down);
    dual.key(Key::Ok);dual.tick();dual.key(Key::Ok);dual.tick();dual.tick();
    CHECK(dual.shows("Profile management")&&dual.shows("Suggested match")&&!dc.catalog(provider::Kind::Emby),"fresh dual login suggests same profile name in different case despite old mapping");
    dual.key(Key::Green);dual.tick();
    CHECK(dc.emby_profiles.linked(emby::plex_profile_key(dc.auth,"u-admin"))==initial_user.scope().key(),"initial matching saves exact case-insensitive suggestion");
    // Merely having previously saved, unassigned Emby credentials is not a dual login.
    Rig plex;emby_fixture(plex);auto& pc=plex.app->context();pc.emby_profiles.put(a);pc.emby_profiles.save(plex.storage);
    plex.http.on("GET","/home/users",200,kHomeUsers);plex.app->start();plex.tick();
    plex.http.on("GET","/pins/777",200,R"({"id":777,"authToken":"tok-xyz"})");plex.tick(2000);plex.tick();plex.key(Key::Green);plex.tick();plex.tick();
    CHECK(plex.shows("Profile management")&&plex.shows("Plex profiles")&&!plex.shows("Emby profiles")&&!plex.shows("Linked Emby user")&&!pc.catalog(provider::Kind::Emby),"Plex-only setup shows visibility and administrator without Emby matching");
    plex.key(Key::Green);plex.tick();plex.tick();CHECK(plex.shows("Who's watching?"),"Plex-only management continues to profile picker");
}

void test_emby_only_profiles_and_migration(){
    Rig t;emby_fixture(t);auto a=emby::Session{"https://emby.example.com/emby","emby-srv","Emby test","emby-user","Viewer","emby-token"};
    auto b=emby::Session{"https://emby.example.com/emby","emby-srv","Emby test","guest","Guest","guest-token"};
    t.http.on("GET","/emby/Users/guest",200,R"({"Id":"guest","Name":"Guest"})");
    emby::Profiles profiles;profiles.put(a,true);profiles.put(b,true);profiles.standalone_selected=a.scope().key();profiles.save(t.storage);
    t.app.reset();t.app=std::make_unique<app::App>(t.exec,t.http,t.r,t.storage,t.player,plex::ClientIdentity{});t.app->start();for(int i=0;i<3;++i)t.tick();
    auto& c=t.app->context();CHECK(c.catalog(provider::Kind::Emby)&&c.auth.token.empty()&&dynamic_cast<screens::HomeScreen*>(t.app->top()),"Emby-only setup opens shared home");open_emby_account(t);CHECK(t.shows("Emby profiles"),"Emby-only setup has its own profile management");
    for(int i=0;i<4;++i)t.key(Key::Down);
    t.key(Key::Ok);t.tick();CHECK(t.shows("Emby profiles")&&t.shows("Guest")&&t.shows("Emby test"),"Emby-only users can be managed without Plex");
    t.key(Key::Green);t.tick();CHECK(t.shows("Who's watching?")&&t.shows("Guest"),"Emby-only picker lists multiple users");t.key(Key::Right);t.key(Key::Ok);for(int i=0;i<3;++i)t.tick();
    CHECK(c.catalog(provider::Kind::Emby)&&c.catalog(provider::Kind::Emby)->scope()==b.scope()&&c.auth.token.empty()&&!c.server&&t.http.count("/api/v2/pins")==0,"switching standalone Emby users never authenticates Plex");
    app::MemoryStorage legacy;legacy.write("emby-auth.json",R"({"endpoint":"https://emby.example.com/emby","serverId":"emby-srv","serverName":"Emby test","userId":"emby-user","userName":"Viewer","token":"emby-token"})");
    app::AuthState auth;auto emby_only=emby::Profiles::load(legacy,auth);CHECK(emby_only.selected(auth)&&emby_only.selected(auth)->session.scope()==a.scope(),"legacy Emby-only session migrates without another login");
    auth.token="plex-token";auth.account_scope=app::random_client_id();auth.profile_uuid="profile";auto dual=emby::Profiles::load(legacy,auth);CHECK(dual.entries.size()==1&&!dual.selected(auth)&&!dual.entries.front().standalone,"legacy dual session requires explicit mapping rather than granting all Plex profiles access");
}

void test_emby_setup_and_connection_policy(){
    {
        FakeHttp http;plex::ClientIdentity id;
        http.on("POST","connect.emby.media/service/user/authenticate",200,R"({"ConnectUserId":"cloud-user","ConnectAccessToken":"cloud-token"})");
        http.on("GET","connect.emby.media/service/servers?",200,R"([{"SystemId":"emby-srv","Name":"Emby","AccessKey":"server-key","LocalAddress":"https://local.example:8096","Url":"https://remote.example"}])");
        http.on("GET","local.example:8096/emby/System/Info/Public",200,R"({"Id":"wrong-server","ServerName":"Wrong","ProductName":"Emby Server"})");
        http.on("GET","remote.example/emby/System/Info/Public",200,R"({"Id":"emby-srv","ServerName":"Emby","ProductName":"Emby Server"})");
        http.on("GET","remote.example/emby/Connect/Exchange?",200,R"({"LocalUserId":"emby-user","AccessToken":"remote-token"})");
        http.on("GET","remote.example/emby/Users/emby-user",200,R"({"Id":"emby-user","Name":"Viewer","ServerId":"emby-srv"})");
        auto servers=emby::connect_servers(http,id,"viewer","password");
        CHECK(servers&&servers->size()==1,"Emby Connect returns linked servers");
        if(servers&&!servers->empty()){
            auto session=emby::connect_server(http,id,servers->front());
            CHECK(session&&session->token=="remote-token"&&http.count("local.example:8096/emby/Connect/Exchange")==0,"wrong LAN identity gets no access key; verified remote fallback");
            if(session){
                app::MemoryStorage storage;emby::Profiles profiles;profiles.put(*session,true);profiles.standalone_selected=session->scope().key();profiles.save(storage);
                auto saved=emby::Profiles::load(storage,app::AuthState{});
                http.on("GET","local.example:8096/emby/System/Info/Public",200,R"({"Id":"emby-srv","ServerName":"Emby","ProductName":"Emby Server"})");
                http.on("GET","local.example:8096/emby/Connect/Exchange?",200,R"({"LocalUserId":"emby-user","AccessToken":"local-token"})");
                http.on("GET","local.example:8096/emby/Users/emby-user",200,R"({"Id":"emby-user","Name":"Viewer","ServerId":"emby-srv"})");
                auto restored=emby::restore(http,id,saved.entries.empty()?emby::Session{}:saved.entries.front().session);
                CHECK(restored&&restored->scope()==session->scope()&&restored->token=="local-token","saved Connect session returns to verified local address");
            }
        }
        provider::Ref p{{provider::Kind::Plex,"plex-server","plex-user"},provider::Resource::Item,"101"},e{{provider::Kind::Emby,"emby-srv","emby-user"},provider::Resource::Item,"101"};
        app::MemoryStorage prefs;
        CHECK(app::PreferredProvider::remember(prefs,p,e,2)&&app::PreferredProvider::choice(prefs,p,e)==2,"per-title provider choice persists");
        e.scope.user="other-user";
        CHECK(app::PreferredProvider::choice(prefs,p,e)==0,"provider choice isolated by exact account");
    }

    const auto hint=emby::parse_lan_reply(R"({"Address":"http://192.168.1.10:8096","Id":"emby-srv","Name":"Living room"})","192.168.1.10");
    CHECK(hint&&hint->address=="192.168.1.10:8096/emby"&&hint->id=="emby-srv","Emby LAN discovery suggests HTTPS-first address");
    CHECK(!emby::parse_lan_reply(R"({"Address":"http://192.168.1.99:8096","Id":"emby-srv","Name":"Wrong"})","192.168.1.10"),"discovery refuses unrelated advertised origin");
    CHECK(!emby::parse_lan_reply(R"({"Address":"http://8.8.8.8:8096","Id":"emby-srv","Name":"Remote"})","8.8.8.8"),"discovery refuses public sender");
    CHECK(!emby::parse_lan_reply(R"({"Address":"http://user@192.168.1.10:8096","Id":"emby-srv"})","192.168.1.10"),"discovery rejects embedded credentials");
    Rig t;emby_fixture(t);auto& c=t.app->context();
    c.emby_discovery=[] {return std::vector<emby::LanServer>{{"192.168.1.10:8096/emby","emby-srv","Living room"}};};
    c.set_desktop_fullscreen=[](bool){return true;};c.settings.desktop_onscreen_keyboard=false;
    t.app->start();t.tick();CHECK(t.shows("192.168.1.10:8096/emby")&&t.shows("AB12"),"single LAN address prefilled alongside Plex QR");
    t.key(Key::Down);t.key(Key::Ok);t.app->top()->on_text("Viewer");t.key(Key::Green);
    t.key(Key::Down);t.key(Key::Ok);t.app->top()->on_text("dual-password");
    t.http.on("GET","/pins/777",200,R"({"id":777,"authToken":"tok-xyz"})");t.tick(2000);t.tick();
    CHECK(t.app->top()->wants_text_input()&&t.shows("Symbols")&&!t.shows_part("dual-password"),"Plex pairing does not interrupt Emby password editor");
    CHECK(c.auth.token.empty(),"Plex token waits for explicit setup completion");
    t.key(Key::Green);for(int i=0;i<3;++i)t.key(Key::Down);t.key(Key::Ok);t.tick();
    CHECK(c.catalog(provider::Kind::Emby)&&t.shows("Continue")&&t.shows("Plex account linked"),"both logins complete on same setup screen");
    t.http.on("GET","/home/users",200,R"({"users":[]})");
    t.key(Key::Ok);for(int i=0;i<3;++i)t.tick();CHECK(t.shows("Profile management")&&!c.catalog(provider::Kind::Emby),"dual Continue requires explicit profile matching");
    t.key(Key::Down);t.key(Key::Down);t.key(Key::Ok);t.tick();CHECK(t.shows("Add Emby user"),"initial matching can add another Emby user");
    t.http.on("POST","/emby/Users/AuthenticateByName",200,R"({"ServerId":"emby-srv","User":{"Id":"emby-user-2","Name":"Guest"},"AccessToken":"guest-token"})");
    t.key(Key::Down);t.key(Key::Ok);CHECK(t.shows("Symbols"),"additional login during setup always has virtual keyboard");t.app->top()->on_text("Guest");t.key(Key::Green);
    t.key(Key::Down);t.key(Key::Ok);t.app->top()->on_text("guest-password");t.key(Key::Green);for(int i=0;i<3;++i)t.key(Key::Down);t.key(Key::Ok);t.tick();
    CHECK(t.shows("Profile management")&&c.emby_profiles.entries.size()==2&&!c.catalog(provider::Kind::Emby),"second Emby user saved separately without inheriting access");
    t.key(Key::Up);t.key(Key::Up);t.key(Key::Ok);CHECK(t.shows_part("Emby user for Plex"),"OK opens an explicit Emby user selection list");t.key(Key::Down);t.key(Key::Ok);CHECK(t.shows("Viewer")&&t.shows("Emby test"),"mapping selects authenticated Emby user");t.key(Key::Green);t.tick();CHECK(t.shows("Who's watching?"),"matching leads to profile selection");t.key(Key::Ok);for(int i=0;i<6;++i)t.tick();CHECK(c.server&&c.catalog(provider::Kind::Emby)&&t.shows("Continue Watching"),"matched profile connects both providers");
    auto saved=emby::Profiles::load(t.storage,c.auth);CHECK(saved.selected(c.auth)&&saved.selected(c.auth)->session.endpoint=="https://192.168.1.10:8096/emby","scheme-free address saves verified HTTPS endpoint");
    Rig multi;emby_fixture(multi);multi.app->context().emby_discovery=[] {return std::vector<emby::LanServer>{{"192.168.1.10:8096/emby","first","First"},{"192.168.1.11:8096/emby","second","Second"}};};
    multi.app->start();multi.tick();CHECK(multi.shows("Address or hostname")&&multi.shows("Local servers (2)"),"multiple LAN servers require selection");
    for(int i=0;i<4;++i)multi.key(Key::Down);
    multi.key(Key::Ok);CHECK(multi.shows("Local Emby servers"),"LAN chooser opens");multi.key(Key::Down);multi.key(Key::Ok);CHECK(multi.shows("192.168.1.11:8096/emby"),"remote selects exact local server");
    // The setup checkbox is reachable by remote and writes the same setting as Account.
    multi.key(Key::Down);multi.key(Key::Down);multi.key(Key::Down);multi.key(Key::Ok);
    CHECK(multi.app->context().settings.emby_allow_insecure&&app::load_settings(multi.storage).emby_allow_insecure,"setup checkbox enables and persists HTTP permission");
    multi.key(Key::Ok);CHECK(!multi.app->context().settings.emby_allow_insecure,"setup checkbox can turn HTTP off");
    Rig policy;emby_fixture(policy);auto& pc=policy.app->context();
    policy.http.fail("https://lan.example:8096");
    auto auths=policy.http.count("AuthenticateByName");
    CHECK(!emby::authenticate(policy.http,pc.identity,"lan.example:8096","Viewer","pw")&&policy.http.count("http://lan.example")==0&&policy.http.count("AuthenticateByName")==auths,"default refuses HTTP fallback before sending credentials");
    CHECK(!emby::authenticate(policy.http,pc.identity,"http://lan.example:8096","Viewer","pw")&&policy.http.count("http://lan.example")==0,"explicit HTTP requires permission too");
    CHECK(!emby::authenticate(policy.http,pc.identity,"https://lan.example:8096","Viewer","pw",true)&&policy.http.count("http://lan.example")==0,"explicit HTTPS is never downgraded");
    auto login=emby::authenticate(policy.http,pc.identity,"lan.example:8096","Viewer","pw",true);
    CHECK(login&&login->endpoint=="http://lan.example:8096/emby"&&policy.http.count("AuthenticateByName")==auths+1,"opt-in allows HTTP fallback only after HTTPS probe fails");
    if(login){
        CHECK(!emby::restore(policy.http,pc.identity,*login)&&!emby::logout(policy.http,pc.identity,*login),"saved HTTP token is not sent when insecure connections are disabled");
        pc.toggle_emby_insecure();CHECK(pc.settings.emby_allow_insecure&&app::load_settings(policy.storage).emby_allow_insecure,"insecure permission persists");
        pc.emby_profiles.put(*login,true);pc.emby_profiles.standalone_selected=login->scope().key();CHECK(pc.bind_emby(*login)&&pc.emby_profiles.save(policy.storage),"opt-in authorizes verified HTTP session");
        pc.toggle_emby_insecure();CHECK(!pc.catalog(provider::Kind::Emby)&&pc.emby_auth.valid(),"disabling insecure disconnects HTTP without deleting saved session");
    }
    // Settings still provides an independent sign-in and respects the desktop keyboard preference.
    Rig settings;emby_fixture(settings);settings.sign_in();auto& sc=settings.app->context();
    sc.set_desktop_fullscreen=[](bool){return true;};sc.settings.desktop_onscreen_keyboard=false;
    sc.nav.push(std::make_unique<screens::SettingsScreen>(sc));settings.tick();settings.key(Key::Left);for(int i=0;i<5;++i)settings.key(Key::Down);settings.key(Key::Right);
    for(int i=0;i<8;++i)settings.key(Key::Down);
    CHECK(settings.shows("Allow insecure connections"),"HTTP permission accessible in Settings Account");settings.key(Key::Ok);CHECK(sc.settings.emby_allow_insecure&&app::load_settings(settings.storage).emby_allow_insecure,"Settings toggles same Emby HTTP permission");
    settings.http.on("GET","/home/users",200,R"({"users":[]})");settings.key(Key::Up);settings.key(Key::Ok);settings.tick();CHECK(settings.shows("Emby account"),"Settings Emby login remains available");settings.key(Key::Ok);CHECK(settings.app->top()->wants_text_input()&&settings.shows("Done")&&!settings.shows("Symbols"),"Settings login respects desktop virtual keyboard preference");
    Rig wrong;emby_fixture(wrong);auto& wc=wrong.app->context();
    CHECK(!emby::authenticate(wrong.http,wc.identity,"192.168.1.10:8096","Viewer","pw",true,"wrong-id")&&wrong.http.count("AuthenticateByName")==0,"discovered identity checked before password transmission");
    wrong.http.on("POST","AuthenticateByName",401,"");CHECK(!emby::authenticate(wrong.http,wc.identity,"192.168.1.10:8096","Viewer","pw",true)&&wrong.http.count("http://192.168.1.10")==0,"HTTPS credential rejection never falls back to HTTP");
}

void test_expired_token_and_signout() {
    {
        Rig t;
        t.storage.write("auth.json", R"({"clientId":"c1","token":"old","serverId":"srv-1"})");
        t.app = std::make_unique<app::App>(t.exec, t.http, t.r, t.storage, t.player, plex::ClientIdentity{});
        t.http.on("GET", "/resources", 401, "");
        t.app->start(); t.tick(); t.tick();
        CHECK(t.shows("Sign in to Plex"), "401 sends the user back to sign-in");
        auto a = util::parse_json(*t.storage.read("auth.json"));
        CHECK(a && a->get("token").as_string().empty() && a->get("clientId").as_string() == "c1", "stale token cleared, client id kept");
    }
    {
        Rig t;
        t.storage.write("auth.json", R"({"clientId":"c1","token":"good","serverId":"srv-1"})");
        t.app = std::make_unique<app::App>(t.exec, t.http, t.r, t.storage, t.player, plex::ClientIdentity{});
        t.app->start(); t.tick(); t.tick(); t.tick();
        CHECK(t.shows("Continue Watching"), "saved token reconnects straight to home");
        CHECK(t.http.count("/pins") == 0, "no PIN requested when already signed in");
        t.key(Key::Ok); for (int i = 0; i < 7; ++i) t.key(Key::Down);
        t.key(Key::Ok);t.key(Key::Left);for(int i=0;i<5;++i)t.key(Key::Down);t.key(Key::Right);for(int i=0;i<10;++i)t.key(Key::Down);t.key(Key::Ok);
        CHECK(t.shows("Sign out of Plex?"),"sign out requires confirmation");t.key(Key::Ok);CHECK(t.shows("Settings"),"cancel sign out");t.key(Key::Ok);t.key(Key::Right);t.key(Key::Ok);
        CHECK(t.shows("Sign in to Plex"), "Sign out returns to the login screen");
        auto a = util::parse_json(*t.storage.read("auth.json"));
        CHECK(a && a->get("token").as_string().empty(), "sign out clears the token");
    }
    {
        Rig t;
        t.storage.write("auth.json", R"({"clientId":"c1","token":"good"})");
        t.app = std::make_unique<app::App>(t.exec, t.http, t.r, t.storage, t.player, plex::ClientIdentity{});
        t.http.fail("plex.direct");
        t.app->start(); t.tick(); t.tick();
        CHECK(t.shows("Could not connect"), "unreachable server shows an error");
        t.http.rules.pop_back();   // network back
        t.key(Key::Ok); t.tick(); t.tick();
        CHECK(t.shows("Continue Watching"), "OK retries the connection");
    }
}

void test_profiles() {
    // Profile switching must work regardless of the optional playlist drawer entry.
    for (bool playlists_visible : {false,true}) {
    Rig t;
    t.app->context().settings.show_playlists=playlists_visible;
    t.app->context().save_settings();
    t.http.on("GET", "/home/users", 200, kHomeUsers);
    t.http.on("POST", "/switch", 401, "");
    t.http.on("POST", "/home/users/u-kid/switch?pin=1234", 200, R"({"authToken":"kid-token"})");
    t.http.on("POST", "/home/users/u-admin/switch", 200, R"({"authToken":"admin-token"})");
    t.app->start(); t.tick();
    t.http.on("GET", "/pins/777", 200, R"({"id":777,"authToken":"acct-token"})");
    t.tick(2000); t.tick(); t.key(Key::Green); t.tick(); t.tick();
    t.key(Key::Green);t.tick();t.tick();
    CHECK(t.shows("Who's watching?"), "profile picker shown when the account has several profiles");
    CHECK(t.shows("Cosmin") && t.shows("Kids") && t.shows("PIN"), "profiles listed, protected one marked");
    t.key(Key::Right);
    t.key(Key::Ok);
    CHECK(t.shows("Enter PIN for Kids"), "protected profile asks for a PIN");
    for (int i = 0; i < 4; ++i) t.key(Key::Ok);      // 1111
    t.tick(); t.tick();
    CHECK(t.shows("Incorrect PIN"), "wrong PIN is rejected with a message");
    t.key(Key::Ok);                                  // 1
    t.key(Key::Right); t.key(Key::Ok);               // 2
    t.key(Key::Right); t.key(Key::Ok);               // 3
    t.key(Key::Down); t.key(Key::Left); t.key(Key::Left); t.key(Key::Ok);   // 4
    t.tick(); t.tick(); t.tick(); t.tick();
    CHECK(t.shows("Continue Watching"), "home reached after the right PIN");
    CHECK(t.shows_part("Kids"), "active profile named in the header");
    auto a = util::parse_json(*t.storage.read("auth.json"));
    CHECK(a && a->get("token").as_string() == "kid-token" && a->get("accountToken").as_string() == "acct-token" &&
          a->get("profileName").as_string() == "Kids", "profile token saved, account token kept for switching");
    bool used_profile_token = false;
    for (auto& rq : t.http.log) if (rq.url.find("/library/sections") != std::string::npos && FakeHttp::header(rq, "X-Plex-Token") == "srvtok") used_profile_token = true;
    CHECK(used_profile_token, "server calls use the server access token");
    bool resources_with_kid = false;
    for (auto& rq : t.http.log) if (rq.url.find("/resources") != std::string::npos && FakeHttp::header(rq, "X-Plex-Token") == "kid-token") resources_with_kid = true;
    CHECK(resources_with_kid, "server discovery uses the profile token");

    // Search, Discover, Watchlist, Movies, TV Shows, optional Playlists, Switch profile.
    t.key(Key::Ok);
    CHECK(t.shows("Playlists")==playlists_visible,"profile drawer respects independent playlist visibility");
    for (int i = 0; i < 5+int(playlists_visible); ++i) t.key(Key::Down);
    t.key(Key::Ok);
    CHECK(t.shows("Who's watching?"), "Switch profile reopens the picker");
    t.key(Key::Left); t.key(Key::Ok);                // Cosmin (unprotected)
    t.tick(); t.tick(); t.tick(); t.tick();
    CHECK(t.shows("Continue Watching"), "switched profile loads home again");
    auto b = util::parse_json(*t.storage.read("auth.json"));
    CHECK(b && b->get("token").as_string() == "admin-token", "token replaced by the new profile's");
    }
}

void test_profile_skipped_for_single_user() {
    Rig t;
    t.http.on("GET", "/home/users", 200, R"({"id":1,"users":[{"uuid":"u1","title":"Solo","admin":true}]})");
    t.sign_in();
    t.tick();
    CHECK(t.shows("Continue Watching"), "no picker for a one-profile account");
    CHECK(t.http.count("/switch") == 0, "no profile switch attempted");
}

void test_pointer() {
    Rig t;
    t.sign_in();
    t.frame(); t.tick(); t.frame();
    t.app->on_pointer_click(100, 65);                 // hamburger
    t.frame();
    t.app->on_pointer_click(120, 190);                // Search in drawer
    t.tick();
    CHECK(t.shows("Type to search"), "clicking a tile opens it");
    t.app->on_pointer_click(1900, 1000);              // empty area: ignored
    t.key(Key::Back);
    CHECK(t.shows("Continue Watching"), "back on home");
    t.frame();
    t.app->on_pointer_move(500, 900);                 // hover the second continue-watching card
    t.app->on_pointer_click(500, 900);
    t.tick(); t.tick();
    CHECK(t.shows("Alpha") && t.shows("Resume from 2:00"), "clicking a card opens its detail");
    t.frame();
    t.app->on_pointer_click(520, 650);                // the Resume button
    t.tick();
    CHECK(t.player.position_ms() >= 120000 && t.player.state() == webzy::PlaybackState::Playing, "clicking Resume plays from the resume point");
    t.tick(100);
    t.frame();
    t.app->on_pointer_click(960, 915);                // middle of the progress bar
    CHECK(t.player.position_ms() == 3000000, "clicking the progress bar seeks");
    t.app->on_pointer_click(960, 400);                // elsewhere: pause
    CHECK(t.player.state() == webzy::PlaybackState::Paused, "clicking the video toggles pause");
    t.key(Key::Back);
    t.key(Key::Back);
    t.frame();
    t.app->on_pointer_move(100, 65);                  // hover hamburger: focus on navigation
    t.app->on_scroll(-1);                             // wheel down: continue-watching row
    t.key(Key::Ok);
    CHECK(t.shows("Resume from 2:00") && !t.shows("Type to search"), "wheel down moves focus down a row");
}

void test_video_frames_and_resume_guard() {
    Rig t;
    t.http.on("GET", "/library/metadata/101", 200, kMetadataNoDurationAnywhere);
    t.sign_in();
    t.key(Key::Down); t.key(Key::Right); t.key(Key::Ok); t.tick();
    CHECK(t.shows("Resume from 2:00:00"), "resume offset beyond one hour shown");
    t.key(Key::Ok);
    CHECK(t.player.state() == webzy::PlaybackState::Playing, "resume beyond one hour starts playing");
    t.tick(1000); t.tick(1000);
    CHECK(t.player.state() == webzy::PlaybackState::Playing && t.shows("PLAYING"), "unknown duration never ends playback by itself");
    CHECK(t.http.count("/:/scrobble") == 0, "an unknown duration is never marked watched");
    t.player.frames = true;
    t.frame();
    CHECK(t.r.videos > 0, "engine video frames are drawn");
    t.key(Key::Back);
    CHECK(t.http.count("/:/scrobble") == 0, "leaving does not mark it watched");
    CHECK(t.shows("Alpha"), "back on detail");

    // Duration only present on Media is picked up.
    Rig u;
    u.http.on("GET", "/library/metadata/101", 200, kMetadataNoDuration);
    u.sign_in();
    u.key(Key::Down); u.key(Key::Right); u.key(Key::Ok); u.tick();
    u.key(Key::Ok);
    CHECK(u.player.duration_ms() == 9000000 && u.player.position_ms() == 7200000, "Media duration used when the item has none");
}

void test_continue_removal_refresh(){
    Rig t;auto& c=t.app->context();
#ifdef WEBZY_TV_LAUNCHER
    c.launcher_bridge=true;
#endif
    t.sign_in();
    auto* original_home=dynamic_cast<screens::HomeScreen*>(t.app->top());
    CHECK(original_home,"Continue Watching Home loaded");if(!original_home)return;
    auto count=[&]{
        auto* home=original_home;
#ifdef WEBZY_TV_LAUNCHER
        auto snapshot=util::parse_json(t.storage.read("glasshouse-home.json").value_or("{}"));
        auto n=snapshot?snapshot->get("continueWatching").size():0;
        if(home)CHECK(home->continue_watching_count()==n,"launcher snapshot agrees with Home");
        return n;
#else
        return home->continue_watching_count();
#endif
    };
    CHECK(count()==3,"initial Continue Watching snapshot has three cards");
    t.key(Key::Down);t.key(Key::Right);t.key(Key::Ok);t.tick();t.tick();
    t.http.on("PUT","/actions/removeFromContinueWatching",503,"unavailable");
    t.key(Key::Right);t.key(Key::Right);t.key(Key::Right);t.key(Key::Ok);t.key(Key::Down);t.key(Key::Ok);t.tick();
    CHECK(t.shows_part("Could not remove from Continue Watching")&&count()==3,"failed removal leaves shelf unchanged");
    t.http.on("PUT","/actions/removeFromContinueWatching",200,"");
    t.key(Key::Ok);t.key(Key::Down);t.key(Key::Ok);t.tick();
    CHECK(dynamic_cast<screens::HomeScreen*>(t.app->top())&&count()==2,"successful removal updates shelf despite stale hub response");
    auto* home=dynamic_cast<screens::HomeScreen*>(t.app->top());if(!home)return;
    home->refresh_home_media();t.tick();t.tick();
    CHECK(count()==2,"stale refresh cannot restore removed card");
    CHECK(c.server->remove_continue_watching("202","90"),"episode removal succeeds");
    home->refresh_home_media();t.tick();t.tick();CHECK(count()==1,"episode removal hides deduplicated show card");
    CHECK(c.server->remove_continue_watching("301","91"),"last card removal succeeds");
    home->refresh_home_media();t.tick();t.tick();CHECK(count()==0,"empty Continue Watching removes shelf and safely restores focus");
    t.http.on("GET","/hubs?",200,R"({"MediaContainer":{"Hub":[]}})");
    home->refresh_home_media();t.tick();t.tick();
    t.http.on("GET","/hubs?",200,kHubs);
    home->refresh_home_media();t.tick();t.tick();CHECK(count()==3,"confirmed absence permits legitimate later reappearance");
}

void test_personal_ratings_history(){
    Rig t;t.sign_in();auto& c=t.app->context();
    t.http.on("GET","/library/metadata/991",200,R"({"MediaContainer":{"Metadata":[{"ratingKey":"991","type":"movie","title":"Rating test","rating":9.1,"ratingImage":"rottentomatoes://image.rating.ripe","audienceRating":8.4,"audienceRatingImage":"rottentomatoes://image.rating.upright","userRating":7,"duration":120000,"Media":[{"Part":[{"key":"/part/file"}]}]}]}})");
    t.http.on("PUT","/:/rate",200,"");t.http.on("PUT","/actions/removeFromContinueWatching",200,"");
    plex::MediaItem item;item.rating_key="991";item.type="movie";item.title="Rating test";
    c.nav.push(std::make_unique<screens::DetailScreen>(c,item,std::nullopt,std::string{},true));t.tick();t.tick();
    auto star_areas=[&]{
        t.frame();std::array<int,5> areas{};
        const int provider_y=t.r.text_y("Rotten Tomatoes Critic 91%   |   Rotten Tomatoes Audience 84%");
        const int y=provider_y+34+2,first=ui::kMargin+360+60+12;
        if(provider_y<0)return areas;
        for(const auto& [rc,color]:t.r.scanlines){
            if(color.r!=ui::theme::kAccent.r||color.g!=ui::theme::kAccent.g||color.b!=ui::theme::kAccent.b||rc.y<y||rc.y>y+24)continue;
            for(int i=0;i<5;++i)if(rc.x>=first+i*29-12&&rc.x+rc.w<=first+i*29+13)areas[i]+=rc.w;
        }
        return areas;
    };
    const auto initial=star_areas();
    CHECK(!t.r.has("Rate")&&!t.r.has_part("Your rating"),"detail displays a separate star row without a Rate button or numeric rating");
    CHECK(initial[0]>0&&t.r.text_y("Rotten Tomatoes Critic 91%   |   Rotten Tomatoes Audience 84%")>=0,"personal stars appear beneath the provider ratings");
    CHECK(initial[0]>0&&initial[0]==initial[1]&&initial[1]==initial[2]&&initial[3]>0&&initial[3]<initial[2]&&initial[4]==0,"7/10 draws three full stars, one half star and one empty star");
    t.key(Key::Right);t.key(Key::Right);t.key(Key::Ok);t.key(Key::Ok);
    CHECK(t.shows_part("Your rating —")&&t.shows("Save rating"),"remote opens rating picker with explicit Save");t.key(Key::Right);t.key(Key::Ok);
    CHECK(t.http.count("/:/rate")==0&&t.shows("4.0 / 5"),"OK on stars moves to Save without writing");t.key(Key::Ok);t.tick();
    CHECK(star_areas()[3]==initial[0]&&t.http.count("rating=8")==1,"remote saves selected personal rating");
    t.key(Key::Ok);t.key(Key::Ok);CHECK(t.shows("4.0 / 5"),"rating opens on existing four-star selection");
    t.key(Key::Left);CHECK(t.shows("3.5 / 5"),"left adjusts rating by half a star");t.key(Key::Back);
    CHECK(t.http.count("/:/rate")==1&&star_areas()[3]==initial[0],"Back cancels draft without saving");
    t.key(Key::Ok);t.key(Key::Ok);t.frame();t.app->on_pointer_click(1060,530);t.tick();
    CHECK(t.http.count("/:/rate")==1&&t.shows("3.5 / 5"),"pointer selects draft without writing");
    t.frame();t.app->on_pointer_click(640,690);t.tick();
    CHECK(t.http.count("rating=7")==1&&star_areas()==initial,"pointer selects left half of fourth star");
    t.key(Key::Ok);t.key(Key::Ok);t.key(Key::Down);t.key(Key::Right);t.key(Key::Right);t.key(Key::Left);t.key(Key::Ok);t.tick();
    CHECK((star_areas()==std::array<int,5>{})&&t.http.count("rating=-1")==1,"remote removes personal rating");
    t.key(Key::Ok);t.key(Key::Down);t.key(Key::Ok);t.tick();
    CHECK(t.http.count("removeFromContinueWatching")==1&&t.http.count("scrobble")==0,"remove from Continue Watching preserves watched state");
    t.http.on("GET","/status/sessions/history/all",200,R"({"MediaContainer":{"totalSize":3,"Metadata":[{"ratingKey":"991","type":"movie","title":"History movie","viewedAt":1700000000,"accountID":1},{"ratingKey":"992","type":"episode","title":"History episode","viewedAt":1699999999,"accountID":1},{"ratingKey":"993","type":"movie","title":"Foreign title","viewedAt":1699999998,"accountID":2}]}})");
    c.nav.push(std::make_unique<screens::SettingsScreen>(c));t.tick();t.key(Key::Left);for(int i=0;i<5;++i)t.key(Key::Down);t.key(Key::Right);for(int i=0;i<2;++i)t.key(Key::Down);
    CHECK(t.shows("Watch history"),"account settings includes history");t.key(Key::Ok);for(int i=0;i<4;++i)t.tick();
    CHECK(t.shows("History movie")&&t.shows("History episode")&&!t.shows("Foreign title"),"history displays only active account movies and episodes");
    t.key(Key::Right);t.key(Key::Ok);CHECK(t.shows("History movie")&&!t.shows("History episode"),"movie filter applies to loaded history");
    t.key(Key::Down);t.key(Key::Ok);t.tick();CHECK(t.shows("Rating test"),"history entry opens normal details");
}

void test_watch_history_scroll(){
    Rig t;t.sign_in();auto& c=t.app->context();
    std::string first=R"({"MediaContainer":{"offset":0,"totalSize":11,"Metadata":[)";
    for(int i=0;i<8;++i){if(i)first+=",";first+="{\"ratingKey\":\""+std::to_string(500+i)+"\",\"type\":\"movie\",\"title\":\"History row "+std::to_string(i)+"\",\"viewedAt\":"+std::to_string(1700000000-i)+",\"accountID\":1}";}
    first+="]}}";
    t.http.on("GET","/status/sessions/history/all",200,first);
    c.nav.push(std::make_unique<screens::WatchHistoryScreen>(c));for(int i=0;i<5;++i)t.tick();
    CHECK(t.shows("History row 0")&&!t.shows("Next page")&&!t.shows("Previous page"),"history is a continuous list, not page controls");
    CHECK(t.http.count("/status/sessions/history/all")==1,"history waits for scrolling before loading more rows");
    CHECK(t.shows("History row 7")&&t.r.text_y("History row 7")+78<=ui::kScreenH-ui::kMargin&&t.r.text_y("History row 7")>900,"same-day history fills the safe area with eight complete rows");
    t.http.on("GET","/status/sessions/history/all",200,R"({"MediaContainer":{"offset":8,"totalSize":11,"Metadata":[{"ratingKey":"600","type":"episode","title":"Older episode","viewedAt":1699999991,"accountID":1},{"ratingKey":"601","type":"movie","title":"Older movie","viewedAt":1699999990,"accountID":1},{"ratingKey":"602","type":"movie","title":"Private foreign row","viewedAt":1699999989,"accountID":2}]}})");
    for(int i=0;i<10;++i){t.app->on_scroll(-1);t.tick();t.frame();}
    CHECK(t.shows("Older episode")&&t.shows("Older movie")&&!t.shows("Private foreign row"),"wheel scroll appends next server batch and excludes other accounts");
    CHECK(t.shows("History row 2")&&t.shows("End of history")&&t.r.text_y("Older movie")>900&&t.r.text_y("End of history")<250,"end of history backfills the viewport and keeps status above the rows");
    CHECK(t.http.count("/status/sessions/history/all")==2,"scroll prefetches next batch exactly once");
    bool offset_ok=false;for(const auto& req:t.http.log)if(req.url.find("/status/sessions/history/all")!=std::string::npos&&FakeHttp::header(req,"X-Plex-Container-Start")=="8")offset_ok=true;
    CHECK(offset_ok,"scroll advances by raw server record count");
    for(int i=0;i<10;++i){t.key(Key::Up);t.frame();}
    CHECK(t.shows("History row 0"),"previously loaded rows remain available when scrolling back");
    t.key(Key::Right);t.key(Key::Right);t.key(Key::Ok);
    CHECK(t.shows("Older episode")&&!t.shows("History row 0"),"episode filter searches across all accumulated batches");
    CHECK(t.http.count("/status/sessions/history/all")==2,"end of history does not repeatedly request exhausted batches");
}

void test_watch_history_initial_fill(){
    Rig t;t.sign_in();auto& c=t.app->context();
    std::string page=R"({"MediaContainer":{"offset":0,"totalSize":9,"Metadata":[)";
    for(int i=0;i<7;++i){if(i)page+=",";page+="{\"ratingKey\":\""+std::to_string(800+i)+"\",\"type\":\"movie\",\"title\":\"Initial row "+std::to_string(i)+"\",\"viewedAt\":"+std::to_string(1700000000-i)+",\"accountID\":1}";}
    page+="]}}";
    t.http.on("GET","/status/sessions/history/all",200,page);
    c.nav.push(std::make_unique<screens::WatchHistoryScreen>(c));
    for(int i=0;i<5&&t.http.count("/status/sessions/history/all")==0;++i)t.tick();
    t.http.on("GET","/status/sessions/history/all",200,R"({"MediaContainer":{"offset":7,"totalSize":9,"Metadata":[{"ratingKey":"807","type":"movie","title":"Initial row 7","viewedAt":1699999993,"accountID":1},{"ratingKey":"808","type":"episode","title":"Initial row 8","viewedAt":1699999992,"accountID":1}]}})");
    for(int i=0;i<5;++i)t.tick();
    CHECK(t.http.count("/status/sessions/history/all")==2&&t.shows("Initial row 7")&&t.r.text_y("Initial row 7")>900,"initial history fetch fills the viewport without input");
    CHECK(t.shows("Initial row 0")&&!t.shows("Initial row 8"),"initial auto-fill keeps first viewport at the beginning");
}

void test_watch_history_date_layout(){
    Rig t;t.sign_in();auto& c=t.app->context();
    std::string page=R"({"MediaContainer":{"offset":0,"totalSize":9,"Metadata":[)";
    for(int i=0;i<9;++i){if(i)page+=",";page+="{\"ratingKey\":\""+std::to_string(700+i)+"\",\"type\":\"movie\",\"title\":\"Daily row "+std::to_string(i)+"\",\"viewedAt\":"+std::to_string(1700000000-i*86400)+",\"accountID\":1}";}
    page+="]}}";
    t.http.on("GET","/status/sessions/history/all",200,page);
    c.nav.push(std::make_unique<screens::WatchHistoryScreen>(c));for(int i=0;i<5;++i)t.tick();
    CHECK(t.shows("Daily row 5")&&!t.shows("Daily row 6")&&t.r.text_y("Daily row 5")+78<=ui::kScreenH-ui::kMargin,"date headings consume layout space without clipping rows");
    const int row_y=t.r.text_y("Daily row 4");
    t.app->on_pointer_move(800,row_y+10);t.frame();
    CHECK(t.r.text_y("Daily row 4")==row_y,"hovering an already visible history row does not scroll it");
    for(int i=0;i<9;++i){t.key(Key::Down);t.frame();}
    CHECK(t.shows("Daily row 3")&&t.shows("Daily row 8")&&!t.shows("Daily row 2"),"last multi-date viewport backfills without clipping");
    for(int i=0;i<9;++i){t.key(Key::Up);t.frame();}
    CHECK(t.shows("Daily row 0")&&t.shows("Daily row 5"),"scrolling back restores the full first viewport");
}

void test_watch_history_mixed_dates_fixed_viewport(){
    Rig t;t.sign_in();auto& c=t.app->context();
    std::string page=R"({"MediaContainer":{"offset":0,"totalSize":12,"Metadata":[)";
    for(int i=0;i<12;++i){
        if(i)page+=",";
        const auto day=i<8?0:i<10?1:2;
        page+="{\"ratingKey\":\""+std::to_string(900+i)+"\",\"type\":\"movie\",\"title\":\"Mixed row "+std::to_string(i)+"\",\"viewedAt\":"+std::to_string(1700000000-day*86400-i)+",\"accountID\":1}";
    }
    page+="]}}";
    t.http.on("GET","/status/sessions/history/all",200,page);
    c.nav.push(std::make_unique<screens::WatchHistoryScreen>(c));for(int i=0;i<5;++i)t.tick();
    t.frame();
    const int first_y=t.r.text_y("Mixed row 3"),second_y=t.r.text_y("Mixed row 4");
    CHECK(first_y>=250&&second_y-first_y==91,"same-day rows use a fixed stride");
    for(int i=0;i<9;++i)t.key(Key::Down);
    t.frame();
    const int after_y=t.r.text_y("Mixed row 3"),delta=first_y-after_y;
    CHECK(after_y>=250&&delta==120&&second_y-t.r.text_y("Mixed row 4")==delta,"crossing a date boundary translates existing rows by the same offset");
    CHECK(!t.r.clipped_rows.empty()&&t.r.clipped_rows.front().y==250&&t.r.clipped_rows.back().y+t.r.clipped_rows.back().h==1000&&!t.r.clipping,"partial rows fill a fixed clipped viewport and clipping is restored");
    // The next date boundary lands inside the first group's fourth row.
    t.key(Key::Down);t.key(Key::Down);t.frame();
    if(t.r.clipped_rows.empty())return;
    const auto top=t.r.clipped_rows.front();
    CHECK(top.y==250&&top.h<84,"a partial leading row is retained instead of repacking the viewport");
    const int stable=t.r.text_y("Mixed row 4");
    t.app->on_pointer_move(800,top.y+1);t.frame();
    CHECK(t.r.text_y("Mixed row 4")==stable,"hovering a clipped row does not shift the list");
    auto* history=t.app->top();t.app->on_pointer_click(800,249);
    CHECK(t.app->top()==history,"a clipped row cannot be activated outside the viewport");
    for(int i=0;i<12;++i)t.key(Key::Down);
    t.frame();
    CHECK(t.r.has("Mixed row 11")&&!t.r.clipped_rows.empty()&&t.r.clipped_rows.back().y+t.r.clipped_rows.back().h==1000,"last record aligns with fixed bottom edge");
    for(int i=0;i<13;++i)t.key(Key::Up);
    t.frame();
    CHECK(t.r.text_y("Mixed row 3")==first_y&&t.r.text_y("Mixed row 4")==second_y,"returning to the beginning restores original document positions");
}

void test_multipart_playback(){
    const auto json=R"({"MediaContainer":{"Metadata":[{"ratingKey":"998","type":"movie","title":"Multipart","duration":120000,"Media":[{"id":"a","duration":120000,"Part":[{"id":11,"key":"/library/parts/11/file","duration":50000,"indexes":"sd"},{"id":12,"key":"/library/parts/12/file","duration":70000,"indexes":"sd"}]},{"id":"b","duration":120000,"Part":[{"id":21,"key":"/library/parts/21/file","duration":120000}]}]}]}})";
    auto item=plex::parse_page(*util::parse_json(json)).items.front();
    auto selected=plex::select_media_version(item,0);
    CHECK(selected&&selected->parts.size()==2&&selected->duration_ms==120000,"multipart version retains only its ordered files");
    if(!selected)return;
    auto map=plex::PartTimeline::make(selected->parts);
    CHECK(map&&map->index(49999)==0&&map->index(50000)==1&&map->length(1)==70000&&map->index(120000)==1,"multipart timeline maps boundaries");
    auto fresh=item;std::swap(fresh.versions[0],fresh.versions[1]);CHECK(plex::find_media_version(fresh,*selected)==1,"multipart version remaps by all ordered part identities");
    std::swap(fresh.versions[1].parts[0],fresh.versions[1].parts[1]);CHECK(!plex::find_media_version(fresh,*selected),"reordered multipart files are rejected");
    auto invalid=selected->parts;invalid[1].duration_ms=0;CHECK(!plex::PartTimeline::make(invalid),"unknown part duration does not invent a timeline");
    const std::string decision=R"({"MediaContainer":{"Metadata":[{"Media":[{"Part":[{"id":11,"decision":"directplay"},{"id":12,"decision":"transcode","videoDecision":"transcode"}]}]}]}})";
    CHECK(plex::PlexServer::parse_playback_decision(decision,12).mode=="Transcoding"&&plex::PlexServer::parse_playback_decision(decision,11).mode=="Direct Play"&&plex::PlexServer::parse_playback_decision(decision,99).mode=="Server decision unavailable","decision diagnostics use the requested file");
    auto settle=[](Rig& t){for(int i=0;i<8;++i)t.tick();};
    for(int quality:{0,1}){
        Rig t;t.sign_in();auto& c=t.app->context();c.settings.quality=quality;c.settings.post_play_recommendations=false;c.settings.allow_sleep_timer=true;
        t.http.on("GET","/library/metadata/998",200,json);t.http.on("GET","/transcode/universal/decision",200,"{}");
        c.nav.push(std::make_unique<screens::PlayerScreen>(c,item,0));settle(t);
        CHECK(t.player.duration_ms()==50000,"first file receives local duration");
        c.sleep_timer.set(app::SleepTimer::EndOfTitle,c.sleep_now(),true);
        if(!quality){
            t.http.on("GET","/library/parts/12/indexes/sd/",200,"IMG");
            t.player.seek_ms(40000);t.tick();t.app->on_key_down(Key::Right,false);t.frame();settle(t);t.frame();
            CHECK(t.http.count("/library/parts/12/indexes/sd/20000")>0&&t.player.position_ms()==40000,"cross-part preview uses destination part and local time without seeking");
            t.app->on_key_down(Key::Back,false);t.app->on_key_up(Key::Right);
        }
        t.player.seek_ms(49900);t.tick(100);settle(t);
        CHECK(t.player.loads==2&&t.player.duration_ms()==70000&&t.player.position_ms()==0,"first EOF loads second file at local zero");
        CHECK(c.sleep_timer.at_end()&&t.http.count("/:/scrobble")==0&&t.http.count("state=stopped")==1,"intermediate EOF retires session without completion");
        if(quality)CHECK(t.player.last_url.find("partIndex=1")!=std::string::npos&&t.http.count("/transcode/universal/stop?")==1,"transcode uses second part index and retires first");
        else CHECK(t.player.last_url.find("/library/parts/12/file")!=std::string::npos,"direct play opens second file");
        t.tick(2000);settle(t);CHECK(t.http.count("time=52000")>0,"second part reports combined Plex time");
        t.player.seek_ms(69900);t.tick(100);settle(t);CHECK(!c.sleep_timer.active()&&t.player.state()==webzy::PlaybackState::Idle&&t.http.count("/:/scrobble")==1,"end-of-title timer expires only at final EOF");
        c.nav.push(std::make_unique<screens::PlayerScreen>(c,item,62000));settle(t);
        CHECK(t.player.duration_ms()==(quality?58000:70000)&&t.player.position_ms()==(quality?0:12000),"resume maps global offset to second file local offset");
        if(quality)CHECK(t.player.last_url.find("offset=12")!=std::string::npos,"transcode resume uses local offset");
        t.key(Key::PlayPause);t.key(Key::Rewind);settle(t);t.key(Key::Rewind);settle(t);
        CHECK(quality?t.player.last_url.find("partIndex=0")!=std::string::npos:t.player.last_url.find("/library/parts/11/file")!=std::string::npos,"backward seek crosses file boundary");
        CHECK(t.player.state()==webzy::PlaybackState::Paused,"cross-part seek preserves paused state");
        t.key(Key::PlayPause);
        const auto loads=t.player.loads;const auto watched=t.http.count("/:/scrobble");
        t.http.on("POST","/:/timeline",200,R"({"MediaContainer":{"terminationCode":2001,"terminationText":"Stop multipart"}})");
        t.player.seek_ms(t.player.duration_ms()-100);t.tick(100);settle(t);
        CHECK(t.player.loads==loads&&t.shows("Stop multipart")&&t.http.count("/:/scrobble")==watched,"Plex termination at intermediate EOF prevents next part and watched status");
    }
}

void test_preplay_tracks(){
    Rig t;t.sign_in();auto& c=t.app->context();
    const std::string first=R"({"MediaContainer":{"Metadata":[{"ratingKey":"993","type":"movie","title":"Track test","duration":100000,"viewOffset":12000,"Media":[{"id":"a","duration":100000,"Part":[{"id":11,"key":"/library/parts/11/file","Stream":[{"id":41,"streamType":2,"index":1,"codec":"aac","language":"English","selected":true},{"id":42,"streamType":2,"index":2,"codec":"ac3","language":"Romanian"},{"id":43,"streamType":3,"index":3,"codec":"srt","language":"English","selected":true}]}]},{"id":"b","duration":100000,"Part":[{"id":22,"key":"/library/parts/22/file","Stream":[{"id":51,"streamType":2,"index":1,"codec":"aac","language":"German"}]}]}]}]}})";
    t.http.on("GET","/library/metadata/993",200,first);t.http.on("PUT","/library/parts/11",200,"");
    t.player.track_list={{7,"audio","English","eng","aac",2,true,false,false,"",1},{8,"audio","Romanian","rum","ac3",6,false,false,false,"",2},{9,"sub","English","eng","srt",0,true,false,false,"",3}};
    plex::MediaItem preview;preview.type="movie";preview.rating_key="993";
    c.nav.push(std::make_unique<screens::DetailScreen>(c,preview));for(int i=0;i<5;++i)t.tick();
    for(int i=0;i<4;++i)t.key(Key::Right);
    t.key(Key::Ok);
    CHECK(t.shows("More actions")&&t.shows("Audio")&&t.shows("Subtitles"),"preplay track choices in More for default version of multi-version movie");
    t.key(Key::Down);t.key(Key::Ok);CHECK(t.shows_part("Romanian")&&!t.shows_part("German"),"track menu lists only the selected version");
    t.key(Key::Down);t.key(Key::Back);CHECK(t.http.count("audioStreamID=42")==0,"preplay Back cancels without writing");
    t.key(Key::Down);t.key(Key::Ok);t.key(Key::Down);t.key(Key::Ok);t.tick();
    CHECK(t.http.count("audioStreamID=42&allParts=0")==1&&t.shows("More actions"),"preplay audio selection saves only selected part");
    t.key(Key::Down);t.key(Key::Down);t.key(Key::Ok);CHECK(t.shows_part("Search subtitles online"),"preplay subtitles offer search");
    t.key(Key::Up);t.key(Key::Ok);t.tick();CHECK(t.http.count("subtitleStreamID=0&allParts=0")==1,"preplay subtitle Off saves zero");
    t.key(Key::Back);for(int i=0;i<4;++i)t.key(Key::Left);t.key(Key::Ok);for(int i=0;i<8;++i)t.tick();
    CHECK(t.player.last_url.find("/library/parts/11/file")!=std::string::npos&&t.player.position_ms()==12000,"preplay choice preserves exact file and resume position");
    CHECK(!t.player.track_list[0].selected&&t.player.track_list[1].selected&&!t.player.track_list[2].selected,"explicit preplay audio and Off survive stale startup metadata");
    auto parsed=util::parse_json(first);auto item=plex::parse_page(*parsed).items.front();auto chosen=plex::preplay_target(item);
    CHECK(chosen&&plex::record_preplay_track(*chosen,true,42)&&plex::record_preplay_track(*chosen,false,0),"valid part-local intent can be recorded");
    auto other=plex::select_media_version(*chosen,1);CHECK(other&&!other->preplay_tracks.active()&&!plex::retain_preplay_tracks(*other,*chosen),"version change cannot leak explicit stream IDs");
    auto missing=*chosen;missing.parts.front().streams.clear();CHECK(!plex::retain_preplay_tracks(missing,*chosen),"missing explicit stream cannot silently fall back");
}

void test_preplay_subtitle_download(){
    Rig t;t.sign_in();auto& c=t.app->context();
    const std::string base=R"({"MediaContainer":{"Metadata":[{"ratingKey":"994","type":"movie","title":"Subtitle search test","duration":100000,"Media":[{"id":"a","duration":100000,"Part":[{"id":11,"key":"/library/parts/11/file","Stream":[{"id":41,"streamType":2,"index":1,"codec":"aac","language":"English","selected":true}]}]}]}]}})";
    auto fresh=base;const auto pos=fresh.find("true}");fresh.insert(pos+5,R"(,{"id":99,"streamType":3,"codec":"srt","language":"Romanian","languageCode":"ro","key":"/library/streams/99"})");
    t.http.on("GET","/library/metadata/994?",200,base);
    t.http.on("GET","/library/metadata/994/subtitles",200,R"({"MediaContainer":{"Stream":[{"key":"provider-key","codec":"srt","languageCode":"ro","displayTitle":"Romanian result","providerTitle":"Provider"}]}})");
    t.http.on("PUT","/library/metadata/994/subtitles",200,"");t.http.on("PUT","/library/parts/11",200,"");
    plex::MediaItem preview;preview.type="movie";preview.rating_key="994";
    c.nav.push(std::make_unique<screens::DetailScreen>(c,preview));for(int i=0;i<5;++i)t.tick();
    t.key(Key::Right);t.key(Key::Right);t.key(Key::Ok);t.key(Key::Down);t.key(Key::Down);t.key(Key::Ok);
    t.key(Key::Up);t.key(Key::Ok);CHECK(t.shows("Subtitle language"),"preplay search opens language selector");
    t.key(Key::Down);t.key(Key::Ok);t.tick();CHECK(t.shows_part("Romanian result")&&t.http.count("language=ro")==1,"preplay search uses selected language");
    t.http.on("GET","/library/metadata/994?",200,fresh);
    t.key(Key::Ok);t.tick();CHECK(t.shows_part("Romanian")&&t.http.count("key=provider-key")==1,"download refresh exposes actual external subtitle on selected file");
    CHECK(t.http.count("subtitleStreamID=99")==0,"download refresh does not guess an explicit selection");
    t.key(Key::Down);t.key(Key::Ok);t.tick();CHECK(t.http.count("subtitleStreamID=99&allParts=0")==1,"new downloaded track can be selected before playback");
}

void test_movie_versions(){
    Rig t;t.sign_in();
    const std::string first=R"({"MediaContainer":{"Metadata":[{"ratingKey":"901","type":"movie","title":"Versioned movie","editionTitle":"Extended Edition","duration":100000,"viewOffset":12000,"Media":[{"id":"a","videoResolution":"1080","Part":[{"id":11,"key":"/library/parts/11/file"}]},{"id":"b","duration":100000,"videoResolution":"4k","Part":[{"id":22,"key":"/library/parts/22/file"}]}]}]}})";
    t.http.on("GET","/library/metadata/901",200,first);
    plex::MediaItem preview;preview.type="movie";preview.rating_key="901";preview.title="Versioned movie";
    auto& c=t.app->context();c.nav.push(std::make_unique<screens::DetailScreen>(c,preview));t.tick();t.tick();
    CHECK(t.shows_part("Extended Edition")&&t.shows("Version"),"movie details shows edition and version selector");
    for(int i=0;i<3;++i)t.key(Key::Right);
    t.key(Key::Ok);
    CHECK(t.shows("Movie version"),"remote opens version selector");t.key(Key::Down);t.key(Key::Back);
    CHECK(t.shows_part("Version 1"),"Back cancels version choice");t.key(Key::Ok);t.key(Key::Down);t.key(Key::Ok);
    CHECK(t.shows_part("Version 2")&&t.shows_part("4K"),"remote selects second movie version");
    for(int i=0;i<3;++i)t.key(Key::Left);
    t.key(Key::Ok);t.tick();t.tick();t.tick();
    CHECK(t.player.last_url.find("/library/parts/22/file")!=std::string::npos&&t.player.position_ms()==12000,"chosen movie version starts exact file at resume offset");
    t.key(Key::Back);t.tick();t.tick();CHECK(t.shows_part("Version 2"),"selected version retained after returning to details");
    CHECK(!app::PreferredVersions::choice(t.storage,c.auth,preview).empty(),"explicit version persisted");
    t.key(Key::Back);t.tick();c.nav.push(std::make_unique<screens::DetailScreen>(c,preview));t.tick();t.tick();
    CHECK(t.shows_part("Version 2")&&t.shows_part("4K"),"reopening movie restores preferred version");
    t.key(Key::Back);t.tick();c.nav.push(std::make_unique<screens::PlayerScreen>(c,preview,12000));for(int i=0;i<5;++i)t.tick();
    CHECK(t.player.last_url.find("/library/parts/22/file")!=std::string::npos&&t.player.position_ms()==12000,"launch without details uses saved version");

}

void test_preferred_version_storage(){
    using app::PreferredVersions;
    app::MemoryStorage storage;app::AuthState auth;auth.server_id="server-a";auth.profile_uuid="profile-a";auth.token="private-token";
    plex::MediaItem item;item.rating_key="901";item.type="episode";
    plex::MediaVersion a,b;a.id="a";b.id="b";
    plex::MediaPart p,q,r;p.id=11;p.key="/library/parts/11/file";p.duration_ms=50000;
    q.id=22;q.key="/library/parts/22/file";q.duration_ms=50000;
    r.id=33;r.key="/library/parts/33/file";r.duration_ms=50000;
    a.parts={p};b.parts={q,r};item.versions={a,b};item.parts={p,q,r};
    auto selected=plex::select_media_version(item,1);
    CHECK(selected&&PreferredVersions::remember(storage,auth,*selected),"multipart choice persisted");
    auto text=storage.read(PreferredVersions::filename);CHECK(text&&text->find("private-token")==std::string::npos&&text->find("/library/parts/")==std::string::npos,"store contains identities, not tokens or paths");
    auto fresh=item;std::swap(fresh.versions[0],fresh.versions[1]);
    CHECK(PreferredVersions::restore(storage,auth,fresh)&&fresh.media_index==0&&fresh.parts.size()==2&&fresh.parts[0].id==22,"persistent choice remapped by ordered identity");
    auto other=auth;other.profile_uuid="profile-b";fresh=item;
    CHECK(!PreferredVersions::restore(storage,other,fresh),"profile scope isolated");
    other=auth;other.server_id="server-b";CHECK(!PreferredVersions::restore(storage,other,fresh),"server scope isolated");
    fresh.rating_key="902";CHECK(!PreferredVersions::restore(storage,auth,fresh),"episode scope isolated");
    fresh=item;fresh.type="movie";CHECK(!PreferredVersions::restore(storage,auth,fresh),"title type scope isolated");
    fresh=item;fresh.versions.pop_back();CHECK(!PreferredVersions::restore(storage,auth,fresh)&&!fresh.explicit_version,"removed preference falls back to default");
    fresh=item;std::swap(fresh.versions[1].parts[0],fresh.versions[1].parts[1]);CHECK(!PreferredVersions::restore(storage,auth,fresh),"part order must match");
    fresh=item;fresh.versions.push_back(b);CHECK(!PreferredVersions::restore(storage,auth,fresh),"ambiguous identity rejected");
    auto replacement=plex::select_media_version(item,0);CHECK(replacement&&PreferredVersions::remember(storage,auth,*replacement),"new explicit selection replaces previous choice");
    fresh=item;CHECK(PreferredVersions::restore(storage,auth,fresh)&&fresh.parts.size()==1&&fresh.parts[0].id==11,"replacement restored");
    storage.write(PreferredVersions::filename,"malformed");fresh=item;CHECK(!PreferredVersions::restore(storage,auth,fresh),"corrupt preference file ignored");
}

void test_episode_versions(){
    Rig t;t.sign_in();auto& c=t.app->context();
    auto page=[](const std::string& items){return R"({"MediaContainer":{"Metadata":[)"+items+"]}}";};
    const std::string base=R"({"ratingKey":"901","type":"episode","title":"Versioned episode","grandparentRatingKey":"900","parentRatingKey":"910","parentIndex":1,"index":1,"duration":100000,"viewOffset":12000,"Media":[)";
    const std::string a=R"({"id":"a","duration":100000,"videoResolution":"1080","Part":[{"id":11,"key":"/library/parts/11/file"}]})";
    const std::string b=R"({"id":"b","duration":100000,"videoResolution":"4k","Part":[{"id":22,"key":"/library/parts/22/file"}]})";
    const auto first=base+a+","+b+"]}";
    const auto reordered=base+b+","+a+"]}";
    const std::string second=R"({"ratingKey":"902","type":"episode","title":"Single-version episode","grandparentRatingKey":"900","parentRatingKey":"910","parentIndex":1,"index":2,"duration":100000,"Media":[{"id":"c","videoResolution":"720","Part":[{"key":"/library/parts/33/file"}]}]})";
    t.http.on("GET","/library/metadata/900?",200,page(R"({"ratingKey":"900","type":"show","title":"Versioned series"})"));
    t.http.on("GET","/library/metadata/900/children",200,page(R"({"ratingKey":"910","type":"season","title":"Season 1","index":1})"));
    t.http.on("GET","/library/metadata/900/allLeaves",200,page(first+","+second));
    t.http.on("GET","/library/metadata/901?",200,page(first));
    t.http.on("GET","/library/metadata/902?",200,page(second));
    plex::MediaItem preview;preview.type="episode";preview.rating_key="901";preview.grandparent_rating_key="900";
    c.nav.push(std::make_unique<screens::DetailScreen>(c,preview));for(int i=0;i<5;++i)t.tick();
    CHECK(t.shows("Episodes")&&t.shows("Version")&&t.shows_part("Version 1"),"episode browser exposes versions for the selected episode");
    for(int i=0;i<3;++i)t.key(Key::Right);
    t.key(Key::Ok);
    CHECK(t.shows("Episode version"),"remote opens episode version list");
    t.key(Key::Down);t.key(Key::Back);CHECK(t.shows_part("Version 1"),"cancel leaves episode version unchanged");
    t.key(Key::Ok);t.key(Key::Down);t.key(Key::Ok);
    CHECK(t.shows_part("Version 2")&&t.shows_part("4K"),"episode details reflect exact selected version");
    t.key(Key::Down);t.key(Key::Right);t.tick();
    CHECK(t.shows("Single-version episode")&&!t.shows("Version"),"another episode does not inherit selected version");
    t.key(Key::Left);t.tick();CHECK(t.shows_part("Version 2")&&t.shows_part("4K"),"returning to episode retains its own version choice");
    t.http.on("GET","/library/metadata/901?",200,page(reordered));
    t.key(Key::Ok);for(int i=0;i<5;++i)t.tick();
    CHECK(t.player.last_url.find("/library/parts/22/file")!=std::string::npos&&t.player.position_ms()==12000,"episode playback uses exact chosen part after metadata reorder and resumes at saved offset");
    t.key(Key::Back);for(int i=0;i<4;++i)t.tick();
    CHECK(t.shows_part("Version 1")&&t.shows_part("4K"),"episode choice survives playback return and remaps reordered index");
}

void test_watched_flow() {
    Rig t;
    t.http.on("GET", "/library/sections/1/all", 200, kWatchedMix);
    t.http.on("GET", "/library/metadata/501", 200, kSeenMovie);
    t.http.on("GET", "/:/unscrobble", 200, "");
    t.sign_in();
    t.key(Key::Ok); for(int i=0;i<3;++i)t.key(Key::Down); t.key(Key::Ok); t.tick(); t.tick();    // Movies library
    CHECK(t.shows("Seen") && t.shows("Half") && t.shows("Series"), "library with mixed watched states");
    CHECK(t.shows("\xE2\x9C\x93"), "watched item shows a check mark");
    CHECK(t.shows("6"), "show shows its unwatched episode count");

    t.key(Key::Ok); t.tick();                                  // open "Seen" (ratingKey 501)
    CHECK(t.shows("Play"), "watched movie offers Play");
    t.key(Key::Right); CHECK(t.shows("Mark unwatched"), "watched icon exposes its action on focus"); t.key(Key::Ok); t.tick(); t.tick();
    CHECK(t.http.count("/:/unscrobble") == 1, "toggling a watched item sends unscrobble");
    CHECK(t.http.count("key=501") >= 1, "for that item");
    t.key(Key::Back);
    t.tick(); t.tick();
    CHECK(t.shows("Seen"), "library shown again (and refreshed)");
    CHECK(t.http.count("X-Plex-Container-Start=0") >= 2, "library reloaded when returning to it");
    plex::MediaItem movie;movie.type="movie";movie.title="Alpha";movie.rating_key="101";
    auto& c=t.app->context();c.nav.push(std::make_unique<screens::DetailScreen>(c,movie));t.tick();t.tick();
    t.key(Key::Right);t.key(Key::Right);t.key(Key::Ok);
    CHECK(t.shows("Are you sure you want to mark this movie as watched?"),"movie watched confirmation uses movie type");
    const auto count=t.http.count("/:/scrobble");t.key(Key::Right);t.key(Key::Ok);t.tick();
    CHECK(t.http.count("/:/scrobble")==count+1,"explicit confirmation sends movie scrobble");

}

void test_live_tv_visibility() {
    Rig t;
    t.http.on("GET", "/livetv/dvrs", 200, R"({"MediaContainer":{"size":0}})");
    t.sign_in(); t.tick(); t.key(Key::Ok);
    CHECK(!t.shows("Live TV"), "Home hides Live TV with no DVR");
    auto* home = dynamic_cast<screens::HomeScreen*>(t.app->top());
    CHECK(home != nullptr, "Home remains available without DVR");
    if (!home) return;
    t.http.on("GET", "/livetv/dvrs", 200, kDvrs);
    home->on_resume(); t.tick();
    CHECK(t.shows("Live TV"), "Home refresh reveals newly configured DVR");
    t.http.on("GET", "/livetv/dvrs", 200, R"({"MediaContainer":{"Dvr":[]}})");
    home->on_resume(); t.tick();
    CHECK(!t.shows("Live TV"), "Home refresh hides removed DVR");
    t.http.on("GET", "/livetv/dvrs", 403, "forbidden");
    home->on_resume(); t.tick();
    CHECK(!t.shows("Live TV"), "Home hides inaccessible DVR");
    Rig e;emby_fixture(e);emby_library_fixture(e);auto& ec=e.app->context();
    const auto session=emby::Session{"https://emby.example.com/emby","emby-srv","Emby test","emby-user","Viewer","emby-token"};
    ec.emby_profiles.put(session,true);ec.emby_profiles.standalone_selected=session.scope().key();ec.emby_profiles.save(e.storage);
    e.http.on("GET","/LiveTv/Info",200,R"({"IsEnabled":true,"EnabledUsers":["emby-user"]})");
    e.http.on("GET","/LiveTv/Channels",200,R"({"Items":[{"Id":"301","Name":"News channel","ChannelNumber":"7","ChannelType":"TV"}],"TotalRecordCount":1})");
    e.http.on("GET","/LiveTv/Programs",200,R"({"Items":[],"TotalRecordCount":0})");
    e.app->start();for(int i=0;i<5;++i)e.tick();
    auto cat=ec.catalog(provider::Kind::Emby);CHECK(bool(cat),"Emby TV test has active profile");if(!cat)return;
    open_home_destination(e,"Live TV");for(int i=0;i<3;++i)e.tick();CHECK(e.shows("News channel"),"configured Emby channels appear in shared guide without EPG");
    e.http.on("POST","/Items/301/PlaybackInfo",200,R"({"PlaySessionId":"tv-session","MediaSources":[{"Id":"tv-source","LiveStreamId":"tv-stream","SupportsTranscoding":true}]})");
    e.http.on("GET","/Videos/301/master.m3u8",200,"#EXTM3U\n#EXT-X-TARGETDURATION:4\n#EXT-X-MEDIA-SEQUENCE:10\n#EXTINF:4.0,\n10.ts\n#EXTINF:4.0,\n11.ts\n#EXTINF:4.0,\n12.ts\n");
    e.http.on("POST","/LiveStreams/Close",204,"");e.http.on("DELETE","/Videos/ActiveEncodings",204,"");
    auto tune=emby::live_tune(*cat,"301");CHECK(bool(tune),"Emby channel has independent tune identity");if(!tune)return;
    auto stream=emby::live_stream(*cat,*tune,20000,"1920x1080",true,{});
    auto rewind=emby::live_stream(*cat,*tune,20000,"1920x1080",true,4);
    CHECK(stream&&rewind&&stream->hls_sequence==12&&rewind->hls_sequence==11&&rewind->transcode_session==stream->transcode_session&&e.http.count("/Items/301/PlaybackInfo")==1,"Emby seek selects retained segment within the existing stream");
    (void)emby::live_checkin(*cat,*tune,"stopped",0);CHECK(e.http.count("/LiveStreams/Close")==1,"Emby stop releases stream once");
}

void test_live_tv_flow() {
    platform::env_set("TZ", "UTC", true);
#ifdef _WIN32
    _tzset();
#else
    tzset();
#endif
    Rig t;
    t.http.on("GET", "/livetv/dvrs", 200, kDvrs);
    t.http.on("GET", "/media/providers", 200, kProviders);
    t.http.on("GET", "/lineups/plex/channels", 200, kChannels);
    t.http.on("GET", "/tv.plex.providers.epg.cloud:3/grid", 200, kGrid);
    t.http.on("POST", "/tune", 200, kTune);
    t.http.on("GET", "/transcode/universal/decision", 200, R"({"MediaContainer":{"transcodeDecisionText":"Requested quality limit","Metadata":[{"Media":[{"videoCodec":"h264","audioCodec":"aac","Part":[{"decision":"transcode","videoDecision":"transcode","audioDecision":"copy"}]}]}]}})");
    t.http.on("GET", "/:/timeline", 200, "");
    t.http.on("GET", "/media/subscriptions?", 200, kRules);
    t.http.on("GET", "/media/subscriptions/scheduled", 200, kGrabs);
    t.http.on("GET", "/media/subscriptions/template", 200, kTemplates);
    t.http.on("POST", "/media/subscriptions?", 200, "{}");
    t.http.on("DELETE", "/media/grabbers/operations/op1", 200, "");
    t.sign_in();
    t.app->context().now_epoch = [] { return static_cast<int64_t>(1700000000); };
    t.app->context().settings.audio_boost=350;t.app->context().settings.live_quality=3;t.player.local_gain=true;
    t.tick(); t.tick();
    t.key(Key::Ok);
    CHECK(t.shows("Live TV"), "Home drawer offers Live TV when the server has a DVR");
    for(int i=0;i<5;++i)t.key(Key::Down); // Live TV after Search, Discover, Watchlist and libraries
    t.key(Key::Ok); t.tick(); t.tick();
    CHECK(t.shows("What's On") && t.shows("Guide") && t.shows("Recordings"), "Live TV tabs");
    CHECK(t.shows("Show X") && t.shows("Late Film"), "What's On lists what is airing");
    t.app->on_pointer_move(490, 150);    // hover the Guide tab chip
    t.app->on_pointer_move(500, 155);
    CHECK(t.shows("Late Film") && !t.shows_part("Program options"), "hovering a tab does not switch it");
    t.app->on_pointer_move(300, 350);    // back onto the first card
    CHECK(t.shows("Late Film"), "still on What's On");
    CHECK(t.shows("2.1  TWO") && t.shows("10  Ten"), "channel labels, sorted by number");
    CHECK(!t.shows("THREE") && !t.shows("3.1  THREE"), "channels disabled in the DVR lineup are hidden");

    // --- watch from start
    t.key(Key::Ok);
    CHECK(t.shows("Watch live") && t.shows("Remove recording"), "sheet for an airing program already scheduled to record");
    const int deletes=t.http.count("/media/subscriptions/55");
    t.key(Key::Right);t.key(Key::Ok);
    CHECK(t.shows_part("Remove the recording of Show X?")&&t.shows("Yes")&&t.shows("No"),"program removal asks for confirmation");
    t.key(Key::Ok);CHECK(t.http.count("/media/subscriptions/55")==deletes,"default No leaves recording untouched");
    t.key(Key::Ok);t.key(Key::Right);t.key(Key::Ok);t.key(Key::Back);
    CHECK(t.http.count("/media/subscriptions/55")==deletes,"Back cancels recording removal");
    t.key(Key::Ok);
    t.key(Key::Right); t.key(Key::Right); t.key(Key::Ok);
    CHECK(t.shows("Unfavorite") && t.storage.read("channel-favorites.json").has_value(), "favorite saved from program options");
    t.key(Key::Ok);
    CHECK(t.shows("Favorite"), "favorite can be removed");
    t.key(Key::Left); t.key(Key::Left);
    t.key(Key::Ok);                    // Watch live -> tune
    t.tick(); t.tick();
    CHECK(t.shows("Watch from start (16 min ago)"), "buffered history offers watch-from-start");
    t.key(Key::Ok);                    // from start
    t.tick(); t.tick();
    CHECK(t.player.state() == webzy::PlaybackState::Playing, "live stream playing");
    t.key(Key::Green);CHECK(t.shows("Playback information")&&!t.shows("Live statistics")&&t.player.statistics_queries==0,"Live TV ordinary Info remains with advanced statistics Off");t.key(Key::Back);
    t.app->context().settings.advanced_playback_statistics=true;
    t.player.statistics.buffered_bytes=2*1048576;t.player.statistics.buffer_capacity_bytes=4*1048576;
    t.key(Key::Green);CHECK(t.shows("Live statistics")&&t.shows("2 MiB / 4 MiB"),"Live TV uses actual small-cache diagnostics");
    t.key(Key::Back);CHECK(!t.shows("Live statistics")&&t.player.state()==webzy::PlaybackState::Playing,"Live TV Back closes Info without releasing tuner");
    CHECK(t.player.last_url.find("maxVideoBitrate=8000")!=std::string::npos&&t.app->context().settings.quality==0,"Live TV starts at its independent preferred quality");
    CHECK(t.player.boost==350&&t.player.last_url.find("audioBoost=100")!=std::string::npos,"native live gain applied once locally, no double server boost");
    CHECK(t.player.last_url.find("start.m3u8") != std::string::npos && t.player.last_url.find("offset=1000") != std::string::npos, "stream started at the program start offset");
    t.tick(10000); t.tick();
    bool beat = false;
    for (auto& rq : t.http.log) if (rq.url.find("/:/timeline") != std::string::npos && rq.url.find("state=playing") != std::string::npos && rq.url.find("livetv%2Fsessions%2Fabc") != std::string::npos) beat = true;
    CHECK(beat, "heartbeat keeps the tuner session alive");
    CHECK(!t.shows_part("-16:"), "overlay hides itself after a few seconds");
    t.app->on_pointer_move(500, 500);    // moving the pointer reveals the controls
    CHECK(t.shows_part("-16:"), "overlay shows how far behind live");
    t.frame();CHECK(t.r.last_text_box(ui::wall_clock_text(1700000000,24)).y==48,"Live TV overlay has current wall time at upper right");
    t.app->context().settings.clock_format=0;t.frame();CHECK(t.r.last_text_box(ui::wall_clock_text(1700000000,24)).y!=48,"Live TV respects clock Off");t.app->context().settings.clock_format=24;
    // --- live quality from the in-player menu: keeps the time-shifted position, persists as the default
    t.key(Key::Up);
    CHECK(!t.shows_part("-16:"), "live Up hides visible timeline controls");
    t.key(Key::Up); CHECK(t.shows_part("-16:"), "live Up reveals hidden controls");
    t.key(Key::Yellow);
    CHECK(t.shows("Quality") && t.shows_part("* 8 Mbps (1080p)"), "live player has the options menu");
    t.key(Key::Down);
    t.key(Key::Ok); t.tick(); t.tick();
    CHECK(t.player.last_url.find("maxVideoBitrate=4000") != std::string::npos && t.player.last_url.find("videoResolution=1280x720") != std::string::npos, "live stream restarted at the chosen quality");
    CHECK(t.player.last_url.find("offset=1010") != std::string::npos, "restart keeps the time-shifted position (10 s further on)");
    auto saved_q = util::parse_json(*t.storage.read("settings.json"));
    CHECK(saved_q && saved_q->get("liveQuality").as_int() == 4 && saved_q->get("quality").as_int()==0, "live quality choice saved independently of movie quality");
    const auto session_start=t.player.last_url.find("&session=");
    const auto session_end=t.player.last_url.find('&',session_start+1);
    const auto live_session=session_start==std::string::npos?std::string{}:t.player.last_url.substr(session_start,session_end-session_start);
    const int tunes_before_seek=t.http.count("/tune"),stops_before_seek=t.http.count("state=stopped"),seeks_before=t.player.seek_calls;
    t.key(Key::PlayPause);t.app->on_key(Key::Forward);
    CHECK(t.player.state()==webzy::PlaybackState::Paused&&t.player.last_url.find(live_session)!=std::string::npos&&t.shows("BUFFERING")&&!t.shows("Seeking..."),"DVR seek keeps the old stream and regular controls while negotiating");
    t.tick();t.tick();
    CHECK(t.player.state()==webzy::PlaybackState::Paused&&t.player.last_url.find("offset=1040")!=std::string::npos&&!live_session.empty()&&t.player.last_url.find(live_session)!=std::string::npos,"paused DVR forward seek reopens at exact offset in the same transcode session");
    t.key(Key::Rewind);t.tick();t.tick();
    CHECK(t.player.state()==webzy::PlaybackState::Paused&&t.player.last_url.find("offset=1030")!=std::string::npos,"paused DVR backward seek lands at the earlier offset");
    t.http.on("GET","/:/timeline",200,R"({"MediaContainer":{"CaptureBuffer":{"TranscodeSession":{"timeStamp":1699998000,"minOffsetAvailable":20,"maxOffsetAvailable":1990}}}})");
    t.tick(3000);t.tick();t.frame();
    t.app->on_pointer_click(1839,915);t.tick();t.tick();
    CHECK(t.player.state()==webzy::PlaybackState::Paused&&t.player.last_url.find("offset=1989")!=std::string::npos,"timeline can seek to updated available live edge while paused");
    t.key(Key::PlayPause);
    CHECK(t.player.state()==webzy::PlaybackState::Playing&&t.player.seek_calls==seeks_before&&t.http.count("/tune")==tunes_before_seek&&t.http.count("state=stopped")==stops_before_seek,"DVR seeking never relies on local HLS seek or releases the tuner; resume plays");
    t.http.on("GET","/:/timeline",200,"");
    const int switch_stopped=t.http.count("state=stopped"), transcoder_stopped=t.http.count("/video/:/transcode/universal/stop");
    t.app->on_key(Key::Digit1);t.app->on_key(Key::Digit0);
    CHECK(t.shows("Channel 10"),"numeric entry shows exact requested channel without tuning early");
    t.app->on_key(Key::Ok);
    CHECK(t.shows("Starting Ten...")&&!t.shows("Starting TWO..."),"loading label shows destination channel before tune completes");
    t.tick();t.tick();
    CHECK(t.player.state()==webzy::PlaybackState::Playing&&t.shows("10  Ten"),"next channel starts within live player");
    CHECK(t.http.count("state=stopped")==switch_stopped+1,"channel switch releases previous tuner");
    CHECK(t.http.count("/video/:/transcode/universal/stop")==transcoder_stopped,"channel switch does not explicitly stop Plex tuner transcoder");
    CHECK(t.shows_part("Next ·")&&t.shows_part("Late Film"),"mini guide uses the next airing on the playing channel");
    t.key(Key::LastChannel);t.tick();t.tick();
    CHECK(t.player.state()==webzy::PlaybackState::Playing&&t.shows("2.1  TWO"),"last channel returns to the previous tuned channel");
    t.player.frames=true;const int guide_tunes=t.http.count("/tune"),guide_stopped=t.http.count("state=stopped");
    t.key(Key::Guide);t.tick();t.tick();
    CHECK(t.shows("Guide")&&t.shows("Now playing")&&t.shows("2.1  TWO")&&t.shows("Show X"),"in-player EPG opens with active channel");
    CHECK(t.r.last_video.x==1392&&t.r.last_video.y==24&&t.r.last_video.w==448&&t.r.last_video.h==252,"actual desktop frame draws into top-right preview");
    CHECK(t.http.count("/tune")==guide_tunes&&t.http.count("state=stopped")==guide_stopped,"guide preview reuses the existing tuner");
    t.key(Key::Green);CHECK(t.shows("Guide filters"),"filters are accessible in the in-player guide");
    for(int i=0;i<3;++i)t.key(Key::Down);
    t.key(Key::Ok);
    CHECK(t.shows("Filters: Movies")&&t.shows("Late Film")&&!t.shows("Show X"),"in-player guide filters the airings without retuning");
    CHECK(t.http.count("/tune")==guide_tunes&&t.http.count("state=stopped")==guide_stopped,"changing filter leaves live tuner alone");
    t.key(Key::Back);CHECK(t.player.state()==webzy::PlaybackState::Playing&&!t.shows("Now playing")&&t.r.last_video.w==1920,"Back closes guide and restores fullscreen without stopping");
    t.key(Key::Down);for(int i=0;i<4;++i)t.key(Key::Right);CHECK(t.shows("Guide"),"guide action available in remote player controls");
    t.key(Key::Ok);t.tick();t.tick();t.key(Key::Down);t.key(Key::Ok);t.tick();t.tick();
    CHECK(t.player.state()==webzy::PlaybackState::Playing&&t.shows("10  Ten"),"selecting another airing in guide changes active channel");
    t.key(Key::Red);t.tick();t.tick();t.player.frames=false;
    CHECK(t.shows("2.1  TWO"),"channel selection still works after guide");
    const int stopped0 = t.http.count("state=stopped");
    t.key(Key::Back);
    CHECK(t.http.count("state=stopped") == stopped0 + 1, "leaving releases the tuner");
    CHECK(t.shows("What's On"), "back on the Live TV screen");

    // --- watch live (second channel), then back out of the choice
    t.key(Key::Right); t.key(Key::Ok);
    t.key(Key::Ok); t.tick(); t.tick();
    CHECK(t.shows("Watch live"), "choice shown for the second channel too");
    t.key(Key::Right); t.key(Key::Ok);   // Watch live
    t.tick(); t.tick();
    CHECK(t.player.last_url.find("offset=") == std::string::npos, "live edge has no offset");
    CHECK(t.player.last_url.find("maxVideoBitrate=4000") != std::string::npos, "the saved quality applies to the next channel");
    t.key(Key::Back);
    t.key(Key::Left); t.key(Key::Ok); t.key(Key::Ok); t.tick(); t.tick();
    const int stopped1 = t.http.count("state=stopped");
    t.key(Key::Back);                    // decline the choice
    CHECK(t.http.count("state=stopped") == stopped1 + 1, "declining the choice releases the tuner");
    t.key(Key::Back);                    // close the sheet

    // --- guide + record
    t.key(Key::Up);                      // tab bar
    t.key(Key::Right);                   // Guide
    t.key(Key::Down);
    CHECK(t.shows("2.1") && t.shows("Show X"), "guide grid shows channels and programs");
    t.key(Key::Down);                    // second channel, airing now
    t.key(Key::Ok);
    CHECK(t.shows("Record") && t.shows("Watch live"), "sheet for a program that is not scheduled");
    t.key(Key::Right);                   // Record
    t.key(Key::Ok); t.tick(); t.tick();
    CHECK(t.shows("Record this episode") && t.shows("Record all new episodes"), "recording options come from the server template");
    t.key(Key::Ok); t.tick(); t.tick(); t.tick();
    CHECK(t.shows("Recording destination"), "recording destination picker");
    t.key(Key::Ok); t.tick(); t.tick(); t.tick();
    CHECK(t.shows("Recording scheduled"), "confirmation shown");
    bool posted = false;
    for (auto& rq : t.http.log) if (rq.method == "POST" && rq.url.find("/media/subscriptions?") != std::string::npos && rq.url.find("type=4") != std::string::npos) posted = true;
    CHECK(posted, "recording rule created on the server");

    // --- recordings manager
    t.key(Key::Up); t.key(Key::Up);      // to the tab bar
    t.key(Key::Right);                   // Recordings
    t.key(Key::Down);                    // into the sub-tabs
    CHECK(t.shows("Upcoming (2)") && t.shows("Rules (2)"), "recordings sub-tabs with counts");
    t.key(Key::Down);                    // first upcoming recording
    CHECK(t.shows("Today") && t.shows("Show X") && t.shows_part("RECORDING 12%"), "upcoming recordings grouped by day, in-progress one marked");
    CHECK(t.shows_part("Recording now"), "detail panel for the selected recording");
    t.key(Key::Right);                   // focus the panel button
    t.key(Key::Ok);
    CHECK(t.shows_part("Stop and delete the recording of Show X"), "confirmation before cancelling");
    t.key(Key::Left); t.key(Key::Ok); t.tick(); t.tick();
    CHECK(t.http.count("/media/grabbers/operations/op1") == 1, "recording cancelled on the server");

    t.key(Key::Left); t.key(Key::Up);    // back to the list, then the sub-tabs
    t.key(Key::Right);                   // Rules
    t.key(Key::Down);
    CHECK(t.shows("Records new episodes only") && t.shows_part("2 upcoming"), "rules show what they record and how many are upcoming");
    CHECK(t.shows_part("Saved to: DVR TV") && t.shows_part("Storage used: 2.0 GB"), "rule detail panel");
    t.key(Key::Right); t.key(Key::Ok);
    CHECK(t.shows("Manage recording rule"), "rule management sheet");
    t.key(Key::Down);t.key(Key::Down);t.key(Key::Ok);
    CHECK(t.shows_part("Delete the recording rule for Show X"), "confirmation before deleting a rule");
    t.key(Key::Left); t.key(Key::Ok); t.tick(); t.tick();
    bool deleted = false;
    for (auto& rq : t.http.log) if (rq.method == "DELETE" && rq.url.find("/media/subscriptions/12") != std::string::npos) deleted = true;
    CHECK(deleted, "rule deleted on the server");
    t.key(Key::Back); t.key(Key::Back);
    CHECK(t.shows("Continue Watching"), "Back returns home");

    // --- hovering never switches tabs; clicking does
    t.key(Key::Ok); t.key(Key::Ok); t.tick(); t.tick();  // reopen drawer, select Live TV
    t.frame();
    t.app->on_pointer_click(490, 150);   // click the Guide tab
    t.tick();
    CHECK(t.shows("Tue 14 Nov") && t.shows("Show X"), "clicking a tab switches to it (guide shows the day and details)");
    // Cancel a tune before its result is delivered, then leave the screen entirely.
    t.key(Key::Down);t.app->on_key(Key::Ok);t.app->on_key(Key::Ok);
    const int pending_stop=t.http.count("state=stopped");
    t.app->on_key(Key::Back);t.app->on_key(Key::Back);t.tick();t.tick();
    CHECK(t.shows("Continue Watching"),"Back exits Live TV while a tune is pending");
    CHECK(t.http.count("state=stopped")==pending_stop+1,"late tuner result released even after screen destruction");
}

void test_guide_filters_and_favorite_order(){
    Rig t;
    t.http.on("GET","/livetv/dvrs",200,kDvrs);t.http.on("GET","/media/providers",200,kProviders);
    t.http.on("GET","/lineups/plex/channels",200,kChannels);
    std::string grid=kGrid;auto pos=grid.find("\"summary\":\"First.\"");
    grid.insert(pos,"\"Genre\":[{\"tag\":\"Sports\"}],\"live\":true,");
    t.http.on("GET","/tv.plex.providers.epg.cloud:3/grid",200,grid);
    t.http.on("GET","/media/subscriptions?",200,kRules);t.http.on("GET","/media/subscriptions/scheduled",200,kGrabs);
    t.sign_in();t.tick();t.tick();auto& c=t.app->context();c.now_epoch=[] {return int64_t(1700000000);};
    app::ChannelFavorites favorites;favorites.load(t.storage,c.auth.server_id,c.auth.profile_uuid);
    CHECK(favorites.toggle(t.storage,"2.1")&&favorites.toggle(t.storage,"10"),"favorite list initially preserves insertion order");
    app::ChannelFavorites other;other.load(t.storage,c.auth.server_id,"other-profile");
    CHECK(!other.contains("2.1")&&other.toggle(t.storage,"unrelated"),"favorite order is profile scoped");
    c.nav.push(std::make_unique<screens::LiveTvScreen>(c,false,true));for(int i=0;i<5;++i)t.tick();
    CHECK(t.shows("Filters: All channels")&&t.shows("Show X")&&t.shows("Late Film"),"guide offers filters with all programs initially");
    auto choose=[&](int from,int to){t.key(Key::Green);for(int i=from;i<to;++i)t.key(Key::Down);for(int i=from;i>to;--i)t.key(Key::Up);t.key(Key::Ok);};
    choose(0,3);CHECK(t.shows("Filters: Movies")&&t.shows("Late Film")&&!t.shows("Show X"),"movie filter excludes episode airings");
    choose(3,5);CHECK(t.shows("Filters: Sports")&&t.shows("Show X")&&!t.shows("Late Film"),"sports filter uses Plex genre metadata");
    choose(5,6);CHECK(t.shows("No matching guide programs"),"empty filter is explicit");
    t.key(Key::Ok);CHECK(t.shows("No matching guide programs"),"empty guide cannot activate a hidden program");
    choose(6,2);CHECK(t.shows("Filters: HD channels")&&t.shows("Late Film")&&!t.shows("Show X"),"HD filter uses channel metadata");
    choose(2,9);CHECK(t.shows("Filters: Scheduled recordings")&&t.shows("Show X")&&!t.shows("Late Film"),"recording filter uses actual subscription ID");
    choose(9,0);CHECK(t.shows("Late Film")&&t.shows("Show X"),"all channels restores full guide");
    t.frame();t.app->on_pointer_click(1200,150);CHECK(t.shows("Guide filters"),"pointer opens guide filters");
    for(int i=0;i<10;++i)t.key(Key::Down);
    t.key(Key::Ok);
    CHECK(t.shows("Reorder favorites")&&t.shows("2.1  TWO")&&t.shows("10  Ten"),"reorder list shows saved channels");
    t.key(Key::Ok);CHECK(t.shows("Move down"),"first favorite can move down");t.key(Key::Ok);
    t.key(Key::Back);t.key(Key::Back);t.key(Key::Back);t.key(Key::Down);
    t.frame();CHECK(t.r.text_y("* 10")>=0&&t.r.text_y("* 10")<t.r.text_y("* 2.1"),"favorite order immediately changes guide rows");
    favorites.load(t.storage,c.auth.server_id,c.auth.profile_uuid);other.load(t.storage,c.auth.server_id,"other-profile");
    CHECK(favorites.rank("10")<favorites.rank("2.1")&&other.contains("unrelated"),"new order persists without changing other profiles");
    choose(0,1);CHECK(t.shows("Filters: Favorites")&&t.shows("Late Film")&&t.shows("Show X"),"favorites filter includes saved channels");
    t.key(Key::Back);c.nav.push(std::make_unique<screens::LiveTvScreen>(c,false,true));for(int i=0;i<5;++i)t.tick();t.frame();
    CHECK(t.r.text_y("* 10")>=0&&t.r.text_y("* 10")<t.r.text_y("* 2.1"),"order survives reopening guide");
    // First row is Ten after reordering. Open its options and assign it to a custom group.
    t.key(Key::Yellow);for(int i=0;i<3;++i)t.key(Key::Right);t.key(Key::Ok);
    CHECK(t.shows("Add to Group 1"),"program options open editable channel groups");
    t.key(Key::Ok);CHECK(t.shows("Remove from Group 1"),"channel group membership changes immediately");
    t.key(Key::Back);t.key(Key::Back);choose(0,11);
    CHECK(t.shows("Filters: Group 1")&&t.shows("Late Film")&&!t.shows("Show X"),"group filter uses saved channel identities");
    // The following airing of Ten begins at 1700005000, not the current airing.
    t.key(Key::Right);t.key(Key::Yellow);for(int i=0;i<3;++i)t.key(Key::Right);t.key(Key::Ok);
    CHECK(t.shows("Reminder set"),"future program reminder is scheduled");
    c.now_epoch=[] {return int64_t(1700005000);};t.tick();
    CHECK(t.shows("Program reminder")&&t.shows_part("Late Film"),"reminder appears when the airing begins");
}

void open_alpha_player(Rig& t) {
    t.http.on("GET", "/library/metadata/101", 200, kMetaStreams);
    t.http.on("GET", "/transcode/universal/decision", 200, R"({"MediaContainer":{"transcodeDecisionText":"Requested quality limit","Metadata":[{"Media":[{"videoCodec":"h264","audioCodec":"aac","Part":[{"decision":"transcode","videoDecision":"transcode","audioDecision":"copy"}]}]}]}})");
    t.key(Key::Down); t.key(Key::Right); t.key(Key::Ok); t.tick();   // Alpha detail
    t.key(Key::Ok);                                                // Resume from 2:00
}

void test_playback_bookmarks(){
    using app::Bookmarks;
    app::MemoryStorage storage;
    CHECK(!app::load_settings(storage).playback_bookmarks,"bookmarks default Off");
    storage.write("settings.json",R"({"playbackBookmarks":"true"})");
    CHECK(!app::load_settings(storage).playback_bookmarks,"invalid bookmark preference defaults Off");
    auto preferences=app::PlaybackSettings{};preferences.playback_bookmarks=true;
    app::save_profile_settings(storage,"profile",preferences,true);
    CHECK(app::load_profile_settings(storage,"profile").playback_bookmarks&&!app::load_profile_settings(storage,"other").playback_bookmarks,"bookmark preference is isolated by profile");
    preferences.playback_bookmarks=false;app::save_profile_settings(storage,"profile",preferences,true);
    CHECK(!app::load_profile_settings(storage,"profile").playback_bookmarks,"bookmark Off persists");
    provider::Ref ref{{provider::Kind::Plex,"server","profile"},provider::Resource::Item,"101"};
    const auto key=Bookmarks::key(ref,"movie");
    auto foreign=ref;foreign.scope.user="other";auto emby=ref;emby.scope.kind=provider::Kind::Emby;auto server=ref;server.scope.server="other";auto episode=ref;episode.id="102";
    CHECK(!key.empty()&&Bookmarks::key(ref,"show").empty()&&Bookmarks::key({},"movie").empty(),"only scoped movies and episodes can be bookmarked");
    CHECK(Bookmarks::save(storage,key,{{12345,"Scene"},{900,"Opening"}}),"persist bookmark positions and titles");
    auto saved=Bookmarks::load(storage,key);CHECK(saved.size()==2&&saved.front().position==900&&saved.back().title=="Scene","bookmarks sorted by exact positions");
    CHECK(Bookmarks::load(storage,Bookmarks::key(foreign,"movie")).empty()&&Bookmarks::load(storage,Bookmarks::key(emby,"movie")).empty()&&Bookmarks::load(storage,Bookmarks::key(server,"movie")).empty()&&Bookmarks::load(storage,Bookmarks::key(episode,"episode")).empty(),"bookmark scope isolates provider, server, profile and item");
    CHECK(!Bookmarks::save(storage,key,{{0,"a"},{0,"b"}})&&!Bookmarks::save(storage,key,{{-1,"a"}})&&!Bookmarks::save(storage,key,{{10,""}}),"reject invalid and duplicate bookmark entries");
    ui::BookmarkPanel panel;int calls=0;int64_t target=-1;auto seek=[&](int64_t pos){++calls;target=pos;};
    auto press=[&](Key k,std::optional<int64_t> position=5000,int64_t dur=100000){panel.key(k,storage,key,position,dur,seek);};
    panel.open(storage,key,false);press(Key::Ok,{});CHECK(Bookmarks::load(storage,key).size()==2,"unconfirmed playback cannot create bookmarks");
    press(Key::Ok);CHECK(Bookmarks::load(storage,key).size()==3&&calls==0,"save actual position without seeking");
    press(Key::Ok);press(Key::Down);press(Key::Ok);CHECK(panel.editing(),"bookmark rename editor");panel.text("\b\b\b\b\b\b\b\b\b\b\b\b\b\b\b\b\b\b\b\bMy scene");press(Key::Green);saved=Bookmarks::load(storage,key);CHECK(saved.size()==3&&saved[1].title=="My scene","bookmark rename persists");
    press(Key::Ok);press(Key::Down);press(Key::Down);press(Key::Ok);press(Key::Ok);CHECK(Bookmarks::load(storage,key).size()==3,"removal confirmation defaults to cancel");
    press(Key::Ok);press(Key::Ok);CHECK(calls==1&&target==5000&&!panel.is_open(),"jump closes panel and seeks exactly once to saved position");
    panel.open(storage,key,true);press(Key::Down);press(Key::Down);press(Key::Ok);press(Key::Ok,5000,4000);CHECK(calls==1&&panel.is_open(),"out-of-range bookmark not clamped or played");
    press(Key::Ok);press(Key::Down);press(Key::Down);press(Key::Ok);press(Key::Right);press(Key::Ok);CHECK(Bookmarks::load(storage,key).size()==2,"confirmed removal persists");
    panel.key(Key::Ok,storage,Bookmarks::key(foreign,"movie"),5000,100000,seek);CHECK(!panel.is_open(),"changed profile closes stale bookmark panel");
    const auto original=storage.read(Bookmarks::filename);
    panel.open(storage,key,false);press(Key::Back);CHECK(!panel.is_open(),"Back closes bookmark list");
    panel.open(storage,key,false);press(Key::Down);press(Key::Ok);press(Key::Back);CHECK(!panel.is_open(),"Back closes bookmark actions in one press");
    panel.open(storage,key,false);press(Key::Down);press(Key::Ok);press(Key::Down);press(Key::Ok);panel.text(" unsaved");press(Key::Back);CHECK(!panel.is_open()&&!panel.editing()&&storage.read(Bookmarks::filename)==original,"Back cancels rename and closes the modal without saving");
    panel.open(storage,key,true);press(Key::Down);press(Key::Ok);press(Key::Down);press(Key::Down);press(Key::Ok);press(Key::Right);press(Key::Back);CHECK(!panel.is_open()&&storage.read(Bookmarks::filename)==original,"Back cancels even a focused Remove confirmation without deleting");
    storage.write(Bookmarks::filename,"malformed");CHECK(Bookmarks::load(storage,key).empty()&&!Bookmarks::save(storage,key,{{1,"a"}})&&storage.read(Bookmarks::filename)=="malformed","corrupt bookmark data is not silently overwritten");
    {
        Rig settings;settings.sign_in();auto& sc=settings.app->context();
        CHECK(!sc.settings.playback_bookmarks,"bookmarks are opt-in for existing profiles");
        sc.nav.push(std::make_unique<screens::SettingsScreen>(sc));settings.tick();
        for(int i=0;i<35&&!settings.shows("Playback bookmarks");++i)settings.key(Key::Down);
        const int y=settings.r.text_y("Playback bookmarks");CHECK(y>=0,"Playback settings exposes bookmark toggle");
        if(y>=0){settings.app->on_pointer_click(700,y+15);settings.tick();}
        CHECK(sc.settings.playback_bookmarks&&sc.stored_settings().playback_bookmarks,"bookmark setting On persists through the UI");
        settings.frame();if(y>=0){settings.app->on_pointer_click(700,y+15);settings.tick();}
        CHECK(!sc.settings.playback_bookmarks&&!sc.stored_settings().playback_bookmarks,"bookmark setting Off persists through the UI");
    }
    Rig t;t.sign_in();open_alpha_player(t);for(int i=0;i<5;++i)t.tick();auto& c=t.app->context();
    const auto actual=t.player.position_ms();const auto seeks=t.player.seek_calls;
    t.key(Key::Down);for(int i=0;i<12;++i)t.key(Key::Right);
    CHECK(!t.shows("Bookmarks"),"Plex bookmark control hidden by default");
    c.settings.playback_bookmarks=true;t.tick();t.key(Key::Right);
    CHECK(t.shows("Bookmarks"),"Plex bookmark control reachable by remote when enabled");t.key(Key::Ok);CHECK(t.shows("+ Save current position"),"Plex opens in-player bookmark panel");t.key(Key::Ok);
    auto item_key=Bookmarks::key({c.server->scope(),provider::Resource::Item,"101"},"movie");saved=Bookmarks::load(t.storage,item_key);CHECK(saved.size()==1&&saved.front().position==actual&&t.player.seek_calls==seeks,"Plex bookmark captures real position");
    t.key(Key::Ok);t.key(Key::Down);t.key(Key::Ok);CHECK(t.shows("Rename bookmark"),"Plex rename open");
    t.app->on_text(" unsaved");auto* plex_player=t.app->top();
    t.app->on_key_down(Key::Back,false);t.app->on_key_up(Key::Back);t.tick();
    CHECK(t.app->top()==plex_player&&!t.shows("Rename bookmark")&&!t.shows("+ Save current position")&&Bookmarks::load(t.storage,item_key).front().title==saved.front().title,"Plex Escape dismisses nested editor without stopping playback or saving");
    t.key(Key::Ok);CHECK(t.shows("+ Save current position"),"Plex reopens bookmark modal");
    c.settings.playback_bookmarks=false;t.tick();CHECK(!t.shows("+ Save current position")&&Bookmarks::load(t.storage,item_key).size()==1,"disabling bookmarks closes modal and preserves saved positions");
    c.settings.playback_bookmarks=true;t.tick();
    t.app->on_key_down(Key::Right,false);t.app->on_key_up(Key::Right);t.tick();
    CHECK(t.player.position_ms()!=actual,"seek away before returning to bookmark");
    t.key(Key::Down);for(int i=0;i<12;++i)t.key(Key::Right);t.key(Key::Ok);t.key(Key::Down);t.key(Key::Ok);t.key(Key::Ok);t.tick();
    CHECK(t.player.position_ms()==actual&&t.player.seek_calls==seeks+2,"Plex bookmark jump reuses existing seek path");
    c.nav.pop();t.tick();c.nav.push(std::make_unique<screens::PlayerScreen>(c,plex::parse_item(*util::parse_json(R"({"ratingKey":"101","type":"movie","title":"Alpha","duration":7200000,"Media":[{"id":555,"Part":[{"id":55,"key":"/library/parts/55/1/file.mkv"}]}]})")),0));for(int i=0;i<5;++i)t.tick();
    t.key(Key::Down);for(int i=0;i<12;++i)t.key(Key::Right);t.key(Key::Ok);CHECK(t.shows_part("Bookmark at "+util::format_clock(actual)),"saved Plex bookmark returns when reopening movie");

    Rig e;emby_fixture(e);emby_library_fixture(e);auto& ec=e.app->context();
    const emby::Session session{"https://emby.example.com/emby","emby-srv","Emby test","emby-user","Viewer","emby-token"};
    ec.emby_profiles.put(session,true);ec.emby_profiles.standalone_selected=session.scope().key();ec.emby_profiles.save(e.storage);
    e.http.on("POST","/Sessions/Playing",204,"");e.app->start();for(int i=0;i<5;++i)e.tick();
    const provider::Ref eref{session.scope(),provider::Resource::Item,"101"};ec.nav.push(screens::emby_player(ec,eref,true));for(int i=0;i<5;++i)e.tick();
    auto epos=e.player.position_ms();auto eseeks=e.player.seek_calls;
    e.key(Key::Down);for(int i=0;i<12;++i)e.key(Key::Right);CHECK(!e.shows("Bookmarks"),"Emby bookmark action hidden by default");
    ec.settings.playback_bookmarks=true;e.tick();e.key(Key::Right);CHECK(e.shows("Bookmarks"),"Emby bookmark action reachable when enabled");e.key(Key::Ok);e.frame();e.app->on_pointer_click(950,255);e.tick();
    auto ekey=Bookmarks::key(eref,"movie");saved=Bookmarks::load(e.storage,ekey);CHECK(saved.size()==1&&saved.front().position==epos&&e.player.seek_calls==eseeks,"Emby saves actual position by pointer");
    e.key(Key::Ok);e.key(Key::Down);e.key(Key::Down);e.key(Key::Ok);CHECK(e.shows("Remove this bookmark?"),"Emby removal confirmation open");
    auto* emby_player=e.app->top();e.app->on_key_down(Key::Back,false);e.app->on_key_up(Key::Back);e.tick();
    CHECK(e.app->top()==emby_player&&!e.shows("Remove this bookmark?")&&!e.shows("+ Save current position")&&Bookmarks::load(e.storage,ekey).size()==1,"Emby Escape closes confirmation without deleting or exiting playback");
    e.key(Key::Up);e.app->on_key_down(Key::Right,false);e.app->on_key_up(Key::Right);e.tick();CHECK(e.player.position_ms()!=epos,"Emby seeks away from bookmark");
    e.key(Key::Down);for(int i=0;i<12;++i)e.key(Key::Right);e.key(Key::Ok);e.frame();e.app->on_pointer_click(950,350);e.frame();e.app->on_pointer_click(950,370);e.tick();
    CHECK(e.player.position_ms()==epos&&e.player.seek_calls==eseeks+2,"Emby bookmark pointer jump uses existing seek path");
}

void test_server_speed_test_flow(){
    Rig t;t.sign_in();auto& c=t.app->context();
    t.http.on("GET","/library/sections/1/all",200,R"({"MediaContainer":{"Metadata":[{"ratingKey":"101","type":"movie","Media":[{"Part":[{"key":"/library/parts/55/1/file.mkv","size":999999999}]}]}]}})");
    net::HttpResponse sample{206,{}, {}};
    sample.content_range="bytes 0-536870911/999999999";sample.sample_bytes=5242880;sample.sample_seconds=5.0;sample.sample_stopped=true;
    t.http.rules.push_back({"GET","/library/parts/55/1/file.mkv",sample});
    c.nav.push(std::make_unique<screens::SettingsScreen>(c));t.tick();
    for(int i=0;i<30;++i)t.key(Key::Down);
    CHECK(t.shows("Network speed test"),"speed test is reachable through Playback settings by remote");
    t.key(Key::Ok);CHECK(dynamic_cast<screens::NetworkTestScreen*>(t.app->top())&&t.shows("Not tested"),"speed test opens separate server screen");
    const int loads=t.player.loads;const int quality=c.settings.quality;
    t.key(Key::Ok);t.tick();
    CHECK(t.shows("8.4 Mbps")&&t.shows_part("Suggested maximum: 4 Mbps")&&c.connection_measurements.recent(c.catalog()).has_value(),"completed test displays measured throughput and conservative quality");
    CHECK(t.player.loads==loads&&c.settings.quality==quality,"speed test does not play media or change saved quality");
    auto fast=sample;fast.sample_bytes=312500000;t.http.rules.push_back({"GET","/library/parts/55/1/file.mkv",fast});
    t.key(Key::Ok);t.tick();CHECK(t.shows("500.0 Mbps")&&t.shows_part("Suggested: Original (Direct Play)"),"fast server test recommends Original, not a higher capped preset");
    t.http.rules.push_back({"GET","/library/parts/55/1/file.mkv",sample});t.key(Key::Ok);t.tick();
    CHECK(t.shows_part("Suggested maximum: 4 Mbps"),"slow retest still recommends a capped quality");
    t.key(Key::Back);CHECK(dynamic_cast<screens::SettingsScreen*>(t.app->top()),"Back restores Settings");
    t.key(Key::Back);open_alpha_player(t);for(int i=0;i<8;++i)t.tick();
    for(int i=0;i<6;++i)t.tick(1000);
    CHECK(t.shows_part("Recent server connection: 8.4 Mbps")&&t.shows_part("Try 4 Mbps")&&c.settings.quality==quality&&t.player.last_url.find("/library/parts/")!=std::string::npos,"Plex playback advises lower quality without automatically reloading or persisting");
}

void test_sleep_timer(){
    using Clock=app::SleepTimer::Clock;
    auto settle=[](Rig& t){for(int i=0;i<8;++i)t.tick();};
    auto focus_timer=[](Rig& t){
        t.key(Key::Up);t.key(Key::Down);
        const int steps=dynamic_cast<screens::LivePlayerScreen*>(t.app->top())?5:4;
        for(int i=0;i<steps;++i)t.key(Key::Right);
    };
    auto open_timer=[&](Rig& t){focus_timer(t);t.key(Key::Ok);};
    auto choose_minutes=[&](Rig& t,int index){open_timer(t);for(int i=0;i<index;++i)t.key(Key::Down);t.key(Key::Ok);};
    auto open_movie=[&](Rig& t,Clock::time_point& now,int quality=0){
        t.sign_in();auto& c=t.app->context();c.sleep_now=[&now]{return now;};c.settings.quality=quality;c.settings.allow_sleep_timer=true;
        t.http.on("GET","/transcode/universal/decision",200,"{}");t.http.on("GET","/transcode/universal/stop",200,"");
        open_alpha_player(t);settle(t);
    };
    {
        Rig t;t.sign_in();auto& c=t.app->context();
        CHECK(!c.settings.allow_sleep_timer&&!t.app->context().stored_settings().allow_sleep_timer,"sleep timer permission defaults Off");
        c.nav.push(std::make_unique<screens::SettingsScreen>(c));t.tick();
        // Playback group is the default selected group. Reach the new row by its label.
        for(int i=0;i<30&&!t.shows("Allow sleep timer");++i)t.key(Key::Down);
        const int y=t.r.text_y("Allow sleep timer");CHECK(y>=0,"Playback settings offers sleep timer permission");
        if(y>=0){t.app->on_pointer_click(700,y+15);t.tick();}
        CHECK(c.settings.allow_sleep_timer&&t.app->context().stored_settings().allow_sleep_timer,"permission On persists through settings action");
        c.sleep_timer.set(15,c.sleep_now());t.frame();if(y>=0){t.app->on_pointer_click(700,y+15);t.tick();}
        CHECK(!c.settings.allow_sleep_timer&&!t.app->context().stored_settings().allow_sleep_timer&&!c.sleep_timer.active(),"permission Off persists and cancels pending timer");
        t.key(Key::Back);open_alpha_player(t);settle(t);
        t.key(Key::Down);for(int i=0;i<4;++i)t.key(Key::Right);
        CHECK(t.shows("Info")&&!t.shows_part("Sleep timer"),"permission Off removes button from navigation");
        t.key(Key::Left);CHECK(t.shows("Quality"),"permission Off keeps adjacent Quality and Info actions");t.key(Key::Ok);
        CHECK(!t.shows_part("Sleep timer"),"permission Off does not leave a Quality menu entry");
        ui::PlayerControls controls;
        auto live=controls.actions(false,true,false,false,false,false,true);
        auto disabled=controls.actions(false,true);
        auto room=controls.actions(true,false,false,false,false,false,true);
        CHECK(std::find(live.begin(),live.end(),ui::PlayerControls::Timer)!=live.end()&&std::find(live.begin(),live.end(),ui::PlayerControls::Timer)+1==std::find(live.begin(),live.end(),ui::PlayerControls::Info),"enabled Live TV button precedes Info");
        CHECK(std::find(disabled.begin(),disabled.end(),ui::PlayerControls::Timer)==disabled.end()&&std::find(room.begin(),room.end(),ui::PlayerControls::Timer)==room.end(),"disabled and room rows have no timer action");
    }
    {
        app::SleepTimer timer;Clock::time_point now{};
        CHECK(!timer.active()&&!timer.turn_off_tv()&&timer.remaining(now)=="Off","sleep timer is initially Off and not a power-off action");
        for(int minutes:app::SleepTimer::minutes){
            CHECK(timer.set(minutes,now)&&timer.choice()==minutes,"all offered sleep durations are valid");
            if(minutes){CHECK(!timer.due(now+std::chrono::minutes(minutes)-std::chrono::milliseconds(1)),"sleep timer never fires early");CHECK(timer.due(now+std::chrono::minutes(minutes)),"sleep timer fires at monotonic deadline");}
        }
        CHECK(!timer.set(13,now)&&!timer.set(app::SleepTimer::EndOfTitle,now,false),"unsupported duration or Live TV end-of-title is rejected");
        CHECK(timer.set(app::SleepTimer::EndOfTitle,now)&&timer.at_end()&&!timer.due(now+std::chrono::hours(24)),"end of title waits for actual completion, not a guessed duration");
    }
    {
        Rig t;Clock::time_point now{};open_movie(t,now);auto& c=t.app->context();
        t.key(Key::Yellow);CHECK(!t.shows_part("Sleep timer"),"combined quality/audio/subtitles options have no sleep timer footer");t.key(Key::Back);
        focus_timer(t);CHECK(t.shows("Sleep timer"),"dedicated timer action follows Quality in VOD");
        t.key(Key::Right);CHECK(t.shows("Info"),"timer is directly before Info");t.key(Key::Left);t.key(Key::Ok);
        CHECK(t.shows("Sleep timer")&&t.shows("* Off")&&t.shows_part("15 minutes")&&t.shows_part("30 minutes")&&t.shows_part("45 minutes")&&t.shows_part("60 minutes")&&t.shows_part("90 minutes")&&t.shows_part("120 minutes")&&t.shows_part("End of current movie or episode"),"sleep menu presents all standalone VOD durations");
        CHECK(!t.shows_part("On expiry")&&!t.shows_part("Turn off TV"),"desktop never offers TV power off");
        t.key(Key::Down);t.key(Key::Ok);CHECK(c.sleep_timer.choice()==15&&t.shows("Sleep timer · 15:00"),"remote arms timer and displays remaining time");
        open_timer(t);t.key(Key::Down);t.key(Key::Back);CHECK(c.sleep_timer.choice()==15,"Back closes timer without applying focused duration");
        t.key(Key::PlayPause);t.tick();const auto pos=t.player.position_ms();
        const auto related_before=t.http.count("/library/metadata/101/related");
        now+=std::chrono::minutes(15)-std::chrono::seconds(1);t.tick();
        CHECK(t.player.state()==webzy::PlaybackState::Paused&&t.shows("Sleep timer · 0:01"),"timer counts down even while paused");
        now+=std::chrono::seconds(1);settle(t);
        CHECK(t.player.state()==webzy::PlaybackState::Idle&&!c.sleep_timer.active()&&t.http.count("state=stopped")==1&&t.http.count("time="+std::to_string(pos)+"&state=stopped")==1,"timed stop retires actual position exactly once");
        CHECK(t.http.count("/:/scrobble")==0&&t.http.count("/library/metadata/101/related")==related_before,"early timer expiry neither forces watched nor opens post-play");
    }
    {
        Rig t;Clock::time_point now{};open_movie(t,now);auto& c=t.app->context();
        t.key(Key::Down);t.key(Key::Up);t.frame();
        // Six collapsed 72px controls with 14px gaps, fifth action is the timer.
        t.app->on_pointer_click(1089,1017);t.tick();CHECK(t.shows("Sleep timer")&&t.shows("* Off"),"pointer opens the dedicated timer action");
        t.frame();const int row=t.r.text_y("  30 minutes");CHECK(row>=0,"pointer can see duration row");if(row>=0)t.app->on_pointer_click(1250,row+8);t.tick();
        CHECK(c.sleep_timer.choice()==30,"pointer arms timer through dedicated timer panel");
        open_timer(t);t.key(Key::Up);t.key(Key::Up);t.key(Key::Ok);now+=std::chrono::hours(1);t.tick();
        CHECK(!c.sleep_timer.active()&&t.player.state()==webzy::PlaybackState::Playing,"Off cancels the running timer");
        choose_minutes(t,1);t.key(Key::Back);t.key(Key::Back);settle(t);
        CHECK(!c.sleep_timer.active(),"leaving playback clears the session timer");
    }
    for(bool accepted:{true,false}){
        Rig t;Clock::time_point now{};open_movie(t,now,1);auto& c=t.app->context();int requests=0;bool clean=false;
        c.request_tv_power_off=[&]{++requests;clean=t.player.state()==webzy::PlaybackState::Idle&&t.http.count("state=stopped")==1&&t.http.count("/transcode/universal/stop")==1;return accepted?util::Result<bool>::ok(true):util::Result<bool>::fail("Denied");};
        open_timer(t);CHECK(t.shows_part("On expiry: Stop playback"),"TV sleep defaults to stop playback");
        t.key(Key::Right);t.key(Key::Ok);CHECK(t.shows_part("On expiry: Turn off TV"),"TV-only option selects standby action");
        t.key(Key::Up);t.key(Key::Down);t.key(Key::Ok);CHECK(c.sleep_timer.choice()==15&&c.sleep_timer.turn_off_tv(),"TV timer retains selected standby action");
        auto outstanding=c.sleep_timer.track_cleanup();now+=std::chrono::minutes(15);settle(t);
        CHECK(t.player.state()==webzy::PlaybackState::Idle&&requests==0,"power-off waits for outstanding cleanup after the local engine stops");
        outstanding.reset();settle(t);CHECK(requests==1&&clean,"power-off requested once only after VOD stopped timeline and exact transcoder cleanup");
        if(!accepted){CHECK(t.shows("Playback stopped. TV power-off was not confirmed."),"TV permission failure remains visible without restarting playback");t.key(Key::Ok);settle(t);}
        CHECK(requests==1&&t.player.state()==webzy::PlaybackState::Idle&&!dynamic_cast<screens::PlayerScreen*>(t.app->top()),"completed or acknowledged sleep action exits playback without retry");
    }
    {
        Rig t;Clock::time_point now{};open_movie(t,now);auto& c=t.app->context();int power=0;
        c.request_tv_power_off=[&]{++power;return util::Result<bool>::ok(true);};
        c.sleep_timer.set_turn_off_tv(true);c.sleep_timer.set(15,now);
        t.http.on("POST","state=stopped",200,R"({"MediaContainer":{"terminationCode":2001,"terminationText":"Administrator stop"}})");
        now+=std::chrono::minutes(15);settle(t);
        CHECK(power==0&&t.shows("Administrator stop")&&t.shows("Playback stopped by Plex"),"administrator termination on retirement supersedes sleep power-off");
    }
    const std::string first=R"({"ratingKey":"901","type":"episode","title":"Timer first","grandparentRatingKey":"900","parentIndex":1,"index":1,"duration":120000,"Media":[{"Part":[{"key":"/library/parts/901/file.mkv"}]}]})";
    const std::string second=R"({"ratingKey":"902","type":"episode","title":"Timer next","grandparentRatingKey":"900","parentIndex":1,"index":2,"duration":120000,"Media":[{"Part":[{"key":"/library/parts/902/file.mkv"}]}]})";
    auto page=[](const std::string& entries){return "{\"MediaContainer\":{\"Metadata\":["+entries+"]}}";};
    auto open_episode=[&](Rig& t,Clock::time_point& now,int countdown){
        t.sign_in();auto& c=t.app->context();c.sleep_now=[&now]{return now;};c.settings.autoplay_countdown=countdown;c.settings.autoplay_next=true;c.settings.allow_sleep_timer=true;
        t.http.on("GET","/library/metadata/900/allLeaves",200,page(first+","+second));t.http.on("GET","/library/metadata/902",200,page(second));
        c.nav.push(std::make_unique<screens::PlayerScreen>(c,plex::parse_item(*util::parse_json(first)),0));settle(t);
    };
    auto eof=[&](Rig& t){t.player.seek_ms(t.player.duration_ms()-1);t.tick(1);settle(t);};
    {
        Rig t;Clock::time_point now{};open_episode(t,now,0);auto& c=t.app->context();
        choose_minutes(t,7);CHECK(c.sleep_timer.at_end(),"remote selects end-of-title mode");eof(t);
        CHECK(t.player.last_url.find("/901/")!=std::string::npos&&t.player.state()==webzy::PlaybackState::Idle&&!t.shows("UP NEXT")&&t.http.count("/:/scrobble")==1,"end of episode completes normally but suppresses autoplay");
    }
    {
        Rig t;Clock::time_point now{};open_episode(t,now,0);auto& c=t.app->context();
        choose_minutes(t,1);eof(t);CHECK(t.player.last_url.find("/902/")!=std::string::npos&&c.sleep_timer.choice()==15,"timed sleep survives autoplay player replacement");
        now+=std::chrono::minutes(15);settle(t);CHECK(t.player.state()==webzy::PlaybackState::Idle&&t.http.count("state=stopped")==2&&!c.sleep_timer.active(),"continued timer expires on the next episode");
    }
    {
        Rig t;Clock::time_point now{};open_episode(t,now,30);auto& c=t.app->context();c.sleep_timer.set(15,now);eof(t);
        CHECK(t.shows("UP NEXT"),"countdown active before timer expiry");now+=std::chrono::minutes(15);settle(t);t.tick(30000);
        CHECK(t.player.last_url.find("/901/")!=std::string::npos&&t.player.state()==webzy::PlaybackState::Idle&&!t.shows("UP NEXT"),"timer expiry during Up Next prevents a delayed next episode");
    }
    {
        Rig t;Clock::time_point now{};t.sign_in();auto& c=t.app->context();c.sleep_now=[&now]{return now;};c.settings.allow_sleep_timer=true;
        t.http.on("GET","/transcode/universal/decision",200,"{}");t.http.on("GET","/transcode/universal/stop",200,"");t.http.on("GET","/:/timeline",200,"");
        plex::TuneResult tune;tune.rating_key="991";tune.session_path="/livetv/sessions/timer";tune.session_id="live-timer";
        c.nav.push(std::make_unique<screens::LivePlayerScreen>(c,tune,plex::Program{},plex::Channel{},std::nullopt));settle(t);
        int power=0;bool clean=false;c.request_tv_power_off=[&]{++power;clean=t.player.state()==webzy::PlaybackState::Idle&&t.http.count("state=stopped")==1&&t.http.count("/transcode/universal/stop")==1;return util::Result<bool>::ok(true);};
        focus_timer(t);CHECK(t.shows("Sleep timer"),"Live TV dedicated timer follows Guide");t.key(Key::Right);CHECK(t.shows("Info"),"Live TV timer immediately precedes Info");t.key(Key::Left);t.key(Key::Ok);CHECK(t.shows("Sleep timer")&&!t.shows_part("End of current movie or episode"),"Live TV offers elapsed durations only");
        t.key(Key::Right);t.key(Key::Ok);t.key(Key::Up);t.key(Key::Down);t.key(Key::Ok);
        CHECK(c.sleep_timer.choice()==15&&c.sleep_timer.turn_off_tv(),"Live TV exposes TV sleep action");
        now+=std::chrono::minutes(15);settle(t);CHECK(power==1&&clean,"Live TV retires tuner and exact transcoder before standby");
    }
}

void test_software_transcode(){
    Rig t;t.sign_in();auto& ctx=t.app->context();
    ctx.set_desktop_hwdec=[](bool){};ctx.set_desktop_fullscreen=[](bool){return true;};
    ctx.nav.push(std::make_unique<screens::SettingsScreen>(ctx));t.tick();
    for(int i=0;i<7;++i)t.key(Key::Down);
    CHECK(!t.shows("Experimental")&&t.shows("Transcode when software decoding"),"desktop hides experimental PGS and offers conversion policy");
    t.key(Key::Ok);
    CHECK(ctx.settings.transcode_software&&t.app->context().stored_settings().transcode_software,"software conversion setting saved");
    t.key(Key::Down);t.key(Key::Down);CHECK(t.shows("Hardware decoding"),"hardware decoding belongs in Playback");
    t.key(Key::Ok);CHECK(!ctx.settings.desktop_hwdec&&!ctx.stored_settings().desktop_hwdec,"hardware decoding toggle persists from Playback");
    t.key(Key::Ok);CHECK(ctx.settings.desktop_hwdec,"hardware decoding can be restored");
    t.key(Key::Back);
    open_alpha_player(t);t.tick();
    t.tick(2000);CHECK(t.player.last_url.find("file.mkv")!=std::string::npos,"hardware decoding preserves direct play");
    t.player.software_decode=true;t.tick(750);CHECK(t.player.last_url.find("file.mkv")!=std::string::npos,"brief software indication does not restart");
    t.tick(800);t.tick();t.tick();
    CHECK(t.player.last_url.find("start.m3u8")!=std::string::npos&&t.player.last_url.find("directPlay=0")!=std::string::npos&&t.player.last_url.find("directStream=0")!=std::string::npos,"software fallback requests forced video conversion");
    CHECK(t.player.last_url.find("hevc")==std::string::npos,"HEVC source fallback avoids unsupported HEVC output");
    int n=t.http.count("/transcode/universal/decision");t.tick(3000);t.tick();CHECK(t.http.count("/transcode/universal/decision")==n,"software fallback attempted only once per playback");
}

struct FailingStorage final : app::Storage {
    app::MemoryStorage data;
    std::string fail;
    std::optional<std::string> read(const std::string& name) override { return data.read(name); }
    bool write(const std::string& name, const std::string& value) override {
        return name != fail && data.write(name, value);
    }
    void remove(const std::string& name) override { data.remove(name); }
    bool reset_app_data() override { return data.reset_app_data(); }
};

void test_failed_settings_and_bookmarks() {
    FailingStorage storage;
    Rig t(&storage);t.sign_in();
    auto& c=t.app->context();
    c.nav.push(std::make_unique<screens::SettingsScreen>(c));t.tick();
    const auto profile=c.settings_profile;
    CHECK(!profile.empty(),"Save failure uses an authenticated profile");
    storage.fail="settings.json";
    t.key(Key::Right);t.key(Key::Down);t.key(Key::Ok);
    CHECK(t.shows_part("Could not save settings")&&c.settings.quality==0&&
          app::load_profile_settings(storage,profile).quality==0,"Failed device setting keeps prior quality and shows recovery guidance");
    storage.fail.clear();t.key(Key::Ok);
    CHECK(!t.shows_part("Could not save settings")&&c.stored_settings().quality==9,"Retry preserves the pending quality selection");
    for(int i=0;i<35&&!t.shows("Playback bookmarks");++i)t.key(Key::Down);
    const int y=t.r.text_y("Playback bookmarks");
    CHECK(y>=0,"Bookmark preference is reachable");
    if(y<0)return;
    storage.fail="profile-settings.json";
    t.app->on_pointer_click(700,y+15);t.tick();
    CHECK(t.shows_part("Could not save settings")&&!c.settings.playback_bookmarks&&
          !c.stored_settings().playback_bookmarks,"Failed personal switch rolls back immediately");
    storage.fail.clear();t.frame();t.app->on_pointer_click(700,y+15);t.tick();
    CHECK(c.stored_settings().playback_bookmarks&&!t.shows_part("Could not save settings"),"Personal switch can be retried");
    auto both=c.settings;both.quality=1;both.playback_bookmarks=false;
    storage.fail="settings.json";
    CHECK(!app::save_profile_settings(storage,profile,both,true),"Combined write reports the second failure");
    Rig restarted(&storage);
    CHECK(restarted.app->context().settings.quality==9&&restarted.app->context().settings.playback_bookmarks,
          "Restart retains both previous values after a partial save failure");

    const auto key=app::Bookmarks::key({c.server->scope(),provider::Resource::Item,"101"},"movie");
    CHECK(app::Bookmarks::save(storage,key,{{200,"Opening"}}),"Seed bookmark");
    ui::BookmarkPanel panel;panel.open(storage,key,false);
    auto press=[&](Key k){panel.key(k,storage,key,500,5000,[](int64_t){});};
    press(Key::Down);press(Key::Ok);press(Key::Down);press(Key::Ok);panel.text(" credits");
    storage.fail=app::Bookmarks::filename;press(Key::Green);
    panel.draw(t.r,[](ui::Rect,int){},500,5000);
    auto saved=app::Bookmarks::load(storage,key);
    CHECK(panel.editing()&&t.r.has_part("Could not save bookmarks")&&saved.size()==1&&saved.front().title=="Opening",
          "Failed rename keeps the draft open and original bookmark intact");
    storage.fail.clear();press(Key::Green);saved=app::Bookmarks::load(storage,key);
    CHECK(!panel.editing()&&saved.size()==1&&saved.front().title=="Opening credits","Retry saves only the pending rename");
    storage.write("profile-settings.json","broken");
    CHECK(!app::save_profile_settings(storage,profile,both,true)&&storage.read("profile-settings.json")=="broken",
          "Malformed profile storage cannot be silently replaced");
}

void test_pending_provider_changes() {
    // Rig runs workers inline and queues completion until the next tick.
    Rig t;t.sign_in();auto& c=t.app->context();
    const auto original=c.auth.token;
    auto* home=dynamic_cast<screens::HomeScreen*>(t.app->top());
    CHECK(home,"Signed-in Home for delayed responses");if(!home)return;
    const std::string hubs="discover.provider.plex.tv/hubs/sections/home";
    t.http.on("GET",hubs,200,R"({"MediaContainer":{"Hub":[{"title":"Old shelf","Metadata":[{"ratingKey":"old","type":"movie","title":"Private film"}]}]}})");
    c.auth.token="first";t.tick();
    t.http.on("GET",hubs,200,R"({"MediaContainer":{"Hub":[]}})");
    c.auth.token=original;t.tick();t.tick();
    CHECK(t.http.count(hubs)>=3&&std::none_of(c.home_shelves.begin(),c.home_shelves.end(),[](const auto& h){return h.second=="Old shelf";}),
          "Pending Home shelf cannot survive a token change");
    const std::string search="discover.provider.plex.tv/library/search";
    t.http.on("GET",search,200,R"({"MediaContainer":{"SearchResults":[{"SearchResult":[{"Metadata":{"ratingKey":"old","type":"movie","title":"Old cloud result"}}]}]}})");
    c.nav.push(std::make_unique<screens::SearchScreen>(c));t.tick();t.app->on_text("alp");t.tick(700);
    t.http.on("GET",search,200,R"({"MediaContainer":{"SearchResults":[]}})");
    c.auth.token="replacement";t.tick();t.tick(700);t.tick();
    CHECK(t.http.count(search)==2&&t.shows("Alpha")&&!t.shows("Old cloud result"),"Search discards pending cloud results and reruns the query");
    t.key(Key::Back);
    plex::MediaItem item;item.rating_key="101";item.title="Private preview";item.type="movie";item.source=c.server->scope();
    c.nav.push(std::make_unique<screens::DetailScreen>(c,item));t.tick();
    c.auth.token=original;
    c.auth.profile_uuid="second-profile";
    const auto previous=c.server;
    CHECK(c.bind_plex(std::make_shared<plex::PlexServer>(t.http,c.identity,previous->base_url(),
          "second-profile-token",previous->name(),c.auth.scope())),"Switch Plex profile while awaiting Details");
    c.activate_profile_settings();
    t.tick();
    CHECK(t.shows("Item connection unavailable")&&!t.shows("Private preview")&&!t.shows("A film."),"Details hides old preview and ignores late metadata");
    t.key(Key::Ok);CHECK(t.player.loads==0,"Stale Details cannot start playback");t.key(Key::Back);
    const std::string endpoint="discover.provider.plex.tv/library/sections/watchlist/all";
    t.http.on("GET",endpoint,200,R"({"MediaContainer":{"Metadata":[{"ratingKey":"old","type":"movie","title":"Private watchlist"}]}})");
    c.nav.push(std::make_unique<screens::LibraryScreen>(c,plex::Library{"","Watchlist","movie"},screens::LibraryScreen::SharedGroup::Watchlist));t.tick();
    t.http.on("GET",endpoint,200,R"({"MediaContainer":{"Metadata":[{"ratingKey":"new","type":"movie","title":"Replacement film"}]}})");
    c.auth.token="updated";t.tick();t.tick();t.tick();
    CHECK(t.shows("Replacement film")&&!t.shows("Private watchlist"),"Watchlist rebuilds from the current session after an in-flight change");
    t.key(Key::Back);
    item.source={};item.rating_key="cloud-id";
    t.http.on("GET","/metadata/cloud-id",200,R"({"MediaContainer":{"Metadata":[{"ratingKey":"cloud-id","type":"movie","title":"Private cloud details","watchlisted":false}]}})");
    c.nav.push(std::make_unique<screens::CatalogScreen>(c,item));t.tick();
    c.disconnect_plex();t.tick();
    CHECK(t.shows_part("Plex connection changed")&&!t.shows("Private cloud details")&&!t.shows("Add to Watchlist"),"Disconnected cloud details hide artwork and actions");
    t.key(Key::Ok);CHECK(t.http.count("/actions/addToWatchlist")==0,"Stale cloud title cannot mutate the Watchlist");
}

void test_settings_and_quality() {
    Rig t;
    t.sign_in();
    t.key(Key::Ok); for (int i = 0; i < 8; ++i) t.key(Key::Down);    // Settings (after Upcoming)
    t.key(Key::Ok);
    CHECK(t.shows("Settings") && t.shows("Video quality") && t.shows_part("Original (Direct Play)"), "settings screen");
    t.key(Key::Right);CHECK(t.shows("80 Mbps (4K)")&&t.shows("70 Mbps (4K)"),"highest 4K qualities visible immediately");
    t.key(Key::Down);t.key(Key::Ok);
    CHECK(t.app->context().stored_settings().quality==9&&t.shows_part("80 Mbps (4K)"),"select and persist highest 4K quality");
    t.key(Key::Ok);CHECK(t.shows("80 Mbps (4K)"),"reopen quality menu at saved 4K choice");
    for(int i=app::quality_display_position(9);i<app::quality_display_position(1);++i)t.key(Key::Down);
    t.key(Key::Ok); // preserve the existing 20 Mbps playback assertions
    CHECK(t.shows_part("20 Mbps (1080p)"), "quality changes");
    for(int i=0;i<6;++i)t.key(Key::Down);
    t.key(Key::Ok); // HEVC off
    CHECK(t.shows_part("Not allowed"),"HEVC changes within Playback group");
    t.key(Key::Left);t.key(Key::Down);t.key(Key::Right);t.key(Key::Ok); // Audio language opens menu
    CHECK(t.shows("English")&&t.shows("Romanian"),"language opens a selection list");
    t.key(Key::Down);t.key(Key::Ok);CHECK(t.shows("English"),"language choice committed");
    t.key(Key::Left);t.key(Key::Down);t.key(Key::Right);t.key(Key::Ok); // subtitles on
    auto saved=t.app->context().stored_settings();
    CHECK(saved.quality==1&&saved.audio_lang=="eng"&&saved.subtitles_on&&!saved.allow_hevc,"settings saved immediately");
    t.key(Key::Left);t.key(Key::Down);t.key(Key::Right);
    CHECK(!t.shows("Desktop display"), "fullscreen unavailable without desktop window callback");
    int toggles=0;t.app->context().set_desktop_fullscreen=[&](bool){++toggles;return true;};
    t.key(Key::Left);t.key(Key::Up);t.key(Key::Down);t.key(Key::Right); // reselect Interface after installing callback
    t.key(Key::Ok);
    CHECK(t.shows_part("Fullscreen") && toggles == 1 && t.app->context().stored_settings().desktop_fullscreen, "fullscreen toggle applied and persisted");
    t.key(Key::Ok);
    CHECK(t.shows_part("Windowed") && toggles == 2 && !t.app->context().stored_settings().desktop_fullscreen, "windowed toggle applied and persisted");
    t.app->context().set_desktop_fullscreen=[](bool){return false;};t.key(Key::Ok);
    CHECK(!t.app->context().stored_settings().desktop_fullscreen, "failed window transition not persisted");
    t.key(Key::Down);t.key(Key::Ok);CHECK(!t.app->context().stored_settings().desktop_onscreen_keyboard,"desktop keyboard toggle persists");
    t.key(Key::Back);
    CHECK(t.shows("Continue Watching"), "Back returns home");

    // The saved quality, audio and subtitle choices drive playback.
    open_alpha_player(t);
    CHECK(t.player.last_url.find("start.m3u8") != std::string::npos, "lower quality plays through the transcoder");
    CHECK(t.player.last_url.find("maxVideoBitrate=20000") != std::string::npos && t.player.last_url.find("videoResolution=1920x1080") != std::string::npos, "bitrate and resolution from settings");
    CHECK(t.player.last_url.find("audioStreamID=2") != std::string::npos, "preferred audio language picks the English stream");
    CHECK(t.player.last_url.find("subtitleStreamID=4") != std::string::npos && t.player.last_url.find("subtitles=burn") != std::string::npos, "subtitles on picks the English subtitle");
    CHECK(t.player.last_url.find("hevc") == std::string::npos, "HEVC excluded when not allowed");
    CHECK(t.player.last_url.find("offset=120") != std::string::npos, "resume point passed to the transcoder");
    CHECK(t.shows_part("Transcoding  20 Mbps (1080p)") && t.shows("2:00"), "overlay shows the mode and the position within the whole item");
    t.key(Key::Green);CHECK(t.shows("Playback")&&t.shows("Transcoding")&&t.shows_part("Requested quality limit")&&t.shows("Video conversion")&&t.shows("Audio conversion")&&t.shows("Original"),"info distinguishes server video/audio decision and reason");
    CHECK(!t.shows_part("Live server session"),"Info hides session polling status");t.key(Key::Green);

    // Seeking a transcoded stream restarts it at the new position.
    t.key(Key::Right);
    CHECK(t.player.last_url.find("offset=150") != std::string::npos, "seek +30 s restarts the stream at 2:30");
}

void test_chapters_and_thumbnails(){
    Rig t;t.sign_in();auto& c=t.app->context();
    const std::string meta=R"({"ratingKey":"101","type":"movie","title":"Alpha","duration":6000000,"Chapter":[{"startTimeOffset":0,"tag":"Opening"},{"startTimeOffset":200000,"tag":"Journey","thumb":"/library/media/555/chapterImages/2"},{"startTimeOffset":300000,"tag":"Arrival"},{"startTimeOffset":400000,"tag":"Fourth"},{"startTimeOffset":500000,"tag":"Fifth"},{"startTimeOffset":600000,"tag":"Sixth"},{"startTimeOffset":700000,"tag":"Seventh"},{"startTimeOffset":800000,"tag":"Eighth"}],"Media":[{"id":555,"Part":[{"id":55,"key":"/library/parts/55/1/file.mkv","indexes":"sd"}]}]})";
    t.http.on("GET","/library/metadata/101",200,"{\"MediaContainer\":{\"Metadata\":["+meta+"]}}");
    t.http.on("GET","/library/parts/55/indexes/sd/",200,"IMG");
    t.http.on("GET","/library/media/555/chapterImages/2",200,"CHAPTER");
    c.nav.push(std::make_unique<screens::PlayerScreen>(c,plex::parse_item(*util::parse_json(meta)),10000));for(int i=0;i<5;++i)t.tick();
    const auto seeks=t.player.seek_calls;
    auto preview_drawn=[](const Rig& r){return std::any_of(r.r.drawn_textures.begin(),r.r.drawn_textures.end(),[](auto rc){return rc.w==320&&rc.h==180&&(rc.y==643||rc.y==687);});};
    t.app->on_key_down(Key::Right,false);t.frame();t.tick();t.frame();
    CHECK(t.http.count("/library/parts/55/indexes/sd/40000")>0&&t.player.seek_calls==seeks&&preview_drawn(t),"held seek requests and draws exact thumbnail without committing");
    CHECK(t.r.text_y("0:40")==827,"image timestamp aligned with compact fallback just above timeline");
    t.app->on_key_down(Key::Right,true);t.frame();
    CHECK(preview_drawn(t)&&t.player.seek_calls==seeks,"last ready thumbnail stays visible while next image loads");
    t.tick();t.frame();CHECK(preview_drawn(t),"replacement thumbnail stays anchored above timeline");
    t.tick(5000);t.frame();CHECK(preview_drawn(t),"pending release-only seek keeps its image visible");
    t.app->on_key_down(Key::Back,false);t.app->on_key_up(Key::Right);CHECK(t.player.seek_calls==seeks,"thumbnail preview cancels without seek");
    t.app->on_pointer_move(960,871);t.frame();t.tick();t.frame();
    CHECK(t.http.count("/library/parts/55/indexes/sd/3000000")>0&&t.player.seek_calls==seeks&&preview_drawn(t),"hover draws timestamp preview on shifted timeline without seeking");
    t.tick(1000);t.frame();CHECK(!preview_drawn(t)&&t.player.seek_calls==seeks,"idle pointer preview expires without seeking");
    t.key(Key::Down);CHECK(t.shows("Chapters")&&!t.shows("Opening"),"chapter shelf affordance below playback actions, not a separate modal button");
    t.key(Key::Down);t.frame();t.tick();t.frame();
    CHECK(t.shows("Opening")&&t.shows("Journey")&&t.shows("Arrival")&&t.r.text_y("Opening")==t.r.text_y("Journey"),"Down expands horizontal chapter shelf below timeline");
    CHECK(t.http.count("/library/media/555/chapterImages/2")>0&&std::any_of(t.r.drawn_textures.begin(),t.r.drawn_textures.end(),[](auto rc){return rc.y==834&&rc.w>200;}),"chapter image requested and shelf draws artwork");
    t.key(Key::Right);t.key(Key::Ok);CHECK(t.player.seek_calls==seeks+1&&t.player.position_ms()==200000,"remote chapter selection commits one seek");
    t.tick();t.key(Key::Down);t.frame();t.app->on_pointer_click(700,900);t.tick();CHECK(t.player.seek_calls==seeks+2&&t.player.position_ms()==300000,"pointer chapter selection commits correct chapter");
    t.tick();t.key(Key::Down);for(int i=0;i<6;++i)t.app->on_key_down(Key::Right,true);
    CHECK(t.shows("Eighth")&&!t.shows("Opening"),"held Right scrolls chapter shelf horizontally");
    t.key(Key::Up);CHECK(!t.shows("Opening")&&!t.shows("Eighth")&&t.player.seek_calls==seeks+2,"Up returns to playback controls without seek");
    t.frame();t.app->on_pointer_click(960,1030);CHECK(t.shows("Arrival"),"pointer affordance expands chapter shelf at current chapter");
    t.app->on_scroll(-1);t.key(Key::Ok);CHECK(t.player.seek_calls==seeks+3&&t.player.position_ms()==400000,"mouse wheel scrolls shelf to the next chapter");
    Rig no;no.sign_in();open_alpha_player(no);no.key(Key::Down);no.key(Key::Down);CHECK(!no.shows("Chapters"),"missing chapters leave original player action row");
    for(int count:{1,2}){
        Rig few;few.sign_in();auto response=util::parse_json(meta);auto chapters=util::Json::array();for(int i=0;i<count;++i)chapters.push(response->get("Chapter")[i]);response->set("Chapter",std::move(chapters));
        few.http.on("GET","/library/metadata/101",200,"{\"MediaContainer\":{\"Metadata\":["+response->dump()+"]}}");
        auto& fc=few.app->context();fc.nav.push(std::make_unique<screens::PlayerScreen>(fc,plex::parse_item(*response),0));for(int i=0;i<5;++i)few.tick();
        few.key(Key::Down);few.key(Key::Down);CHECK(!few.shows("Chapters")&&!few.shows("Opening"),"one or two chapters hide shelf and navigation");
    }
    Rig fallback;fallback.sign_in();auto& fc=fallback.app->context();
    auto sparse=plex::parse_item(*util::parse_json(R"({"ratingKey":"101","type":"movie","title":"Alpha","duration":6000000,"Media":[{"Part":[{"key":"/library/parts/55/1/file.mkv","indexes":"sd"}]}]})"));
    fallback.http.on("GET","/library/parts/55/indexes/sd/",404,"not found");fallback.http.on("GET","/library/parts/55/indexes/sd?",200,test_bif());
    fc.nav.push(std::make_unique<screens::PlayerScreen>(fc,std::move(sparse),10000));for(int i=0;i<5;++i)fallback.tick();
    auto fs=fallback.player.seek_calls;fallback.app->on_key_down(Key::Right,false);
    for(int i=0;i<7;++i){fallback.frame();fallback.tick();}fallback.frame();
    CHECK(preview_drawn(fallback)&&fallback.http.count("/library/parts/55/indexes/sd?")==1&&fallback.player.seek_calls==fs,"advertised index with sparse part ID renders via one bounded BIF download");
    fallback.app->on_key_down(Key::Right,true);for(int i=0;i<3;++i){fallback.frame();fallback.tick();}fallback.frame();
    CHECK(preview_drawn(fallback)&&fallback.http.count("/library/parts/55/indexes/sd?")==1&&fallback.player.seek_calls==fs,"subsequent preview reuses downloaded index without another seek or index request");
    fallback.app->on_key_down(Key::Back,false);fallback.app->on_key_up(Key::Right);CHECK(fallback.player.seek_calls==fs,"fallback preview Back still cancels");
    // Advertised BIF is fetched before the first scrub. A quick press/release
    // must allow asynchronous image creation even if no frame was drawn while held.
    Rig quick;quick.sign_in();auto& qc=quick.app->context();
    quick.http.on("GET","/library/metadata/101",200,"{\"MediaContainer\":{\"Metadata\":["+meta+"]}}");
    quick.http.on("GET","/library/parts/55/indexes/sd?",200,test_bif());
    qc.nav.push(std::make_unique<screens::PlayerScreen>(qc,plex::parse_item(*util::parse_json(meta)),10000));for(int i=0;i<5;++i)quick.tick();
    CHECK(quick.http.count("/library/parts/55/indexes/sd?")==1,"advertised preview index prefetched on playback start");
    const auto qs=quick.player.seek_calls;
    quick.app->on_key_down(Key::Right,false);quick.app->on_key_up(Key::Right);
    for(int i=0;i<4;++i){quick.frame();quick.tick(16);}quick.frame();
    CHECK(quick.player.seek_calls==qs+1&&preview_drawn(quick),"quick release commits once and displays thumbnail after asynchronous image creation");
    quick.tick(1000);quick.frame();CHECK(!preview_drawn(quick)&&quick.player.seek_calls==qs+1,"released thumbnail expires within one second without altering playback");
    quick.app->on_key_down(Key::Left,false);quick.frame();quick.app->on_key_down(Key::Back,false);quick.app->on_key_up(Key::Left);quick.frame();
    CHECK(!preview_drawn(quick)&&quick.player.seek_calls==qs+1,"cancelling new scrub cannot show the previous released thumbnail or seek");
    // A transient error must not disable later valid image targets.
    Rig changed;changed.sign_in();auto& cc=changed.app->context();
    changed.http.on("GET","/library/metadata/101",200,"{\"MediaContainer\":{\"Metadata\":["+meta+"]}}");
    changed.http.on("GET","/library/parts/55/indexes/sd/",503,"temporary failure");
    changed.http.on("GET","/library/parts/55/indexes/sd/70000?",200,"IMG");
    cc.nav.push(std::make_unique<screens::PlayerScreen>(cc,plex::parse_item(*util::parse_json(meta)),10000));for(int i=0;i<5;++i)changed.tick();
    const auto cs=changed.player.seek_calls;changed.app->on_key_down(Key::Right,false);changed.frame();changed.tick(120);
    changed.app->on_key_down(Key::Right,true);changed.frame();changed.tick();changed.frame();
    CHECK(changed.http.count("/library/parts/55/indexes/sd/70000?")>0&&preview_drawn(changed)&&changed.player.seek_calls==cs,"temporary image failure does not prevent subsequent valid target image");
    // Disabled server previews: no index or image requests, even while seeking.
    Rig disabled;disabled.sign_in();auto& dc=disabled.app->context();
    auto without=meta;auto flag=without.find(",\"indexes\":\"sd\"");without.erase(flag,std::string(",\"indexes\":\"sd\"").size());
    disabled.http.on("GET","/library/metadata/101",200,"{\"MediaContainer\":{\"Metadata\":["+without+"]}}");
    dc.nav.push(std::make_unique<screens::PlayerScreen>(dc,plex::parse_item(*util::parse_json(without)),10000));for(int i=0;i<5;++i)disabled.tick();
    disabled.app->on_key_down(Key::Right,false);disabled.frame();disabled.tick();disabled.frame();
    CHECK(disabled.http.count("/indexes/")==0&&!preview_drawn(disabled)&&disabled.r.text_y("0:40")==827,"missing index draws timestamp directly above timeline and makes no preview requests");
    for(int i=0;i<8;++i){disabled.app->on_key_down(Key::Right,true);disabled.frame();disabled.tick();}
    CHECK(disabled.http.count("/indexes/")==0,"disabled preview remains disabled across seek targets");
    // Stale advertisement: a definitive 404 stops per-timestamp probing.
    Rig absent;absent.sign_in();auto& ac=absent.app->context();
    absent.http.on("GET","/library/metadata/101",200,"{\"MediaContainer\":{\"Metadata\":["+meta+"]}}");
    absent.http.on("GET","/library/parts/55/indexes/sd",404,"not found");
    ac.nav.push(std::make_unique<screens::PlayerScreen>(ac,plex::parse_item(*util::parse_json(meta)),10000));for(int i=0;i<5;++i)absent.tick();
    absent.app->on_key_down(Key::Right,false);absent.frame();absent.tick();absent.frame();
    const auto requests=absent.http.count("/library/parts/55/indexes/sd/");
    for(int i=0;i<12;++i){absent.app->on_key_down(Key::Right,true);absent.frame();absent.tick();}
    CHECK(requests==1&&absent.http.count("/library/parts/55/indexes/sd/")==requests&&!preview_drawn(absent),"404 disables further direct image requests for this playback");
    absent.app->on_key_down(Key::Back,false);absent.app->on_key_up(Key::Right);absent.key(Key::Back);
    absent.http.on("GET","/library/parts/55/indexes/sd/",200,"IMG");
    ac.nav.push(std::make_unique<screens::PlayerScreen>(ac,plex::parse_item(*util::parse_json(meta)),10000));for(int i=0;i<5;++i)absent.tick();
    absent.app->on_key_down(Key::Right,false);for(int i=0;i<4;++i){absent.frame();absent.tick();}absent.frame();
    CHECK(absent.http.count("/library/parts/55/indexes/sd/")>requests&&preview_drawn(absent),"new player rechecks an earlier missing thumbnail");

}

void test_seek_preview() {
    Rig t; t.sign_in(); open_alpha_player(t);
    auto before=t.player.seek_calls;
    const auto start=t.player.position_ms();
    t.app->on_key_down(Key::Right,false);
    CHECK(t.player.seek_calls==before && t.shows("SEEK PREVIEW"),"physical press previews without seeking");
    for(int i=0;i<10;++i){ t.tick(100); t.app->on_key_down(Key::Right,true); }
    CHECK(t.player.seek_calls==before,"hold produces no engine seeks");
    CHECK(t.shows(util::format_clock(start+330000)),"preview accumulates from target, not decoder position");
    t.app->on_key_up(Key::Right);
    CHECK(t.player.seek_calls==before+1 && t.player.position_ms()==start+330000,"release commits one accumulated seek");
    t.app->on_key_up(Key::Right); t.tick(1000);
    CHECK(t.player.seek_calls==before+1,"duplicate release cannot seek twice");
    t.app->on_key_down(Key::Left,false); t.app->cancel_input(); t.app->on_key_up(Key::Left); t.tick(1000);
    CHECK(t.player.seek_calls==before+1,"focus loss cancels preview");
    t.app->on_key_down(Key::Left,false); t.tick(2000);
    CHECK(t.player.seek_calls==before+1,"long initial repeat delay never commits");
    t.app->on_key_down(Key::Left,false); t.tick(2000); CHECK(t.player.seek_calls==before+1,"unflagged LG repeat never commits"); t.app->on_key_up(Key::Left);
    CHECK(t.player.seek_calls==before+2,"only actual release commits once");
    t.app->on_key_down(Key::Right,false); t.app->on_key_down(Key::Back,false); t.app->on_key_up(Key::Right);
    CHECK(t.player.seek_calls==before+2,"Back cancels preview without seeking");
}

void test_subtitle_appearance(){
    Rig t;t.sign_in();auto& c=t.app->context();
    CHECK(c.settings.subtitle_style==webzy::SubtitleStyle{}&&c.settings.subtitle_size==100,"appearance defaults preserve ASS and 100% scale");
    c.nav.push(std::make_unique<screens::SettingsScreen>(c));t.tick();
    t.key(Key::Left);t.key(Key::Down);t.key(Key::Down);t.key(Key::Right);
    t.key(Key::Down);t.key(Key::Down);t.key(Key::Ok);
    CHECK(t.shows("Subtitle appearance")&&t.shows("This is a subtitle preview.")&&t.shows("Reset defaults"),"appearance editor has a live sample and reset action");
    int bottom=t.r.text_y("This is a subtitle preview.");
    t.key(Key::Right);CHECK(c.settings.subtitle_size==125&&t.player.appearance_size==125,"size changes apply immediately and persist");
    t.key(Key::Down);t.key(Key::Right);t.key(Key::Down);t.key(Key::Right);t.key(Key::Down);t.key(Key::Right);
    CHECK(c.settings.subtitle_style.font==1&&c.settings.subtitle_style.bold&&c.settings.subtitle_style.color==1,"remote changes family weight and color");
    t.frame();t.app->on_pointer_click(865,205+5*65+29);t.tick();
    CHECK(c.settings.subtitle_style.opacity==50,"pointer appearance adjustment");
    for(int i=0;i<3;++i)t.key(Key::Down);
    t.key(Key::Right);t.key(Key::Right);
    t.frame();CHECK(c.settings.subtitle_style.position==2&&t.r.text_y("This is a subtitle preview.")<bottom,"top setting moves preview upward");
    t.key(Key::Down);t.key(Key::Right);t.key(Key::Down);t.key(Key::Ok);
    CHECK(!c.settings.subtitle_style.respect_ass&&c.settings.subtitle_style.offset==5,"custom text and vertical inset persist");
    auto saved=t.app->context().stored_settings();
    CHECK(saved.subtitle_size==125&&saved.subtitle_style==c.settings.subtitle_style,"appearance settings round trip");
    t.key(Key::Back);CHECK(!t.shows("This is a subtitle preview."),"Back closes editor without leaving settings");
    t.key(Key::Back);open_alpha_player(t);t.tick();
    CHECK(t.player.appearance==saved.subtitle_style&&t.player.appearance_size==125,"saved appearance applied to new playback");
    const auto source=t.player.last_url;const int loads=t.player.loads,seeks=t.player.seek_calls;
    t.key(Key::Yellow);t.key(Key::Right);t.key(Key::Right);
    CHECK(t.shows_part("Subtitle appearance"),"subtitle menu exposes appearance");
    const int timing_y=t.r.text_y("  Subtitle timing: 0 ms");
    CHECK(timing_y>=0&&t.r.text_y("  Subtitle appearance")==timing_y+62,"appearance immediately follows timing in the subtitle menu");
    t.key(Key::Down);t.key(Key::Down);t.key(Key::Ok);
    CHECK(t.shows("This is a subtitle preview."),"player opens shared appearance editor");
    t.key(Key::Left);CHECK(c.settings.subtitle_size==100,"in-player size updates");
    t.frame();t.app->on_pointer_click(300,965);t.tick();
    CHECK(c.settings.subtitle_style==webzy::SubtitleStyle{}&&c.settings.subtitle_size==100,"reset restores all appearance defaults");
    CHECK(t.player.appearance==webzy::SubtitleStyle{}&&t.player.last_url==source&&t.player.loads==loads&&t.player.seek_calls==seeks,"styling changes do not reload or seek the media");
    // Footer buttons are horizontally adjacent. Navigation must not activate either.
    t.key(Key::Right);t.key(Key::Up);t.key(Key::Left);
    CHECK(!c.settings.subtitle_style.respect_ass,"Up from Done returns to the last appearance setting");
    t.key(Key::Down);t.key(Key::Right);t.key(Key::Left);
    CHECK(!c.settings.subtitle_style.respect_ass&&t.shows("This is a subtitle preview."),"footer Left/Right changes focus without activating Reset or Done");
    t.key(Key::Ok);
    CHECK(c.settings.subtitle_style==webzy::SubtitleStyle{}&&t.shows("This is a subtitle preview."),"Left from Done selects Reset and OK resets without closing");
    t.key(Key::Right);t.key(Key::Ok);
    CHECK(!t.shows("This is a subtitle preview."),"Right from Reset selects Done and OK closes the editor");
    t.storage.write("settings.json",R"({"subtitleSize":1000,"subtitleStyleFont":999,"subtitleStyleOpacity":-20,"subtitleStyleOutline":900,"subtitleStylePosition":-4})");
    auto malformed=app::load_settings(t.storage);
    CHECK(malformed.subtitle_size==200&&malformed.subtitle_style.font==2&&malformed.subtitle_style.opacity==0&&malformed.subtitle_style.outline==4&&malformed.subtitle_style.position==0,"appearance persistence bounds malformed preferences");
}

void test_subtitle_search_flow(){
    Rig t;t.sign_in();open_alpha_player(t);
    t.http.on("GET","/library/metadata/101/subtitles",200,R"({"MediaContainer":{"Stream":[{"key":"online123","codec":"srt","languageCode":"eng","displayTitle":"Alpha subtitle","fileName":"Alpha.release.group.srt","providerTitle":"OpenSubtitles"}]}})");
    t.http.on("PUT","/library/metadata/101/subtitles",204,"");
    t.key(Key::Yellow);t.key(Key::Right);t.key(Key::Right);
    CHECK(t.shows_part("Search subtitles online"),"subtitle menu offers server search");
    t.key(Key::Up);t.key(Key::Ok);
    CHECK(t.shows_part("English")&&t.shows_part("Romanian"),"subtitle search language selection");
    t.key(Key::Ok);t.tick();CHECK(t.shows_part("Alpha subtitle")&&!t.shows_part("Alpha.release.group.srt"),"subtitle result displays pretty name, not filename");
    std::string updated=kMetaStreams;auto pos=updated.find("]}]}]}]}}");CHECK(pos!=std::string::npos,"metadata fixture supports extra subtitle");
    updated.insert(pos,R"(,{"id":6,"streamType":3,"codec":"srt","languageCode":"eng","key":"/library/streams/6"})");
    t.http.on("GET","/library/metadata/101?",200,updated);
    t.http.on("GET","/library/streams/6",200,"1\n00:02:00,000 --> 00:02:10,000\nExternal subtitle test\n\n");
    auto old_url=t.player.last_url; t.key(Key::Ok);t.tick();t.tick();t.tick();
    CHECK(t.player.last_url==old_url,"downloaded subtitle does not restart video");
    CHECK(t.shows_part("External subtitle test"),"downloaded subtitle renders locally");
}

void test_saved_tracks_and_subtitle_timing(){
    Rig t;t.sign_in();auto& c=t.app->context();
    auto meta=std::string(R"({"ratingKey":"101","type":"movie","title":"Alpha","duration":6000000,"Media":[{"Part":[{"id":55,"key":"/library/parts/55/1/file.mkv","Stream":[{"id":20,"streamType":2,"index":1,"codec":"ac3","displayTitle":"English AC3 5.1","title":"Director Commentary"},{"id":21,"streamType":2,"index":2,"codec":"ac3","selected":true},{"id":30,"streamType":3,"index":3,"codec":"srt","displayTitle":"English SRT","selected":true}]}]}]})");
    auto item=plex::parse_item(*util::parse_json(meta));
    t.http.on("GET","/library/metadata/101",200,"{\"MediaContainer\":{\"Metadata\":["+meta+"]}}");
    t.http.on("PUT","/library/parts/55?",200,"");
    t.http.on("GET","/transcode/universal/decision",200,R"({"MediaContainer":{"Metadata":[{"Media":[{"Part":[{"decision":"directplay"}]}]}]}})");
    t.player.track_list={{7,"audio","Movie.2026.ac3","eng","ac3",6,true,false,false,"",1},{8,"audio","Romanian","rum","ac3",6,false,false,false,"",2},{9,"sub","English SDH","eng","srt",0,false,true,false,"",3}};
    c.nav.push(std::make_unique<screens::PlayerScreen>(c,item,120000));for(int i=0;i<4;++i)t.tick();
    CHECK(t.player.track_list[1].selected&&t.player.track_list[2].selected,"restore exact Plex stream indexes, not engine ids");
    CHECK(t.http.count("/library/parts/55?")==0,"restoring preferences does not rewrite server selection");
    auto last_decision=[&](){for(auto it=t.http.log.rbegin();it!=t.http.log.rend();++it)if(it->url.find("/transcode/universal/decision")!=std::string::npos)return it->url;return std::string{};};
    auto last_report=[&](){for(auto it=t.http.log.rbegin();it!=t.http.log.rend();++it)if(it->url.find("/:/timeline")!=std::string::npos)return it->url;return std::string{};};
    t.tick();auto initial=last_report();auto source=t.player.last_url;
    CHECK(initial.find("audioStreamID=21")!=std::string::npos&&initial.find("subtitleStreamID=30")!=std::string::npos,"initial timeline reports selected Plex tracks");
    CHECK(last_decision().find("directPlay=1")!=std::string::npos&&last_decision().find("audioStreamID=21")!=std::string::npos,"initial direct play decision registers selected audio");
    t.key(Key::Yellow);t.key(Key::Right);CHECK(t.shows_part("English AC3 5.1")&&t.shows_part("Director Commentary")&&!t.shows_part("Movie.2026.ac3"),"engine track uses Plex pretty display title matched by stream index");t.key(Key::Up);t.key(Key::Ok);
    CHECK(t.player.track_list[0].selected&&t.http.count("/library/parts/55?audioStreamID=20")==1,"audio switch persists matching Plex stream ID");
    t.tick();t.tick();CHECK(last_report().find("audioStreamID=20")!=std::string::npos&&last_report().find("subtitleStreamID=30")!=std::string::npos&&t.player.last_url==source,"local audio switch updates timeline without restarting source");
    CHECK(last_decision().find("audioStreamID=20")!=std::string::npos&&last_decision().find("subtitleStreamID=30")!=std::string::npos,"audio switch refreshes direct play decision");
    t.key(Key::Yellow);t.key(Key::Right);t.key(Key::Right);CHECK(t.shows_part("English SDH")&&t.shows_part("Forced"),"subtitle menu preserves engine title and forced flag alongside Plex display title");t.key(Key::Up);t.key(Key::Up);t.key(Key::Up);t.key(Key::Ok);
    CHECK(!t.player.track_list[2].selected&&t.http.count("/library/parts/55?subtitleStreamID=0")==1,"subtitles off persists across clients");
    t.tick();t.tick();CHECK(last_report().find("audioStreamID=20")!=std::string::npos&&last_report().find("subtitleStreamID=0")!=std::string::npos&&t.player.last_url==source,"subtitle Off updates timeline without restarting source");
    CHECK(last_decision().find("subtitleStreamID=0")!=std::string::npos&&last_decision().find("audioStreamID=20")!=std::string::npos,"subtitle Off refreshes direct play decision");
    CHECK(t.http.count("/transcode/universal/start")==0,"decision refresh does not start a transcoder");
    const auto sid=source.substr(source.find("X-Plex-Session-Identifier=")+26);
    CHECK(last_decision().find("X-Plex-Session-Identifier="+sid)!=std::string::npos&&last_report().find("X-Plex-Session-Identifier="+sid)!=std::string::npos,"decision, media and timeline share the active session");
    auto decisions=t.http.count("/transcode/universal/decision");t.tick(2100);t.tick();
    CHECK(t.http.count("/transcode/universal/decision")==decisions,"unchanged tracks do not repeat the media decision");
    t.key(Key::Yellow);t.key(Key::Right);t.key(Key::Right);t.key(Key::Down);t.key(Key::Ok);
    CHECK(t.shows("Subtitle timing"),"timing submenu opens with remote navigation");
    t.key(Key::Right);CHECK(t.player.last_subtitle_delay==0,"directional navigation does not change timing");
    t.key(Key::Ok);CHECK(t.player.last_subtitle_delay==250,"activate Later applies +250 ms");
    t.key(Key::Ok);CHECK(t.player.last_subtitle_delay==500,"repeated activation retains focus");
    t.key(Key::Left);CHECK(t.player.last_subtitle_delay==500,"moving to Earlier does not change timing");
    t.key(Key::Ok);CHECK(t.player.last_subtitle_delay==250,"activate Earlier subtracts 250 ms");
    t.key(Key::Right);t.key(Key::Right);t.key(Key::Ok);CHECK(t.player.last_subtitle_delay==0,"activate Reset restores original timing");
    t.key(Key::Right);t.key(Key::Ok);CHECK(!t.shows("Subtitle timing"),"activate Done closes overlay");
    t.key(Key::Back);
    // Fresh metadata can override the stale item passed from the previous detail screen.
    std::string fresh=R"({"ratingKey":"101","type":"movie","title":"Alpha","duration":6000000,"Media":[{"Part":[{"id":55,"key":"/library/parts/55/1/file.mkv","Stream":[{"id":20,"streamType":2,"index":1,"codec":"ac3","selected":true},{"id":21,"streamType":2,"index":2,"codec":"ac3"},{"id":30,"streamType":3,"index":3,"codec":"srt"}]}]}]})";
    t.http.on("GET","/library/metadata/101",200,"{\"MediaContainer\":{\"Metadata\":["+fresh+"]}}");
    c.nav.push(std::make_unique<screens::PlayerScreen>(c,item,125000));t.tick();t.tick();
    CHECK(t.player.track_list[0].selected&&!t.player.track_list[2].selected,"reopening honors fresh server selection and subtitles off");
}
void test_external_subtitle_initial_reporting(){
    Rig t;t.sign_in();auto& c=t.app->context();
    const std::string meta=R"({"ratingKey":"991","type":"movie","title":"External subtitle","duration":120000,"Media":[{"container":"mkv","videoCodec":"h264","audioCodec":"ac3","Part":[{"id":991,"key":"/library/parts/991/file.mkv","Stream":[{"id":20,"streamType":2,"index":1,"codec":"ac3","selected":true},{"id":30,"streamType":3,"codec":"srt","selected":true,"key":"/library/streams/30"}]}]}]})";
    auto item=plex::parse_item(*util::parse_json(meta));
    t.http.on("GET","/library/metadata/991",200,"{\"MediaContainer\":{\"Metadata\":["+meta+"]}}");
    t.http.on("GET","/library/streams/30",200,"1\n00:00:00,000 --> 00:01:00,000\nExternal cue\n\n");
    t.http.on("GET","/transcode/universal/decision",200,R"({"MediaContainer":{"Metadata":[{"Media":[{"Part":[{"id":991,"decision":"directplay"}]}]}]}})");
    t.player.track_list={{7,"audio","English","eng","ac3",6,true,false,false,"",1},{9,"sub","Embedded","eng","srt",0,false,false,false,"",2}};
    c.nav.push(std::make_unique<screens::PlayerScreen>(c,item,10000));for(int i=0;i<8;++i)t.tick();
    CHECK(t.http.count("subtitleStreamID=0")==0&&t.http.count("/transcode/universal/decision")==1,"pending external subtitle never produces a false Off metadata decision");
    CHECK(t.http.count("subtitleStreamID=30")>=2&&t.shows_part("External cue"),"external subtitle activates and is reported using Plex stream ID");
    t.player.use_presentation_clock=true;t.player.presentation_clock=59999;
    CHECK(t.shows_part("External cue"),"external subtitle remains through last millisecond before cue end");
    t.player.presentation_clock=60000;
    CHECK(!t.shows_part("External cue")&&t.player.position_ms()==10000&&t.player.last_subtitle_delay==0,"external subtitle uses displayed frame clock at zero offset without moving report clock");
    t.player.presentation_clock.reset();
    CHECK(!t.shows_part("External cue"),"external subtitle hidden until a presentation clock exists");
    t.player.presentation_clock=10000;t.player.pending_seek=true;
    CHECK(!t.shows_part("External cue"),"pending seek hides old external subtitle");
    t.player.pending_seek=false;
    CHECK(t.shows_part("External cue"),"external subtitle restored after confirmed seek");
}
// Subtitle switches send a new metadata decision, not a session status poll.
void test_dashboard_subtitle_reporting(){
    Rig t;t.sign_in();auto& c=t.app->context();
    const std::string meta=R"({"ratingKey":"101","type":"movie","title":"Alpha","duration":6000000,"Media":[{"container":"mkv","videoCodec":"h264","audioCodec":"ac3","Part":[{"id":55,"key":"/library/parts/55/1/file.mkv","Stream":[{"id":20,"streamType":2,"index":1,"codec":"ac3","selected":true},{"id":30,"streamType":3,"index":2,"codec":"srt","selected":true},{"id":31,"streamType":3,"index":3,"codec":"srt"}]}]}]})";
    auto item=plex::parse_item(*util::parse_json(meta));
    t.http.on("GET","/library/metadata/101",200,"{\"MediaContainer\":{\"Metadata\":["+meta+"]}}");
    t.http.on("PUT","/library/parts/55?",200,"");
    auto decision=[](int subtitle){return std::string(R"({"MediaContainer":{"Metadata":[{"Media":[{"Part":[{"id":55,"decision":"directplay","Stream":[)")+(subtitle?std::string(R"({"id":)")+std::to_string(subtitle)+R"(,"streamType":3,"selected":true,"decision":"copy"})":"")+R"(]}]}]}]}})";};
    t.http.on("GET","subtitleStreamID=30",200,decision(30));
    t.http.on("GET","subtitleStreamID=31",200,decision(31));
    t.http.on("GET","subtitleStreamID=0",200,decision(0));
    t.player.track_list={{7,"audio","English","eng","ac3",6,true,false,false,"",1},{9,"sub","English","eng","srt",0,false,false,false,"",2},{10,"sub","Romanian","rum","srt",0,false,false,false,"",3}};
    c.nav.push(std::make_unique<screens::PlayerScreen>(c,item,120000));for(int i=0;i<5;++i)t.tick();
    CHECK(t.player.track_list[1].selected&&!t.player.track_list[2].selected,"initial subtitle restored before Dashboard switch");
    const auto source=t.player.last_url;
    const auto sid=source.substr(source.find("X-Plex-Session-Identifier=")+26);
    auto last_decision=[&](){for(auto it=t.http.log.rbegin();it!=t.http.log.rend();++it)if(it->url.find("/transcode/universal/decision")!=std::string::npos)return it->url;return std::string{};};
    auto initial=t.http.count("/transcode/universal/decision");
    t.key(Key::Yellow);t.key(Key::Right);t.key(Key::Right);t.key(Key::Down);t.key(Key::Ok);t.tick();t.tick();
    CHECK(t.player.track_list[2].selected&&!t.player.track_list[1].selected&&t.player.last_url==source,"alternate subtitle plays locally without reloading media");
    CHECK(t.http.count("/transcode/universal/decision")==initial+1&&last_decision().find("subtitleStreamID=31")!=std::string::npos,"alternate subtitle refreshes server metadata");
    auto first=last_decision();
    bool scoped=false;for(const auto& r:t.http.log)if(r.method=="PUT"&&r.url.find("subtitleStreamID=31")!=std::string::npos)scoped=FakeHttp::header(r,"X-Plex-Session-Identifier")==sid;
    CHECK(scoped,"subtitle preference write carries stable playback session identity");
    CHECK(first.find("X-Plex-Session-Identifier="+sid)!=std::string::npos&&first.find("session="+sid+"&")==std::string::npos&&first.find("subtitles=sidecar")!=std::string::npos,"new subtitle decision identity, same playback identity and soft-subtitle metadata");
    t.tick(2100);t.tick();t.tick(2100);t.tick();
    CHECK(t.http.count("/status/sessions")==0&&t.http.count("/transcode/universal/decision")==initial+1,"normal playback never reads Dashboard or repeats unchanged track decisions");
    CHECK(t.player.track_list[2].selected&&t.player.last_url==source&&t.http.count("/transcode/universal/start")==0,"reporting repair never changes media or selected subtitle");

}
void test_bitmap_platform_policy(){
    for(bool desktop : {true,false}){
        Rig t;t.player.client_subtitles=desktop;t.sign_in();auto& c=t.app->context();
        const std::string meta=R"({"ratingKey":"101","type":"movie","title":"Alpha","duration":6000000,"Media":[{"Part":[{"id":55,"key":"/library/parts/55/1/file.mkv","Stream":[{"id":20,"streamType":2,"index":1,"codec":"ac3","selected":true},{"id":30,"streamType":3,"index":2,"codec":"pgs","selected":true}]}]}]})";
        auto item=plex::parse_item(*util::parse_json(meta));
        t.http.on("GET","/library/metadata/101",200,"{\"MediaContainer\":{\"Metadata\":["+meta+"]}}");
        t.http.on("GET","/transcode/universal/decision",200,"{}");
        t.player.track_list={{7,"audio","English","eng","ac3",6,true,false,false,"",1},{9,"sub","English","eng","hdmv_pgs_subtitle",0,false,false,false,"",2}};
        if(desktop)c.settings.allow_server_transcoding=false;
        c.nav.push(std::make_unique<screens::PlayerScreen>(c,item,120000));t.tick();t.tick();t.tick();
        if(desktop){
            CHECK(t.player.last_url.find("start.m3u8")==std::string::npos&&t.player.track_list[1].selected,"desktop restores PGS locally even with server transcoding disabled");
            CHECK(t.http.count("directPlay=0")==0&&t.http.count("/transcode/universal/start")==0,"desktop PGS never requests a transcoding decision or starts a transcoder");
        }else{
            CHECK(t.player.last_url.find("start.m3u8")!=std::string::npos&&t.player.last_url.find("subtitleStreamID=30")!=std::string::npos&&t.player.last_url.find("subtitles=burn")!=std::string::npos,"TV requests server-rendered PGS with selected stream");
        }
    }
}
void test_advanced_playback_statistics(){
    app::MemoryStorage storage;
    CHECK(!app::load_settings(storage).advanced_playback_statistics,"advanced statistics default Off");
    storage.write("settings.json",R"({"advancedPlaybackStatistics":"true"})");
    CHECK(!app::load_settings(storage).advanced_playback_statistics,"invalid advanced preference defaults Off");
    auto preferences=app::PlaybackSettings{};preferences.advanced_playback_statistics=true;
    app::save_profile_settings(storage,"profile",preferences,true);
    CHECK(app::load_profile_settings(storage,"profile").advanced_playback_statistics&&!app::load_profile_settings(storage,"other").advanced_playback_statistics,"advanced preference is isolated by profile");
    preferences.advanced_playback_statistics=false;app::save_profile_settings(storage,"profile",preferences,true);
    CHECK(!app::load_profile_settings(storage,"profile").advanced_playback_statistics,"advanced preference Off persists");
    {
        Rig settings;settings.sign_in();auto& sc=settings.app->context();
        sc.nav.push(std::make_unique<screens::SettingsScreen>(sc));settings.tick();
        bool misplaced=false;for(int i=0;i<35;++i){misplaced|=settings.shows("Advanced playback statistics");settings.key(Key::Down);}
        CHECK(!misplaced,"Playback settings no longer contains the advanced statistics toggle");
        settings.key(Key::Left);for(int i=0;i<3;++i)settings.key(Key::Down);settings.key(Key::Right);
        for(int i=0;i<20;++i)settings.key(Key::Down);
        settings.frame();const int y=settings.r.text_y("Advanced playback statistics");CHECK(y>=0,"Interface settings exposes advanced statistics toggle");
        if(y>=0){settings.app->on_pointer_click(700,y+15);settings.tick();}
        CHECK(sc.settings.advanced_playback_statistics&&sc.stored_settings().advanced_playback_statistics,"advanced setting On persists through the UI");
        settings.frame();if(y>=0){settings.app->on_pointer_click(700,y+15);settings.tick();}
        CHECK(!sc.settings.advanced_playback_statistics&&!sc.stored_settings().advanced_playback_statistics,"advanced setting Off persists through the UI");
    }
    CHECK(ui::diagnostic_count(0)=="0"&&ui::diagnostic_count({})=="Unavailable"&&ui::diagnostic_count(-1)=="Unavailable","unknown frame counts are not reported as zero");
    CHECK(ui::diagnostic_bytes(0)=="0 MiB"&&ui::diagnostic_bytes(32*1048576)=="32 MiB"&&ui::diagnostic_bytes(-1)=="Unavailable","buffer statistics use explicit binary units");
    CHECK(ui::diagnostic_rate(0)=="0 kbps"&&ui::diagnostic_rate(2500000)=="20 Mbps"&&ui::diagnostic_rate({})=="Unavailable","input rate converted from bytes per second to bits per second");
    CHECK(ui::diagnostic_ms(0.034)=="+34 ms"&&ui::diagnostic_ms(-0.02)=="-20 ms"&&ui::diagnostic_ms(std::numeric_limits<double>::quiet_NaN())=="Unavailable","signed engine sync and invalid values are handled");
    provider::MediaItem hdr_source;hdr_source.hdr="HDR10+";std::vector<std::string> hdr_lines;
    ui::append_playing_media(hdr_lines,{"Video: HEVC","Dynamic range: HDR (PQ)"},&hdr_source,true);
    CHECK(std::find(hdr_lines.begin(),hdr_lines.end(),"Source dynamic range: HDR10+")!=hdr_lines.end(),"keep source HDR variant separate from reported PQ stream");
    FrameEngine engine(0);ui::PlaybackInfoSample sample;
    engine.statistics.buffered_bytes=32*1048576;engine.statistics.buffer_capacity_bytes=128*1048576;
    engine.statistics.buffered_seconds=12.5;engine.statistics.input_bytes_per_second=2500000;
    engine.statistics.output_dropped_frames=0;engine.statistics.decoder_dropped_frames=7;engine.statistics.av_sync_seconds=-0.02;
    sample.refresh(engine,true,true);CHECK(engine.statistics_queries==0&&!sample.valid,"idle engine does not expose stale diagnostics");
    engine.load({"http://test.invalid/movie",0,120000});engine.play();sample.refresh(engine,true,true);
    CHECK(sample.valid&&engine.statistics_queries==1,"first diagnostic snapshot is sampled immediately");
    for(int i=0;i<60;++i){sample.tick(10);sample.refresh(engine,true,true);}
    CHECK(engine.statistics_queries==1,"diagnostic polling is not tied to render frame rate");
    engine.statistics.output_dropped_frames=4;sample.tick(400);sample.refresh(engine,true,true);
    CHECK(engine.statistics_queries==2&&sample.stats.output_dropped_frames==4,"statistics refresh at one second");
    NullRenderer r;ui::draw_live_statistics(r,sample,"Test engine","Local external",0);
    CHECK(r.has("Live statistics")&&r.has("32 MiB / 128 MiB")&&r.has("12.5 s (est.)")&&r.has("20 Mbps")&&r.has("-20 ms")&&r.has("0 ms"),"statistics display occupancy, rate, signed sync and zero configured subtitle delay");
    CHECK(!r.has("Engine-reported, not measured display output"),"advanced panel has no engine-reported footer");
    CHECK(std::any_of(r.rounded.begin(),r.rounded.end(),[](const auto& entry){return entry.first.w==128&&entry.first.h==6;}),"native cache occupancy bar reflects real byte fraction");
    engine.pending_seek=true;engine.statistics={};sample.refresh(engine,true,true);CHECK(sample.seeking&&engine.statistics_queries==3&&!sample.stats.buffered_bytes,"seek transition refreshes rather than keeping old cached measurements");
    engine.stop();sample.refresh(engine,true,true);CHECK(!sample.valid&&!sample.stats.buffered_bytes&&!sample.stats.output_dropped_frames,"retired engine clears the previous snapshot");
    r.clear({0,0,0,255});ui::draw_live_statistics(r,sample,"Test engine","Server-rendered",std::nullopt);
    CHECK(r.has("Unavailable")&&r.has("Not applicable")&&r.has("Server-rendered")&&!r.has("0 ms"),"missing diagnostics and server subtitle timing are explicit");
    Rig t;t.sign_in();open_alpha_player(t);for(int i=0;i<5;++i)t.tick();
    t.player.statistics.buffered_bytes=16*1048576;t.player.statistics.buffer_capacity_bytes=128*1048576;
    t.player.statistics.output_dropped_frames=0;t.player.statistics.input_bytes_per_second=1250000;
    t.player.details={"Dynamic range: Dolby Vision (Profile 8)","Video bitrate: 45 Mbps"};
    const int loads=t.player.loads,seeks=t.player.seek_calls;auto* screen=t.app->top();
    t.key(Key::Green);CHECK(t.shows("Playback information")&&!t.shows("Live statistics")&&t.player.statistics_queries==0,"Plex ordinary Info remains with advanced statistics Off");
    t.app->context().settings.advanced_playback_statistics=true;t.frame();CHECK(t.player.statistics_queries==1,"enabling diagnostics refreshes immediately");
    CHECK(t.shows("Live statistics")&&t.shows("16 MiB / 128 MiB")&&t.shows("10 Mbps")&&t.shows("Dolby Vision (Profile 8)")&&t.shows("45 Mbps"),"Plex Info combines current stream metadata and live cache statistics");
    const auto queries=t.player.statistics_queries;t.frame();t.frame();CHECK(t.player.statistics_queries==queries,"multiple draw calls reuse statistics snapshot");
    t.player.statistics.buffered_bytes=24*1048576;t.tick(1000);CHECK(t.shows("24 MiB / 128 MiB"),"open Info displays updated cache sample");
    t.app->context().settings.advanced_playback_statistics=false;t.frame();
    const auto disabled_queries=t.player.statistics_queries;t.tick(1000);t.frame();
    CHECK(t.shows("Playback information")&&!t.shows("Live statistics")&&t.player.statistics_queries==disabled_queries,"disabling advanced statistics hides the panel and stops advanced queries immediately");
    t.key(Key::Back);CHECK(!t.shows("Live statistics")&&t.app->top()==screen&&t.player.loads==loads&&t.player.seek_calls==seeks,"Back closes diagnostics without restarting or seeking playback");
    const auto hidden_queries=t.player.statistics_queries;t.tick(1000);t.frame();CHECK(t.player.statistics_queries==hidden_queries,"closed Info does not poll backend diagnostics");
}
void test_player_menu() {
    {   // Direct Play: audio/subtitle switching happens inside the file, quality change restarts as transcode.
        Rig t;
        t.player.track_list = {{1, "audio", "", "eng", "eac3", 6, true, false, true}, {2, "audio", "", "rum", "ac3", 6, false, false, false},
                               {1, "sub", "", "eng", "srt", 0, false, false, false}};
        t.sign_in();
        open_alpha_player(t);
        CHECK(t.player.last_url.find("start.m3u8") == std::string::npos && t.player.state() == webzy::PlaybackState::Playing, "default settings: Direct Play");
        CHECK(t.shows_part("Direct Play"), "overlay says Direct Play");
        t.tick(1000);
        t.key(Key::Up);
        CHECK(!t.shows("PLAYING"), "Up hides visible timeline controls");
        t.key(Key::Up); CHECK(t.shows("PLAYING") && !t.shows_part("* Original"), "Up reveals hidden controls without opening settings");
        t.player.details={"Audio path: App decoded PCM","Audio volume: 100%"};
        t.key(Key::Green); CHECK(t.shows("Playback information"), "Green opens playback information");
        CHECK(t.shows("Audio path")&&!t.shows("Audio volume"),"Info preserves audio path but hides volume");
        t.key(Key::Up);CHECK(t.shows("Playback information")&&!t.shows("PLAYING"),"Up hides timeline independently of info");
        t.key(Key::Up);CHECK(t.shows("Playback information")&&t.shows("PLAYING"),"Up restores controls while retaining info");
        t.key(Key::Green); CHECK(!t.shows("Playback information"), "Green closes playback information");
        auto seek_count=t.player.seek_calls;
        t.key(Key::Down); t.app->on_key_down(Key::Right,false); t.app->on_key_up(Key::Right);
        CHECK(t.player.seek_calls==seek_count,"M11 moving between controls never seeks");
        t.key(Key::Ok);
        CHECK(t.shows_part("* Off") && !t.shows_part("* Original"), "Subtitle button opens only subtitle choices");
        CHECK(t.shows_part("Subtitle timing: 0 ms"),"Timing entry is visible in dedicated subtitle menu");
        t.key(Key::Back); t.key(Key::Up);
        t.key(Key::Yellow);
        CHECK(t.shows("Quality") && t.shows("Audio") && t.shows("Subtitles"), "Yellow opens the settings menu");
        CHECK(t.shows_part("* Original (Direct Play)"), "current quality marked");
        CHECK(t.shows_part("* eng") && t.shows_part("rum"), "audio list comes from the engine's tracks");
        t.key(Key::Right); t.key(Key::Down); t.key(Key::Ok);   // audio: second track
        bool second = false;
        for (auto& tr : t.player.track_list) if (tr.type == "audio" && tr.id == 2 && tr.selected) second = true;
        CHECK(second, "audio track switched inside the file");
        CHECK(t.player.last_url.find("start.m3u8") == std::string::npos, "no restart for an in-file track switch");
        t.key(Key::Yellow);
        t.key(Key::Right); t.key(Key::Right); t.key(Key::Down); t.key(Key::Down); t.key(Key::Down); t.key(Key::Ok);   // subtitles: first track
        bool sub_on = false;
        for (auto& tr : t.player.track_list) if (tr.type == "sub" && tr.selected) sub_on = true;
        CHECK(sub_on, "subtitle track enabled");
        t.key(Key::Yellow);
        for (int i = 0; i < app::quality_display_position(4); ++i) t.key(Key::Down); // quality column: 4 Mbps
        CHECK(t.shows_part("4 Mbps (720p)"), "quality choices listed");
        t.key(Key::Ok);
        CHECK(t.player.last_url.find("maxVideoBitrate=4000") != std::string::npos && t.player.last_url.find("offset=121") != std::string::npos, "quality change restarts at the current position");
        CHECK(t.shows_part("Transcoding  4 Mbps (720p)"), "mode shown after switching");
        auto q = util::parse_json(*t.storage.read("settings.json"));
        CHECK(q && q->get("quality").as_int() == 4, "in-video quality choice is saved like the Settings screen");
        CHECK(t.http.count("state=stopped") >= 1, "the previous stream's session is closed on restart");
        t.key(Key::Yellow);                                                         // open the menu (cursor on the current 4 Mbps)
        for (int i = 0; i < app::quality_display_position(4); ++i) t.key(Key::Up); // move up to Original
        t.key(Key::Ok);
        CHECK(t.player.last_url.find("start.m3u8") == std::string::npos, "choosing Original returns to Direct Play");
        t.key(Key::Yellow);t.key(Key::Down);t.key(Key::Ok);t.tick();
        CHECK(t.player.last_url.find("maxVideoBitrate=80000")!=std::string::npos&&t.player.last_url.find("videoResolution=3840x2160")!=std::string::npos,"Plex in-player high quality requests actual 4K bitrate and resolution");
    }
    {   // No engine tracks: choices come from the server's streams and restart through the transcoder.
        Rig t;
        t.sign_in();
        open_alpha_player(t);
        t.tick(1000);
        t.key(Key::Yellow);
        CHECK(t.shows_part("English (EAC3 5.1)") && t.shows_part("Romanian (AC3 5.1)") && t.shows_part("Romanian (PGS)"), "audio and subtitle lists from the server's streams");
        t.key(Key::Right); t.key(Key::Down); t.key(Key::Ok);                   // Romanian audio
        CHECK(t.player.last_url.find("audioStreamID=3") != std::string::npos && t.player.last_url.find("start.m3u8") != std::string::npos, "audio choice restarts through the transcoder");
        t.key(Key::Yellow);
        t.key(Key::Right); t.key(Key::Right); t.key(Key::Down); t.key(Key::Down); t.key(Key::Down); t.key(Key::Down); t.key(Key::Ok);   // subtitles: Romanian
        CHECK(t.player.last_url.find("subtitleStreamID=5") != std::string::npos && t.player.last_url.find("audioStreamID=3") != std::string::npos, "subtitle choice keeps the audio choice");
        t.key(Key::Yellow); t.key(Key::Right); t.key(Key::Right);
        t.key(Key::Up);t.key(Key::Up);t.key(Key::Up);t.key(Key::Up);t.key(Key::Ok);  // Off above timing, appearance and both tracks
        CHECK(t.player.last_url.find("subtitleStreamID=0")!=std::string::npos||t.player.last_url.find("subtitles=none")!=std::string::npos,"server subtitle Off remains accessible");
        t.key(Key::Back);
        CHECK(t.shows("Alpha"), "Back leaves the player");
        t.key(Key::Ok);
        t.frame();
        t.app->on_pointer_click(1046, 1010); // dedicated quality icon
        CHECK(t.shows_part("Original (Direct Play)"), "pointer opens quality panel");
    }
}

void test_redaction() {
    const std::string s = util::redact_secrets("GET https://x/y?pin=1234&X-Plex-Token=SECRET&a=1 {\"authToken\":\"TOK\"}");
    CHECK(s.find("1234") == std::string::npos && s.find("SECRET") == std::string::npos && s.find("TOK") == std::string::npos, "secrets redacted");
    CHECK(s.find("a=1") != std::string::npos, "other parameters kept");
    CHECK(util::redact_secrets("https://x/stream?api_key=emby-secret&Static=true").find("emby-secret")==std::string::npos,"Emby stream token redacted");
}

void test_image_cache_eviction() {
    FakeHttp http;
    NullRenderer r;
    util::Executor exec(0);
    ui::ImageCache cache(exec, http, r, 2);
    http.on("GET", "img", 200, "DATA");
    for (int i = 0; i < 4; ++i) { CHECK(cache.get("http://x/img" + std::to_string(i)) == 0, "first get starts a fetch"); exec.drain_main(); }
    CHECK(cache.texture_count() == 2 && r.destroyed == 2, "least recently used textures destroyed past the limit");
    CHECK(cache.get("http://x/img3") != 0, "recent texture still cached");
    const int fetches = http.count("img");
    cache.get("http://x/img3");
    CHECK(http.count("img") == fetches, "cached image not refetched");
    http.on("GET", "bad", 404, "");
    cache.get("http://x/bad"); exec.drain_main();
    cache.get("http://x/bad");
    CHECK(http.count("bad") == 1, "failed image is not retried every frame");
    cache.get("http://x/bad",512);exec.drain_main();
    CHECK(http.count("bad")==1&&cache.response_status("http://x/bad",512)==404,"missing artwork is shared across texture sizes");
    cache.forget_missing("http://x/bad",1600);cache.get("http://x/bad");exec.drain_main();
    CHECK(http.count("bad")==2,"explicit preview recheck can retry missing image");
    http.on("GET","gone",410,"");
    const std::string gone="http://x/gone";
    cache.get(gone,512);exec.drain_main();cache.get(gone,1600);exec.drain_main();
    CHECK(http.count("gone")==1&&cache.response_status(gone,1600)==410,"HTTP 410 is shared across sizes");
    cache.forget_missing(gone,512);
    CHECK(!cache.response_status(gone,512)&&!cache.response_status(gone,1600),"explicit recheck clears every stale size for the same missing image");
    cache.get(gone,1600);exec.drain_main();CHECK(http.count("gone")==2,"explicit preview recheck retries HTTP 410");

    auto disk=std::filesystem::temp_directory_path()/("webzy-cache-test-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    {ui::ImageCache first(exec,http,r);first.configure_disk(disk.string());first.get("http://x/img-disk");exec.drain_main();}
    auto disk_fetches=http.count("img-disk");
    {ui::ImageCache second(exec,http,r);second.configure_disk(disk.string());second.get("http://x/img-disk");exec.drain_main();CHECK(second.get("http://x/img-disk")!=0&&http.count("img-disk")==disk_fetches,"disk artwork survives cache restart");}
    {ui::ImageCache prefetch(exec,http,r);prefetch.configure_disk(disk.string());
        const auto scope=provider::Scope{provider::Kind::Plex,"server","profile"};
        const std::string url="http://x/webp-art", image="RIFF1234WEBPdata";
        http.on("GET","webp-art",200,image);
        auto file=disk/ui::ImageCache::disk_artwork_key(scope,url);
        {std::ofstream stale(file,std::ios::binary);stale<<"not image";}
        prefetch.prefetch_disk(scope,{url});prefetch.pump_disk_prefetch();exec.drain_main();
        std::ifstream refreshed(file,std::ios::binary);std::string bytes((std::istreambuf_iterator<char>(refreshed)),{});
        CHECK(bytes==image,"prefetch repairs unsupported cached artwork instead of accepting it");
        CHECK(std::filesystem::exists(disk/ui::ImageCache::disk_artwork_key(scope,url)),"launcher prefetch caches WebP under the scoped snapshot key");
    }
    std::filesystem::remove_all(disk);
    struct SizedRenderer:NullRenderer{size_t texture_bytes(int)const override{return 64;}} sized;
    ui::ImageCache bounded(exec,http,sized,160,100);
    bounded.get("http://x/imgA");exec.drain_main();bounded.get("http://x/imgB");exec.drain_main();
    CHECK(bounded.texture_count()==1&&sized.destroyed==1,"byte budget evicts even below texture count limit");
    struct PreparedRenderer:NullRenderer{
        int prepared=0,uploaded=0,last_size=0;
        ImageDecoder image_decoder()const override {return [](const uint8_t*,size_t,int side)->PreparedImage{return std::make_shared<int>(side);};}
        int upload_image(const PreparedImage& p)override{++uploaded;last_size=*static_cast<int*>(p.get());return next_id++;}
    } prepared;
    ui::ImageCache catalog(exec,http,prepared);
    int img3_before=http.count("img3");catalog.get("http://x/img1",512);catalog.get("http://x/img2",512);catalog.get("http://x/img3",512);
    CHECK(http.count("img3")==img3_before,"artwork concurrency reserves a worker for metadata");
    exec.drain_main();CHECK(prepared.uploaded==2&&prepared.last_size==512,"worker prepared catalog-sized images for upload");
    catalog.get("http://x/img1",800);exec.drain_main();CHECK(prepared.last_size==800&&catalog.texture_count()==3,"different image sizes have independent cache entries");
    SizedRenderer stress;
    {
        ui::ImageCache long_catalog(exec,http,stress,8,512);
        long_catalog.get("http://x/img-active1");long_catalog.get("http://x/img-active2");
        for(int i=0;i<2000;++i)long_catalog.get("http://x/img-deferred"+std::to_string(i));
        CHECK(long_catalog.entry_count()==2&&long_catalog.loading("http://x/img-active1",1600)&&!long_catalog.loading("http://x/img-deferred0",1600),"deferred artwork does not allocate records or masquerade as an active fetch");
        exec.drain_main();
        for(int i=0;i<2000;++i){long_catalog.get("http://x/img-catalog"+std::to_string(i));exec.drain_main();}
        CHECK(long_catalog.entry_count()==8&&long_catalog.texture_count()==8&&long_catalog.resident_bytes()==512&&!long_catalog.loading("http://x/img-active1",1600)&&!long_catalog.response_status("http://x/img-active1",1600),"long catalog bounds records and texture memory; evicted entries are not in flight");
        for(int i=0;i<700;++i){long_catalog.get("http://x/bad"+std::to_string(i));exec.drain_main();}
        CHECK(long_catalog.entry_count()<=520&&long_catalog.texture_count()==8,"failed URL records bounded separately from ready textures");
        CHECK(long_catalog.response_status("http://x/bad699",1600)==404,"recent failure status remains visible");
    }
    CHECK(stress.created==stress.destroyed,"cache teardown frees every resident texture");

}

// Same app, but with real worker threads (run under ThreadSanitizer to catch data races).
void test_threaded_home() {
    FakeHttp http;
    NullRenderer r;
    app::MemoryStorage storage;
    webzy::MockPlaybackEngine player{1000};
    http.on("GET", "/resources", 200, kResources);
    http.on("GET", "/identity", 200, R"({"MediaContainer":{"machineIdentifier":"srv-1"}})");
    http.on("GET", "/library/sections", 200, kSections);
        http.on("GET", "discover.provider.plex.tv/library/sections", 404, "not found");
    http.on("GET", "/hubs?", 200, kHubs);
    http.on("GET", "/photo/:/transcode", 200, "IMG");
    storage.write("auth.json", R"({"clientId":"c1","token":"good","serverId":"srv-1"})");
    {
        util::Executor exec(3);
        app::App app(exec, http, r, storage, player, plex::ClientIdentity{});
        app.start();
        bool ok = false;
        for (int i = 0; i < 2000 && !ok; ++i) {
            app.tick(16);
            app.draw();
            ok = r.has("Continue Watching") && r.has("webzy") && r.created >= 2;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        CHECK(ok, "threaded: home loads with images using worker threads");
        exec.stop();  // quiesce workers before the app is destroyed
    }
}


void test_profile_settings_and_launch(){
    // Legacy values become defaults, but profile overrides never affect another user or device policy.
    app::MemoryStorage st;auto legacy=app::PlaybackSettings{};legacy.quality=2;legacy.home_rows=2;legacy.subtitle_lang="rum";app::save_settings(st,legacy);
    auto admin=app::load_profile_settings(st,"plex-admin");auto guest=app::load_profile_settings(st,"plex-guest");
    CHECK(admin.live_quality==-1&&app::live_quality_index(admin)==2&&guest.home_rows==2&&guest.subtitle_lang=="rum","legacy profile defaults and Live TV inherit video quality");
    admin.live_quality=4;admin.ask_profile_at_launch=true;admin.home_rows=3;admin.allow_server_transcoding=false;app::save_profile_settings(st,"plex-admin",admin,true);
    guest=app::load_profile_settings(st,"plex-guest");guest.home_rows=1;guest.subtitle_lang="eng";guest.allow_server_transcoding=true;guest.quality=0;guest.live_quality=0;guest.ask_profile_at_launch=false;app::save_profile_settings(st,"plex-guest",guest,false);
    admin=app::load_profile_settings(st,"plex-admin");guest=app::load_profile_settings(st,"plex-guest");
    CHECK(admin.home_rows==3&&guest.home_rows==1&&admin.subtitle_lang=="rum"&&guest.subtitle_lang=="eng","personal settings isolated between profiles");
    CHECK(!guest.allow_server_transcoding&&guest.quality==2&&guest.live_quality==4&&guest.ask_profile_at_launch&&app::live_quality_index(guest)==4,"regular profile cannot persist device settings");
    auto forged=util::parse_json(*st.read("profile-settings.json"));auto entry=forged->get("plex-guest");entry.set("allowServerTranscoding",util::Json::boolean(true));entry.set("quality",util::Json::integer(7));forged->set("plex-guest",entry);st.write("profile-settings.json",forged->dump());
    CHECK(!app::load_profile_settings(st,"plex-guest").allow_server_transcoding&&app::load_profile_settings(st,"plex-guest").quality==2,"profile file cannot override admin-only values");
    auto bad=app::load_settings(st);bad.live_quality=99;app::save_settings(st,bad);CHECK(app::load_settings(st).live_quality==-1,"invalid Live TV preference falls back to default");

    Rig t;t.http.on("GET","/home/users",200,R"({"users":[{"uuid":"admin","title":"Admin","admin":true},{"uuid":"guest","title":"Guest","admin":false}]})");
    t.http.on("POST","/home/users/admin/switch",200,R"({"authToken":"admin-token"})");t.http.on("POST","/home/users/guest/switch",200,R"({"authToken":"guest-token"})");t.sign_in();t.key(Key::Ok);for(int i=0;i<5;++i)t.tick();auto& c=t.app->context();
    CHECK(c.settings_admin()&&c.auth.profile_uuid=="admin","Plex Home administrator gets device settings");
    c.nav.push(std::make_unique<screens::SettingsScreen>(c));t.tick();t.key(Key::Down);t.key(Key::Ok);
    CHECK(t.shows("Live TV quality")&&t.shows("Use default"),"Live TV preference offers default and quality choices");
    t.key(Key::Down);t.key(Key::Down);t.key(Key::Ok);
    CHECK(c.settings.live_quality==9&&c.settings.quality==0,"Live TV high quality is independently persisted");
    t.key(Key::Ok);for(int i=app::quality_display_position(9);i<app::quality_display_position(4);++i)t.key(Key::Down);
    t.key(Key::Ok);CHECK(c.settings.live_quality==4&&c.settings.quality==0,"Live TV setting does not change movie quality");
    t.key(Key::Left);for(int i=0;i<5;++i)t.key(Key::Down);t.key(Key::Right);t.key(Key::Down);
    CHECK(t.shows("Ask profile at launch"),"administrator can find launch preference");t.key(Key::Ok);CHECK(c.settings.ask_profile_at_launch&&c.stored_settings().ask_profile_at_launch,"launch preference toggles and persists from settings");
    t.key(Key::Back);c.settings.home_rows=3;c.settings.subtitle_lang="rum";c.save_settings();
    c.nav.push(std::make_unique<screens::ProfileScreen>(c,false));t.tick();t.tick();t.key(Key::Right);t.key(Key::Ok);for(int i=0;i<5;++i)t.tick();
    CHECK(!c.settings_admin()&&c.auth.profile_uuid=="guest"&&c.settings.home_rows==1&&c.settings.subtitle_lang=="eng","switch loads guest preferences without inheriting administrator changes");
    c.nav.push(std::make_unique<screens::SettingsScreen>(c));t.tick();
    CHECK(!t.shows("Video quality")&&!t.shows("Live TV quality")&&!t.shows("Allow Direct Play")&&!t.shows("Watch Together")&&t.shows("Skip intro"),"regular settings hide technical options and retain skip behavior");
    t.key(Key::Left);t.key(Key::Down);t.key(Key::Right);CHECK(t.shows("Audio language")&&!t.shows("Audio boost")&&!t.shows("Allow app audio downmix"),"regular audio settings only allow language");
    t.key(Key::Left);t.key(Key::Down);t.key(Key::Right);CHECK(t.shows("Subtitle appearance")&&t.shows("Subtitle language"),"regular profile retains subtitle settings");
    t.key(Key::Left);t.key(Key::Down);t.key(Key::Right);CHECK(t.shows("Home rows")&&t.shows("Show Collections")&&t.shows("Show Playlists"),"regular profile retains interface preferences");
    t.key(Key::Left);t.key(Key::Down);t.key(Key::Right);CHECK(t.shows("Watch history")&&!t.shows("Emby account")&&!t.shows("Ask profile at launch")&&!t.shows("Sign out of Plex"),"regular account settings only expose watch history");
    t.key(Key::Back);c.settings.home_rows=2;c.settings.subtitle_lang="fre";c.save_settings();
    t.app.reset();t.app=std::make_unique<app::App>(t.exec,t.http,t.r,t.storage,t.player,plex::ClientIdentity{});int connects=t.http.count("/resources");t.app->start();for(int i=0;i<3;++i)t.tick();
    CHECK(t.shows("Who's watching?")&&t.http.count("/resources")==connects,"ask profile at launch shows picker before server connection");
    t.key(Key::Left);t.key(Key::Ok);for(int i=0;i<5;++i)t.tick();auto& r=t.app->context();
    CHECK(r.settings_admin()&&r.auth.profile_uuid=="admin"&&r.settings.home_rows==3&&r.settings.subtitle_lang=="rum"&&r.settings.live_quality==4,"admin profile settings and role restore after restart");
    r.nav.push(std::make_unique<screens::ProfileScreen>(r,false));t.tick();t.tick();t.key(Key::Right);t.key(Key::Ok);for(int i=0;i<5;++i)t.tick();
    CHECK(!r.settings_admin()&&r.settings.home_rows==2&&r.settings.subtitle_lang=="fre","guest settings survive switch and restart");
}
void test_emby_admin_preferences(){
    Rig t;emby_fixture(t);auto a=emby::Session{"https://emby.example.com/emby","emby-srv","Emby test","emby-user","Viewer","emby-token"};auto b=emby::Session{"https://emby.example.com/emby","emby-srv","Emby test","guest","Guest","guest-token"};
    t.http.on("GET","/emby/Users/guest",200,R"({"Id":"guest","Name":"Guest","Policy":{"IsAdministrator":false}})");
    emby::Profiles profiles;profiles.put(a,true);profiles.put(b,true);profiles.standalone_selected=a.scope().key();profiles.save(t.storage);
    auto defaults=app::PlaybackSettings{};defaults.ask_profile_at_launch=true;app::save_settings(t.storage,defaults);
    t.app.reset();t.app=std::make_unique<app::App>(t.exec,t.http,t.r,t.storage,t.player,plex::ClientIdentity{});t.app->start();t.tick();
    CHECK(t.shows("Who's watching?")&&t.shows("Guest")&&!t.app->context().catalog(provider::Kind::Emby),"Emby-only launch picker defers connection");
    t.key(Key::Ok);for(int i=0;i<5;++i)t.tick();auto& c=t.app->context();CHECK(c.settings_admin()&&!c.server&&c.emby_auth.admin,"verified standalone Emby admin gets device settings");
    c.settings.home_rows=3;c.save_settings();c.nav.push(std::make_unique<screens::ProfileScreen>(c,false));t.tick();t.key(Key::Right);t.key(Key::Ok);for(int i=0;i<5;++i)t.tick();
    CHECK(!c.settings_admin()&&c.settings.home_rows==1&&c.emby_auth.user_id=="guest","standalone Emby guest gets independent preferences and restricted settings");
    c.nav.push(std::make_unique<screens::SettingsScreen>(c));t.tick();CHECK(t.shows("Account")&&!t.shows("App information")&&!t.shows("Video quality")&&t.shows("Skip intro"),"standalone guest gets personal account history but no administrator categories");
    const int account_y=t.r.text_y("Account");if(account_y>=0)t.app->on_pointer_click(200,account_y+8);t.tick();
    CHECK(t.shows("Watch history")&&!t.shows("Emby account")&&!t.shows("Ask profile at launch"),"guest account exposes only personal history");
}

void test_profile_management_policy(){
    Rig t;
    t.http.on("GET","/home/users",200,R"({"users":[{"uuid":"first","title":"First","admin":false},{"uuid":"owner","title":"Owner","admin":true},{"uuid":"guest","title":"Guest","admin":false}]})");
    t.http.on("POST","/home/users/first/switch",200,R"({"authToken":"first-token"})");
    t.http.on("POST","/home/users/owner/switch",200,R"({"authToken":"owner-token"})");
    t.http.on("POST","/home/users/guest/switch",200,R"({"authToken":"guest-token"})");
    t.app->start();t.tick();t.http.on("GET","/pins/777",200,R"({"id":777,"authToken":"account-token"})");t.tick(2000);t.tick();t.key(Key::Green);t.tick();t.tick();
    CHECK(t.shows("Profile management")&&t.shows("Plex profiles")&&t.shows("Admin")&&!t.shows("Add Emby user")&&!t.shows("Linked Emby user"),"Plex-only setup has visibility and admin without Emby controls");
    CHECK(app::load_settings(t.storage).profile_setup_mode==1,"unfinished setup is persisted");
    t.app.reset();t.app=std::make_unique<app::App>(t.exec,t.http,t.r,t.storage,t.player,plex::ClientIdentity{});t.app->start();t.tick();t.tick();
    CHECK(t.shows("Profile management")&&!t.app->context().server,"restart cannot bypass unfinished management");
    t.key(Key::Ok);CHECK(t.shows("Choose another administrator before hiding this profile."),"default first administrator cannot be hidden");
    t.key(Key::Down);t.key(Key::Ok);t.key(Key::Green);t.tick();t.tick();
    auto& c=t.app->context();const auto first=c.plex_settings_profile("first"),owner=c.plex_settings_profile("owner"),guest=c.plex_settings_profile("guest");
    auto saved=app::load_settings(t.storage);
    CHECK(saved.admin_profile==first&&saved.hidden_profiles==std::vector<std::string>{owner}&&saved.profile_setup_mode==4,"first profile is default admin and server admin can be hidden");
    CHECK(t.shows("Who's watching?")&&t.shows("First")&&t.shows("Guest")&&!t.shows("Owner"),"initial profile picker excludes hidden owner");
    t.app.reset();t.app=std::make_unique<app::App>(t.exec,t.http,t.r,t.storage,t.player,plex::ClientIdentity{});t.app->start();t.tick();t.tick();
    CHECK(t.shows("Who's watching?")&&!t.app->context().server&&!t.shows("Owner"),"restart after management cannot bypass required profile choice");
    t.key(Key::Ok);for(int i=0;i<5;++i)t.tick();auto& r=t.app->context();
    CHECK(r.settings_admin()&&r.auth.profile_uuid=="first"&&!r.auth.administrator()&&app::load_settings(t.storage).profile_setup_mode==0,"chosen local administrator does not require server administrator role");
    r.nav.push(std::make_unique<screens::ProfileMatchScreen>(r,false));t.tick();t.tick();
    // Select the third row's Admin checkbox by pointer. Hide the former admin via the first row's Visible checkbox.
    t.frame();t.app->on_pointer_click(1478,590);t.tick();t.frame();t.app->on_pointer_click(1360,380);t.tick();
    t.key(Key::Back);CHECK(app::load_settings(t.storage).admin_profile==first&&!r.plex_profile_hidden("first"),"Back discards local administrator and visibility drafts");
    r.nav.push(std::make_unique<screens::ProfileMatchScreen>(r,false));t.tick();t.tick();
    t.frame();t.app->on_pointer_click(1478,590);t.tick();t.frame();t.app->on_pointer_click(1360,380);t.tick();t.key(Key::Green);t.tick();t.tick();
    CHECK(app::load_settings(t.storage).admin_profile==guest&&r.plex_profile_hidden("first")&&!r.settings_admin()&&!r.server&&t.shows("Who's watching?")&&t.shows("Guest")&&!t.shows("First"),"transferring admin and hiding active profile disconnects it before choosing another");
    t.key(Key::Ok);for(int i=0;i<5;++i)t.tick();CHECK(r.settings_admin()&&r.auth.profile_uuid=="guest","new administrator can access device settings");
    r.nav.push(std::make_unique<screens::ProfileMatchScreen>(r,false));t.tick();t.tick();
    t.key(Key::Down);t.key(Key::Ok);t.key(Key::Green);t.tick(); // restore original server owner without assigning admin
    r.nav.push(std::make_unique<screens::ProfileScreen>(r,false));t.tick();t.tick();
    CHECK(t.shows("Owner")&&!t.shows("First"),"hidden profile can be restored by administrator");
    t.key(Key::Left);t.key(Key::Ok);for(int i=0;i<5;++i)t.tick();
    CHECK(r.auth.profile_uuid=="owner"&&r.auth.administrator()&&!r.settings_admin(),"server owner is a regular app profile unless selected as local admin");
    r.nav.push(std::make_unique<screens::SettingsScreen>(r));t.tick();CHECK(!t.shows("App information")&&!t.shows("Video quality"),"regular server owner cannot access administrator settings");t.key(Key::Back);
    r.nav.push(std::make_unique<screens::ProfileMatchScreen>(r,false));t.tick();CHECK(t.shows("Only an administrator can manage profiles."),"regular profile cannot open management directly");
}
void test_emby_only_initial_profile_management(){
    Rig t;emby_fixture(t);t.http.fail("plex.tv");
    t.app->start();t.tick();auto edit=[&](const std::string& value){t.key(Key::Ok);t.app->top()->on_text(value);t.key(Key::Green);};
    edit("https://emby.example.com");t.key(Key::Down);edit("Viewer");t.key(Key::Down);edit("pw");for(int i=0;i<3;++i)t.key(Key::Down);t.key(Key::Ok);t.tick();
    auto& c=t.app->context();CHECK(c.emby_auth.valid(),"initial Emby account authenticated");t.key(Key::Ok);t.tick();
    CHECK(t.shows("Profile management")&&t.shows("Emby profiles")&&t.shows("Add Emby user")&&!t.shows("Plex profiles")&&!t.shows("Auto-match"),"Emby-only setup offers profile creation and administration without Plex");
    t.key(Key::Down);t.key(Key::Ok);t.tick();CHECK(t.shows("Add Emby user"),"add second authenticated account during initial setup");
    t.http.on("POST","/emby/Users/AuthenticateByName",200,R"({"ServerId":"emby-srv","User":{"Id":"guest","Name":"Guest","Policy":{"IsAdministrator":false}},"AccessToken":"guest-token"})");
    t.http.on("GET","/emby/Users/guest",200,R"({"Id":"guest","Name":"Guest","Policy":{"IsAdministrator":false}})");
    edit("https://emby.example.com");t.key(Key::Down);edit("Guest");t.key(Key::Down);edit("pw2");for(int i=0;i<3;++i)t.key(Key::Down);t.key(Key::Ok);t.tick();t.tick();
    CHECK(c.emby_profiles.entries.size()==2&&t.shows("Guest")&&t.shows("Profile management"),"Emby profile list includes separately authenticated users");
    const auto first=c.emby_profiles.entries.front().key(),guest=c.emby_profiles.entries.back().key();
    // Hide the guest before saving; the first account remains the only administrator.
    t.frame();t.app->on_pointer_click(1365,488);t.tick();t.key(Key::Green);t.tick();
    CHECK(app::load_settings(t.storage).admin_profile==first&&c.emby_profiles.find(guest)&&!c.emby_profiles.find(guest)->standalone&&t.shows("Who's watching?")&&!t.shows("Guest"),"hidden Emby user retained for later restoration but not selectable");
    t.key(Key::Ok);for(int i=0;i<5;++i)t.tick();CHECK(c.settings_admin()&&!c.server&&c.emby_auth.user_id=="emby-user","first Emby account defaults to device admin");
    c.nav.push(std::make_unique<screens::ProfileMatchScreen>(c,false));t.tick();t.frame();
    CHECK(t.shows("Guest")&&!t.shows("Plex profiles"),"Emby-only management includes hidden users");
    t.app->on_pointer_click(1482,488);t.tick(); // second Admin checkbox, automatically restores visibility
    t.frame();t.app->on_pointer_click(1365,380);t.tick(); // hide former admin
    t.key(Key::Green);t.tick();
    CHECK(t.shows("Who's watching?")&&t.shows("Guest")&&!t.shows("Viewer")&&app::load_settings(t.storage).admin_profile==guest,"standalone Emby admin handoff keeps exactly one visible administrator");
    t.key(Key::Ok);for(int i=0;i<5;++i)t.tick();CHECK(c.settings_admin()&&!c.emby_auth.admin&&c.emby_auth.user_id=="guest"&&!c.server,"Emby user can administer this app without server-admin permissions or Plex");
    CHECK(t.http.count("/home/users")==0,"Emby-only management never enumerates Plex profiles");
}

void test_app_information_and_reset(){
    Rig t;t.sign_in();auto& c=t.app->context();
    c.auth.profile_admin=true;c.save_auth();c.activate_profile_settings();
    emby::Session em{"https://emby.example.com/emby","emby-srv","Emby","u1","Viewer","emby-token",true};
    c.emby_profiles.put(em,true);c.emby_profiles.links[emby::plex_profile_key(c.auth,c.auth.profile_uuid)]=em.scope().key();c.emby_profiles.save(t.storage);
    c.emby_auth=em;c.providers.connect(emby::connection(t.http,c.identity,em));
    c.settings.home_rows=3;c.settings.live_quality=4;c.settings.ask_profile_at_launch=true;c.settings.emby_allow_insecure=true;c.save_settings();
    for(auto name:{"preferred-versions.json","channel-favorites.json","library-preferences.json","last-live-channel.json","glasshouse-home.json","party-relay"})t.storage.write(name,"old data");
    const auto disk=std::filesystem::temp_directory_path()/("webzy-reset-cache-"+app::random_client_id());
    c.images.configure_disk(disk.string());t.http.on("GET","reset-test-image",200,"IMG");
    c.images.get("http://x/reset-test-image");t.tick();
    CHECK(c.images.disk_usage().files==1&&c.images.disk_usage().bytes==3&&c.images.texture_count()>0,"app cache stats reflect persistent and resident artwork");
    c.nav.push(std::make_unique<screens::SettingsScreen>(c));t.tick();
    CHECK(t.shows("App information"),"administrator sees App information tab");
    t.key(Key::Left);for(int i=0;i<7;++i)t.key(Key::Down);t.key(Key::Right);
    CHECK(t.shows("Reset app")&&t.shows("Version")&&t.shows("Artwork cache")&&t.shows("Plex + Emby"),"information panel shows stats and connected providers");
    t.key(Key::Ok);CHECK(t.shows("Reset Webzy?"),"reset requires confirmation");t.key(Key::Ok);
    CHECK(c.auth.token.size()>0&&c.emby_profiles.entries.size()==1&&t.storage.read("profile-settings.json"),"default Cancel keeps all accounts and preferences");
    c.images.get("http://x/reset-test-image-2");
    const auto device=c.identity.client_id;
    t.key(Key::Ok);t.key(Key::Right);t.key(Key::Ok);for(int i=0;i<5;++i)t.tick();
    CHECK(dynamic_cast<screens::LoginScreen*>(t.app->top())&&c.auth.token.empty()&&c.auth.account_token.empty()&&c.emby_profiles.entries.empty()&&!c.emby_auth.valid()&&!c.catalog()&&!c.catalog(provider::Kind::Emby),"reset returns to fresh sign-in and clears all provider sessions");
    CHECK(c.settings.home_rows==1&&c.settings.live_quality==-1&&!c.settings.ask_profile_at_launch&&!c.settings.emby_allow_insecure&&c.settings_profile.empty()&&c.settings.admin_profile.empty()&&c.settings.profile_setup_mode==0,"reset restores profile and device settings defaults");
    CHECK(app::load_auth(t.storage).token.empty()&&app::load_auth(t.storage).client_id==device,"only installation identity remains in auth state");
    bool removed=true;for(auto name:{"emby-auth.json","settings.json","profile-settings.json","preferred-versions.json","channel-favorites.json","library-preferences.json","last-live-channel.json","glasshouse-home.json","party-relay"})removed=removed&&!t.storage.read(name);
    CHECK(removed&&!std::filesystem::exists(disk)&&c.images.disk_usage().files==0&&c.images.texture_count()==0,"reset removes persistent settings and both artwork caches");
    t.app.reset();t.app=std::make_unique<app::App>(t.exec,t.http,t.r,t.storage,t.player,plex::ClientIdentity{});t.app->start();t.tick();
    CHECK(dynamic_cast<screens::LoginScreen*>(t.app->top())&&!t.app->context().catalog(),"restart after reset cannot restore old accounts");
    Rig guest;guest.sign_in();auto& g=guest.app->context();g.auth.profile_admin=true;g.settings.admin_profile=g.plex_settings_profile("another-profile");g.save_auth();
    g.nav.push(std::make_unique<screens::SettingsScreen>(g));guest.tick();
    CHECK(!guest.shows("App information")&&!guest.shows("Integrations"),"non-admin cannot see App information or Integrations");
    g.reset_app_requested=true;guest.tick();CHECK(!g.auth.token.empty()&&g.server,"non-admin reset request is rejected");
    std::filesystem::remove_all(disk);
}
void test_reset_waits_for_artwork(){
    struct SlowImageHttp:FakeHttp{
        std::atomic_bool entered=false,release=false;
        net::HttpResponse send(const net::HttpRequest& req)override{
            if(req.url.find("slow-reset-image")!=std::string::npos){entered=true;while(!release.load())std::this_thread::sleep_for(std::chrono::milliseconds(1));return {200,"IMG",{}};}
            return FakeHttp::send(req);
        }
    } http;
    NullRenderer r;app::MemoryStorage storage;FrameEngine player{0};util::Executor exec(1);
    app::App a(exec,http,r,storage,player,plex::ClientIdentity{});auto& c=a.context();
    auto dir=std::filesystem::temp_directory_path()/("webzy-reset-pending-"+app::random_client_id());
    c.images.configure_disk(dir.string());c.images.get("http://x/slow-reset-image");
    for(int i=0;i<1000&&!http.entered;++i)std::this_thread::sleep_for(std::chrono::milliseconds(1));
    CHECK(http.entered.load(),"artwork worker entered before reset");
    c.reset_app_requested=true;a.tick(0);a.tick(0);a.draw();
    CHECK(r.has("Resetting Webzy…")&&!a.top(),"reset waits without displaying old screens while artwork worker runs");
    http.release=true;
    for(int i=0;i<1000&&!a.top();++i){a.tick(0);std::this_thread::sleep_for(std::chrono::milliseconds(1));}
    CHECK(dynamic_cast<screens::LoginScreen*>(a.top())&&!std::filesystem::exists(dir)&&c.images.entry_count()==0,"late artwork write is removed before setup reopens");
    exec.stop();std::filesystem::remove_all(dir);
}
void test_file_storage_reset(){
    auto root=std::filesystem::temp_directory_path()/("webzy-reset-files-"+app::random_client_id());
    app::FileStorage storage(root.string());
    for(auto name:{"auth.json","emby-auth.json","settings.json","profile-settings.json","playback-bookmarks.json","library-preferences.json","preferred-versions.json","channel-favorites.json","last-live-channel.json","glasshouse-home.json","glasshouse-status.json","glasshouse-command.json","party-relay","auth.json.tmp","glasshouse-command.json.reading"})storage.write(name,"test");
    storage.write("unrelated.txt","old");
    CHECK(storage.write("unrelated.txt","keep")&&storage.read("unrelated.txt")=="keep","file storage atomically replaces an existing preference");
    CHECK(storage.reset_app_data()&&!storage.read("auth.json")&&!storage.read("emby-auth.json")&&!storage.read("profile-settings.json")&&!storage.read("playback-bookmarks.json")&&!storage.read("auth.json.tmp")&&!storage.read("glasshouse-command.json.reading")&&storage.read("unrelated.txt")=="keep","file reset removes known app files and temporary credentials without touching unrelated files");
    std::filesystem::remove_all(root);
}

void test_internal_containers() {
    using namespace platform::internal;
    std::vector<FixturePacket> packets{{{1}, 20, 1}, {{2}, 10, 2}, {{3}, 20, 2}, {{4}, 0, 1}};
    sort_fixture_packets(packets);
    CHECK(packets[0].bytes == std::vector<unsigned char>{4} &&
          packets[1].bytes == std::vector<unsigned char>{2} &&
          packets[2].bytes == std::vector<unsigned char>{1} &&
          packets[3].bytes == std::vector<unsigned char>{3} &&
          packets[2].es == 1 && packets[3].es == 2,
          "fixture presentation sort preserves equal timestamp order and stream identity");
    packets.clear();
    sort_fixture_packets(packets);
    CHECK(packets.empty(), "empty fixture sort is safe");
    TextCache cache;
    CHECK(evict_text_cache(cache).empty(), "empty text cache eviction is safe");
    // Opaque stand-in handles are compared but never dereferenced or sent to SDL.
    int handles[5]{};
    for (int i = 0; i < 5; ++i)
        cache.emplace(std::to_string(i), TextTex{reinterpret_cast<SDL_Texture*>(&handles[i]), 10, 20,
                                                static_cast<std::uint64_t>(i == 3 ? 2 : i)});
    const auto retired = evict_text_cache(cache);
    CHECK(retired.size() == 4 && cache.size() == 1 && cache.contains("4") &&
          cache.at("4").w == 10 && cache.at("4").h == 20,
          "text cache retains newest entries and evicts median ties");
    for (int i = 0; i < 4; ++i)
        CHECK(std::count(retired.begin(), retired.end(), reinterpret_cast<SDL_Texture*>(&handles[i])) == 1,
              "each evicted texture handle is returned exactly once");
}

}  // namespace

void run_app_tests() {
    test_playback_bookmarks();
    test_wall_clock();
    test_library_screensaver();
    test_emby_screensaver();
    test_screensaver_settings_menu();
    test_home_rows_dropdown();
    test_server_speed_test_flow();
    test_internal_containers();
    test_app_information_and_reset();
    test_reset_waits_for_artwork();
    test_file_storage_reset();
    test_profile_management_policy();
    test_emby_only_initial_profile_management();
    test_profile_settings_and_launch();
    test_emby_admin_preferences();
    test_emby_keyboard_enter();
    test_emby_authentication();
    test_emby_library();
    test_emby_stream_controls();
    test_emby_standalone_playback_settings();
    test_emby_lifecycle_chapters();
    test_emby_network_recovery();
    test_unified_provider_home_search();
    test_emby_setup_and_connection_policy();
    test_emby_profile_matching();
    test_emby_name_matching();
    test_emby_only_profiles_and_migration();
    test_episode_subtitle_format();
    test_provider_isolation();
    test_threaded_home();
    test_sign_in_and_home();
    test_update_screen();
#ifdef WEBZY_TV_LAUNCHER
    test_launcher_management_screen();
    test_launcher_bridge();
    test_live_service_mode();
#endif
    test_home_discovery();
    test_dynamic_home_shelves();
    test_home_recent_dedup_and_drawer();
    test_home_layout_and_profiles();
    test_desktop_instance();
    test_arr_watchlist_status();
    test_watchlist_filters();
    test_upcoming_calendar();
    test_arr_episode_details();
    test_seerr_requests();
    test_new_detail_shelves();
    test_episode_secondary_shelves();
    test_show_resume_selection();
    test_continue_watching_episode_navigation();
    test_episode_queue_and_autoplay();
    test_cinema_experience();
    test_sleep_timer();
    test_collections_and_playlists();
    test_playlist_management();
    test_collection_playlist_visibility();
    test_plex_skip_markers();
    test_shared_ui_polish();
    test_stop_notice_layout();
    test_plex_server_stop();
    test_network_playback_recovery();
    test_plex_session_lifecycle();
    test_settings_contextual_help();
    test_audio_boost_dropdown();
    test_cloud_home_shelves();
    test_cloud_catalog_and_relay();
    test_discover_filters();
    test_home_drawer_refresh();
    test_repeated_plex_page();
    test_home_partial_focus();
    test_library_page_retry();
    test_discover_sorted_retry();
    test_discover_retry();
    test_discover_pagination();
    test_discover_catalog_genre_pages();
    test_discover_filtered_catalog_isolation();
    test_catalog_local_match();
    test_catalog_guid_fallback();
    test_detail_and_playback();
    test_personal_ratings_history();
    test_continue_removal_refresh();
    test_watch_history_scroll();
    test_watch_history_date_layout();
    test_watch_history_initial_fill();
    test_watch_history_mixed_dates_fixed_viewport();
    test_multipart_playback();
    test_preplay_tracks();
    test_preplay_subtitle_download();
    test_preferred_version_storage();
    test_movie_versions();
    test_episode_versions();
    test_library_paging();
    test_advanced_library_filters();
    test_search();
    test_search_input_boundaries();
    test_unified_keyboard_search();
    test_profiles();
    test_profile_skipped_for_single_user();
    test_pointer();
    test_video_frames_and_resume_guard();
    test_redaction();
    test_pending_provider_changes();
    test_failed_settings_and_bookmarks();
    test_settings_and_quality();
    test_software_transcode();
    test_advanced_playback_statistics();
    test_player_menu();
    test_bitmap_platform_policy();
    test_saved_tracks_and_subtitle_timing();
    test_external_subtitle_initial_reporting();
    test_dashboard_subtitle_reporting();
    test_subtitle_search_flow();
    test_subtitle_appearance();
    test_seek_preview();
    test_chapters_and_thumbnails();
    test_live_tv_visibility();
    test_live_tv_flow();
    test_guide_filters_and_favorite_order();
    test_watched_flow();
    test_offline_plex_restart();
    test_expired_token_and_signout();
    test_image_cache_eviction();
    std::printf("app flow tests done\n");
}
