#include "owp/reconcile.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace owp {
namespace {

std::optional<int64_t> end_of(std::optional<int64_t> d) {
    if (!d || *d <= 0) return std::nullopt;
    return std::max<int64_t>(*d - kEndMarginMs, 0);
}
int64_t clamp_to(int64_t x, std::optional<int64_t> end) {
    if (x < 0) return 0;
    if (end && x > *end) return *end;
    return x;
}
// Relay time when local playback starts in `playing`: later than at_ms when the local
// position (anchor) is negative.
double start_at(int64_t at_ms, int64_t anchor, double rate) {
    return static_cast<double>(at_ms) + (anchor < 0 ? static_cast<double>(-anchor) / rate : 0.0);
}
double round6(double x) { return static_cast<double>(std::llround(x * 1e6)) / 1e6; }  // half away from zero, like Dart

}  // namespace

StepResult reconcile_step(Phase phase, int64_t position_ms, int64_t at_ms, double rate,
                          int64_t duration_ms, int64_t relay_now_ms, int64_t offset_ms,
                          const PlayerReading& player, bool nudging,
                          std::optional<int64_t> since_seek_ms) {
    StepResult res;
    if (phase == Phase::Idle) return res;

    const bool cooled = !since_seek_ms || *since_seek_ms >= kSeekCooldownMs;
    const auto end = end_of(player.duration_ms);
    auto set_rate = [&](double want) {
        if (player.can_set_rate && std::fabs(player.applied_rate - want) > kRateTolerance)
            res.actions.push_back(StepAction::set_rate(round6(want)));
    };

    const int64_t accuracy = player.seek_accuracy_ms;
    const int64_t anchor = position_ms + offset_ms;
    bool held = phase != Phase::Playing;
    if (phase == Phase::Playing) {
        const double s = start_at(at_ms, anchor, rate);
        if (static_cast<double>(relay_now_ms) < s) {
            held = true;
            res.play_in_ms = static_cast<int64_t>(std::ceil(s - static_cast<double>(relay_now_ms)));
        }
    }

    if (held) {
        const int64_t hold_at = clamp_to(anchor, end);
        if (!player.paused) res.actions.push_back(StepAction::pause());
        set_rate(rate);
        if (std::llabs(player.position_ms - hold_at) > std::max(kHeldSeekThresholdMs, accuracy) && cooled)
            res.actions.push_back(StepAction::seek(hold_at));
        res.nudging = false;
        return res;
    }

    const int64_t room = position_at(true, position_ms, at_ms, rate, duration_ms, relay_now_ms);
    int64_t target = room + offset_ms;
    if (target < 0) target = 0;
    bool nudge = nudging && player.can_set_rate;
    if (end && target >= *end && player.position_ms >= *end) {
        set_rate(rate);
        res.nudging = false;
        return res;
    }
    if (player.buffering) { res.nudging = nudge; return res; }

    const int64_t drift = player.position_ms - target;
    const int64_t size = std::llabs(drift);
    bool seek = false;
    if (player.can_set_rate) {
        if (size > std::max(kSeekThresholdMs, accuracy)) { nudge = false; seek = cooled; }
        else if (nudge) nudge = size >= kNudgeExitMs;
        else if (size > kDeadbandMs) nudge = true;
    } else if (size > std::max(kSeekOnlyThresholdMs, accuracy)) {
        seek = cooled;
    }
    const double factor = drift > 0 ? 1 - kNudgeFactor : 1 + kNudgeFactor;
    set_rate(nudge ? rate * factor : rate);
    if (seek) res.actions.push_back(StepAction::seek(clamp_to(target + kSeekLeadMs, end)));
    if (player.paused) res.actions.push_back(StepAction::play());
    res.nudging = nudge;
    return res;
}

std::optional<int64_t> hold_position(Phase phase, int64_t position_ms, int64_t at_ms, double rate,
                                     int64_t offset_ms, int64_t relay_now_ms,
                                     std::optional<int64_t> player_duration_ms) {
    if (phase == Phase::Idle) return std::nullopt;
    const int64_t anchor = position_ms + offset_ms;
    if (phase == Phase::Playing && static_cast<double>(relay_now_ms) >= start_at(at_ms, anchor, rate))
        return std::nullopt;
    return clamp_to(anchor, end_of(player_duration_ms));
}

}  // namespace owp
