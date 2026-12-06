// Plex Live TV / DVR models. The physical tuner is attached to the Plex server; the server
// owns tuning, scheduling and recording. Reference: Plezy lib/services/plex_client/parts/live_tv.dart
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "util/json.h"

namespace plex {

struct EpgProvider { std::string identifier, grid_endpoint, id; };
struct Dvr {
    std::string key, lineup, lineup_title;
    // Channels the user enabled in the DVR's lineup. Empty + !has_mappings = show every channel.
    std::vector<std::string> enabled_channels;
    bool has_mappings = false;
};

struct Channel {
    std::string key, identifier, title, number, thumb;
    bool hd = false;
    // Channels sort by their number (numeric where possible: "2.1" < "10").
    double number_value() const;
};

// One airing on the guide.
struct Program {
    std::string key, rating_key, guid, title, summary, type, thumb, art;
    std::string grandparent_title, parent_title;
    std::string channel_id, channel_call_sign;
    std::string subscription_id, grandparent_subscription_id;  // recording rule keys, when scheduled
    int year = 0, index = 0, parent_index = 0;
    int64_t begins_at = 0, ends_at = 0;  // epoch seconds
    bool live = false;
    std::vector<std::string> genres;

    bool airing_at(int64_t now) const { return begins_at <= now && now < ends_at; }
    int duration_minutes() const { return static_cast<int>((ends_at - begins_at + 30) / 60); }
    double progress_at(int64_t now) const {
        if (ends_at <= begins_at) return 0.0;
        const double p = static_cast<double>(now - begins_at) / static_cast<double>(ends_at - begins_at);
        return p < 0 ? 0 : (p > 1 ? 1 : p);
    }
    // Text for rows/cards: "Show" for series episodes, else the title.
    std::string display_title() const { return grandparent_title.empty() ? title : grandparent_title; }
    std::string display_subtitle() const;  // "S2E5  Episode title" or empty
};

// The seekable window of a live session (enables time-shift / watch-from-start).
struct CaptureBuffer {
    double started_at = 0;      // epoch seconds of the buffer origin
    double seek_start_s = 0;    // earliest seekable offset from the origin
    double seek_end_s = 0;      // latest seekable offset (the live edge)
    int64_t seekable_start_epoch() const { return static_cast<int64_t>(started_at + seek_start_s + 0.5); }
    int64_t seekable_end_epoch() const { return static_cast<int64_t>(started_at + seek_end_s + 0.5); }
};

// Parse a server-reported TranscodeSession capture window.
std::optional<CaptureBuffer> parse_capture_buffer(const util::Json& session);

struct TuneResult {
    std::string rating_key, title, session_path, session_id;
    int64_t duration_ms = 0, begins_at = 0;
    std::optional<CaptureBuffer> buffer;
};

// How to start a tuned channel: live edge, or time-shifted to the start of the program.
struct StartChoice {
    bool offer_from_start = false;   // true when more than a minute of history exists
    int64_t minutes_ago = 0;         // how far back "from start" reaches
    int offset_seconds = 0;          // value for the stream `offset` parameter when starting from the start
};
// Port of Plezy's watch-from-start decision (screens/video_player/parts/playback_start.dart).
StartChoice decide_start(const TuneResult& tune, int64_t program_begins_at, int64_t now_epoch);

// A server-supplied template for a new recording rule (one per way of recording a program).
struct RecordingPreference {
    std::string id, label, value, summary;
    std::vector<std::pair<std::string,std::string>> choices;
};
struct RuleTemplate {
    std::string key, title, parameters, airings_type;
    int type = 0;  // 4 = this airing/episode, 2 = the series
    int target_section = 0, target_location = 0;
    bool selected = false;
    std::vector<RecordingPreference> options;
    std::vector<std::pair<std::string, std::string>> prefs;  // setting id -> value (or default)
};

struct Grab {
    std::string id, status, title, subtitle, rating_key, channel_id, channel_name;
    std::string reason, subscription_id;
    bool completed() const { return status=="complete" || status=="completed" || status=="finished"; }
    bool failed() const { return status=="error" || status=="failed"; }
    bool cancelled() const { return status=="cancelled" || status=="canceled"; }
    bool conflicting() const { return status=="conflict" || status=="conflicting"; }
    bool historical() const { return completed() || failed() || cancelled(); }
    bool can_cancel() const { return !id.empty() && (recording_now() || conflicting() || status=="scheduled" || status=="pending"); }
    std::string status_label() const;
    bool same_airing(const Grab& other) const;
    double percent = 0;
    int64_t begins_at = 0, ends_at = 0;
    bool recording_now() const { return status == "grabbing" || status == "recording"; }
};

struct RecordingRule {
    std::string key, title, airings_type, library_title, channel_id, channel_name;
    int type = 0;                 // 2 = series, 4 = single airing
    int64_t created_at = 0, storage_total = 0;  // epoch seconds, bytes
    std::vector<RecordingPreference> options;
    std::vector<Grab> upcoming;   // this rule's scheduled recordings (from includeGrabs=1)
    // Plain-English description of what the rule records.
    std::string describe() const;
};

// ---- parsers (exposed for tests)
std::vector<EpgProvider> parse_epg_providers(const util::Json& root);
std::vector<Dvr> parse_dvrs(const util::Json& root);
std::vector<Channel> parse_channels(const util::Json& root);
std::vector<Program> parse_programs(const util::Json& root);
// error is set from the container's status/message when the tune was refused.
std::optional<TuneResult> parse_tune(const util::Json& root, std::string* error);
std::vector<RuleTemplate> parse_rule_templates(const util::Json& root);
std::vector<RecordingRule> parse_rules(const util::Json& root);
std::vector<Grab> parse_grabs(const util::Json& root);
// Accept a numeric subscription ID or the server's canonical relative subscription key.
std::string subscription_id(std::string_view key);
struct RecordingSchedule { std::vector<Grab> upcoming, history; };
RecordingSchedule organize_recordings(const std::vector<RecordingRule>& rules,const std::vector<Grab>& scheduled);

}  // namespace plex
