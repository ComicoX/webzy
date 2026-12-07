// Live TV / DVR calls on PlexServer. Endpoint paths and parameters follow Plezy's
// plex_client/parts/live_tv.dart; they have not been exercised against a live DVR yet.
#include <algorithm>
#include <random>

#include "plex/parse.h"
#include "plex/plex_server.h"
#include "plex/plex_tv.h"
#include "util/log.h"
#include "util/strutil.h"

namespace plex {
using util::Json;
using util::Result;

namespace {
template <class T>
Result<T> fail_of(const net::HttpResponse& r) {
    if (!r.error.empty()) return Result<T>::fail("network: " + r.error);
    return Result<T>::fail("HTTP " + std::to_string(r.status), r.status);
}
std::string random_hex(int n) {
    std::random_device rd;
    std::string s;
    for (int i = 0; i < n; ++i) s.push_back("0123456789abcdef"[rd() & 15]);
    return s;
}
}  // namespace

Result<std::vector<Dvr>> PlexServer::dvrs(bool fresh) {
    std::lock_guard lock(dvr_list_mutex_);
    if(!fresh&&dvr_list_&&std::chrono::steady_clock::now()-dvr_list_at_<std::chrono::seconds(2))return Result<std::vector<Dvr>>::ok(*dvr_list_);
    dvr_list_.reset();
    auto j = get_json("/livetv/dvrs");
    if (!j) return Result<std::vector<Dvr>>::fail(j.error, j.http_status);
    auto result=parse_dvrs(*j);dvr_list_=result;dvr_list_at_=std::chrono::steady_clock::now();
    return Result<std::vector<Dvr>>::ok(std::move(result));
}

Result<std::vector<EpgProvider>> PlexServer::epg_providers() {
    auto j = get_json("/media/providers");
    if (!j) return Result<std::vector<EpgProvider>>::fail(j.error, j.http_status);
    return Result<std::vector<EpgProvider>>::ok(parse_epg_providers(*j));
}

Result<std::vector<Channel>> PlexServer::channels(const std::vector<EpgProvider>& providers) {
    std::vector<Channel> all;
    std::string last_error;
    for (const auto& p : providers) {
        const bool cloud = p.identifier.rfind("tv.plex.providers.epg", 0) == 0;
        if (cloud) {  // the cloud guide lists channels at a fixed path; fall back to the provider's own
            auto j = get_json("/lineups/plex/channels");
            if (j) { auto ch = parse_channels(*j); if (!ch.empty()) { all.insert(all.end(), ch.begin(), ch.end()); continue; } }
        }
        auto j = get_json("/" + p.identifier + "/lineups/dvr/channels");
        if (j) { auto ch = parse_channels(*j); all.insert(all.end(), ch.begin(), ch.end()); }
        else last_error = j.error;
    }
    if (all.empty() && !last_error.empty()) return Result<std::vector<Channel>>::fail(last_error);
    // de-duplicate (several providers can list the same channel)
    std::vector<Channel> out;
    for (auto& c : all)
        if (std::none_of(out.begin(), out.end(), [&](const Channel& o) { return o.key == c.key; })) out.push_back(std::move(c));
    std::stable_sort(out.begin(), out.end(), [](const Channel& a, const Channel& b) { return a.number_value() < b.number_value(); });
    return Result<std::vector<Channel>>::ok(std::move(out));
}

Result<std::vector<Program>> PlexServer::guide(const std::vector<EpgProvider>& providers, int64_t from, int64_t to) {
    std::vector<Program> all;
    std::string last_error;
    for (const auto& p : providers) {
        // Plex filter operators ride in the key: endsAt> and beginsAt<
        auto j = get_json(p.grid_endpoint, {{"endsAt>", std::to_string(from)}, {"beginsAt<", std::to_string(to)}});
        if (!j) { last_error = j.error; continue; }
        auto progs = parse_programs(*j);
        all.insert(all.end(), progs.begin(), progs.end());
    }
    if (all.empty() && !last_error.empty()) return Result<std::vector<Program>>::fail(last_error);
    return Result<std::vector<Program>>::ok(std::move(all));
}

Result<TuneResult> PlexServer::tune(const std::string& dvr_key, const std::string& channel_identifier) {
    const std::string sid = random_hex(20);
    net::HttpRequest rq;
    rq.method = "POST";
    rq.url = util::with_query(base_ + "/livetv/dvrs/" + util::url_encode(dvr_key) + "/channels/" + util::url_encode(channel_identifier) + "/tune",
                              {{"X-Plex-Session-Identifier", sid}});
    rq.headers = common_headers(id_, token_);
    rq.timeout_ms = 60000;  // tuning can take a while
    auto r = http_.send(rq);
    // A refused/dropped connection never reached the server, so one retry is safe; a timeout is
    // not retried (the server may already be tuning, and a second tune could claim a second tuner).
    if (r.status == 0 && !r.error.empty() && r.error.find("imed out") == std::string::npos) {
        WLOG_W("tune: connection failed (%s), retrying once", r.error.c_str());
        r = http_.send(rq);
    }
    if (!r.ok()) {
        if (r.status == 0) return Result<TuneResult>::fail("network: " + r.error);
        return Result<TuneResult>::fail(r.status == 503 ? "no tuner is free right now" : "HTTP " + std::to_string(r.status), r.status);
    }
    auto j = util::parse_json(r.body);
    if (!j) return Result<TuneResult>::fail("invalid JSON from server");
    std::string err;
    auto t = parse_tune(*j, &err);
    if (!t) return Result<TuneResult>::fail(err);
    t->session_id = sid;
    return Result<TuneResult>::ok(std::move(*t));
}

Result<PlexServer::PlaybackDecision> PlexServer::live_stream_decision(const TuneResult& tune, std::optional<int> offset_seconds, bool allow_hevc,
                                                int max_kbps, const std::string& resolution, bool native_ts, int audio_boost, const std::string& transcode_session) {
    // HEVC is only listed when the player can decode it; broadcast MPEG-2 is always copyable.
    const std::string video_target =
        std::string("add-transcode-target(type=videoProfile&context=streaming&protocol=hls&container=mpegts&videoCodec=h264") +
        (allow_hevc ? "%2Chevc" : "") + (native_ts ? "" : "%2Cmpeg2video") + "&audioCodec=aac%2Cac3%2Ceac3%2Cmp3)";
    const std::string profile_extra = "add-settings(DirectPlayStreamSelection=true)+" + video_target +
        "+add-transcode-target(type=subtitleProfile&context=streaming&protocol=hls&container=webvtt&subtitleCodec=webvtt)";
    util::Params q = {
        {"hasMDE", "1"}, {"path", tune.session_path}, {"mediaIndex", "0"}, {"partIndex", "0"}, {"protocol", "hls"},
        {"fastSeek", "1"},
        {"directPlay", "0"},   // a tuned session is only reachable through the transcoder's HLS output
        {"directStream", "1"}, // remux, no re-encode
        {"subtitleSize", "100"}, {"audioBoost", std::to_string(std::clamp(audio_boost,100,400))}, {"location", "lan"}, {"addDebugOverlay", "0"},
        {"autoAdjustQuality", "0"}, {"directStreamAudio", audio_boost>100?"0":"1"}, {"mediaBufferSize", "157286"},
        {"session", transcode_session.empty()?random_hex(20):transcode_session},  // keep the playback transcode identity across time-shift seeks
        {"subtitles", "none"}, {"copyts", "0"}, {"Accept-Language", "en"},
        {"X-Plex-Session-Identifier", tune.session_id},
        {"X-Plex-Client-Profile-Extra", profile_extra},
        {"X-Plex-Incomplete-Segments", native_ts ? "0" : "1"},
        {"X-Plex-Product", id_.product}, {"X-Plex-Version", id_.version}, {"X-Plex-Client-Identifier", id_.client_id},
        {"X-Plex-Platform", "Generic"}, {"X-Plex-Client-Profile-Name", "Generic"},
    };
    if (offset_seconds) q.emplace_back("offset", std::to_string(*offset_seconds));
    if (max_kbps > 0) { q.emplace_back("maxVideoBitrate", std::to_string(max_kbps)); q.emplace_back("videoQuality", "100"); }
    if (!resolution.empty()) q.emplace_back("videoResolution", resolution);

    util::Params with_token = q;
    with_token.emplace_back("X-Plex-Token", token_);
    net::HttpRequest rq;
    rq.url = util::with_query(base_ + "/video/:/transcode/universal/decision", with_token);
    rq.headers = {{"Accept-Language", "en"},{"Accept","application/json"}};
    auto r = http_.send(rq);
    if (!r.ok()) return fail_of<PlaybackDecision>(r);
    WLOG_D("live decision ok (%zu bytes)", r.body.size());
    auto d=parse_playback_decision(r.body);
    d.url=util::with_query(base_+"/video/:/transcode/universal/start.m3u8",with_token);
    for(const auto& [k,v]:q)if(k=="session")d.transcode_session=v;
    return Result<PlaybackDecision>::ok(std::move(d));
}

Result<std::string> PlexServer::live_stream_url(const TuneResult& tune,std::optional<int> offset_seconds,bool allow_hevc,int max_kbps,const std::string& resolution,bool native_ts,int audio_boost){
    auto d=live_stream_decision(tune,offset_seconds,allow_hevc,max_kbps,resolution,native_ts,audio_boost);
    if(!d)return Result<std::string>::fail(d.error,d.http_status);
    return Result<std::string>::ok(std::move(d->url));
}

Result<bool> PlexServer::stop_transcode(const std::string& session){
    if(session.empty())return Result<bool>::ok(true);
    net::HttpRequest rq;rq.url=util::with_query(base_+"/video/:/transcode/universal/stop",{{"session",session}});
    rq.headers=common_headers(id_,token_);rq.timeout_ms=5000;rq.follow_redirects=false;auto r=http_.send(rq);
    if(!r.ok())return fail_of<bool>(r);
    return Result<bool>::ok(true);
}

Result<PlexServer::TimelineReply> PlexServer::live_timeline(const TuneResult& tune, const std::string& state, int64_t time_ms, int64_t playback_ms) {
    net::HttpRequest rq;
    rq.url = util::with_query(base_ + "/:/timeline",
        {{"ratingKey", tune.rating_key}, {"key", tune.session_path}, {"state", state}, {"hasMDE", "1"},
         {"time", std::to_string(time_ms)}, {"duration", std::to_string(tune.duration_ms)},
         {"playbackTime", std::to_string(playback_ms)}, {"X-Plex-Session-Identifier", tune.session_id}});
    rq.headers = common_headers(id_, token_);
    if(!tune.session_id.empty())rq.headers.emplace_back("X-Plex-Session-Identifier",tune.session_id);
    rq.max_body_bytes=64*1024;rq.timeout_ms=5000;rq.follow_redirects=false;
    auto r = http_.send(rq);
    if(r.error.empty()){auto reply=parse_timeline_reply(r.body);if(reply.terminated)return Result<TimelineReply>::ok(std::move(reply));}
    if (!r.ok()) return fail_of<TimelineReply>(r);
    TimelineReply reply;
    if(auto json=util::parse_json(r.body)){
        const auto& mc=json->get("MediaContainer");
        const auto& container=mc.is_object()?mc:*json;
        auto first=[](const Json& j)->const Json&{return j.is_array()&&!j.items().empty()?j.items().front():j;};
        const auto& wrapper=first(container.get("CaptureBuffer"));
        auto top=parse_capture_buffer(first(container.get("TranscodeSession")));
        if(wrapper.is_object()){
            reply.capture_buffer=parse_capture_buffer(first(wrapper.get("TranscodeSession")));
            reply.playback_stream=top;
        }else reply.capture_buffer=top;
    }
    return Result<TimelineReply>::ok(std::move(reply));
}

Result<std::vector<RuleTemplate>> PlexServer::recording_templates(const std::string& guid) {
    auto j = get_json("/media/subscriptions/template", {{"guid", guid}});
    if (!j) return Result<std::vector<RuleTemplate>>::fail(j.error, j.http_status);
    return Result<std::vector<RuleTemplate>>::ok(parse_rule_templates(*j));
}

Result<bool> PlexServer::create_recording(const RuleTemplate& t) {
    util::Params q;
    if (t.target_section > 0) q.emplace_back("targetLibrarySectionID", std::to_string(t.target_section));
    if (t.target_location > 0) q.emplace_back("targetSectionLocationID", std::to_string(t.target_location));
    q.emplace_back("type", std::to_string(t.type));
    for (const auto& [k, v] : t.prefs) q.emplace_back("prefs[" + k + "]", v);
    // `parameters` is already URL-encoded by the server: it goes in verbatim.
    std::string url = base_ + "/media/subscriptions";
    std::string rest = util::with_query("", q);  // starts with '?'
    url += t.parameters.empty() ? rest : "?" + t.parameters + (rest.empty() ? "" : "&" + rest.substr(1));
    net::HttpRequest rq;
    rq.method = "POST";
    rq.url = url;
    rq.follow_redirects=false;rq.timeout_ms=10000;
    rq.headers = common_headers(id_, token_);
    auto r = http_.send(rq);
    if (r.status == 409) return Result<bool>::fail("already scheduled", 409);
    if (!r.ok()) return r.status == 403 ? Result<bool>::fail("only the server admin can schedule recordings", 403) : fail_of<bool>(r);
    return Result<bool>::ok(true);
}

Result<std::vector<RecordingRule>> PlexServer::recording_rules() {
    auto j = get_json("/media/subscriptions", {{"includeGrabs", "1"}, {"includeStorage", "1"}});
    if (!j) return Result<std::vector<RecordingRule>>::fail(j.error, j.http_status);
    return Result<std::vector<RecordingRule>>::ok(parse_rules(*j));
}

Result<RecordingRule> PlexServer::recording_rule(const std::string& key) {
    auto id=subscription_id(key);
    if(id.empty())return Result<RecordingRule>::fail("Invalid recording rule ID");
    auto j=get_json("/media/subscriptions/"+id,{{"includeGrabs","1"}});
    if(!j)return Result<RecordingRule>::fail(j.error,j.http_status);
    auto rules=parse_rules(*j);
    auto it=std::find_if(rules.begin(),rules.end(),[&](const auto& r){return subscription_id(r.key)==id;});
    if(it==rules.end())return Result<RecordingRule>::fail("Recording rule not returned by Plex");
    return Result<RecordingRule>::ok(std::move(*it));
}

Result<std::vector<Grab>> PlexServer::scheduled_recordings() {
    auto j = get_json("/media/subscriptions/scheduled");
    if (!j) return Result<std::vector<Grab>>::fail(j.error, j.http_status);
    return Result<std::vector<Grab>>::ok(parse_grabs(*j));
}

Result<bool> PlexServer::edit_recording(const std::string& key,const std::vector<std::pair<std::string,std::string>>& prefs){
    const auto id=subscription_id(key);
    if(id.empty()||prefs.empty())return Result<bool>::fail("Invalid recording rule or options");
    util::Params q;
    for(const auto& [k,v]:prefs)q.emplace_back("prefs["+k+"]",v);
    net::HttpRequest rq;rq.method="PUT";rq.url=util::with_query(base_+"/media/subscriptions/"+id,q);
    rq.headers=common_headers(id_,token_);rq.follow_redirects=false;rq.timeout_ms=10000;
    auto r=http_.send(rq);return r.ok()?Result<bool>::ok(true):fail_of<bool>(r);
}
Result<bool> PlexServer::move_recording(const std::string& key,const std::string& after){
    const auto id=subscription_id(key), predecessor=subscription_id(after);
    if(id.empty()||(!after.empty()&&(predecessor.empty()||predecessor==id)))return Result<bool>::fail("Invalid recording priority");
    util::Params q;if(!predecessor.empty())q.emplace_back("after",predecessor);
    net::HttpRequest rq;rq.method="PUT";rq.url=util::with_query(base_+"/media/subscriptions/"+id+"/move",q);
    rq.headers=common_headers(id_,token_);rq.follow_redirects=false;rq.timeout_ms=10000;
    auto r=http_.send(rq);return r.ok()?Result<bool>::ok(true):fail_of<bool>(r);
}
Result<bool> PlexServer::delete_recording_rule(const std::string& key) {
    net::HttpRequest rq;
    rq.method = "DELETE";
    const auto id=subscription_id(key);
    if(id.empty())return Result<bool>::fail("Invalid recording rule ID");
    rq.url = base_ + "/media/subscriptions/" + id;
    rq.follow_redirects=false;rq.timeout_ms=10000;
    rq.headers = common_headers(id_, token_);
    auto r = http_.send(rq);
    if (!r.ok()) return fail_of<bool>(r);
    return Result<bool>::ok(true);
}

Result<bool> PlexServer::cancel_grab(const std::string& id) {
    net::HttpRequest rq;
    rq.method = "DELETE";
    std::string_view operation=id;
    constexpr std::string_view prefix="/media/grabbers/operations/";
    if(operation.starts_with(prefix))operation.remove_prefix(prefix.size());
    if(operation.empty()||operation=="."||operation==".."||operation.size()>512||operation.find_first_of("/\\?#")!=std::string_view::npos)return Result<bool>::fail("Invalid recording operation ID");
    rq.url = base_ + std::string(prefix) + util::url_encode(operation);
    rq.follow_redirects=false;rq.timeout_ms=10000;
    rq.headers = common_headers(id_, token_);
    auto r = http_.send(rq);
    if (!r.ok()) return fail_of<bool>(r);
    return Result<bool>::ok(true);
}

}  // namespace plex
