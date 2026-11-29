#include "owp/clock.h"

#include <cstdlib>

namespace owp {

void ClockSync::ping(int64_t id, int64_t at_ms) {
    for (auto it = pending_.begin(); it != pending_.end();)
        it = (at_ms - it->second > kForgetAfterMs) ? pending_.erase(it) : std::next(it);
    pending_[id] = at_ms;
}

PongResult ClockSync::pong(int64_t id, int64_t server_time, int64_t at_ms) {
    auto it = pending_.find(id);
    if (it == pending_.end()) return PongResult::Ignored;
    const int64_t sent_at = it->second;
    pending_.erase(it);
    if (at_ms - sent_at > kForgetAfterMs) return PongResult::Ignored;
    const int64_t rtt = at_ms - sent_at;
    if (rtt < 0 || rtt > kMaxRttMs) return PongResult::Ignored;
    const int64_t offset = server_time - (sent_at + rtt / 2);  // rtt >= 0, so / matches Dart's ~/
    PongResult result = PongResult::Accepted;
    if (auto b = best(); b && std::llabs(offset - b->offset_ms) > (rtt + b->rtt_ms) / 2 + kStepSlackMs) {
        samples_.clear();
        result = PongResult::Stepped;
    }
    samples_.push_back({offset, rtt});
    if (samples_.size() > kWindow) samples_.erase(samples_.begin());
    return result;
}

std::optional<ClockSample> ClockSync::best() const {
    if (samples_.empty()) return std::nullopt;
    ClockSample b = samples_.front();
    for (size_t i = 1; i < samples_.size(); ++i)
        if (samples_[i].rtt_ms < b.rtt_ms) b = samples_[i];
    return b;
}

std::optional<int64_t> ClockSync::relay_time_at(int64_t local_ms) const {
    auto b = best();
    return b ? std::optional<int64_t>(local_ms + b->offset_ms) : std::nullopt;
}

}  // namespace owp
