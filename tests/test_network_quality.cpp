#include "check.h"
#include "fake_http.h"
#include "app/network_quality.h"
#include "plex/plex_server.h"
#include "emby/auth.h"
#include <chrono>
namespace {
net::HttpResponse sample(){
    net::HttpResponse response{206,{}, {}};
    response.content_range="bytes 0-536870911/999999999";
    response.sample_bytes=5242880;response.sample_seconds=5.0;response.sample_stopped=true;
    response.elapsed_seconds=9.0;return response;
}
}
void run_network_quality_tests(){
    FakeHttp http;http.rules.push_back({"GET","/file",sample()});
    auto speed=net::measure_connection(http,"https://server/file",{{"X-Plex-Token","secret"}});
    CHECK(speed.valid()&&speed.mbps>8.38&&speed.mbps<8.39,"server speed uses actual bytes and elapsed time, decimal Mbps");
    CHECK(http.log.size()==1&&!http.log.back().follow_redirects&&http.log.back().https_only&&http.log.back().max_body_bytes==net::speed_sample_bytes&&http.log.back().timeout_ms==20000&&http.log.back().sample_duration_ms==5000&&FakeHttp::header(http.log.back(),"Range")=="bytes=0-536870911","sample bounded and credentials cannot follow redirects");
    CHECK(!net::measure_connection(http,"https://server/file",{},[]{return true;}).valid()&&http.log.size()==1,"cancelled test issues no request");
    auto invalid=sample();invalid.content_range="bytes 1-536870912/999999999";http.rules.push_back({"GET","/file",invalid});
    CHECK(!net::measure_connection(http,"https://server/file",{}).valid(),"reject mismatched range");
    invalid=sample();invalid.status=200;http.rules.push_back({"GET","/file",invalid});
    CHECK(!net::measure_connection(http,"https://server/file",{}).valid(),"reject full response instead of range");
    invalid=sample();invalid.sample_stopped=false;invalid.sample_bytes=1024;http.rules.push_back({"GET","/file",invalid});
    CHECK(!net::measure_connection(http,"https://server/file",{}).valid(),"reject incomplete sample");
    auto fast=sample();fast.sample_bytes=312500000;http.rules.push_back({"GET","/file",fast});
    CHECK(net::measure_connection(http,"https://server/file",{}).mbps==500.0,"500 Mbps sample excludes connection overhead and does not allocate media body");
    fast.sample_stopped=false;fast.sample_bytes=net::speed_sample_bytes;fast.sample_seconds=2.0;http.rules.push_back({"GET","/file",fast});
    CHECK(net::measure_connection(http,"https://server/file",{}).mbps>2000.0,"full byte budget supports multi-gigabit connection estimates");
    auto short_file=sample();short_file.content_range="bytes 0-67108863/67108864";short_file.sample_stopped=false;short_file.sample_bytes=67108864;short_file.sample_seconds=1.0;http.rules.push_back({"GET","/file",short_file});
    CHECK(net::measure_connection(http,"https://server/file",{}).valid(),"valid range shortened at file EOF accepted");
    invalid=sample();invalid.sample_seconds=1;http.rules.push_back({"GET","/file",invalid});
    CHECK(!net::measure_connection(http,"https://server/file",{}).valid(),"premature sample stop rejected");
    invalid=sample();invalid.content_encoding="gzip";http.rules.push_back({"GET","/file",invalid});
    CHECK(!net::measure_connection(http,"https://server/file",{}).valid(),"compressed response is not an original byte range");
    http.fail("/file");CHECK(!net::measure_connection(http,"https://server/file",{}).valid(),"transport failure never displayed as zero speed");
    CHECK(app::quality_for_speed(13)==3&&app::quality_for_speed(5)==5&&app::quality_for_speed(1)==0,"quality recommendation uses headroom and no false safe minimum");
    CHECK(app::quality_for_speed(91.9)==12&&app::quality_for_speed(500)==9&&app::lower_quality(9,100000)==13&&app::lower_quality(8,80000)==10,"4K presets use bandwidth ordering without changing existing IDs");
    CHECK(!app::original_quality_headroom(91.9)&&!app::original_quality_headroom(114.0)&&app::original_quality_headroom(115.0)&&app::original_quality_headroom(500)&&!app::original_quality_headroom(INFINITY),"Original suggested only above 80 Mbps conservative budget");
    CHECK(app::lower_quality(0,120000,500.0)==9&&app::lower_quality(9,120000,500.0)==13,"Original speed recommendation never prevents capped downgrade advice");
    CHECK(app::lower_quality(0,10000)==3&&app::lower_quality(3,10000)==4&&app::lower_quality(0,1000)==0,"suggest only a bitrate below current source or preset");
    app::NetworkAdvisor advisor;
    for(int i=0;i<20;++i)advisor.update(1000,false,true,false,0,30000,{});
    CHECK(!advisor.visible(),"room/startup/ineligible playback never warns");
    for(int i=0;i<20;++i)advisor.update(1000,true,true,true,0,30000,{});
    CHECK(!advisor.visible(),"pause and seeks never warn");
    for(int i=0;i<7;++i)advisor.update(1000,true,true,false,0,30000,{});
    CHECK(!advisor.visible(),"brief buffering ignored");
    advisor.update(1000,true,false,false,0,30000,{});
    for(int i=0;i<8;++i)advisor.update(1000,true,true,false,0,30000,{});
    CHECK(advisor.visible()&&advisor.headline()=="Playback is buffering"&&advisor.detail().find("20 Mbps")!=std::string::npos,"sustained stalls suggest lower quality without asserting measured network fault");
    for(int i=0;i<30;++i)advisor.update(1000,true,true,false,0,30000,{});
    CHECK(!advisor.visible(),"no repeating warning on same stream");
    advisor.reset();for(int i=0;i<5;++i)advisor.update(1000,true,false,false,0,30000,10.0);
    CHECK(advisor.visible()&&advisor.headline().find("10.0 Mbps")!=std::string::npos&&advisor.detail().find("4 Mbps")!=std::string::npos,"recent measured speed suggests lower preset even before buffering");
    advisor.reset();for(int i=0;i<20;++i)advisor.update(1000,true,true,false,7,30000,1.0);
    CHECK(!advisor.visible(),"lowest quality does not suggest lowering further");
    FakeHttp ph;plex::ClientIdentity id;id.client_id="tester";
    ph.on("GET","/library/sections",200,R"({"MediaContainer":{"Directory":[{"key":"1","type":"movie","title":"Movies"}]}})");
    ph.on("GET","/library/sections/1/all",200,R"({"MediaContainer":{"Metadata":[{"ratingKey":"9","type":"movie","Media":[{"Part":[{"key":"/library/parts/../bad","size":999999999},{"key":"/library/parts/1/file.mkv","size":999999999}]}]}]}})");
    ph.rules.push_back({"GET","/library/parts/1/file.mkv",sample()});
    auto plex=std::make_shared<plex::PlexServer>(ph,id,"https://plex.example","token","Plex",provider::Scope{provider::Kind::Plex,"server","user"});
    auto p=plex->test_connection({});CHECK(p.valid()&&ph.count("/../bad")==0&&ph.log.back().url=="https://plex.example/library/parts/1/file.mkv"&&FakeHttp::header(ph.log.back(),"X-Plex-Token")=="token","Plex uses scoped original file and authenticated range");
    FakeHttp eh;emby::Session session;session.endpoint="https://emby.example/emby";session.server_id="server";session.user_id="user";session.token="emby-token";session.server_name="Emby";
    eh.on("GET","/Users/user/Items?",200,R"({"Items":[{"Id":"movie1","Type":"Movie","Name":"Sample"}],"TotalRecordCount":1})");
    eh.on("GET","/Items/movie1/PlaybackInfo",200,R"({"MediaSources":[{"Id":"remote","Protocol":"Http","IsRemote":true,"Container":"mkv","SupportsDirectPlay":true},{"Id":"source1","Protocol":"File","Container":"mkv","SupportsDirectPlay":true,"DirectStreamUrl":"https://untrusted.invalid/movie"}]})");
    eh.rules.push_back({"GET","/Videos/movie1/stream",sample()});
    auto emby=emby::connection(eh,id,session);
    CHECK(emby&&emby->test_connection({}).valid()&&eh.log.back().url.find("MediaSourceId=source1")!=std::string::npos&&eh.log.back().url.find("Static=true")!=std::string::npos&&eh.count("untrusted.invalid")==0&&FakeHttp::header(eh.log.back(),"X-Emby-Token")=="emby-token","Emby samples permitted static local source with own token");
    app::ConnectionMeasurements measurements;const auto now=std::chrono::steady_clock::now();
    measurements.record(plex,p,now);CHECK(measurements.recent(plex,now).has_value()&&!measurements.recent(emby,now)&&!measurements.recent(plex,now+std::chrono::minutes(11)),"speed results are provider/connection scoped and expire");
    auto other=std::make_shared<plex::PlexServer>(ph,id,"https://other.example","token","Plex",plex->scope());
    CHECK(!measurements.recent(other,now),"reconnection cannot reuse a speed from another route");
    measurements.record(plex,{0,"failed"},now);CHECK(!measurements.recent(plex,now),"failed retest invalidates old speed");
}
