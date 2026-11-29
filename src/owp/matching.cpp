#include "owp/matching.h"
#include <algorithm>
#include <array>
#include <cstdlib>
#include <tuple>

namespace owp {
namespace {
constexpr std::array<std::string_view, 8> namespaces{"imdb", "tmdb", "tvdb", "plex", "anilist", "anidb", "kitsu", "mal"};
std::string_view id(const IdMap& ids, std::string_view ns) {
    for (const auto& [key, value] : ids) if (key == ns) return value;
    return {};
}
bool shares_id(const IdMap& a, const IdMap& b) {
    for (auto ns : namespaces) if (!id(a, ns).empty() && id(a, ns) == id(b, ns)) return true;
    return false;
}
bool differs_id(const IdMap& a, const IdMap& b) {
    for (auto ns : namespaces) if (!id(a, ns).empty() && !id(b, ns).empty() && id(a, ns) != id(b, ns)) return true;
    return false;
}
char fold(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c; }
bool fold_equal(std::string_view a, std::string_view b) {
    return !a.empty() && a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return fold(x) == fold(y); });
}
bool size_equal(std::optional<int64_t> a, std::optional<int64_t> b) { return a && b && a == b; }
} // namespace

namespace {
bool equal_json(const util::Json& a, const util::Json& b) {
    if (a.type() != b.type()) return false;
    if (a.is_object()) {
        if (a.size() != b.size()) return false;
        for (const auto& k : a.keys()) if (!b.find(k) || !equal_json(a.get(k), b.get(k))) return false;
        return true;
    }
    if (a.is_array()) {
        if (a.size() != b.size()) return false;
        for (size_t i = 0; i < a.size(); ++i) if (!equal_json(a[i], b[i])) return false;
        return true;
    }
    if (a.is_number()) return a.as_double() == b.as_double();
    return a.dump() == b.dump();
}
}
bool same_media(const Media& a, const Media& b) { return equal_json(media_to_json(a), media_to_json(b)); }
bool same_title(const Media& a, const Media& b) {
    if (a.kind != b.kind) return false;
    if (a.kind == "movie") return shares_id(a.ids, b.ids);
    if (a.kind == "episode") {
        if (shares_id(a.ids, b.ids)) return true;
        return !differs_id(a.ids, b.ids) && a.series && b.series && shares_id(a.series->ids, b.series->ids)
            && a.season && a.season == b.season && a.episode && a.episode == b.episode;
    }
    return a.kind == "video" && a.file && b.file && (fold_equal(a.file->oshash, b.file->oshash)
        || (size_equal(a.file->size_bytes, b.file->size_bytes) && fold_equal(a.file->name, b.file->name)));
}
bool duration_counts(std::optional<int64_t> d) { return d && *d >= 1 && *d <= kMaxPositionMs; }

std::vector<RankedCandidate> rank_candidates(const Media& media, std::vector<Candidate> candidates) {
    const FileHints f = media.file.value_or(FileHints{});
    auto key = [&](const Candidate& c) {
        const bool known = duration_counts(c.duration_ms);
        return std::tuple(!fold_equal(c.oshash, f.oshash), !size_equal(c.size_bytes, f.size_bytes),
            !fold_equal(c.name, f.name), !known, known ? std::llabs(*c.duration_ms - media.duration_ms) : 0LL);
    };
    std::stable_sort(candidates.begin(), candidates.end(), [&](const auto& a, const auto& b) { return key(a) < key(b); });
    std::vector<RankedCandidate> out;
    for (auto& c : candidates) {
        std::optional<int64_t> delta;
        if (duration_counts(c.duration_ms)) delta = *c.duration_ms - media.duration_ms;
        out.push_back({std::move(c), delta});
    }
    return out;
}
MatchWalk::MatchWalk(const Media& media, std::vector<Candidate> candidates)
    : ranked_(rank_candidates(media, std::move(candidates))), duration_(media.duration_ms) {}
void MatchWalk::consider(size_t i) {
    const auto delta = ranked_[i].delta_ms;
    if (!delta) return;
    if (std::llabs(*delta) <= kMatchToleranceMs) {
        choice_ = i;
        result_ = Result::Matched;
    } else if (!choice_ || std::llabs(*delta) < std::llabs(*ranked_[*choice_].delta_ms)) {
        choice_ = i;
    }
}
std::optional<MatchWalk::Probe> MatchWalk::next_probe() {
    if (pending_) return pending_;
    if (result_ != Result::Searching) return std::nullopt;
    while (cursor_ < ranked_.size()) {
        const size_t i = cursor_++;
        if (ranked_[i].delta_ms) {
            consider(i);
            if (result_ == Result::Matched) return std::nullopt;
        } else if (ranked_[i].candidate.can_probe && !budget_gone_ && probed_.size() < kMaxProbes) {
            pending_ = Probe{i, kProbeBudgetMs - spent_};
            return pending_;
        }
    }
    result_ = choice_ ? Result::Mismatch : Result::Unavailable;
    return std::nullopt;
}
bool MatchWalk::complete_probe(std::optional<int64_t> duration, int64_t took_ms) {
    if (!pending_ || took_ms < 0) return false;
    const Probe probe = *pending_;
    pending_.reset();
    if (took_ms > probe.deadline_ms) {
        budget_gone_ = true;
        return true;
    }
    spent_ += took_ms;
    probed_.push_back(probe.index);
    if (duration_counts(duration)) {
        ranked_[probe.index].delta_ms = *duration - duration_;
        consider(probe.index);
    }
    return true;
}
std::optional<int64_t> MatchWalk::delta_ms() const { return choice_ ? ranked_[*choice_].delta_ms : std::nullopt; }
} // namespace owp
