// Local-player reconciliation (SDK.md §11). Port of sdk/dart/lib/src/reconcile.dart.
// Pure function: given the room snapshot and what the player reports, say what to do.
#pragma once
#include <cstdint>
#include <optional>
#include <vector>

#include "owp/timeline.h"

namespace owp {

inline constexpr int64_t kTickMs = 500;
inline constexpr int64_t kDeadbandMs = 350;
inline constexpr int64_t kNudgeExitMs = 150;
inline constexpr int64_t kSeekThresholdMs = 2000;
inline constexpr int64_t kSeekOnlyThresholdMs = 1000;
inline constexpr double kNudgeFactor = 0.04;
inline constexpr int64_t kSeekLeadMs = 250;
inline constexpr int64_t kSeekCooldownMs = 2000;
inline constexpr int64_t kHeldSeekThresholdMs = 500;
inline constexpr int64_t kEndMarginMs = 1000;
inline constexpr double kRateTolerance = 0.001;

struct PlayerReading {
    int64_t position_ms = 0;
    bool paused = false;
    bool buffering = false;
    std::optional<int64_t> duration_ms;
    bool can_set_rate = false;
    double applied_rate = 1.0;     // the rate the SDK last set on the adapter
    int64_t seek_accuracy_ms = 0;  // how far a seek may land from the requested position
};

struct StepAction {
    enum class Kind { Pause, Play, SetRate, Seek } kind;
    double rate = 0;          // SetRate
    int64_t position_ms = 0;  // Seek
    static StepAction pause() { return {Kind::Pause, 0, 0}; }
    static StepAction play() { return {Kind::Play, 0, 0}; }
    static StepAction set_rate(double r) { return {Kind::SetRate, r, 0}; }
    static StepAction seek(int64_t p) { return {Kind::Seek, 0, p}; }
};

struct StepResult {
    std::vector<StepAction> actions;  // order: pause, setRate, seek, play
    bool nudging = false;
    std::optional<int64_t> play_in_ms;  // step again after this many ms (held start)
};

// Local position = room position + offset_ms. since_seek_ms is nullopt when the SDK never
// seeked on this adapter.
StepResult reconcile_step(Phase phase, int64_t position_ms, int64_t at_ms, double rate,
                          int64_t duration_ms, int64_t relay_now_ms, int64_t offset_ms,
                          const PlayerReading& player, bool nudging,
                          std::optional<int64_t> since_seek_ms);

// Where a bound adapter holds; nullopt in idle and while local playback runs.
std::optional<int64_t> hold_position(Phase phase, int64_t position_ms, int64_t at_ms, double rate,
                                     int64_t offset_ms, int64_t relay_now_ms,
                                     std::optional<int64_t> player_duration_ms);

}  // namespace owp
