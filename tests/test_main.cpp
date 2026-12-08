// Dependency-free test harness (no GoogleTest needed on a bare toolchain).
// Usage: webzy_tests [vectors_dir]   (defaults to tests/vectors next to the source tree)
#include <cmath>
#include <cstdio>
#include <fstream>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

#include "check.h"
#include "media/srt.h"
#include "media/ass_overlay.h"
#include "owp/clock.h"
#include "owp/reconcile.h"
#include "owp/room_code.h"
#include "owp/timeline.h"
#include "playback/mock_engine.h"
#include "ui/focus.h"
#include "util/json.h"

void run_log_tests();
void run_network_quality_tests();
void run_read_ahead_tests();
void run_plex_tests();
void run_plex_resolver_tests();
void run_app_tests();
#ifdef WEBZY_TV_LAUNCHER
void run_webos_input_tests();
#endif
void run_livetv_tests();
void run_protocol_tests(const std::string& vectors_dir);
void run_websocket_tests();
#ifdef WEBZY_TEST_TLS_IDENTITY
void run_tls_identity_tests();
#endif
#ifdef WEBZY_TEST_WINDOWS_BUNDLE
void run_windows_bundle_tests();
#endif
void run_party_tests();
void run_matching_tests(const std::string& vectors_dir);

using util::Json;

static std::optional<Json> load(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return std::nullopt;
    std::stringstream ss; ss << f.rdbuf();
    return util::parse_json(ss.str());
}
static std::optional<int64_t> opt_int(const Json& j) { return j.is_null() ? std::nullopt : std::optional<int64_t>(j.as_int()); }

// ---------------------------------------------------------------- JSON module
static void test_json() {
    auto v = util::parse_json(R"({"a":[1,2.5,-3e2,true,null,"x\u00e9\ud83d\ude00"],"b":{"c":9007199254740993}})");
    CHECK(v && v->get("a").size() == 6, "json parses nested");
    CHECK(v && v->get("a")[0].is_integer() && v->get("a")[0].as_int() == 1, "int stays int");
    CHECK(v && v->get("a")[1].as_double() == 2.5, "double");
    CHECK(v && v->get("a")[2].as_double() == -300.0 && !v->get("a")[2].is_integer(), "exponent is double");
    CHECK(v && v->get("a")[5].as_string() == "x\xC3\xA9\xF0\x9F\x98\x80", "utf-8 + surrogate pair");
    CHECK(v && v->get("b").get("c").as_int() == 9007199254740993LL, "int64 exact beyond 2^53");
    CHECK(v && v->get("missing").is_null(), "absent key is null");
    CHECK(Json::number(0x1p63).as_int(17)==17&&Json::number(-0x1p64).as_int(17)==17,"out-of-range floating JSON integers use fallback");
    CHECK(Json::number(std::numeric_limits<double>::quiet_NaN()).as_int(17)==17&&Json::number(std::numeric_limits<double>::infinity()).as_int(17)==17,"nonfinite JSON integers use fallback");
    CHECK(Json::integer(INT64_MAX).as_int()==INT64_MAX&&Json::number(-0x1p63).as_int()==INT64_MIN&&Json::number(2.9).as_int()==2,"exact integer boundaries and in-range truncation retained");
    auto huge=util::parse_json("9223372036854775808");CHECK(huge&&huge->as_int(-1)==-1,"oversized server integer cannot overflow conversion");
    CHECK(!util::parse_json("{\"a\":1,}"), "trailing comma rejected");
    CHECK(!util::parse_json("[1] x"), "trailing garbage rejected");
    CHECK(!util::parse_json("\"\\ud800\""), "lone surrogate rejected");
    CHECK(!util::parse_json("\"a\nb\""), "raw control char rejected");
    CHECK(!util::parse_json("01"), "leading zero rejected");
    CHECK(!util::parse_json(std::string(200, '[')), "deep nesting rejected");
    Json o = Json::object();
    o.set("t", Json::string("a\"b\n")); o.set("n", Json::integer(5)); o.set("r", Json::number(1.25));
    CHECK(o.dump() == R"({"t":"a\"b\n","n":5,"r":1.25})", "dump round shape");
    auto rt = util::parse_json(o.dump());
    CHECK(rt && rt->get("t").as_string() == "a\"b\n", "dump/parse round trip");
}

// ---------------------------------------------------------------- conformance tables
static void run_code_routing(const Json& d) {
    int n = 0;
    for (const Json& c : d.get("cases").items()) {
        const std::string name = c.get("name").as_string();
        std::vector<owp::RelayInfo> relays;
        for (const Json& r : c.get("input").get("relays").items())
            relays.push_back({r.get("id").as_string(), r.get("prefixes").as_string()});
        auto code = owp::normalize_code(c.get("input").get("code").as_string());
        const Json& e = c.get("expect");
        if (e.find("error")) { CHECK(!code, name); }
        else {
            CHECK(code && *code == e.get("code").as_string(), name);
            if (code) {
                auto relay = owp::route_code(*code, relays);
                const Json& want = e.get("relay");
                CHECK(want.is_null() ? !relay : (relay && *relay == want.as_string()), name + " [routing]");
            }
        }
        ++n;
    }
    std::printf("code-routing: %d cases\n", n);
}

static void run_timeline(const Json& d) {
    int n = 0;
    for (const Json& c : d.get("cases").items()) {
        const Json& in = c.get("input");
        const Json& r = in.get("room");
        auto phase = owp::phase_from_string(r.get("phase").as_string());
        if (!phase) { CHECK(false, c.get("name").as_string() + " bad phase"); continue; }
        const int64_t t = in.get("serverNowMs").as_int();
        const int64_t pos = owp::position_at(*phase == owp::Phase::Playing, r.get("positionMs").as_int(),
                                             r.get("atMs").as_int(), r.get("rate").as_double(),
                                             in.get("durationMs").as_int(), t);
        const bool run = owp::running(*phase, r.get("atMs").as_int(), t);
        CHECK(pos == c.get("expect").get("positionMs").as_int(), c.get("name").as_string() + " [position]");
        CHECK(run == c.get("expect").get("running").as_bool(), c.get("name").as_string() + " [running]");
        ++n;
    }
    std::printf("timeline: %d cases\n", n);
}

static const char* pong_name(owp::PongResult r) {
    return r == owp::PongResult::Accepted ? "accepted" : r == owp::PongResult::Stepped ? "stepped" : "ignored";
}
static void run_clock(const Json& d) {
    int n = 0;
    for (const Json& c : d.get("cases").items()) {
        const std::string name = c.get("name").as_string();
        owp::ClockSync clk;
        const auto& want = c.get("expect").get("pongs");
        size_t k = 0;
        bool ok = true;
        for (const Json& ev : c.get("input").get("events").items()) {
            if (ev.find("ping")) { clk.ping(ev.get("ping").as_int(), ev.get("atMs").as_int()); continue; }
            auto res = clk.pong(ev.get("pong").as_int(), ev.get("serverTime").as_int(), ev.get("atMs").as_int());
            if (k >= want.size()) { ok = false; break; }
            const Json& w = want[k++];
            auto best = clk.best();
            ok &= std::string(pong_name(res)) == w.get("result").as_string();
            ok &= (best ? std::optional<int64_t>(best->offset_ms) : std::nullopt) == opt_int(w.get("offsetMs"));
            ok &= (best ? std::optional<int64_t>(best->rtt_ms) : std::nullopt) == opt_int(w.get("rttMs"));
        }
        ok &= k == want.size();
        CHECK(ok, name);
        ++n;
    }
    std::printf("clock-sync: %d cases\n", n);
}

static std::string show(const std::vector<owp::StepAction>& a) {
    std::string s;
    for (auto& x : a) {
        using K = owp::StepAction::Kind;
        s += x.kind == K::Pause ? "pause " : x.kind == K::Play ? "play " :
             x.kind == K::SetRate ? "setRate(" + std::to_string(x.rate) + ") " : "seek(" + std::to_string(x.position_ms) + ") ";
    }
    return s;
}
static void run_reconcile(const Json& d) {
    int n = 0;
    for (const Json& c : d.get("cases").items()) {
        const std::string name = c.get("name").as_string();
        const Json& in = c.get("input");
        const Json& r = in.get("room");
        const Json& p = in.get("player");
        auto phase = owp::phase_from_string(r.get("phase").as_string());
        if (!phase) { CHECK(false, name + " bad phase"); continue; }
        owp::PlayerReading pr;
        pr.position_ms = p.get("positionMs").as_int();
        pr.paused = p.get("paused").as_bool();
        pr.buffering = p.get("buffering").as_bool();
        pr.duration_ms = opt_int(p.get("durationMs"));
        pr.can_set_rate = p.get("canSetRate").as_bool();
        pr.applied_rate = p.get("rate").as_double(1.0);
        pr.seek_accuracy_ms = p.get("seekAccuracyMs").as_int(0);
        auto got = owp::reconcile_step(*phase, r.get("positionMs").as_int(), r.get("atMs").as_int(),
                                       r.get("rate").as_double(), in.get("durationMs").as_int(),
                                       in.get("serverNowMs").as_int(), in.get("offsetMs").as_int(), pr,
                                       in.get("nudging").as_bool(), opt_int(in.get("sinceSeekMs")));
        const Json& e = c.get("expect");
        bool ok = got.nudging == e.get("nudging").as_bool() && got.play_in_ms == opt_int(e.get("playInMs")) &&
                  got.actions.size() == e.get("actions").size();
        for (size_t i = 0; ok && i < got.actions.size(); ++i) {
            const Json& w = e.get("actions")[i];
            const std::string what = w.get("do").as_string();
            using K = owp::StepAction::Kind;
            const auto& a = got.actions[i];
            if (what == "pause") ok = a.kind == K::Pause;
            else if (what == "play") ok = a.kind == K::Play;
            else if (what == "setRate") ok = a.kind == K::SetRate && std::fabs(a.rate - w.get("rate").as_double()) < 1e-9;
            else if (what == "seek") ok = a.kind == K::Seek && a.position_ms == w.get("positionMs").as_int();
            else ok = false;
        }
        if (!ok) std::printf("  got: %s nudging=%d playIn=%lld\n", show(got.actions).c_str(), got.nudging,
                             (long long)got.play_in_ms.value_or(-1));
        CHECK(ok, name);
        ++n;
    }
    std::printf("reconcile: %d cases\n", n);
}

static void run_vectors(const std::string& dir) {
    struct T { const char* file; void (*fn)(const Json&); };
    const T tables[] = {{"code-routing.json", run_code_routing}, {"timeline.json", run_timeline},
                        {"clock-sync.json", run_clock}, {"reconcile.json", run_reconcile}};
    for (const T& t : tables) {
        auto j = load(dir + "/" + t.file);
        if (!j) { CHECK(false, std::string("cannot load ") + dir + "/" + t.file); continue; }
        t.fn(*j);
    }
}

// ---------------------------------------------------------------- local unit tests
static void test_misc() {
    CHECK(owp::format_code("k7mq2x").value_or("") == "K7M-Q2X", "format_code");
    CHECK(!owp::normalize_code("\xC0\xAF" "K7MQ2X"), "overlong UTF-8 rejected");
    CHECK(!owp::normalize_code("K7MQ2\xED\xA0\x80"), "surrogate rejected");

    owp::ClockSync c;  // pings unanswered > 10 s are forgotten when a later ping is recorded
    c.ping(1, 0); c.ping(2, 20000);
    CHECK(c.pong(1, 5, 20001) == owp::PongResult::Ignored, "forgotten ping ignored");

    webzy::MockPlaybackEngine e(10'000);
    CHECK(!e.load({""}), "empty url fails");
    CHECK(e.load({"http://x/y.mkv", 2'000}) && e.state() == webzy::PlaybackState::Paused, "load -> paused");
    e.play(); e.tick(3'000);
    CHECK(e.position_ms() == 5'000, "tick advances while playing");
    e.pause(); e.tick(3'000);
    CHECK(e.position_ms() == 5'000, "paused does not advance");
    e.seek_ms(-5); CHECK(e.position_ms() == 0, "seek clamps low");
    e.seek_ms(99'999); CHECK(e.position_ms() == 10'000, "seek clamps high");
    e.play(); e.tick(1); CHECK(e.state() == webzy::PlaybackState::Ended, "end of media");

    ui::FocusGrid g(4, 10);  // rows: 4,4,2
    g.move(ui::Dir::Left); CHECK(g.index() == 0, "left clamps");
    g.move(ui::Dir::Up);   CHECK(g.index() == 0, "up clamps");
    for (int i = 0; i < 9; ++i) g.move(ui::Dir::Right);
    CHECK(g.index() == 3, "right clamps at row end");
    g.move(ui::Dir::Down); g.move(ui::Dir::Down);
    CHECK(g.index() == 9, "down into short last row lands on last item");
}

static void test_subtitle_formats(){
    auto vtt=media::parse_srt("WEBVTT\n\n00:01.250 --> 00:03.500 position:50%\n<v Alice><i>Hello</i> &amp; goodbye\n\n");
    CHECK(vtt.size()==1&&vtt[0].start==1250&&vtt[0].end==3500&&vtt[0].text=="Hello & goodbye","WebVTT timestamps, cue settings and tags");
    auto srt=media::parse_srt("1\r\n00:00:01,500 --> 00:00:02,750\r\n2 < 3 &lt; 4\r\n\r\n");
    CHECK(srt.size()==1&&srt[0].start==1500&&srt[0].text=="2 < 3 < 4","SRT CRLF and literal comparisons");
    CHECK(media::subtitle_stamp("00:01.5")==1500&&media::subtitle_stamp("00:01.50")==1500&&media::subtitle_stamp("00:01.500")==1500,"fractional subtitle times");
    auto bom=media::parse_srt("\xef\xbb\xbf" "00:00:01,000 --> 00:00:02,000\nFirst cue\n");
    CHECK(bom.size()==1&&bom[0].text=="First cue","UTF-8 BOM does not discard an unnumbered first subtitle cue");
    CHECK(media::clean_subtitle_text(std::string(20000,'<'))==std::string(8192,'<'),"malformed markup remains bounded literal text");
    CHECK(media::clean_subtitle_text("{\\i1}Hello {\\broken {\\again",true)=="Hello {\\broken {\\again","unclosed ASS overrides are preserved as literal text");
    CHECK(media::subtitle_stamp("00:61:00.000")<0&&media::subtitle_stamp("00:00:-1.00")<0,"invalid subtitle timestamps rejected");
    CHECK(media::mov_text_packet(std::string("\x00\x03" "ABCignored-style",19))=="ABC","MOV_TEXT length prefix excludes style data");
    CHECK(media::mov_text_packet(std::string("\x00\x10" "bad",5)).empty(),"malformed MOV_TEXT length rejected");
    CHECK(media::ass_packet_text("1,0,Default,,0,0,0,,{\\i1}Hello, world\\Nsecond line")=="Hello, world\nsecond line","ASS text fallback preserves commas and newlines");
    CHECK(webzy::native_bitmap_codec("hdmv_pgs_subtitle")&&webzy::native_bitmap_codec("dvb_subtitle")&&webzy::native_bitmap_codec("dvd_subtitle")&&webzy::native_bitmap_codec("xsub"),"bitmap subtitle codecs recognized");
    const std::string header=R"ASS([Script Info]
ScriptType: v4.00+
PlayResX: 1280
PlayResY: 720
[V4+ Styles]
Format: Name, Fontname, Fontsize, PrimaryColour, SecondaryColour, OutlineColour, BackColour, Bold, Italic, Underline, StrikeOut, ScaleX, ScaleY, Spacing, Angle, BorderStyle, Outline, Shadow, Alignment, MarginL, MarginR, MarginV, Encoding
Style: Default,DejaVu Sans,54,&H0000FFFF,&H00FFFFFF,&H00000000,&H80000000,0,0,0,0,100,100,0,0,1,2,0,2,15,15,20,1
[Events]
Format: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text
)ASS";
    const auto script=header+"Dialogue: 0,0:00:01.00,0:00:03.50,Default,,0,0,0,,{\\an7\\pos(80,90)}Styled, subtitle\n";
    auto cues=media::parse_ass_text(script);CHECK(cues.size()==1&&cues[0].start==1000&&cues[0].end==3500&&cues[0].text=="Styled, subtitle","external ASS fallback timestamps and text");
    media::AssOverlay overlay;
    if(overlay.available()){
        CHECK(overlay.load(script,true),"actual libass external script loads");
        auto image=overlay.render(2000,1280,720);
        CHECK(image&&!image->rects.empty(),"actual libass renders nonempty RGBA overlay");
        if(image&&!image->rects.empty()){
            const auto& r=image->rects.front();bool color=false,alpha=false;
            for(size_t i=0;i+3<r.rgba.size();i+=4){alpha|=r.rgba[i+3]>0;color|=r.rgba[i+3]>200&&r.rgba[i]>100&&r.rgba[i+1]>100&&r.rgba[i+2]<50;}
            CHECK(alpha&&color&&r.y<540,"ASS style color and explicit position retained");
        }
        CHECK(!overlay.render(4000,1280,720),"libass clears expired cue");
        CHECK(overlay.load(header,false)&&overlay.chunk("0,0,Default,,0,0,0,,{\\an7}Embedded ASS",1000,2500),"embedded ASS codec private header and packet load");
        CHECK(bool(overlay.render(2000,1280,720)),"actual libass renders embedded ASS event");
        overlay.reset();CHECK(!overlay.render(2000,1280,720),"ASS context reset clears old media");
        std::puts("Actual host libass rendering exercised");
    }else std::puts("Host libass not installed; styled pixel test skipped");
}
int main(int argc, char** argv) {
    run_log_tests();
    run_network_quality_tests();
    run_read_ahead_tests();
    test_json();
    test_misc();
    run_plex_tests();
    run_plex_resolver_tests();
    run_livetv_tests();
    run_websocket_tests();
#ifdef WEBZY_TEST_TLS_IDENTITY
    run_tls_identity_tests();
#endif
#ifdef WEBZY_TEST_WINDOWS_BUNDLE
    run_windows_bundle_tests();
#endif
    run_party_tests();
    run_matching_tests(argc > 1 ? argv[1] : "tests/vectors");
    run_protocol_tests(argc > 1 ? argv[1] : "tests/vectors");
    run_app_tests();
    test_subtitle_formats();
#ifdef WEBZY_TV_LAUNCHER
    run_webos_input_tests();
#endif
    run_vectors(argc > 1 ? argv[1] : "tests/vectors");
    std::printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
