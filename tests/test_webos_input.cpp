#include "check.h"
#include "platform/webos_input.h"
#include "platform/webos/private_config.h"
#include "platform/webos/app_identity.h"
#include <fstream>
#include "playback/unavailable_engine.h"
#include <array>
#include <cstring>

void run_webos_input_tests(){
    using platform::KeyLayout; using ui::Key;
    {
        namespace fs=std::filesystem;
        using namespace platform::webos;
        char tmp[]="/tmp/webzy-private-config-XXXXXX";
        if(mkdtemp(tmp)){
            auto base=fs::path(tmp), current=config_path(base);
            CHECK(current.filename()=="io.github.comicox.webzy-config","canonical private storage identity");
            CHECK(prepare_config(current)&&private_config_directory(current),"fresh install creates private configuration");
            {std::ofstream f(current/"auth.json");f<<"existing login fixture";}
            CHECK(prepare_config(current),"existing new configuration accepted");
            std::ifstream read(current/"auth.json");std::string value;std::getline(read,value);CHECK(value=="existing login fixture","existing login unchanged");
            // The failing TV reported a current-owner directory reset to 0777.
            // Recover at every launch without requiring a root repair or reset.
            for(const auto mode:{0777,0755}){
                CHECK(chmod(current.c_str(),mode)==0,"simulate firmware resetting directory permissions");
                bool repaired=false;
                CHECK(prepare_config(current,&repaired)&&repaired&&private_config_directory(current),"existing app-owned directory permissions restored");
                std::ifstream saved(current/"auth.json");std::string login;std::getline(saved,login);
                CHECK(login=="existing login fixture","repair preserves account file");
                repaired=true;
                CHECK(prepare_config(current,&repaired)&&!repaired,"private directory is not changed on restart");
            }
            fs::remove_all(current);
            auto other=base/"other";fs::create_directory(other);chmod(other.c_str(),0755);
            fs::create_directory_symlink(other,current);
            CHECK(!prepare_config(current),"symlink is not accepted as private storage");
            struct stat untouched{};
            CHECK(stat(other.c_str(),&untouched)==0&&(untouched.st_mode&0777)==0755,"symlink target permissions unchanged");
            fs::remove(current);
            {std::ofstream f(current);f<<"not a directory";}
            CHECK(!prepare_config(current),"regular file rejected as configuration directory");
            CHECK(fs::is_regular_file(current),"non-directory is not replaced");
            fs::remove_all(base);
        }else CHECK(false,"temporary private config test directory");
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
