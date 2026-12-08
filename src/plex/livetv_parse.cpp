#include <algorithm>
#include <cstdlib>
#include <cmath>
#include "util/log.h"

#include "plex/livetv.h"
#include "plex/parse.h"
#include "util/strutil.h"

namespace plex {
using util::Json;

namespace {

// Plex serialises single children as an object and several as an array.
std::vector<const Json*> list_of(const Json& j) {
    std::vector<const Json*> out;
    if (j.is_array()) for (const Json& e : j.items()) out.push_back(&e);
    else if (j.is_object()) out.push_back(&j);
    return out;
}
const Json* first_of(const Json& j) { auto l = list_of(j); return l.empty() ? nullptr : l.front(); }

std::string str_any(const Json& j) {
    if (j.is_string()) return j.as_string();
    if (j.is_integer()) return std::to_string(j.as_int());
    if (j.is_number()) return util::Json::number(j.as_double()).dump();
    if (j.is_bool()) return j.as_bool() ? "true" : "false";
    return {};
}
std::string pick_str(std::initializer_list<const Json*> js) {
    for (const Json* j : js) { std::string s = str_any(*j); if (!s.empty()) return s; }
    return {};
}
// Subscription templates and saved rules may carry URL-encoded channel hints.
std::string decode_parameter(std::string_view s){
    auto digit=[](char c){return c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:c>='A'&&c<='F'?c-'A'+10:-1;};
    std::string out;
    for(size_t i=0;i<s.size();++i){
        if(s[i]=='%'&&i+2<s.size()&&digit(s[i+1])>=0&&digit(s[i+2])>=0){out+=char(digit(s[i+1])*16+digit(s[i+2]));i+=2;}
        else out+=s[i]=='+'?' ':s[i];
    }
    return out;
}
void read_rule_parameters(RecordingRule& r,std::string_view query){
    if(!query.empty()&&query.front()=='?')query.remove_prefix(1);
    while(!query.empty()){
        auto end=query.find('&');auto part=query.substr(0,end);auto eq=part.find('=');
        if(eq!=std::string_view::npos){
            auto key=decode_parameter(part.substr(0,eq));auto value=decode_parameter(part.substr(eq+1));
            auto open=key.find('[');if(open!=std::string::npos&&key.back()==']')key=key.substr(open+1,key.size()-open-2);
            if(r.channel_id.empty()&&(key=="channelIdentifier"||key=="channelKey"||key=="channelId"||key=="channel"))r.channel_id=value;
            if(r.channel_name.empty()&&(key=="channelNumber"||key=="channelCallSign"||key=="channelTitle"||key=="channelVcn"))r.channel_name=value;
        }
        if(end==std::string_view::npos)break;
        query.remove_prefix(end+1);
    }
}
bool flex_bool(const Json& j) {
    if (j.is_bool()) return j.as_bool();
    if (j.is_number()) return j.as_int() != 0;
    if (j.is_string()) return j.as_string() == "1" || j.as_string() == "true";
    return false;
}
bool has_key(const Json& j) { return !j.is_null(); }

}  // namespace

double Channel::number_value() const {
    if (number.empty()) return 1e9;
    char* end = nullptr;
    const double v = std::strtod(number.c_str(), &end);
    return end == number.c_str() || !std::isfinite(v) || v<0 ? 1e9 : v;
}

std::string Program::display_subtitle() const {
    if (type == "episode" || !grandparent_title.empty()) {
        std::string s;
        if (parent_index > 0 || index > 0) s = std::string("S") + std::to_string(parent_index) + std::string("E") + std::to_string(index) + "  ";
        return s + title;
    }
    return {};
}

std::vector<EpgProvider> parse_epg_providers(const Json& root) {
    std::vector<EpgProvider> out;
    for (const Json& p : root.get("MediaContainer").get("MediaProvider").items()) {
        const std::string ident = p.get("identifier").as_string();
        if (ident.empty() || p.get("protocols").as_string().find("livetv") == std::string::npos) continue;
        for (const Json* f : list_of(p.get("Feature")))
            if (f->get("type").as_string() == "grid" && !f->get("key").as_string().empty())
                out.push_back({ident, f->get("key").as_string(), str_any(p.get("id"))});
    }
    return out;
}

std::vector<Dvr> parse_dvrs(const Json& root) {
    std::vector<Dvr> out;
    const Json& root_mappings = root.get("MediaContainer").get("ChannelMapping");
    const auto dvrs=list_of(root.get("MediaContainer").get("Dvr"));
    for (const Json* d : dvrs) {
        Dvr v;
        v.key = str_any(d->get("key"));
        v.lineup = d->get("lineup").as_string();
        v.lineup_title = d->get("lineupTitle").as_string();
        const auto& mappings=has_key(d->get("ChannelMapping"))?d->get("ChannelMapping"):dvrs.size()==1?root_mappings:util::Json::null();
        v.has_mappings=mappings.is_array()||mappings.is_object();
        for (const Json* m : list_of(mappings)) {
            v.has_mappings = true;
            const std::string ck = str_any(m->get("channelKey"));
            if (!ck.empty() && (!has_key(m->get("enabled")) || flex_bool(m->get("enabled")))) v.enabled_channels.push_back(ck);
        }
        if (!v.key.empty()) out.push_back(std::move(v));
    }
    return out;
}

std::vector<Channel> parse_channels(const Json& root) {
    const Json& mc = root.get("MediaContainer");
    const Json& list = has_key(mc.get("Channel")) ? mc.get("Channel") : mc.get("Metadata");
    std::vector<Channel> out;
    for (const Json* c : list_of(list)) {
        Channel ch;
        ch.key = pick_str({&c->get("key"), &c->get("ratingKey"), &c->get("identifier"), &c->get("id"), &c->get("channelIdentifier")});
        ch.identifier = pick_str({&c->get("identifier"), &c->get("id"), &c->get("channelIdentifier")});
        ch.title = pick_str({&c->get("title"), &c->get("callSign")});
        ch.number = pick_str({&c->get("number"), &c->get("channelNumber"), &c->get("channelVcn"), &c->get("vcn")});
        ch.thumb = c->get("thumb").as_string();
        ch.hd = flex_bool(c->get("hd"));
        if (!ch.key.empty()) out.push_back(std::move(ch));
    }
    std::stable_sort(out.begin(), out.end(), [](const Channel& a, const Channel& b) { return a.number_value() < b.number_value(); });
    return out;
}

namespace {
// `media` is the Media entry carrying this airing's timing (guide metadata may hold several).
Program make_program(const Json& m, const Json* media, bool media_authoritative) {
    auto pick_int = [&](const char* k) -> int64_t {
        const Json& a = media ? media->get(k) : util::Json::null();
        const Json& b = m.get(k);
        const Json& first = media_authoritative ? a : b;
        const Json& second = media_authoritative ? b : a;
        if (has_key(first)) return flex_int(first);
        return flex_int(second);
    };
    auto pick_s = [&](const char* k) -> std::string {
        const std::string a = media ? str_any(media->get(k)) : std::string();
        const std::string b = str_any(m.get(k));
        return media_authoritative ? (a.empty() ? b : a) : (b.empty() ? a : b);
    };
    Program p;
    p.key = m.get("key").as_string();
    p.rating_key = str_any(m.get("ratingKey"));
    p.guid = m.get("guid").as_string();
    p.title = m.get("title").as_string();
    p.summary = m.get("summary").as_string();
    p.type = m.get("type").as_string();
    p.year = static_cast<int>(flex_int(m.get("year")));
    p.begins_at = pick_int("beginsAt");
    p.ends_at = pick_int("endsAt");
    p.grandparent_title = m.get("grandparentTitle").as_string();
    p.parent_title = m.get("parentTitle").as_string();
    p.index = static_cast<int>(flex_int(m.get("index")));
    p.parent_index = static_cast<int>(flex_int(m.get("parentIndex")));
    p.thumb = m.get("thumb").as_string().empty() ? m.get("grandparentThumb").as_string() : m.get("thumb").as_string();
    p.art = m.get("art").as_string();
    std::string chan = pick_s("channelIdentifier");
    if (chan.empty()) if (const Json* c = first_of(m.get("Channel"))) chan = str_any(c->get("id"));
    p.channel_id = chan;
    p.channel_call_sign = pick_s("channelCallSign");
    p.live = flex_bool(m.get("live"));
    for(const auto* g:list_of(m.get("Genre"))) {auto tag=g->get("tag").as_string();if(!tag.empty())p.genres.push_back(std::move(tag));}
    p.subscription_id = str_any(m.get("subscriptionID"));
    p.grandparent_subscription_id = str_any(m.get("grandparentSubscriptionID"));
    return p;
}

void add_programs(const Json& list, std::vector<Program>& out) {
    for (const Json& m : list.items()) {
        const auto medias = list_of(m.get("Media"));
        if (medias.size() > 1) for (const Json* md : medias) out.push_back(make_program(m, md, true));  // back-to-back airings
        else out.push_back(make_program(m, medias.empty() ? nullptr : medias.front(), false));
    }
}
}  // namespace

std::vector<Program> parse_programs(const Json& root) {
    std::vector<Program> out;
    const Json& mc = root.get("MediaContainer");
    add_programs(mc.get("Metadata"), out);
    for (const Json& hub : mc.get("Hub").items()) add_programs(hub.get("Metadata"), out);
    out.erase(std::remove_if(out.begin(), out.end(), [](const Program& p) { return p.channel_id.empty() || p.ends_at <= p.begins_at; }), out.end());
    return out;
}

std::optional<CaptureBuffer> parse_capture_buffer(const Json& session) {
    auto number=[](const Json& j)->std::optional<double>{
        double v=0;
        if(j.is_number())v=j.as_double();
        else if(j.is_string()){
            auto text=j.as_string();char* end=nullptr;
            v=std::strtod(text.c_str(),&end);
            if(end==text.c_str()||end!=text.c_str()+text.size())return {};
        }else return {};
        if(!std::isfinite(v))return {};
        return v;
    };
    const auto origin=number(session.get("timeStamp")),lo=number(session.get("minOffsetAvailable")),hi=number(session.get("maxOffsetAvailable"));
    if(!origin||!lo||!hi||*origin<=0||*origin>1e11||*lo<0||*hi<*lo||*hi>2147483647.0)return {};
    return CaptureBuffer{*origin,*lo,*hi};
}

std::optional<TuneResult> parse_tune(const Json& root, std::string* error) {
    const Json& mc = root.get("MediaContainer");
    const int64_t status = flex_int(mc.get("status"), 0);
    if (status != 0 && status != 200) {
        if (error) *error = mc.get("message").as_string().empty() ? "the server refused to tune this channel" : mc.get("message").as_string();
        return std::nullopt;
    }
    TuneResult t;
    const Json* meta = nullptr;
    if (const Json* sub = first_of(mc.get("MediaSubscription"))) {
        if (const Json* tl = first_of(sub->get("Timeline")))
            if (const Json* m0 = first_of(tl->get("Metadata")))
                if (const Json* md = first_of(m0->get("Media"))) t.begins_at = flex_int(md->get("beginsAt"));
        if (const Json* op = first_of(sub->get("MediaGrabOperation"))) meta = first_of(op->get("Metadata"));
    }
    if (!meta) meta = first_of(mc.get("Metadata"));
    if (!meta) { if (error) *error = mc.get("message").as_string().empty() ? "no session in the tune response" : mc.get("message").as_string(); return std::nullopt; }
    t.session_path = meta->get("key").as_string();
    if (t.session_path.empty()) { if (error) *error = "no session path in the tune response"; return std::nullopt; }
    t.rating_key = str_any(meta->get("ratingKey"));
    t.title = meta->get("title").as_string();
    t.duration_ms = flex_int(meta->get("duration"));
    const Json* ts = first_of(has_key(mc.get("TranscodeSession")) ? mc.get("TranscodeSession") : meta->get("TranscodeSession"));
    if (ts) t.buffer = parse_capture_buffer(*ts);
    if (const Json* md = first_of(meta->get("Media"))) {
        if (t.begins_at == 0) t.begins_at = flex_int(md->get("beginsAt"));
        if (t.duration_ms == 0) t.duration_ms = flex_int(md->get("duration"));
    }
    return t;
}

StartChoice decide_start(const TuneResult& tune, int64_t program_begins_at, int64_t now_epoch) {
    StartChoice c;
    if (!tune.buffer || program_begins_at <= 0) return c;
    const CaptureBuffer& b = *tune.buffer;
    const int64_t offset_program_start = program_begins_at - static_cast<int64_t>(b.started_at + 0.5);
    // The buffer started before the program did (positive offset) and the program began over a minute ago.
    const bool use_program_start = offset_program_start > 0 && now_epoch - program_begins_at > 60;
    const int64_t effective_start = std::clamp(use_program_start ? program_begins_at : b.seekable_start_epoch(), b.seekable_start_epoch(), b.seekable_end_epoch());
    const int64_t elapsed = now_epoch - effective_start;
    const auto lo=static_cast<int64_t>(std::ceil(b.seek_start_s)),hi=static_cast<int64_t>(std::floor(b.seek_end_s));
    if (elapsed > 60 && b.seekable_end_epoch()>effective_start && hi>=lo) {
        c.offer_from_start = true;
        c.minutes_ago = elapsed / 60;
        c.offset_seconds = static_cast<int>(std::clamp(effective_start - static_cast<int64_t>(b.started_at + 0.5), lo,hi));
    }
    return c;
}

std::string subscription_id(std::string_view key) {
    constexpr std::string_view prefix="/media/subscriptions/";
    if(key.starts_with(prefix))key.remove_prefix(prefix.size());
    if(key.empty()||key.size()>32||!std::all_of(key.begin(),key.end(),[](char c){return c>='0'&&c<='9';}))return {};
    return std::string(key);
}

static std::vector<RecordingPreference> recording_options(const Json& sub) {
    std::vector<RecordingPreference> out;
    for (const auto* st:list_of(sub.get("Setting"))) {
        if(out.size()>=64 || flex_bool(st->get("hidden")))continue;
        RecordingPreference p;
        p.id=st->get("id").as_string();p.label=st->get("label").as_string();p.summary=st->get("summary").as_string();
        if(p.id.empty()||p.label.empty()||std::any_of(out.begin(),out.end(),[&](const auto& old){return old.id==p.id;}))continue;
        p.value=has_key(st->get("value"))?str_any(st->get("value")):str_any(st->get("default"));
        const auto values=st->get("enumValues").as_string();
        size_t pos=0;
        while(pos<values.size()&&p.choices.size()<100){
            auto end=values.find('|',pos);
            auto entry=values.substr(pos,end==std::string::npos?end:end-pos);
            auto colon=entry.find(':');
            if(colon!=std::string::npos){
                // The enum's key is the protocol value, its label may be URL-escaped.
                auto value=entry.substr(0,colon);auto label=decode_parameter(entry.substr(colon+1));
                if(!label.empty()&&std::none_of(p.choices.begin(),p.choices.end(),[&](const auto& c){return c.first==value;}))p.choices.emplace_back(std::move(value),std::move(label));
            }
            if(end==std::string::npos)break;
            pos=end+1;
        }
        if(p.choices.empty()&&st->get("type").as_string()=="bool"){
            // Preserve numeric versus true/false spelling used by this server.
            if(p.value=="true"||p.value=="false")p.choices={{"false","Off"},{"true","On"}};
            else if(p.value=="0"||p.value=="1")p.choices={{"0","Off"},{"1","On"}};
        }
        const bool seconds=p.id=="startOffsetSeconds"||p.id=="endOffsetSeconds";
        if(p.choices.empty()&&(seconds||p.id=="startOffsetMinutes"||p.id=="endOffsetMinutes")){
            for(int n=0;n<=120;++n)p.choices.emplace_back(std::to_string(seconds?n*60:n),std::to_string(n)+" min");
        }
        if(p.choices.empty())continue;
        if(std::none_of(p.choices.begin(),p.choices.end(),[&](const auto& c){return c.first==p.value;}))p.choices.insert(p.choices.begin(),{p.value,p.value.empty()?"Server default":p.value});
        out.push_back(std::move(p));
    }
    return out;
}
std::vector<RuleTemplate> parse_rule_templates(const Json& root) {
    std::vector<RuleTemplate> out;
    for (const Json* tpl : list_of(root.get("MediaContainer").get("SubscriptionTemplate")))
        for (const Json* sub : list_of(tpl->get("MediaSubscription"))) {
            RuleTemplate r;
            r.key = str_any(sub->get("key"));
            r.title = sub->get("title").as_string();
            r.parameters = sub->get("parameters").as_string();
            r.airings_type = sub->get("airingsType").as_string();
            r.type = static_cast<int>(flex_int(sub->get("type")));
            r.target_section = static_cast<int>(flex_int(sub->get("targetLibrarySectionID")));
            r.target_location = static_cast<int>(flex_int(sub->get("targetSectionLocationID")));
            r.selected = flex_bool(sub->get("selected"));
            r.options=recording_options(*sub);
            for (const Json* st : list_of(sub->get("Setting"))) {
                const std::string id = st->get("id").as_string();
                if (id.empty()) continue;
                std::string v = has_key(st->get("value")) ? str_any(st->get("value")) : str_any(st->get("default"));
                r.prefs.emplace_back(id, std::move(v));
            }
            out.push_back(std::move(r));
        }
    return out;
}

std::string RecordingRule::describe() const {
    if (type == 4) return "Records a single airing";
    if (airings_type == "new") return "Records new episodes only";
    if (airings_type == "all") return "Records every airing, including reruns";
    return type == 2 ? "Records the series" : "Recording rule";
}

namespace {
Grab parse_grab(const Json& g) {
    Grab x;
    x.id = pick_str({&g.get("id"), &g.get("key")});
    x.status = g.get("status").as_string();
    x.subscription_id=subscription_id(pick_str({&g.get("mediaSubscriptionID"),&g.get("subscriptionID"),&g.get("subscriptionId")}));
    x.reason=util::redact_secrets(pick_str({&g.get("errorMessage"),&g.get("error"),&g.get("message"),&g.get("reason"),&g.get("statusText")}));
    x.begins_at=flex_int(g.get("beginsAt"));x.ends_at=flex_int(g.get("endsAt"));
    x.title=g.get("title").as_string();
    x.channel_id=pick_str({&g.get("channelIdentifier"),&g.get("channelKey"),&g.get("channelId"),&g.get("channel")});
    x.channel_name=pick_str({&g.get("channelTitle"),&g.get("channelCallSign"),&g.get("channelName"),&g.get("channelNumber")});
    x.percent = g.get("percent").is_string() ? std::strtod(g.get("percent").as_string().c_str(), nullptr) : g.get("percent").as_double();
    x.percent=std::isfinite(x.percent)?std::clamp(x.percent,0.0,100.0):0.0;
    if (const Json* m = first_of(g.get("Metadata"))) {
        x.title = m->get("grandparentTitle").as_string().empty() ? m->get("title").as_string() : m->get("grandparentTitle").as_string();
        if (!m->get("grandparentTitle").as_string().empty()) {
            const int s = static_cast<int>(flex_int(m->get("parentIndex"))), e = static_cast<int>(flex_int(m->get("index")));
            x.subtitle = (s > 0 || e > 0 ? std::string("S") + std::to_string(s) + std::string("E") + std::to_string(e) + "  " : std::string()) + m->get("title").as_string();
        }
        x.rating_key = str_any(m->get("ratingKey"));
        if (const Json* md = first_of(m->get("Media"))) {
            x.begins_at = flex_int(md->get("beginsAt"),x.begins_at); x.ends_at = flex_int(md->get("endsAt"),x.ends_at);
            if(x.channel_id.empty())x.channel_id=pick_str({&md->get("channelIdentifier"),&md->get("channelKey"),&md->get("channelId"),&md->get("channelID"),&md->get("channel"),&m->get("channelIdentifier"),&m->get("channelKey"),&m->get("channelId")});
            if(x.channel_name.empty())x.channel_name=pick_str({&md->get("channelCallSign"),&md->get("channelTitle"),&md->get("channelName"),&m->get("channelCallSign"),&md->get("channelNumber"),&md->get("channelVcn"),&m->get("channelNumber")});
        }
        if(const Json* ch=first_of(m->get("Channel"))){if(x.channel_id.empty())x.channel_id=pick_str({&ch->get("identifier"),&ch->get("id"),&ch->get("key")});if(x.channel_name.empty())x.channel_name=pick_str({&ch->get("title"),&ch->get("callSign"),&ch->get("number")});}
    }
    if(x.title.empty())x.title="Recording";
    return x;
}
}  // namespace

std::string Grab::status_label() const {
    if(recording_now())return "Recording";
    if(completed())return "Completed";
    if(failed())return "Failed";
    if(cancelled())return "Cancelled";
    if(conflicting())return "Conflict";
    if(status=="scheduled")return "Scheduled";
    if(status=="pending")return "Pending";
    return status.empty()?"Unknown":status;
}
bool Grab::same_airing(const Grab& other) const {
    if(!id.empty()&&!other.id.empty())return id==other.id;
    return !subscription_id.empty()&&subscription_id==other.subscription_id&&!rating_key.empty()&&rating_key==other.rating_key&&
        !channel_id.empty()&&channel_id==other.channel_id&&begins_at>0&&begins_at==other.begins_at;
}

std::vector<RecordingRule> parse_rules(const Json& root) {
    std::vector<RecordingRule> out;
    for (const Json* s : list_of(root.get("MediaContainer").get("MediaSubscription"))) {
        RecordingRule r;
        r.key = pick_str({&s->get("key"), &s->get("id")});
        r.title = s->get("title").as_string();
        r.airings_type = s->get("airingsType").as_string();
        r.type = static_cast<int>(flex_int(s->get("type")));
        r.library_title = s->get("librarySectionTitle").as_string();
        r.channel_id=pick_str({&s->get("channelIdentifier"),&s->get("channelKey"),&s->get("channelId"),&s->get("channel")});
        r.channel_name=pick_str({&s->get("channelTitle"),&s->get("channelCallSign"),&s->get("channelName"),&s->get("channelNumber")});
        auto read_channel=[&](const Json& node){
            if(r.channel_id.empty())r.channel_id=pick_str({&node.get("channelIdentifier"),&node.get("channelKey"),&node.get("channelId"),&node.get("channel")});
            if(r.channel_name.empty())r.channel_name=pick_str({&node.get("channelTitle"),&node.get("channelCallSign"),&node.get("channelName"),&node.get("channelNumber"),&node.get("channelVcn")});
            if(const auto* ch=first_of(node.get("Channel"))){
                if(r.channel_id.empty())r.channel_id=pick_str({&ch->get("identifier"),&ch->get("key"),&ch->get("id")});
                if(r.channel_name.empty())r.channel_name=pick_str({&ch->get("title"),&ch->get("callSign"),&ch->get("number")});
            }
        };
        read_channel(*s);read_channel(s->get("Preferences"));read_channel(s->get("prefs"));
        for(const auto* m:list_of(s->get("Metadata"))){read_channel(*m);for(const auto* md:list_of(m->get("Media")))read_channel(*md);}
        for(const auto* st:list_of(s->get("Setting"))){
            const auto id=st->get("id").as_string();const auto value=str_any(st->get("value"));
            if(r.channel_id.empty()&&(id=="channelIdentifier"||id=="channelKey"||id=="channelId"||id=="channel"))r.channel_id=value;
            if(r.channel_name.empty()&&(id=="channelNumber"||id=="channelCallSign"||id=="channelTitle"))r.channel_name=value;
        }
        r.options=recording_options(*s);
        read_rule_parameters(r,s->get("parameters").as_string());
        r.created_at = flex_int(s->get("createdAt"));
        r.storage_total = flex_int(s->get("storageTotal"));
        for (const Json* g : list_of(s->get("MediaGrabOperation"))) {
            Grab x = parse_grab(*g);
            if(x.subscription_id.empty())x.subscription_id=subscription_id(r.key);
            if (!x.id.empty()||(!x.rating_key.empty()&&x.begins_at>0)) r.upcoming.push_back(std::move(x));
        }
        std::sort(r.upcoming.begin(), r.upcoming.end(), [](const Grab& a, const Grab& b) { return a.begins_at < b.begins_at; });
        if (!r.key.empty()) out.push_back(std::move(r));
    }
    return out;
}

std::vector<Grab> parse_grabs(const Json& root) {
    std::vector<Grab> out;
    for (const Json* g : list_of(root.get("MediaContainer").get("MediaGrabOperation"))) {
        Grab x = parse_grab(*g);
        if (!x.id.empty()||(!x.rating_key.empty()&&x.begins_at>0)) out.push_back(std::move(x));
    }
    std::sort(out.begin(), out.end(), [](const Grab& a, const Grab& b) { return a.begins_at < b.begins_at; });
    return out;
}

RecordingSchedule organize_recordings(const std::vector<RecordingRule>& rules,const std::vector<Grab>& scheduled) {
    RecordingSchedule out;
    auto merge=[&](Grab g,bool from_schedule){
        // Scheduled endpoint is authoritative for upcoming rows; also include terminal
        // and explicit conflict operations reported in individual subscriptions.
        if(!from_schedule&&!g.historical()&&!g.conflicting())return;
        auto& dst=g.historical()?out.history:out.upcoming;
        auto& other=g.historical()?out.upcoming:out.history;
        if(!from_schedule&&std::any_of(other.begin(),other.end(),[&](const auto& old){return old.same_airing(g);}))return;
        auto it=std::find_if(dst.begin(),dst.end(),[&](const auto& old){return old.same_airing(g);});
        if(it==dst.end()){dst.push_back(std::move(g));return;}
        if(it->id.empty())it->id=g.id;
        if(it->subscription_id.empty())it->subscription_id=g.subscription_id;
        if(it->reason.empty())it->reason=g.reason;
    };
    for(auto g:scheduled){
        // Enrich an existing operation with a captured parent rule identity (never by title).
        for(const auto& rule:rules)for(const auto& candidate:rule.upcoming)
            if(g.same_airing(candidate)){if(g.subscription_id.empty())g.subscription_id=subscription_id(rule.key);if(g.reason.empty())g.reason=candidate.reason;if(g.id.empty())g.id=candidate.id;}
        merge(std::move(g),true);
    }
    for(const auto& rule:rules)for(auto g:rule.upcoming){if(g.subscription_id.empty())g.subscription_id=subscription_id(rule.key);merge(std::move(g),false);}
    std::stable_sort(out.upcoming.begin(),out.upcoming.end(),[](const auto& a,const auto& b){return a.begins_at<b.begins_at;});
    std::stable_sort(out.history.begin(),out.history.end(),[](const auto& a,const auto& b){return a.begins_at>b.begins_at;});
    return out;
}

}  // namespace plex
