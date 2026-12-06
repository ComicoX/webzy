#include "check.h"
#include "platform/webos_input.h"
#include "platform/webos/config_migration.h"
#include <fstream>
#include "playback/unavailable_engine.h"
#include <array>
#include <cstring>

void run_webos_input_tests(){
    using platform::KeyLayout; using ui::Key;
    {
        namespace fs=std::filesystem;
        using namespace platform::webos;
        CHECK(app_id_for_directory("/media/developer/apps/usr/palm/applications/dev.webzy.app")==legacy_app_id,"legacy native identity is not spoofed");
        CHECK(app_id_for_directory("/media/developer/apps/usr/palm/applications/io.github.comicox.webzy")==current_app_id,"new native identity");
        char tmp[]="/tmp/webzy-config-migration-XXXXXX";
        if(mkdtemp(tmp)){
            auto base=fs::path(tmp), old=config_path(base,legacy_app_id), current=config_path(base,current_app_id);
            auto write_private=[](const fs::path& path,const char* data){std::ofstream f(path);f<<data;f.close();chmod(path.c_str(),0600);};
            CHECK(prepare_config(current,old)==ConfigPreparation::Ready&&private_config_directory(current),"fresh new-ID installation creates its own private directory");
            CHECK(!fs::exists(current/"package-migration-pending"),"fresh installation has no migration popup");
            fs::remove_all(current);
            CHECK(prepare_config(old)==ConfigPreparation::Ready,"legacy config initialization");
            write_private(old/"auth.json","legacy token fixture");write_private(old/"settings.json","settings fixture");
            write_private(old/"launcher-manager-request.json","do not import privileged requests");
            CHECK(prepare_config(current,old)==ConfigPreparation::Imported,"readable private legacy settings imported");
            CHECK(fs::exists(current/"auth.json")&&fs::exists(current/"settings.json")&&fs::exists(old/"auth.json")&&fs::exists(current/"package-migration-pending"),"private settings copied without deleting the old app data");
            CHECK(!fs::exists(current/"launcher-manager-request.json"),"legacy launcher requests are not migrated");
            write_private(current/"auth.json","new token fixture");
            CHECK(prepare_config(current,old)==ConfigPreparation::Ready,"existing new configuration never reimports");
            std::ifstream read(current/"auth.json");std::string value;std::getline(read,value);CHECK(value=="new token fixture","new login is not overwritten");
            fs::remove_all(current);chmod(old.c_str(),0000);
            CHECK(prepare_config(current,old)==ConfigPreparation::LegacyUnavailable&&private_config_directory(current),"inaccessible old data cannot block fresh app launch");
            CHECK(!fs::exists(current/"auth.json")&&fs::exists(current/"package-migration-pending"),"unavailable legacy data falls back without claiming migration");
            chmod(old.c_str(),0700);fs::remove_all(current);
            fs::remove(old/"auth.json");fs::create_symlink(old/"settings.json",old/"auth.json");
            CHECK(prepare_config(current,old)==ConfigPreparation::LegacyUnavailable&&!fs::exists(current/"auth.json"),"symlinked legacy credentials not imported");
            fs::remove_all(current);fs::create_directory_symlink(old,current);
            CHECK(prepare_config(current,old)==ConfigPreparation::Failed,"foreign symlink is not accepted as new app storage");
            fs::remove_all(base);
        }else CHECK(false,"temporary migration test directory");
    }
    std::array<unsigned char,56> ev{};
    auto set=[&](size_t off,uint32_t n){std::memcpy(ev.data()+off,&n,4);};
    auto key=[&](KeyLayout layout,uint32_t scan,uint32_t sym,bool repeat=false){
        ev.fill(0);set(0,0x300);set(layout==KeyLayout::Lg?16:12,repeat?0x101:1);
        set(layout==KeyLayout::Lg?20:16,scan);set(layout==KeyLayout::Lg?24:20,sym);
        return platform::decode_remote_key(ev.data(),ev.size(),layout);
    };
    for(auto layout:{KeyLayout::Stock,KeyLayout::Lg}){
        CHECK(key(layout,80,80|(1u<<30)).key==Key::Left,"remote left");
        CHECK(key(layout,79,79|(1u<<30)).key==Key::Right,"remote right");
        CHECK(key(layout,81,81|(1u<<30)).key==Key::Down,"remote down");
        CHECK(key(layout,82,82|(1u<<30)).key==Key::Up,"remote up");
        CHECK(key(layout,40,13).key==Key::Ok,"remote OK");
        CHECK(key(layout,40,13,true).key==Key::None,"no repeated OK");
        CHECK(key(layout,80,80|(1u<<30),true).key==Key::Left,"direction repeat");
    }
    CHECK(key(KeyLayout::Lg,480,0).key==Key::ChannelUp,"LG channel up");
    CHECK(key(KeyLayout::Lg,481,0).key==Key::ChannelDown,"LG channel down");
    CHECK(key(KeyLayout::Lg,495,0).key==Key::Guide,"LG guide");
    CHECK(key(KeyLayout::Lg,30,'1').key==Key::Digit1&&key(KeyLayout::Lg,39,'0').key==Key::Digit0&&key(KeyLayout::Lg,30,'1',true).key==Key::None,"numeric remote keys are delivered once");
    CHECK(key(KeyLayout::Lg,480,0,true).key==Key::None,"held channel key does not start multiple tunes");
    CHECK(key(KeyLayout::Lg,482,0).key==Key::Back,"LG back");
    CHECK(key(KeyLayout::Lg,486,0).key==Key::Red,"LG red");
    CHECK(key(KeyLayout::Lg,487,0).key==Key::Green,"LG green");
    CHECK(key(KeyLayout::Lg,488,0).key==Key::Yellow,"LG yellow");
    CHECK(key(KeyLayout::Lg,489,0).key==Key::Blue,"LG blue");
    CHECK(key(KeyLayout::Lg,505,0).exit,"LG exit");
    CHECK(!key(KeyLayout::Lg,505,0,true).exit,"LG repeated exit ignored");
    CHECK(key(KeyLayout::Lg,451,0).key==Key::Forward,"LG forward");
    CHECK(key(KeyLayout::Lg,452,0).key==Key::Rewind,"LG rewind");
    CHECK(key(KeyLayout::Lg,261,0).key==Key::PlayPause,"LG play/pause");
    CHECK(key(KeyLayout::Lg,450,0).key==Key::None,"separate play not toggle");
    CHECK(key(KeyLayout::Lg,72,0).key==Key::None,"separate pause not toggle");
    key(KeyLayout::Lg,79,79|(1u<<30));set(0,0x301);set(16,0);
    auto released=platform::decode_remote_key(ev.data(),ev.size(),KeyLayout::Lg);
    CHECK(released.released && released.key==Key::Right && !released.repeat,"LG key-up reaches scrubber");
    key(KeyLayout::Lg,72,0);set(0,0x301);CHECK(platform::decode_remote_key(ev.data(),ev.size(),KeyLayout::Lg).key==Key::None,"release ignored");
    CHECK(platform::decode_remote_key(ev.data(),12,KeyLayout::Lg).key==Key::None,"truncated event ignored");
    webzy::UnavailablePlaybackEngine player;
    CHECK(!player.available()&&!player.load({"https://example.org/movie"}),"TV cannot simulate real playback");
    CHECK(!player.try_play()&&!player.try_seek_ms(123)&&!player.first_frame_shown(),"no false playback readiness");
    player.stop();CHECK(player.state()==webzy::PlaybackState::Idle,"unavailable engine resets");
}
