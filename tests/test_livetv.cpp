#include "check.h"
#include "fake_http.h"
#include "fixtures.h"
#include "plex/livetv.h"
#include "plex/plex_server.h"

void run_livetv_tests() {
    plex::ClientIdentity id;
    id.client_id = "cid";
    FakeHttp http;
    plex::PlexServer srv(http, id, "http://pms:32400", "tok", "Home");

    { auto j=util::parse_json(R"({"MediaContainer":{"MediaSubscription":[{"key":"r","channelTitle":"News","MediaGrabOperation":[{"id":"g","Metadata":{"Media":[{"channelIdentifier":"ch-2","channelCallSign":"TWO"}]}}]}]}})");
      auto rules=plex::parse_rules(*j);CHECK(rules.size()==1&&rules[0].channel_name=="News"&&rules[0].upcoming.size()==1&&rules[0].upcoming[0].channel_id=="ch-2"&&rules[0].upcoming[0].channel_name=="TWO","recording channel metadata parsed at rule and grab level"); }
    { auto j=util::parse_json(R"({"MediaContainer":{"MediaSubscription":[{"key":"nested","Metadata":{"Media":{"Channel":{"identifier":"ch-2","title":"TWO"}}}},{"key":"setting","Setting":{"id":"channelNumber","value":"3.1"}},{"key":"param","parameters":"hints%5BchannelIdentifier%5D=ch%2D10&channelCallSign=News+HD"}]}})");
      auto rules=plex::parse_rules(*j);CHECK(rules.size()==3&&rules[0].channel_id=="ch-2"&&rules[0].channel_name=="TWO"&&rules[1].channel_name=="3.1"&&rules[2].channel_id=="ch-10"&&rules[2].channel_name=="News HD","nested rule and setting channel metadata parsed"); }
    { auto j=util::parse_json(R"({"MediaContainer":{"MediaSubscription":[{"key":12,"Setting":[{"id":"minVideoQuality","label":"Resolution","value":"0","enumValues":"0:Any|1:HD"},{"id":"replaceLowerQuality","label":"Replace lower quality","type":"bool","value":true},{"id":"hidden","label":"Hidden","hidden":true,"type":"bool","value":true}],"MediaGrabOperation":[{"id":"failed1","status":"failed","error":"Tuner unavailable","Metadata":{"ratingKey":"17","Media":{"beginsAt":100,"endsAt":200}}},{"id":"conflict1","status":"conflict","Metadata":{"ratingKey":"18","Media":{"beginsAt":300,"endsAt":400}}}]}]}})");
      auto rules=plex::parse_rules(*j);CHECK(rules.size()==1&&rules[0].options.size()==2&&rules[0].options[0].choices.size()==2,"server recording preferences and hidden flags");
      auto schedule=plex::organize_recordings(rules,{});CHECK(schedule.history.size()==1&&schedule.history[0].failed()&&schedule.history[0].reason=="Tuner unavailable","failed operation retains server reason");CHECK(schedule.upcoming.size()==1&&schedule.upcoming[0].conflicting()&&schedule.upcoming[0].subscription_id=="12","conflict retains parent subscription");
      http.on("PUT","/media/subscriptions/12",200,"{}");CHECK(srv.edit_recording("/media/subscriptions/12",{{"minVideoQuality","1"}})&&http.log.back().url.find("prefs%5BminVideoQuality%5D=1")!=std::string::npos&&!http.log.back().follow_redirects,"edit exact rule preferences");CHECK(srv.move_recording("12","13")&&http.log.back().url.find("/12/move?after=13")!=std::string::npos,"move after another rule");CHECK(srv.move_recording("12","")&&http.log.back().url.ends_with("/12/move"),"move to highest priority");CHECK(!srv.move_recording("../12","13"),"reject invalid rule identity"); }
    // ---- discovery
    http.on("GET", "/media/providers", 200, kProviders);
    auto prov = srv.epg_providers();
    CHECK(prov && prov->size() == 1 && (*prov)[0].grid_endpoint == "/tv.plex.providers.epg.cloud:3/grid", "EPG provider found by 'livetv' protocol and grid feature");
    http.on("GET", "/livetv/dvrs", 200, kDvrs);
    auto dvrs = srv.dvrs();
    CHECK(dvrs && dvrs->size() == 1 && (*dvrs)[0].key == "1" && (*dvrs)[0].has_mappings, "DVR parsed");
    CHECK(dvrs && (*dvrs)[0].enabled_channels.size() == 2, "only enabled channel mappings are kept");
    CHECK(srv.dvrs(false)&&http.count("/livetv/dvrs")==1,"guide reuses recent successful DVR inventory");
    auto multi=util::parse_json(R"({"MediaContainer":{"Dvr":[{"key":"1","ChannelMapping":[{"channelKey":"10"}]},{"key":"2","ChannelMapping":[{"channelKey":"2.1"}]},{"key":"3"}],"ChannelMapping":[{"channelKey":"99"}]}})");
    auto lineups=plex::parse_dvrs(*multi);
    CHECK(lineups.size()==3&&lineups[0].enabled_channels==std::vector<std::string>{"10"}&&lineups[1].enabled_channels==std::vector<std::string>{"2.1"}&&!lineups[2].has_mappings,"multiple DVRs retain only their own channel mappings");
    http.on("GET", "/livetv/dvrs", 200, R"({"MediaContainer":{"size":0}})");
    CHECK(srv.dvrs() && srv.dvrs()->empty(), "no DVR configured is an empty list, not an error");

    // ---- channels
    plex::Channel bad_channel;bad_channel.number="nan";CHECK(bad_channel.number_value()==1e9,"nonfinite channel number cannot break sort comparator");
    bad_channel.number="inf";CHECK(bad_channel.number_value()==1e9,"infinite channel number sorted with unknown channels");
    bad_channel.number="2.1";CHECK(bad_channel.number_value()==2.1,"fractional channel numbers retained");
    http.on("GET", "/lineups/plex/channels", 200, kChannels);
    auto ch = srv.channels(*prov);
    CHECK(ch && ch->size() == 3, "channels from the cloud lineup endpoint");
    CHECK(ch && (*ch)[0].number == "2.1" && (*ch)[1].number == "3.1" && (*ch)[2].number == "10", "channels sorted by number");
    CHECK(ch && (*ch)[0].title == "TWO" && (*ch)[2].hd, "call sign used when there is no title; hd flag read");
    FakeHttp h2;
    plex::PlexServer s2(h2, id, "http://pms:32400", "tok");
    h2.fail("/lineups/plex/channels");
    h2.on("GET", "/tv.plex.providers.epg.cloud:3/lineups/dvr/channels", 200, kChannels);
    auto ch2 = s2.channels(*prov);
    CHECK(ch2 && ch2->size() == 3, "falls back to the provider's own channel endpoint");

    // ---- guide
    http.on("GET", "/tv.plex.providers.epg.cloud:3/grid", 200, kGrid);
    auto g = srv.guide(*prov, 1699998000, 1700010000);
    CHECK(g && g->size() == 3, "guide: 3 airings (back-to-back airings split; zero-length one dropped)");
    CHECK(http.log.back().url.find("endsAt%3E=1699998000") != std::string::npos && http.log.back().url.find("beginsAt%3C=1700010000") != std::string::npos, "guide window filters use endsAt> and beginsAt<");
    if (g && g->size() == 3) {
        const auto& p = (*g)[0];
        CHECK(p.channel_id == "ch-2" && p.begins_at == 1699999000 && p.ends_at == 1700002600 && p.channel_call_sign == "TWO", "program timing/channel read from Media");
        CHECK(p.display_title() == "Show X" && p.display_subtitle() == "S1E1  Pilot" && p.subscription_id == "55", "episode labels and rule key");
        CHECK(p.airing_at(1700000000) && !p.airing_at(1700002600) && p.duration_minutes() == 60, "airing window and duration");
        CHECK((*g)[1].channel_id == "ch-10" && (*g)[2].begins_at == 1700005000, "second airing of the same entry kept");
    }

    // ---- tune + watch from start
    http.on("POST", "/tune", 200, kTune);
    auto t = srv.tune("1", "ch-2");
    CHECK(t && t->session_path == "/livetv/sessions/abc" && t->rating_key == "live1" && t->duration_ms == 3600000, "tune result");
    CHECK(t && t->buffer && t->buffer->started_at == 1699998000 && t->buffer->seek_end_s == 1500, "capture buffer parsed");
    CHECK(t && t->begins_at == 1699999000 && !t->session_id.empty(), "stream begin time and session id");
    CHECK(http.log.back().url.find("/livetv/dvrs/1/channels/ch-2/tune") != std::string::npos && http.log.back().url.find("X-Plex-Session-Identifier=") != std::string::npos, "tune request path");
    if (t) {
        auto s = plex::decide_start(*t, 1699999000, 1700000000);
        CHECK(s.offer_from_start && s.minutes_ago == 16 && s.offset_seconds == 1000, "buffer started before the program: start at the program start");
        auto s2b = plex::decide_start(*t, 1699990000, 1700000000);   // program began before the buffer
        CHECK(s2b.offer_from_start && s2b.offset_seconds == 0 && s2b.minutes_ago == 33, "program began before the buffer: start at the buffer start");
        plex::TuneResult fresh = *t;
        fresh.buffer = plex::CaptureBuffer{1699999980, 0, 20};  // tuned 20 s ago: nothing to go back to
        CHECK(!plex::decide_start(fresh, 1699999990, 1700000000).offer_from_start, "no from-start offer when under a minute of history");
        auto s3 = plex::decide_start(*t, 1699999990, 1700000000);
        CHECK(s3.offer_from_start && s3.offset_seconds == 0, "program just started but the buffer is long: offer the buffer start (as Plezy)");
        plex::TuneResult nobuf = *t; nobuf.buffer.reset();
        CHECK(!plex::decide_start(nobuf, 1699999000, 1700000000).offer_from_start, "no capture buffer: live only");
    }
    http.on("POST", "/tune", 200, kTuneRefused);
    auto refused = srv.tune("1", "ch-2");
    CHECK(!refused && refused.error == "No tuner available", "refused tune surfaces the server's message");
    http.on("POST", "/tune", 503, "");
    CHECK(srv.tune("1", "ch-2").error == "no tuner is free right now", "503 means no free tuner");
    FakeHttp h3;
    plex::PlexServer s3(h3, id, "http://pms:32400", "tok");
    h3.fail("/tune", "Couldn't connect to server");
    auto first_try = s3.tune("1", "x");
    CHECK(!first_try && h3.count("/tune") == 2, "a refused connection is retried once");
    FakeHttp h4;
    plex::PlexServer s4(h4, id, "http://pms:32400", "tok");
    h4.fail("/tune", "Operation timed out");
    s4.tune("1", "x");
    CHECK(h4.count("/tune") == 1, "a timeout is never retried (it could claim a second tuner)");

    // ---- stream URL
    http.on("POST", "/tune", 200, kTune);
    t = srv.tune("1", "ch-2");
    http.on("GET", "/transcode/universal/decision", 200, "<MediaContainer/>");
    auto url = srv.live_stream_url(*t, 1000);
    CHECK(url && url->find("http://pms:32400/video/:/transcode/universal/start.m3u8?") == 0, "HLS start URL");
    CHECK(url && url->find("offset=1000") != std::string::npos && url->find("path=%2Flivetv%2Fsessions%2Fabc") != std::string::npos, "offset and session path in URL");
    CHECK(url && url->find("X-Plex-Token=tok") != std::string::npos && url->find("directStream=1") != std::string::npos && url->find("directPlay=0") != std::string::npos, "token, remux (no re-encode)");
    CHECK(url && url->find("h264%252Chevc%252Cmpeg2video") != std::string::npos, "codec list double-encoded as the server expects");
    CHECK(http.count("/transcode/universal/decision") == 1, "decision requested before the URL is returned");
    auto no_off = srv.live_stream_url(*t, std::nullopt, false);
    CHECK(no_off && no_off->find("offset=") == std::string::npos && no_off->find("hevc") == std::string::npos, "live edge has no offset; hevc omitted when unsupported");
    auto native = srv.live_stream_url(*t, std::nullopt, true, 0, {}, true);
    CHECK(native && native->find("mpeg2video") == std::string::npos && native->find("X-Plex-Incomplete-Segments=0") != std::string::npos, "native HLS requests complete segments and supported video codecs");
    auto boosted=srv.live_stream_url(*t,std::nullopt,true,0,{},false,350);
    CHECK(boosted&&boosted->find("audioBoost=350")!=std::string::npos&&boosted->find("directStreamAudio=0")!=std::string::npos,"server audio boost forces audio reencode, not video reencode");
    http.on("GET", "/transcode/universal/decision", 500, "");
    CHECK(!srv.live_stream_url(*t, std::nullopt), "failed decision is an error");

    http.on("GET", "/:/timeline", 200, "<MediaContainer/>");
    CHECK(srv.live_timeline(*t, "stopped", 5000, 5000), "live timeline ok");
    CHECK(http.log.back().url.find("state=stopped") != std::string::npos && http.log.back().url.find("key=%2Flivetv%2Fsessions%2Fabc") != std::string::npos, "stopped timeline releases the tuner session");

    CHECK(FakeHttp::header(http.log.back(),"X-Plex-Session-Identifier")==t->session_id,"live timeline uses playback session header");
    http.on("GET","/:/timeline",200,R"({"MediaContainer":{"terminationCode":2001,"terminationText":"Tuner needed"}})");
    auto terminated=srv.live_timeline(*t,"playing",5000,5000);
    CHECK(terminated&&terminated->terminated&&terminated->reason=="Tuner needed","live timeline exposes stop reason");

    // ---- recording rules
    http.on("GET", "/media/subscriptions/template", 200, kTemplates);
    auto tpls = srv.recording_templates("plex://episode/abc");
    CHECK(tpls && tpls->size() == 2 && (*tpls)[0].type == 4 && (*tpls)[1].type == 2, "templates: episode and series");
    CHECK(tpls && (*tpls)[0].prefs.size() == 2 && (*tpls)[0].prefs[1].second == "true", "pref value wins over default");
    CHECK(http.log.back().url.find("guid=plex%3A%2F%2Fepisode%2Fabc") != std::string::npos, "template asked for by program guid");
    http.on("POST", "/media/subscriptions?", 200, "{}");
    CHECK(tpls && srv.create_recording((*tpls)[0]), "create recording rule");
    const std::string& cu = http.log.back().url;
    CHECK(cu.find("/media/subscriptions?hints%5BrecordingType%5D=1&targetLibrarySectionID=7&targetSectionLocationID=12&type=4") != std::string::npos, "rule params: server parameters verbatim, then target and type");
    CHECK(cu.find("prefs%5BminVideoQuality%5D=0") != std::string::npos && cu.find("prefs%5BreplaceLowerQuality%5D=true") != std::string::npos, "template prefs sent");
    CHECK(http.log.back().method == "POST", "rule created with POST");
    http.on("POST", "/media/subscriptions?", 409, "");
    CHECK(srv.create_recording((*tpls)[0]).error == "already scheduled", "409 means already scheduled");
    http.on("POST", "/media/subscriptions?", 403, "");
    CHECK(srv.create_recording((*tpls)[0]).unauthorized(), "403 means admin required");

    http.on("GET", "/media/subscriptions?", 200, kRules);
    auto rules = srv.recording_rules();
    CHECK(rules && rules->size() == 2 && (*rules)[0].key == "12" && (*rules)[0].title == "Show X" && (*rules)[0].type == 2, "rules listed (numeric key tolerated)");
    CHECK(rules && (*rules)[0].library_title == "DVR TV" && (*rules)[0].storage_total == 2147483648LL && (*rules)[0].created_at == 1690000000, "rule library, storage and creation time");
    CHECK(rules && (*rules)[0].upcoming.size() == 2 && (*rules)[0].upcoming[0].id == "op1" && (*rules)[0].upcoming[1].begins_at == 1700200000, "rule's upcoming recordings, soonest first");
    CHECK(rules && (*rules)[0].describe() == "Records new episodes only" && (*rules)[1].describe() == "Records a single airing", "plain-English rule description");
    http.on("GET", "/media/subscriptions/scheduled", 200, kGrabs);
    auto grabs = srv.scheduled_recordings();
    CHECK(grabs && grabs->size() == 2 && (*grabs)[0].recording_now() && !(*grabs)[1].recording_now(), "grabbing = recording now, scheduled is not");
    CHECK(grabs && (*grabs)[0].title == "Show X" && (*grabs)[0].subtitle == "S1E1  Pilot" && (*grabs)[0].percent == 12.5 && (*grabs)[1].begins_at == 1700100000, "grab fields");

    http.on("DELETE", "/media/subscriptions/12", 200, "");
    CHECK(srv.delete_recording_rule("12") && http.log.back().method == "DELETE", "delete rule");
    http.on("DELETE", "/media/grabbers/operations/op2", 200, "");
    CHECK(srv.cancel_grab("op2") && http.log.back().url.find("/media/grabbers/operations/op2") != std::string::npos, "cancel scheduled recording");
    std::printf("live tv tests done\n");
}
