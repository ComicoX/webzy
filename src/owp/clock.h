// Relay clock estimate from ping/pong pairs (SDK.md §5). Port of sdk/dart/lib/src/clock.dart.
// Times are caller-supplied local monotonic milliseconds, so the estimate is deterministic.
#pragma once
#include <cstdint>
#include <map>
#include <optional>
#include <vector>

namespace owp {

enum class PongResult { Accepted, Stepped, Ignored };

struct ClockSample {
    int64_t offset_ms;  // relay time - local time
    int64_t rtt_ms;
};

class ClockSync {
public:
    static constexpr size_t kWindow = 8;
    static constexpr int64_t kMaxRttMs = 1000;
    static constexpr int64_t kStepSlackMs = 100;
    static constexpr int64_t kForgetAfterMs = 10000;

    void ping(int64_t id, int64_t at_ms);
    PongResult pong(int64_t id, int64_t server_time, int64_t at_ms);
    // Lowest round trip in the window, oldest on a tie.
    std::optional<ClockSample> best() const;
    std::optional<int64_t> relay_time_at(int64_t local_ms) const;

private:
    std::map<int64_t, int64_t> pending_;
    std::vector<ClockSample> samples_;
};

}  // namespace owp
