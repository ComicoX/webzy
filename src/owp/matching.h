// Open Watch Party SDK.md §9.2–9.5. Backend-neutral file identity and matching.
// The caller owns I/O and cancellation; no worker threads, clocks or Plex dependencies.
#pragma once
#include "owp/protocol.h"

namespace owp {
inline constexpr int64_t kMatchToleranceMs = 1500;
inline constexpr int64_t kProbeBudgetMs = 60000;
inline constexpr int kMaxProbes = 4;

bool same_media(const Media& a, const Media& b);
bool same_title(const Media& a, const Media& b);
bool duration_counts(std::optional<int64_t> duration);

struct Candidate {
    std::string id, ref;  // opaque local backend references; never sent to the relay
    std::optional<int64_t> duration_ms, size_bytes;
    std::string oshash, name;
    bool can_probe = false;
};
struct RankedCandidate {
    Candidate candidate;
    std::optional<int64_t> delta_ms;
};
std::vector<RankedCandidate> rank_candidates(const Media& media, std::vector<Candidate> candidates);

// Incremental walk: next_probe() advances through known durations until it needs I/O.
// The driver schedules a probe with the returned deadline (inclusive), and calls
// complete_probe once. A stale completion must be discarded by the caller using
// its session/epoch generation. A missed deadline consumes the remaining budget.
class MatchWalk {
public:
    enum class Result { Searching, Matched, Mismatch, Unavailable };
    struct Probe { size_t index; int64_t deadline_ms; };
    MatchWalk(const Media& media, std::vector<Candidate> candidates);
    std::optional<Probe> next_probe();
    bool complete_probe(std::optional<int64_t> duration, int64_t took_ms);
    const std::vector<RankedCandidate>& candidates() const { return ranked_; }
    const std::vector<size_t>& probed() const { return probed_; }
    Result result() const { return result_; }
    std::optional<size_t> choice() const { return choice_; }
    std::optional<int64_t> delta_ms() const;
private:
    void consider(size_t i);
    std::vector<RankedCandidate> ranked_;
    std::vector<size_t> probed_;
    int64_t duration_, spent_ = 0;
    size_t cursor_ = 0;
    std::optional<Probe> pending_;
    std::optional<size_t> choice_;
    Result result_ = Result::Searching;
    bool budget_gone_ = false;
};
} // namespace owp
