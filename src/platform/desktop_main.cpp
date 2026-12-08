#ifdef WEBZY_HAVE_OWP_SOCKET
#include "net/socket_transport.h"
#include "owp/relay_list.h"
#endif
// Shared Webzy SDL entry point: desktop and webOS 25. GPL-3.0-or-later.
#include "webzy_build_id.h"
#include <SDL.h>
#include <SDL_image.h>
#include <SDL_ttf.h>

#include <cstdio>
#include <exception>
#include <stdexcept>
#include <cstdlib>
#include <cerrno>
#include <cstring>
#include <memory>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include "platform/portable.h"
#ifdef WEBZY_WEBOS
#include "platform/webos_input.h"
#endif
#include "platform/desktop_instance.h"
#ifdef WEBZY_WINDOWS_UPDATER
#include "platform/windows_update.h"
#include "platform/windows_update_process.h"
#endif
#ifdef WEBZY_DESKTOP_UPDATER
#include "platform/desktop_update.h"
#endif
#ifdef WEBZY_WEBOS
#include "platform/webos/native_diagnostics.h"
#include "platform/webos/private_config.h"
#include "platform/webos/app_identity.h"
#include "platform/webos/update_install.h"
#include "platform/webos/tv_power.h"
#if !defined(WEBZY_HAVE_DEMUX)
#error "webOS requires the native FFmpeg playback backend"
#endif
#include "platform/webos/starfish_engine.h"
#include "platform/webos/install_check.h"
#endif

#include "app/app.h"
#include "app/storage.h"
#include "net/curl_http.h"
#include "platform/sdl_renderer.h"
#include "ui/widgets.h"
#include "ui/brand_icon.h"
#include "util/log.h"
#ifndef WEBZY_WEBOS
#if !defined(WEBZY_HAVE_MPV)
#error "Desktop requires libmpv"
#endif
#include "platform/mpv_engine.h"
#endif

namespace {

#ifndef WEBZY_WEBOS
ui::Key map_key(SDL_Keycode k) {
    switch (k) {
        case SDLK_LEFT: return ui::Key::Left;
        case SDLK_RIGHT: return ui::Key::Right;
        case SDLK_UP: return ui::Key::Up;
        case SDLK_DOWN: return ui::Key::Down;
        case SDLK_RETURN: case SDLK_KP_ENTER: return ui::Key::Ok;
        case SDLK_ESCAPE: case SDLK_BACKSPACE: return ui::Key::Back;
        case SDLK_SPACE: case SDLK_p: return ui::Key::PlayPause;
        case SDLK_COMMA: return ui::Key::Rewind;
        case SDLK_PERIOD: return ui::Key::Forward;
        case SDLK_F1: return ui::Key::Red;
        case SDLK_i: case SDLK_F2: return ui::Key::Green;
        case SDLK_o: case SDLK_F3: return ui::Key::Yellow;
        case SDLK_w: case SDLK_F4: return ui::Key::Blue;
        case SDLK_g: return ui::Key::Guide;
        case SDLK_l: return ui::Key::LastChannel;
        case SDLK_0: case SDLK_KP_0: return ui::Key::Digit0;
        case SDLK_1: case SDLK_KP_1: return ui::Key::Digit1;
        case SDLK_2: case SDLK_KP_2: return ui::Key::Digit2;
        case SDLK_3: case SDLK_KP_3: return ui::Key::Digit3;
        case SDLK_4: case SDLK_KP_4: return ui::Key::Digit4;
        case SDLK_5: case SDLK_KP_5: return ui::Key::Digit5;
        case SDLK_6: case SDLK_KP_6: return ui::Key::Digit6;
        case SDLK_7: case SDLK_KP_7: return ui::Key::Digit7;
        case SDLK_8: case SDLK_KP_8: return ui::Key::Digit8;
        case SDLK_9: case SDLK_KP_9: return ui::Key::Digit9;
        default: return ui::Key::None;
    }
}

#endif
}  // namespace

int main(int argc,char** argv) {
#ifdef _WIN32
    SDL_SetMainReady();
#endif
    if(argc==2&&std::string_view(argv[1])=="--version"){std::puts("WEBZY_BUILD_VERSION=" WEBZY_BUILD_VERSION);std::puts("WEBZY_BUILD_ID=" WEBZY_BUILD_ID ";");return 0;}
    if(argc==3&&std::string_view(argv[1])=="--verify-update-version")return std::string_view(argv[2])==WEBZY_BUILD_ID&&plex::ClientIdentity{}.version==WEBZY_BUILD_VERSION?0:1;
#ifdef WEBZY_WEBOS
    if(const char* fixture=std::getenv("WEBZY_INSTALL_CHECK")) {
        const std::string version=WEBZY_BUILD_VERSION;
        std::puts("WEBZY_BUILD_VERSION=" WEBZY_BUILD_VERSION);
        std::puts("WEBZY_BUILD_ID=" WEBZY_BUILD_ID ";");
        if(version!=plex::ClientIdentity{}.version){std::puts("[FAIL] Binary and Plex client versions disagree");return 1;}
        const char* expected=std::getenv("WEBZY_INSTALL_EXPECT_VERSION");
        if(expected&&version!=expected){std::fprintf(stderr,"[FAIL] Installed binary version %s; expected %s\n",version.c_str(),expected);return 1;}
        std::printf("[PASS] Installed executable version %s / %zu-bit runtime\n",version.c_str(),sizeof(void*)*8);
        std::puts("[PASS] Native playback backend compiled (Starfish + FFmpeg)");
        return platform::webos::install_check(fixture);
    }
#endif
#ifdef WEBZY_WINDOWS_UPDATER
    platform::windows_update::Handle update_ready;
    if(argc==3&&std::string_view(argv[1])=="--windows-update-started"){
        update_ready.value=platform::windows_update::parse_handle(argv[2]);
        if(!update_ready.value)return 1;
    }
#endif
    std::string restart_path;
    std::string update_target;
    std::string config_dir = app::FileStorage::default_dir();
#ifndef WEBZY_WEBOS
    platform::DesktopInstance instance;
    auto instance_result=instance.start(config_dir);
    if(instance_result==platform::DesktopInstance::Result::Activated)return 0;
    if(instance_result!=platform::DesktopInstance::Result::Owner){std::fprintf(stderr,"Webzy: could not establish single-instance ownership\n");return 2;}
#endif
    std::string log_path = config_dir + "/webzy.log";
#ifdef _WIN32
    // Only the staged public CA bundle is trusted by default; no TLS bypass.
    if(!std::getenv("SSL_CERT_FILE")){
        char* base=SDL_GetBasePath();auto ca=std::filesystem::path(base?base:".")/"ca-bundle.crt";SDL_free(base);
        if(!std::filesystem::is_regular_file(ca)||platform::env_set("SSL_CERT_FILE",ca.string().c_str(),true)!=0){std::fprintf(stderr,"Webzy: missing CA bundle\n");return 2;}
    }
#endif

#ifdef WEBZY_WEBOS
    std::string assets;
    // SAM can launch with an arbitrary working directory. Resolve installed assets from the ELF.
    std::error_code ec;
    auto exe = std::filesystem::read_symlink("/proc/self/exe", ec);
    if(ec) { char* base=SDL_GetBasePath(); assets=base?base:"."; SDL_free(base); }
    else assets=exe.parent_path().string();
    const auto tv_app_id=platform::webos::current_app_id;
    const std::filesystem::path config_base="/media/developer/temp";
    const char* override_config=std::getenv("WEBZY_CONFIG_DIR");
    const bool custom_config=override_config&&*override_config;
    config_dir=custom_config?override_config:platform::webos::config_path(config_base).string();
    const auto run_dir="/tmp/"+std::string(tv_app_id);
    log_path = run_dir+"/webzy.log";
    if (const char* path = std::getenv("WEBZY_LOG"); path && *path) log_path = path;
    util::log_init(log_path);
    WLOG_I("TV startup: entered current-ID native process; version=%s build=%s uid=%lu",WEBZY_BUILD_VERSION,WEBZY_BUILD_ID,static_cast<unsigned long>(geteuid()));
    platform::env_set("SDL_WEBOS_ACCESS_POLICY_KEYS_BACK", "true", 1);
    SDL_SetHint(SDL_HINT_RENDER_DRIVER, "opengles2");
    // Both HTTPS and WSS use this packaged public CA bundle; never disable verification.
    const auto ca = assets + "/ca-bundle.crt";
    std::error_code ca_error;
    if (std::filesystem::is_regular_file(ca,ca_error)) platform::env_set("SSL_CERT_FILE", ca.c_str(), 1);
    bool config_permissions_repaired=false;
    if(!platform::webos::prepare_config(config_dir,&config_permissions_repaired)){
        const int error=errno;
        WLOG_E("TV startup: configuration directory unavailable or not private: %s (errno=%d: %s)",config_dir.c_str(),error,std::strerror(error));return 2;
    }
    if(config_permissions_repaired)WLOG_I("TV startup: restored owner-only configuration permissions");
    WLOG_I("TV startup: private configuration ready");
#endif
    {
#ifndef WEBZY_WEBOS
        util::log_init(log_path);
#endif
        const char* lvl = std::getenv("WEBZY_LOG_LEVEL");
        if (lvl && std::string(lvl) == "debug") util::log_set_level(util::LogLevel::Debug);
        WLOG_I("Webzy starting; log file %s", log_path.c_str());
#ifdef WEBZY_WEBOS
        WLOG_I("TV app identity: %s; private configuration: %s",std::string(tv_app_id).c_str(),config_dir.c_str());
#endif
    }
    std::string font = platform::SdlRenderer::find_font();
#ifdef WEBZY_WEBOS
    std::error_code font_error;
    if (std::filesystem::is_regular_file(assets + "/appfont.ttf",font_error)) font = assets + "/appfont.ttf";
#endif
    if (font.empty()) {
        WLOG_E("No font found. Install a supported font or set WEBZY_FONT to a local font file");
        return 2;
    }
    platform::env_set("WEBZY_SUBTITLE_FONT", font.c_str(), 0);
#ifdef WEBZY_WEBOS
    platform::env_set("WEBZY_ASS_LIBRARY", (assets + "/lib/libass-plx.so.0").c_str(), 1);
#endif
#ifdef WEBZY_WEBOS
    WLOG_I("TV startup: SDL video initialization begin");
#endif
    if (SDL_Init(SDL_INIT_VIDEO) != 0) { WLOG_E("SDL_Init: %s", SDL_GetError()); return 3; }
    if (TTF_Init() != 0) { WLOG_E("TTF_Init: %s", TTF_GetError()); return 3; }
    const int images = IMG_Init(IMG_INIT_JPG | IMG_INIT_PNG);
    WLOG_I("SDL video driver: %s; image codecs: %d", SDL_GetCurrentVideoDriver(), images);
#ifdef WEBZY_WEBOS
    if ((images & (IMG_INIT_JPG | IMG_INIT_PNG)) != (IMG_INIT_JPG | IMG_INIT_PNG)) {
        WLOG_E("JPEG/PNG initialization failed: %s", IMG_GetError()); return 3;
    }
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE, 8);
    WLOG_I("TV startup: SDL window creation begin");
    SDL_Window* win = SDL_CreateWindow("Webzy", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                       1920, 1080, SDL_WINDOW_OPENGL | SDL_WINDOW_FULLSCREEN);
#else

    SDL_SetHint("SDL_VIDEO_X11_WMCLASS", "webzy");
    SDL_SetHint("SDL_VIDEO_WAYLAND_WMCLASS", "webzy");
    app::FileStorage initial_settings(config_dir);
    const char* fullscreen_env = std::getenv("WEBZY_FULLSCREEN");
    const bool fullscreen = fullscreen_env ? std::string(fullscreen_env) == "1"
                                          : app::load_settings(initial_settings).desktop_fullscreen;
    SDL_Window* win = SDL_CreateWindow("Webzy", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 1600, 900,
                                       SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI | (fullscreen ? static_cast<Uint32>(SDL_WINDOW_FULLSCREEN_DESKTOP) : 0u));
#endif
    if (!win) { WLOG_E("SDL_CreateWindow: %s", SDL_GetError()); return 4; }
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "1");
    char* icon_base = SDL_GetBasePath();
    if (icon_base) {
        const auto icon_path = std::filesystem::path(icon_base) / "largeIcon.png";
        if (auto* icon = IMG_Load(icon_path.string().c_str())) { SDL_SetWindowIcon(win, icon); SDL_FreeSurface(icon); }
        SDL_free(icon_base);
    }
#ifdef WEBZY_WEBOS
    WLOG_I("TV startup: SDL renderer creation begin");
#endif
    SDL_Renderer* sdl = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
#ifndef WEBZY_WEBOS
    if (!sdl) sdl = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
#endif
    if (!sdl) { WLOG_E("SDL_CreateRenderer: %s", SDL_GetError()); return 5; }
    SDL_RendererInfo info{};
    if(SDL_GetRendererInfo(sdl,&info)==0) WLOG_I("renderer: %s flags=%u", info.name, info.flags);
    if(SDL_RenderSetLogicalSize(sdl, ui::kScreenW, ui::kScreenH)!=0){ WLOG_E("logical size: %s",SDL_GetError()); return 5; }
    int drawable_w=0,drawable_h=0; SDL_GetRendererOutputSize(sdl,&drawable_w,&drawable_h);
    WLOG_I("UI drawable %dx%d; logical %dx%d",drawable_w,drawable_h,ui::kScreenW,ui::kScreenH);
    // SDL renderer scales mouse events to its logical coordinate space.

    int rc = 0;
#ifdef WEBZY_WEBOS
    std::ifstream probe_file(run_dir+"/probe-request");
    std::string probe_name;
    if (std::getline(probe_file, probe_name) && !probe_name.empty()) {
        probe_file.close();
        // The root-owned request lives in a sticky directory. Consume it by
        // truncating rather than unlinking, which an app UID may not do.
        std::ofstream consumed(run_dir+"/probe-request", std::ios::trunc);
        consumed.close();
        if (consumed) {
            const bool matrix = probe_name=="matrix-h264-ac3"||probe_name=="matrix-hevc-eac3"||probe_name=="matrix-h264-aac"||probe_name=="matrix-hevc-dts"||probe_name=="matrix-vp9-ac3"||probe_name=="matrix-av1-ac3"||probe_name=="matrix-h264-opus"||probe_name=="matrix-h264-pcm";
            const bool fallback=probe_name=="fallback-dts"||probe_name=="fallback-truehd"||probe_name=="fallback-flac"||probe_name=="fallback-opus";
            const int probe_rc = fallback ? platform::webos::run_feed_probe(assets + "/" + probe_name + ".mkv", sdl)
                : matrix ? platform::webos::run_feed_probe(assets + "/" + probe_name + ".bin", sdl)
                : probe_name == "starfish-preflight"
                ? platform::webos::run_starfish_preflight()
                : probe_name == "starfish-demux"
                    ? platform::webos::run_feed_probe(assets + "/demux-fixture.mkv", sdl)
                    : probe_name == "starfish-feed"
                    ? platform::webos::run_feed_probe(assets + "/feed-fixture.bin", sdl)
                    : 26; // reject unknown requests; only packaged synthetic fixtures are allowed
            WLOG_I("Native diagnostic finished rc=%d; returning to Webzy UI", probe_rc);
        } else {
            WLOG_W("Cannot consume probe request; skipping diagnostic");
        }
    }
#endif
    try {
        platform::SdlRenderer renderer(sdl, font);
        // Present the branded first frame before synchronous backend initialization.
        const int startup_logo=renderer.create_texture(ui::brand_icon,sizeof(ui::brand_icon));
        ui::draw_startup(renderer,startup_logo,"Starting Webzy...");
        renderer.present();
#ifdef WEBZY_WEBOS
        WLOG_I("TV startup: first UI frame presented");
#endif
        if(startup_logo)renderer.destroy_texture(startup_logo);
        app::FileStorage storage(config_dir);
        net::CurlHttp http;
#ifdef WEBZY_WEBOS
        platform::webos::StarfishEngine player;
        WLOG_I("Playback engine: native Starfish + FFmpeg");
#else
        platform::MpvPlaybackEngine mpv;
        if (!mpv.ok()) throw std::runtime_error("Unable to initialize libmpv playback engine");
        webzy::IPlaybackEngine& player = mpv;
        WLOG_I("Playback engine: libmpv");
#endif
        util::Executor exec(6);
        plex::ClientIdentity id;
#ifdef WEBZY_WEBOS
        id.platform = "webOS"; id.device_name = "Webzy (LG TV)";
#elif defined(_WIN32)
        id.platform = "Windows"; id.device_name = "Webzy (Windows)";
#else
        id.platform = "Linux"; id.device_name = "Webzy (desktop)";
#endif
        {
            app::App application(exec, http, renderer, storage, player, id);
            application.context().lan_discovery=plex::discover_lan;
            application.context().emby_discovery=emby::discover_lan;
            application.context().build_id=WEBZY_BUILD_ID;
            application.context().images.configure_disk(config_dir+"/artwork-cache",4);
            application.context().update_repository=std::string(app::kUpdateRepository);
#ifdef WEBZY_WEBOS
            application.context().launcher_bridge=true;
            std::error_code marker_error;
            application.context().live_service_enabled=std::filesystem::is_regular_file(assets+"/live-service.enabled",marker_error);
            application.context().launcher_pid=static_cast<int>(platform::process_id());
            application.context().install_update=platform::webos::install_update;
            application.context().request_tv_power_off=platform::webos::request_power_off;
#else
#ifdef _WIN32
            application.context().update_platform="windows-x86_64";
#ifdef WEBZY_WINDOWS_UPDATER
            if(platform::windows_update::managed_install())application.context().install_update=platform::windows_update::install_update;
#endif
#else
            application.context().update_platform="linux-x86_64";
#endif
#ifdef WEBZY_DESKTOP_UPDATER
            update_target=platform::desktop::update_target();
            application.context().install_update=platform::desktop::install_update;
#endif
#endif
#ifdef WEBZY_HAVE_OWP_SOCKET
            application.context().party_transport=[] { return std::make_unique<net::SocketTransport>(); };
            application.context().emby_remote_transport=[] { return std::make_unique<net::SocketTransport>(); };
            auto& ctx=application.context();
            if(const char* url=std::getenv("WEBZY_PARTY_RELAY"))ctx.default_party_relay=url;
#ifdef WEBZY_WEBOS
            else {std::ifstream relay(assets+"/relay.txt");std::getline(relay,ctx.default_party_relay);}
#endif
            if(!ctx.default_party_relay.empty()&&!owp::valid_relay_url(ctx.default_party_relay))ctx.default_party_relay.clear();
            ctx.party_relay=ctx.settings.relay_configured?ctx.settings.relay_url:ctx.default_party_relay;
#ifndef WEBZY_WEBOS
            if(!ctx.settings.relay_configured&&!std::getenv("WEBZY_PARTY_RELAY")){std::ifstream relay(config_dir+"/party-relay");std::getline(relay,ctx.party_relay);}
#endif
            if(!application.context().party_relay.empty()&&!owp::valid_relay_url(application.context().party_relay)){
                WLOG_W("Invalid Watch Together relay; disabled");application.context().party_relay.clear();
            }
#endif
#ifndef WEBZY_WEBOS
#ifdef WEBZY_HAVE_MPV
            if (mpv.ok()) {
                mpv.set_hwdec(application.context().settings.desktop_hwdec);
                application.context().set_desktop_hwdec = [&mpv](bool enabled){mpv.set_hwdec(enabled);};
            }
#endif
            application.context().desktop_fullscreen_active = (SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN) != 0;
            application.context().set_desktop_fullscreen = [win](bool enabled) {
                if (SDL_SetWindowFullscreen(win, enabled ? static_cast<Uint32>(SDL_WINDOW_FULLSCREEN_DESKTOP) : 0u) != 0) {
                    WLOG_W("Cannot change fullscreen: %s", SDL_GetError());
                    return false;
                }
                return true;
            };
#endif
#ifdef WEBZY_WEBOS
            WLOG_I("TV startup: application initialization begin");
#endif
            application.start();
#ifdef WEBZY_WEBOS
            WLOG_I("TV startup: application initialized");
#endif
#ifndef WEBZY_WEBOS
            SDL_StopTextInput();
#endif
            Uint32 last = SDL_GetTicks();
            bool running = true;
#ifdef WEBZY_WEBOS
            const char* layout_env = std::getenv("WEBZY_KEY_LAYOUT");
            const auto layout = layout_env && std::string(layout_env)=="stock" ? platform::KeyLayout::Stock : platform::KeyLayout::Lg;
            WLOG_I("remote event layout: %s",layout==platform::KeyLayout::Lg?"LG":"stock");
#endif
            const char* run_secs = std::getenv("WEBZY_RUN_SECS");
            const double run_limit = run_secs ? std::atof(run_secs) : 0;
            const Uint32 started = last;
            while (running && !application.wants_quit()) {
#ifndef WEBZY_WEBOS
                if(instance.activation_requested()){SDL_RestoreWindow(win);SDL_ShowWindow(win);SDL_RaiseWindow(win);}
                const bool text_input=application.top()&&application.top()->wants_text_input();
                if(text_input&&!SDL_IsTextInputActive())SDL_StartTextInput();
                if(!text_input&&SDL_IsTextInputActive())SDL_StopTextInput();
#endif
                SDL_Event e;
                while (SDL_PollEvent(&e)) {
                    if (e.type == SDL_QUIT || e.type == SDL_APP_TERMINATING) { WLOG_I("SDL termination received"); running = false; }
                    else if(e.type==SDL_APP_WILLENTERBACKGROUND || e.type==SDL_APP_DIDENTERBACKGROUND) { application.cancel_input(); WLOG_I("SDL application backgrounded"); }
                    else if(e.type==SDL_WINDOWEVENT && e.window.event==SDL_WINDOWEVENT_FOCUS_LOST) application.cancel_input();
                    else if(e.type==SDL_APP_DIDENTERFOREGROUND) WLOG_I("SDL application foregrounded");
                    else if (e.type == SDL_MOUSEMOTION) application.on_pointer_move(e.motion.x, e.motion.y);
                    else if (e.type == SDL_MOUSEBUTTONDOWN) {
                        if (e.button.button == SDL_BUTTON_LEFT) application.on_pointer_click(e.button.x, e.button.y);
                        else if (e.button.button == SDL_BUTTON_RIGHT || e.button.button == SDL_BUTTON_X1) application.on_key(ui::Key::Back);
                    }
                    else if (e.type == SDL_MOUSEWHEEL) { if (e.wheel.y != 0) application.on_scroll(e.wheel.y > 0 ? 1 : -1); }
#ifndef WEBZY_WEBOS
                    else if(e.type==SDL_TEXTINPUT && application.top()&&application.top()->wants_text_input())application.top()->on_text(e.text.text);
#endif
                    else if (e.type == SDL_KEYDOWN || e.type == SDL_KEYUP) {
#ifdef WEBZY_WEBOS
                        const auto remote = platform::decode_remote_key(&e,sizeof e,layout);
                        WLOG_D("remote scancode=%u sym=%u repeat=%d",remote.scancode,remote.sym,remote.repeat);
                        if(remote.exit) running=false;
                        else if(remote.key!=ui::Key::None) { if(remote.released) application.on_key_up(remote.key); else application.on_key_down(remote.key,remote.repeat); }
#else
                        if(application.top()&&application.top()->wants_text_input()){
                            const auto sym=e.key.keysym.sym;
                            if(e.type==SDL_KEYDOWN&&sym==SDLK_BACKSPACE){application.top()->on_text("\b");continue;}
                            if(e.type==SDL_KEYDOWN&&sym==SDLK_a&&(e.key.keysym.mod&KMOD_CTRL)){application.top()->on_text("\x01");continue;}
                            if(e.type==SDL_KEYDOWN&&sym==SDLK_v&&(e.key.keysym.mod&KMOD_CTRL)){
                                if(char* clip=SDL_GetClipboardText()){application.top()->on_text(clip);SDL_free(clip);}continue;
                            }
                            if(e.type==SDL_KEYDOWN&&(sym==SDLK_RETURN||sym==SDLK_KP_ENTER)){application.on_text_enter(e.key.repeat != 0);continue;}
                            if(sym>=32&&sym<127)continue;
                        }
                        const ui::Key k = map_key(e.key.keysym.sym);
                        if (k != ui::Key::None) { if(e.type==SDL_KEYUP) application.on_key_up(k); else application.on_key_down(k,e.key.repeat != 0); }
#endif
                    }
                }
                const Uint32 now = SDL_GetTicks();
                application.tick(static_cast<int>(now - last));
                last = now;
                application.draw();
#ifdef WEBZY_WINDOWS_UPDATER
                if(update_ready.value){
                    if(!SetEvent(update_ready.value))return 8;
                    CloseHandle(update_ready.value);update_ready.value=nullptr;
                }
#endif
                if(run_limit>0 && (now-started)/1000.0>=run_limit) running=false;
            }
            WLOG_I("normal shutdown (app requested quit: %s)",application.wants_quit()?"yes":"no");
            if(application.context().restart_after_update){
                restart_path=update_target;
            }
            exec.stop();  // quiesce background work before the app and its services are destroyed
        }
    } catch (const std::exception& ex) {
        WLOG_E("fatal: %s", ex.what());
        rc = 6;
    }
    SDL_DestroyRenderer(sdl);
    SDL_DestroyWindow(win);
    IMG_Quit();
    TTF_Quit();
    SDL_Quit();
    if(!restart_path.empty()&&rc==0){
#ifndef _WIN32
        execl(restart_path.c_str(),restart_path.c_str(),static_cast<char*>(nullptr));
#endif
        WLOG_E("Update installed but relaunch failed; reopen Webzy manually");return 7;
    }
    return rc;
}
