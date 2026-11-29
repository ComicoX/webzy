// Room timeline (SPEC.md §12.2, SDK.md §8). Port of sdk/dart/lib/src/timeline.dart.
#pragma once
#include <cmath>
#include <cstdint>
#include <optional>
#include <string_view>

namespace owp {

enum class Phase { Idle, Paused, Waiting, Playing };

inline std::optional<Phase> phase_from_string(std::string_view s) {
    if (s == "idle") return Phase::Idle;
    if (s == "paused") return Phase::Paused;
    if (s == "waiting") return Phase::Waiting;
    if (s == "playing") return Phase::Playing;
    return std::nullopt;
}

// Room position at relay time t: playing -> positionMs + max(0, t-atMs)*rate, floored, capped
// at durationMs; every other phase -> positionMs.
inline int64_t position_at(bool playing, int64_t position_ms, int64_t at_ms, double rate,
                           int64_t duration_ms, int64_t t) {
    if (!playing) return position_ms;
    const int64_t elapsed = t > at_ms ? t - at_ms : 0;
    const double moved = static_cast<double>(elapsed) * rate;
    const auto position = static_cast<int64_t>(std::floor(static_cast<double>(position_ms) + moved));
    return position < duration_ms ? position : duration_ms;
}

// Does the room position move at relay time t? (Go reference: Running)
inline bool running(Phase phase, int64_t at_ms, int64_t t) { return phase == Phase::Playing && t >= at_ms; }
inline bool running_phase(Phase phase, int64_t at_ms, int64_t t) { return running(phase, at_ms, t); }

}  // namespace owp
