// Transcoded VOD playback. Same endpoint and client-profile as the live-TV stream (which follows
// Plezy); the VOD-specific parameters (path, bitrate/resolution caps, stream ids, subtitle burn-in)
// are standard Plex transcoder parameters but have not been exercised against a server yet.
#include <algorithm>
#include <random>

#include "plex/plex_server.h"
#include "plex/parse.h"
#include "playback/playback_engine.h"
#include "plex/plex_tv.h"
#include "util/log.h"
#include "util/strutil.h"

namespace plex {
using util::Result;

static std::string rnd_hex(int n) {
    std::random_device rd;
    std::string s;
    for (int i = 0; i < n; ++i) s.push_back("0123456789abcdef"[rd() & 15]);
    return s;
}

// Prefer the actual file when PMS returns more than one Media or Part in a decision.
static const util::Json* decision_part(const util::Json& media,int part_id){
    const auto& parts=media.get("Part");if(!parts.size())return nullptr;
    if(part_id>0){for(const auto& part:parts.items())if(flex_int(part.get("id"))==part_id)return &part;
        if(parts.size()==1&&flex_int(parts[0].get("id"))<=0)return &parts[0];
        return nullptr;}
    for(const auto& part:parts.items())if(part.get("selected").as_bool()||flex_int(part.get("selected"))==1)return &part;
    return &parts[0];
}
static const util::Json* decision_media(const util::Json& media,int part_id){
    if(!media.size())return nullptr;
    if(part_id>0){for(const auto& m:media.items())for(const auto& part:m.get("Part").items())if(flex_int(part.get("id"))==part_id)return &m;}
    for(const auto& m:media.items())if(m.get("selected").as_bool()||flex_int(m.get("selected"))==1)return &m;
    return &media[0];
}

// Metadata-only decision for the original file already loaded by the player.
Result<bool> PlexServer::direct_play_decision(const MediaItem& item, const std::string& session, int audio, int subtitle, int64_t position, const std::string& decision_id) {
    if(!accepts(item.source)||item.rating_key.empty()||item.parts.empty()||session.empty()||audio<=0||subtitle<0)
        return Result<bool>::fail("Incomplete direct play identity");
    // The preference PUT and decision must be ordered even on different workers.
    flush_stream_selections();
    auto safe=[](const std::string& v){return !v.empty()&&v.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-")==std::string::npos?v:std::string("*");};
    auto container=safe(item.parts.front().container.empty()?item.container:item.parts.front().container);
    auto video=safe(item.video_codec), ac=safe(item.audio_codec);
    for(auto* a:item.audio_streams())if(a->id==audio)ac=safe(a->codec);
    // Advertise the complete set of locally available subtitle codecs, not only
    // the initial selection: the server can retain the first session profile.
    std::string sc;
    std::vector<std::string> soft_codecs;
    bool sidecar=false;
    std::string selected_codec;
    for(auto* sub:item.subtitle_streams()){
        auto codec=safe(sub->codec);
        const bool text=webzy::native_text_codec(sub->codec)||sub->codec=="vtt";
        if(sub->id==subtitle){sidecar=text||!sub->key.empty();selected_codec=codec;}
        if(codec=="*")continue;
        if(sub->key.empty()&&(","+sc+",").find(","+codec+",")==std::string::npos){if(!sc.empty())sc+=",";sc+=codec;}
        if((text||!sub->key.empty())&&std::find(soft_codecs.begin(),soft_codecs.end(),codec)==soft_codecs.end())soft_codecs.push_back(codec);
    }
    if(sc.empty())sc="*";
    std::string profile="add-settings(DirectPlayStreamSelection=true)";
    profile+="+add-direct-play-profile(type=videoProfile&protocol=http&container="+container+"&videoCodec="+video+"&audioCodec="+ac+"&subtitleCodec="+sc+")";
    // The soft-subtitle decision must describe a subtitle target, even when
    // the embedded text is rendered locally. This is only an MDE request; no
    // subtitle or video transcode URL returned by PMS is opened by this path.
    for(const auto& codec:soft_codecs)
        profile+="+add-direct-play-profile(type=subtitleProfile&container="+codec+"&subtitleCodec="+codec+")";
    if(!soft_codecs.empty()){
        // Request the selected source format when possible, so the metadata
        // decision need not describe an unrelated conversion.
        const auto codec=sidecar&&!selected_codec.empty()&&selected_codec!="*"?selected_codec:soft_codecs.front();
        profile+="+add-transcode-target(type=subtitleProfile&context=all&protocol=http&container="+codec+"&subtitleCodec="+codec+")";
    }
    // A media decision has its own request/session UUID. The playback identity
    // stays constant across decisions, media reads and timeline heartbeats.
    // Renew only the metadata decision on a subtitle change, never the player.
    const std::string decision_session=decision_id.empty()?session:decision_id;
    const std::string subtitle_mode=subtitle?(sidecar?"sidecar":"embedded"):"none";
    net::HttpRequest rq;
    rq.url=util::with_query(base_+"/video/:/transcode/universal/decision",{
        {"hasMDE","1"},{"path","/library/metadata/"+item.rating_key},{"mediaIndex",std::to_string(item.media_index)},{"partIndex",std::to_string(item.part_index)},
        {"protocol","http"},{"directPlay","1"},{"directStream","0"},{"directStreamAudio","0"},
        {"audioStreamID",std::to_string(audio)},{"subtitleStreamID",std::to_string(subtitle)},{"subtitles",subtitle_mode},
        {"advancedSubtitles","text"},{"offset",std::to_string(position/1000)},{"session",decision_session},{"X-Plex-Session-Identifier",session},
        {"X-Plex-Product",id_.product},{"X-Plex-Version",id_.version},{"X-Plex-Client-Identifier",id_.client_id},
        {"X-Plex-Platform","Generic"},{"X-Plex-Client-Profile-Name","Generic"},{"X-Plex-Client-Profile-Extra",profile}});
    rq.headers=common_headers(id_,token_);
    for(auto& h:rq.headers)if(h.first=="X-Plex-Platform")h.second="Generic";
    rq.headers.emplace_back("X-Plex-Session-Identifier",session);
    rq.timeout_ms=2000;rq.follow_redirects=false;rq.max_body_bytes=1024*1024;
    auto r=http_.send(rq);
    auto confirms=[&](const net::HttpResponse& r){
        if(!r.ok()||parse_playback_decision(r.body,item.parts.front().id).mode!="Direct Play")return false;
        auto j=util::parse_json(r.body);if(!j)return false;
        const auto& metadata=j->get("MediaContainer").get("Metadata");
        if(!metadata.is_array()||metadata.size()==0)return false;
        const auto& media=metadata[0].get("Media");
        if(!media.is_array()||media.size()==0)return false;
        const auto* m=decision_media(media,item.parts.front().id);
        const auto* matched=m?decision_part(*m,item.parts.front().id):nullptr;
        if(!matched)return false;
        const auto& part=*matched;
        bool found=false;
        for(const auto& stream:part.get("Stream").items()){
            if(flex_int(stream.get("streamType"))!=3)continue;
            const auto dec=stream.get("decision").as_string();
            const bool selected=stream.get("selected").as_bool()||flex_int(stream.get("selected"))==1||stream.get("selected").as_string()=="true";
            const bool included=dec=="copy"||dec=="directplay"||dec=="directPlay"||
                (sidecar&&dec=="transcode");
            if(!selected&&!included)continue;
            if(dec=="ignore"||dec=="none")continue;
            if(flex_int(stream.get("id"))!=subtitle||(!dec.empty()&&!included))return false;
            found=true;
        }
        return subtitle==0?!found:found;
    };
    WLOG_I("Plex Direct Play metadata: audio=%d subtitle=%d mode=%s HTTP=%d",audio,subtitle,subtitle_mode.c_str(),r.status);
    if(confirms(r))return Result<bool>::ok(true);
    WLOG_W("Plex Direct Play decision did not confirm subtitle ID %d (HTTP %d)",subtitle,r.status);
    return Result<bool>::fail("Server did not confirm requested Direct Play subtitle",r.status);
}

Result<PlexServer::PlaybackDecision> PlexServer::transcode_decision(const MediaItem& item, const TranscodeOptions& o) {
    if (!accepts(item.source)) return Result<PlaybackDecision>::fail("Item belongs to another connection");
    flush_stream_selections();
    if (item.rating_key.empty() || item.parts.empty()) return Result<PlaybackDecision>::fail("nothing to play");
    const bool fmp4=o.prefer_hevc_fmp4&&o.allow_hevc;
    const std::string video_target =
        std::string("add-transcode-target(type=videoProfile&context=streaming&protocol=hls&container=") +
        (fmp4 ? "mp4&videoCodec=hevc%2Ch264" : o.allow_hevc ? "mpegts&videoCodec=h264%2Chevc" : "mpegts&videoCodec=h264") +
        (o.convert_audio ? "&audioCodec=aac)" : "&audioCodec=aac%2Cac3%2Ceac3%2Cmp3)");
    auto fallback=[&](){auto ts=o;ts.prefer_hevc_fmp4=false;ts.allow_hevc=false;return transcode_decision(item,ts);};
    const std::string profile_extra = "add-settings(DirectPlayStreamSelection=true)+" + video_target +
        "+add-transcode-target(type=subtitleProfile&context=streaming&protocol=hls&container=webvtt&subtitleCodec=webvtt)";
    const std::string session = o.session.empty() ? rnd_hex(16) : o.session;
    util::Params q = {
        {"hasMDE", "1"}, {"path", "/library/metadata/" + item.rating_key}, {"mediaIndex", std::to_string(item.media_index)}, {"partIndex", std::to_string(item.part_index)},
        {"protocol", "hls"}, {"fastSeek", "1"}, {"directPlay", "0"}, {"directStream", o.allow_direct_stream?"1":"0"}, {"directStreamAudio", o.allow_direct_stream&&!o.convert_audio&&o.audio_boost<=100?"1":"0"},
        {"subtitleSize", std::to_string(o.subtitle_size)}, {"audioBoost", std::to_string(o.audio_boost)}, {"location", "lan"}, {"addDebugOverlay", "0"},
        {"autoAdjustQuality", "0"}, {"mediaBufferSize", "157286"}, {"session", session},
        {"copyts", "0"}, {"Accept-Language", "en"},
        {"offset", std::to_string(o.start_ms / 1000)},
        {"X-Plex-Session-Identifier", session},
        {"X-Plex-Client-Profile-Extra", profile_extra},
        {"X-Plex-Incomplete-Segments", "0"},
        {"X-Plex-Product", id_.product}, {"X-Plex-Version", id_.version}, {"X-Plex-Client-Identifier", id_.client_id},
        {"X-Plex-Platform", "Generic"}, {"X-Plex-Client-Profile-Name", "Generic"},
    };
    if (o.max_kbps > 0) { q.emplace_back("maxVideoBitrate", std::to_string(o.max_kbps)); q.emplace_back("videoQuality", "100"); }
    if (!o.resolution.empty()) q.emplace_back("videoResolution", o.resolution);
    if (o.audio_stream_id > 0) q.emplace_back("audioStreamID", std::to_string(o.audio_stream_id));
    if (o.subtitle_stream_id > 0) { q.emplace_back("subtitleStreamID", std::to_string(o.subtitle_stream_id)); q.emplace_back("subtitles", "burn"); }
    else q.emplace_back("subtitles", "none");

    util::Params with_token = q;
    with_token.emplace_back("X-Plex-Token", token_);
    net::HttpRequest rq;
    rq.url = util::with_query(base_ + "/video/:/transcode/universal/decision", with_token);
    rq.headers = {{"Accept-Language", "en"},{"Accept","application/json"}};
    rq.timeout_ms = 30000;
    auto r = http_.send(rq);
    if (!r.ok()) {
        if(fmp4&&r.status!=401&&r.status!=403&&r.status>=400&&r.status<500)return fallback();
        WLOG_W("transcode decision failed: %s %d", r.error.c_str(), r.status);
        if (!r.error.empty()) return Result<PlaybackDecision>::fail("network: " + r.error);
        return Result<PlaybackDecision>::fail("HTTP " + std::to_string(r.status), r.status);
    }
    const bool multipart=item.part_index>0||(item.media_index<item.versions.size()&&item.versions[item.media_index].parts.size()>1);
    auto decision=parse_playback_decision(r.body,multipart?item.parts.front().id:0);
    if(fmp4&&decision.container!="mp4"){
        WLOG_W("desktop fallback: server did not confirm fMP4; requesting H.264 MPEG-TS");
        return fallback();
    }
    decision.url=util::with_query(base_ + "/video/:/transcode/universal/start.m3u8", with_token);
    for(const auto& [k,v]:q)if(k=="session")decision.transcode_session=v;
    return Result<PlaybackDecision>::ok(std::move(decision));
}

PlexServer::PlaybackDecision PlexServer::parse_playback_decision(const std::string& body,int part_id) {
    PlaybackDecision d; d.mode="Server decision unavailable";
    auto j=util::parse_json(body); if(!j) return d;
    const auto& root=j->get("MediaContainer");
    auto str=[](const util::Json& obj,const char* k){return obj.get(k).as_string();};
    d.reason=str(root,"transcodeDecisionText");
    const auto general=str(root,"generalDecisionText"), direct=str(root,"directPlayDecisionText");
    if(!general.empty() && general!=d.reason){if(!d.reason.empty())d.reason+=" | ";d.reason+=general;}
    if(!direct.empty() && direct!=general && direct!=d.reason){if(!d.reason.empty())d.reason+=" | ";d.reason+=direct;}
    const auto& metadata=root.get("Metadata"); if(!metadata.size())return d;
    const auto& media=metadata[0].get("Media"); if(!media.size())return d;
    const auto* selected=decision_media(media,part_id);if(!selected)return d;
    const auto& m=*selected; const auto* matched=decision_part(m,part_id);
    if(part_id>0&&!matched)return d;
    d.video=str(m,"videoDecision"); d.audio=str(m,"audioDecision");
    std::string part;
    if(matched){
        const auto& p=*matched; part=str(p,"decision");
        if(d.video.empty()||(part_id>0&&!str(p,"videoDecision").empty()))d.video=str(p,"videoDecision");
        if(d.audio.empty()||(part_id>0&&!str(p,"audioDecision").empty()))d.audio=str(p,"audioDecision");
        for(const auto& stream:p.get("Stream").items()){
            const auto type=stream.get("streamType").as_int(); const auto dec=str(stream,"decision");
            if(dec.empty())continue;
            if(type==1&&d.video.empty())d.video=dec;
            if(type==2&&d.audio.empty()&&(stream.get("selected").as_bool()||stream.get("selected").as_int()==1||p.get("Stream").size()==2))d.audio=dec;
            auto why=str(stream,"decisionText");if(!why.empty()&&d.reason.find(why)==std::string::npos){if(!d.reason.empty())d.reason+=" | ";d.reason+=why;}
        }
    }
    if(d.video=="transcode"||d.audio=="transcode") d.mode="Transcoding";
    else if(part=="transcode"&&d.video=="copy"&&d.audio=="copy")d.mode="Direct Stream";
    else if(part=="transcode")d.mode="Transcoding";
    else if(part=="directplay"||part=="directPlay")d.mode="Direct Play";
    else if(part=="copy"||part=="directstream"||part=="directStream"||(d.video=="copy"&&d.audio=="copy"))d.mode="Direct Stream";
    const auto v=str(m,"videoCodec"),a=str(m,"audioCodec"),container=str(m,"container");
    d.container=container;
    if(!v.empty())d.output+=v;
    if(!a.empty())d.output+=(d.output.empty()?"":" / ")+a;
    if(!container.empty())d.output+=(d.output.empty()?"":" / ")+container;
    if(m.get("width").as_int()>0&&m.get("height").as_int()>0)d.output+=" / "+std::to_string(m.get("width").as_int())+"x"+std::to_string(m.get("height").as_int());
    if(m.get("bitrate").as_int()>0)d.output+=" / "+std::to_string(m.get("bitrate").as_int())+" kbps";
    return d;
}
Result<PlexServer::PlaybackDecision> PlexServer::active_playback(const std::string& key,const std::string& session,int part_id) {
    net::HttpRequest rq;rq.url=base_+"/status/sessions";rq.headers=common_headers(id_,token_);
    rq.timeout_ms=2000;rq.max_body_bytes=2*1024*1024;rq.follow_redirects=false;
    auto response=http_.send(rq);
    if(!response.ok())return Result<PlaybackDecision>::fail("session information unavailable",response.status);
    auto j=util::parse_json(response.body);
    if(!j)return Result<PlaybackDecision>::fail("invalid session JSON");
    const auto& items=j->get("MediaContainer").get("Metadata");
    const util::Json* match=nullptr;
    bool ambiguous=false;
    for(const auto& m:items.items()) {
        const auto& p=m.get("Player"); const auto& s=m.get("Session");
        const auto& k=m.get("ratingKey");
        if((k.is_number()?std::to_string(k.as_int()):k.as_string())!=key || p.get("machineIdentifier").as_string()!=id_.client_id)continue;
        if(!session.empty()&&s.get("id").as_string()==session){match=&m;ambiguous=false;break;}
        // Session IDs are not always the client-provided identifier. Only accept an unambiguous client/item match.
        if(match)ambiguous=true;
        match=&m;
    }
    if(ambiguous)return Result<PlaybackDecision>::fail("multiple matching sessions");
    if(!match)return Result<PlaybackDecision>::fail("session not reported by server");
    auto root=util::Json::object(), mc=util::Json::object(), arr=util::Json::array();
    arr.push(*match);mc.set("Metadata",std::move(arr));root.set("MediaContainer",std::move(mc));
    auto d=parse_playback_decision(root.dump(),part_id);
    const auto& ts=match->get("TranscodeSession");
    if(ts.is_object()) {
        const auto v=ts.get("videoDecision").as_string(),a=ts.get("audioDecision").as_string();
        if(!v.empty())d.video=v;
        if(!a.empty())d.audio=a;
        if(d.video=="transcode"||d.audio=="transcode")d.mode="Transcoding";
        else if(d.video=="copy"&&d.audio=="copy")d.mode="Direct Stream";
        const auto vc=ts.get("videoCodec").as_string(), ac=ts.get("audioCodec").as_string();
        if(!vc.empty()||!ac.empty())d.output=vc+" / "+ac;
        const auto w=ts.get("width").as_int(),h=ts.get("height").as_int();
        if(w>0&&h>0)d.output+=" / "+std::to_string(w)+"x"+std::to_string(h);
    }
    if(d.mode=="Server decision unavailable")return Result<PlaybackDecision>::fail("session decision not reported");
    return Result<PlaybackDecision>::ok(std::move(d));
}
Result<std::string> PlexServer::transcode_url(const MediaItem& item,const TranscodeOptions& opts){
    auto r=transcode_decision(item,opts);
    if(!r)return Result<std::string>::fail(r.error,r.http_status);
    return Result<std::string>::ok(std::move(r->url));
}
}  // namespace plex
