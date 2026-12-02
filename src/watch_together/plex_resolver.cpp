// Plezy interoperability reference: lib/watch_together/services/{media_descriptor,library_resolver}.dart
// and lib/media/title_copies.dart. Native implementation; protocol decisions remain in owp/.
#include "watch_together/plex_resolver.h"
#include "owp/room_code.h"
#include <algorithm>
#include <regex>
#include <set>
#include <limits>
#include <iterator>

namespace watch_together {
using J = util::Json;
namespace {
const plex::MediaVersion* version_of(const Copy& c) {
    return c.version && *c.version < c.item.versions.size() ? &c.item.versions[*c.version] : nullptr;
}
std::string version_id(const Copy& c) {
    auto v = version_of(c);
    return v ? v->id : "";
}
bool numeric(const std::string& s) {
    return !s.empty() && s.size() <= 12 && s.find_first_not_of("0123456789") == std::string::npos;
}
bool valid_id(const std::string& k, const std::string& v) {
    if (k == "imdb") return v.starts_with("tt") && numeric(v.substr(2));
    static const std::regex plex_guid("plex://(movie|show|season|episode)/[A-Za-z0-9]{1,64}");
    if (k == "plex") return std::regex_match(v, plex_guid);
    return (k == "tmdb" || k == "tvdb" || k == "anidb") && numeric(v);
}
// Preserve UTF-8, remove protocol-forbidden characters, fold ASCII whitespace.
std::string clean(const std::string& s) {
    std::vector<uint32_t> cps;
    if (!owp::decode_utf8(s, cps)) return {};
    std::string out;
    size_t at = 0;
    bool space = false;
    for (auto cp : cps) {
        size_t n = cp < 0x80 ? 1 : cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4;
        if (cp == 32 || (cp >= 9 && cp <= 13)) space = !out.empty();
        else if (!owp::is_forbidden_codepoint(cp)) {
            if (space) out += ' ';
            space = false;
            out.append(s, at, n);
        }
        at += n;
    }
    return out;
}
std::string base_name(const std::string& s) {
    auto p = s.find_last_of("/\\");
    auto n = clean(s.substr(p == std::string::npos ? 0 : p + 1));
    return n == "." || n == ".." ? "" : n;
}
// ASCII case/punctuation folding; non-ASCII bytes are preserved. Full Unicode
// case folding would need a portable Unicode dependency, not available in core.
std::string fold(const std::string& s) {
    std::string out;
    for (unsigned char c : clean(s)) {
        if (c >= 'A' && c <= 'Z') out += static_cast<char>(c + 32);
        else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c >= 128) out += static_cast<char>(c);
    }
    return out;
}
bool shares(const owp::IdMap& a, const owp::IdMap& b) {
    for (auto& [k,v] : a) for (auto& [x,y] : b)
        if (k == x && v == y && valid_id(k,v)) return true;
    return false;
}
bool conflicts(const owp::IdMap& a, const owp::IdMap& b) {
    // Plezy's fallback compares external IDs, not primary Plex agent GUIDs.
    for (auto& [k,v] : a) for (auto& [x,y] : b)
        if (k != "plex" && k == x && v != y && valid_id(k,v)) return true;
    return false;
}
bool safe_key(const std::string& s) {
    return !s.empty() && s.size() <= 32 && s.find_first_not_of("0123456789") == std::string::npos;
}
std::string prefixes(const owp::IdMap& ids) {
    std::string out;
    auto add = [&](std::string v) { if (!out.empty()) out += ','; out += v; };
    for (auto& [k,v] : ids) if (valid_id(k,v)) {
        if (k == "plex") { add(v); continue; }
        if (k == "imdb") add("com.plexapp.agents.imdb://" + v + "?");
        if (k == "tmdb") add("com.plexapp.agents.themoviedb://" + v + "?");
        if (k == "tvdb") add("com.plexapp.agents.thetvdb://" + v + "?");
        add("com.plexapp.agents.hama://" + k + "-" + v + "?");
        if (k == "tmdb") add("com.plexapp.agents.hama://tsdb-" + v + "?");
        if (k == "tvdb") for (int i = 2; i <= 9; ++i) add("com.plexapp.agents.hama://tvdb" + std::to_string(i) + "-" + v + "?");
    }
    return out;
}
bool stopped(const Cancelled& c) { return c && c(); }
} // namespace

owp::IdMap catalogue_ids(const plex::MediaItem& item) {
    owp::IdMap out;
    auto add = [&](std::string k, std::string v) {
        if (valid_id(k,v) && std::none_of(out.begin(), out.end(), [&](auto& p) { return p.first == k; }))
            out.emplace_back(std::move(k), std::move(v));
    };
    auto parse = [&](const std::string& g) {
        auto p = g.find("://");
        if (p == std::string::npos) return;
        auto k = g.substr(0,p), v = g.substr(p+3);
        if (k == "plex") { add(k,g); return; }
        v = v.substr(0,v.find('?'));
        if (k == "com.plexapp.agents.imdb") k = "imdb";
        if (k == "com.plexapp.agents.themoviedb") k = "tmdb";
        if (k == "com.plexapp.agents.thetvdb") k = "tvdb";
        if (k == "com.plexapp.agents.hama") {
            auto d = v.find('-');
            if (d == std::string::npos) return;
            k = v.substr(0,d); v = v.substr(d+1);
            if (k == "tsdb") k = "tmdb";
            if (k == "imdb" && numeric(v)) v = "tt" + v;
            if (k.size() == 5 && k.starts_with("tvdb") && k.back() >= '2' && k.back() <= '9') k = "tvdb";
        }
        add(k,v);
    };
    for (auto& g : item.guids) parse(g);
    parse(item.guid);
    return out;
}

std::string Copy::ref() const {
    // A tuple rather than delimiter concatenation, so local identities cannot collide.
    J a = J::array();
    if(is_emby()){
        a.push(J::string("emby"));a.push(J::string(item.source.key()));a.push(J::string(item.rating_key));a.push(J::string(emby_source_id));
    }else{a.push(J::string(server_id)); a.push(J::string(item.rating_key)); a.push(J::string(version_id(*this)));}
    return a.dump();
}
std::optional<int64_t> Copy::duration() const {
    if(is_emby())return owp::duration_counts(emby_duration)?emby_duration:std::nullopt;
    if (version && !version_of(*this)) return {};
    if (auto v = version_of(*this)) {
        int64_t sum = 0;
        bool known = !v->parts.empty();
        for (auto& p : v->parts) {
            if (p.duration_ms <= 0 || p.duration_ms > owp::kMaxPositionMs - sum) { known = false; break; }
            sum += p.duration_ms;
        }
        if (known) return sum;
        if (owp::duration_counts(v->duration_ms)) return v->duration_ms;
    }
    if (item.versions.size() <= 1 && owp::duration_counts(item.duration_ms)) return item.duration_ms;
    return {};
}
owp::Candidate Copy::candidate() const {
    owp::Candidate c;
    c.id = c.ref = ref(); c.duration_ms = duration(); c.can_probe = !c.duration_ms;
    if(is_emby()){c.size_bytes=emby_size;c.can_probe=false;return c;}
    auto v = version_of(*this);
    if (!v) return c;
    int64_t size = 0;
    bool known = !v->parts.empty();
    for (auto& p : v->parts) {
        if (!p.size_known || p.size < 0 || p.size > std::numeric_limits<int64_t>::max() - size) { known = false; break; }
        size += p.size;
    }
    if (known && size <= owp::kMaxInt) c.size_bytes = size;
    if (v->parts.size() == 1) c.name = base_name(v->parts[0].file);
    return c;
}
std::optional<plex::MediaItem> Copy::playback_item() const {
    if(!item.source.legacy_plex()&&(item.source.kind!=provider::Kind::Plex||!item.source.valid()||item.source.server!=server_id))return {};
    auto selected = item;
    auto v = version_of(*this);
    if (!v) {
        if (version || !item.versions.empty() || item.parts.empty()) return {};
        return selected;
    }
    if (v->parts.empty()) return {};
    selected.parts = v->parts;
    selected.media_index = *version;
    selected.duration_ms = duration().value_or(0);
    selected.video_resolution = v->video_resolution; selected.video_codec = v->video_codec;
    selected.audio_codec = v->audio_codec; selected.container = v->container;
    selected.hdr = v->hdr;
    selected.bitrate_kbps = v->bitrate_kbps; selected.width = v->width; selected.height = v->height;
    return selected;
}
std::optional<owp::Media> describe(const Copy& c, const std::optional<plex::MediaItem>& show, std::optional<int64_t> player_duration) {
    if(c.is_emby()){
        auto safe=[](const std::string& id){return !id.empty()&&id.size()<=512&&id.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_")==std::string::npos;};
        if(!c.item.source.valid()||c.item.source.server!=c.server_id||!safe(c.item.rating_key)||!safe(c.emby_source_id)||c.version||!c.duration()||(c.item.type!="movie"&&c.item.type!="episode"))return {};
    }else{
        if(!c.item.source.legacy_plex()&&(c.item.source.kind!=provider::Kind::Plex||!c.item.source.valid()||c.item.source.server!=c.server_id))return {};
        if(!c.item.playable()||c.server_id.empty()||!safe_key(c.item.rating_key)||(c.version&&!version_of(c))||(!c.version&&c.item.versions.size()>1))return {};
    }
    if(show&&!show->source.legacy_plex()&&show->source!=c.item.source)return {};
    owp::Media m;
    m.kind = c.item.type == "movie" ? "movie" : c.item.type == "episode" ? "episode" : "video";
    m.title = clean(c.item.title);
    if (m.title.empty()) m.title = "Untitled";
    m.duration_ms = c.duration().value_or(player_duration.value_or(0));
    if (m.kind != "video") m.ids = catalogue_ids(c.item);
    if (m.kind != "episode" && c.item.year > 0) m.year = c.item.year;
    if (m.kind == "episode") {
        owp::Series s;
        s.title = clean(show ? show->title : c.item.grandparent_title);
        if (s.title.empty()) s.title = "Unknown series";
        if (show) { s.ids = catalogue_ids(*show); if (show->year > 0) s.year = show->year; }
        m.series = s;
        if (c.item.parent_index_known) m.season = c.item.parent_index;
        if (c.item.index_known) m.episode = c.item.index;
    }
    J ext = J::object(), member = J::object();
    member.set("server", J::string(c.server_id)); member.set("item", J::string(c.item.rating_key));
    if(c.is_emby()){
        member.set("version",J::string(c.emby_source_id));
        ext.set("app.webzy-emby",member);
    }else{
        if (!version_id(c).empty()) member.set("version", J::string(version_id(c)));
        ext.set("app.plezy", member);
    }
    m.ext = ext;
    auto candidate = c.candidate();
    if (candidate.size_bytes || !candidate.name.empty()) m.file = owp::FileHints{candidate.size_bytes,"",candidate.name};
    if (!owp::check_media_for_send(owp::media_to_json(m)) && m.file) {
        m.file->name.clear();
        if (!m.file->size_bytes) m.file.reset();
    }
    if (!owp::check_media_for_send(owp::media_to_json(m))) return {};
    return m;
}

util::Result<std::vector<Copy>> PlexResolver::resolve(const owp::Media& m, Cancelled cancelled) const {
    using R = util::Result<std::vector<Copy>>;
    auto stop = [&] { return stopped(cancelled); };
    std::vector<Copy> result;
    bool failed = false;
    std::set<std::string> seen;
    auto add = [&](std::vector<Copy>& out, const Server& s, const plex::MediaItem& i, const std::string& preferred = "") {
        if (!i.playable() || !safe_key(i.rating_key) || (m.kind != "video" && i.type != m.kind)) return;
        std::vector<size_t> order;
        for (size_t n = 0; n < i.versions.size(); ++n)
            if (!i.versions[n].parts.empty() && (i.versions.size() == 1 || !i.versions[n].id.empty())) order.push_back(n);
        if (!preferred.empty()) std::stable_partition(order.begin(), order.end(), [&](size_t n) { return i.versions[n].id == preferred; });
        for (auto n : order) out.push_back(Copy{s.id,i,n});
        if (i.versions.empty() && !i.parts.empty()) out.push_back(Copy{s.id,i,{}});
    };
    auto merge = [&](std::vector<Copy>& out) {
        for (auto& c : out) if (seen.insert(c.ref()).second) result.push_back(std::move(c));
    };
    // Extension is untrusted: it can only select an already authenticated server and numeric item key.
    auto ext = m.ext ? m.ext->get("app.plezy") : J();
    auto sid = ext.get("server").as_string(), key = ext.get("item").as_string(), preferred = ext.get("version").as_string();
    for (auto& s : servers_) if (s.client && s.id == sid && safe_key(key)) {
        if (stop()) return R::fail("cancelled");
        auto item = s.client->metadata(key,cancelled);
        if (item) { std::vector<Copy> direct; add(direct,s,*item,preferred); merge(direct); }
    }
    if (m.kind == "video" || (m.kind == "episode" && (!m.series || !m.season || !m.episode)))
        return stop() ? R::fail("cancelled") : R::ok(std::move(result));
    const bool emby_origin = m.ext && m.ext->get("app.webzy-emby").is_object();
    bool episode = m.kind == "episode";
    auto query = episode ? m.series->title : m.title;
    auto wanted = episode ? m.series->ids : m.ids;
    auto year = episode ? m.series->year : m.year;
    for (auto& s : servers_) {
        if (stop()) return R::fail("cancelled");
        if (!s.client) { failed = true; continue; }
        std::vector<Copy> ids, titles;
        std::vector<plex::MediaItem> rows;
        std::set<std::string> keys;
        auto collect = [&](const plex::MediaItem& i) {
            if (i.type == (episode ? "show" : "movie") && safe_key(i.rating_key) && keys.insert(i.rating_key).second) rows.push_back(i);
        };
        auto filter = prefixes(wanted);
        if (!filter.empty()) {
            auto r = s.client->lookup_guids(filter,episode,cancelled);
            if (r) for (auto& i : *r) collect(i); else failed = true;
        }
        if (stop()) return R::fail("cancelled");
        auto hubs = s.client->search(query,50,cancelled);
        if (hubs) { for (auto& h : *hubs) for (auto& i : h.items) collect(i); }
        else failed = true;
        // Choose identity-first on EACH server. A title-only copy on a different server remains useful.
        std::vector<plex::MediaItem> id_items, title_items;
        for (auto& row : rows) {
            if (stop()) return R::fail("cancelled");
            auto fresh = s.client->metadata(row.rating_key,cancelled);
            if (!fresh) { failed = true; continue; }
            if (fresh->type != (episode ? "show" : "movie") || !safe_key(fresh->rating_key)) continue;
            auto local = catalogue_ids(*fresh);
            bool byid = shares(wanted,local) && (!emby_origin || !conflicts(wanted,local));
            bool bytitle = !emby_origin && !fold(query).empty() && fold(query) == fold(fresh->title) &&
                (!year || fresh->year == 0 || (*year >= int64_t(fresh->year)-1 && *year <= int64_t(fresh->year)+1)) && !conflicts(wanted,local);
            if (byid) id_items.push_back(std::move(*fresh));
            else if (bytitle) title_items.push_back(std::move(*fresh));
        }
        auto& selected = id_items.empty() ? title_items : id_items;
        auto& out = id_items.empty() ? titles : ids;
        for (auto& fresh : selected) {
            if (stop()) return R::fail("cancelled");
            if (!episode) { add(out,s,fresh); continue; }
            auto children = s.client->children(fresh.rating_key,cancelled);
            if (!children) { failed = true; continue; }
            auto take_episode = [&](const plex::MediaItem& e, bool inside_season) {
                if (stop() || e.type != "episode" || !e.index_known || e.index != *m.episode || !safe_key(e.rating_key)) return;
                if (e.parent_index_known ? e.parent_index != *m.season : !inside_season) return;
                auto full = s.client->metadata(e.rating_key,cancelled);
                if (!full) { failed = true; return; }
                if (!conflicts(m.ids,catalogue_ids(*full))) add(out,s,*full);
            };
            for (auto& child : *children) {
                if (stop()) return R::fail("cancelled");
                if (child.type == "episode") { take_episode(child,false); continue; }
                if (child.type != "season" || !child.index_known || child.index != *m.season || !safe_key(child.rating_key)) continue;
                auto eps = s.client->children(child.rating_key,cancelled);
                if (!eps) { failed = true; continue; }
                for (auto& e : *eps) { if (stop()) return R::fail("cancelled"); take_episode(e,true); }
            }
        }
        merge(ids); merge(titles);
    }
    if (stop()) return R::fail("cancelled");
    if (result.empty() && failed) return R::fail("Plex library lookup incomplete");
    return R::ok(std::move(result));
}
std::optional<int64_t> PlexResolver::probe(const Copy& copy, Cancelled cancelled) const {
    if (copy.is_emby() || !safe_key(copy.item.rating_key)) return {};
    for (auto& s : servers_) if (s.client && s.id == copy.server_id && s.client->accepts(copy.item.source)) {
        if (stopped(cancelled)) return {};
        auto fresh = s.client->metadata(copy.item.rating_key,cancelled);
        if (!fresh || stopped(cancelled)) return {};
        for (size_t n = 0; n < fresh->versions.size(); ++n)
            if (fresh->versions[n].id == version_id(copy)) return Copy{s.id,*fresh,n}.duration();
        if (!copy.version && fresh->versions.empty()) return Copy{s.id,*fresh,{}}.duration();
    }
    return {};
}
std::optional<owp::Media> PlexResolver::describe_copy(const Copy& copy, std::optional<int64_t> player_duration, Cancelled cancelled) const {
    if (stopped(cancelled)) return {};
    if(!copy.item.source.legacy_plex()&&std::none_of(servers_.begin(),servers_.end(),[&](const auto& s){return s.client&&s.id==copy.server_id&&s.client->accepts(copy.item.source);}))return {};
    std::optional<plex::MediaItem> series;
    if (copy.item.type == "episode" && safe_key(copy.item.grandparent_rating_key)) {
        for (auto& s : servers_) if (s.client && s.id == copy.server_id && s.client->accepts(copy.item.source)) {
            auto r = s.client->metadata(copy.item.grandparent_rating_key,cancelled);
            if (r && r->type == "show") series = std::move(*r);
            break;
        }
    }
    if (stopped(cancelled)) return {};
    return describe(copy,series,player_duration);
}
} // namespace watch_together
