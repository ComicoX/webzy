// Open Watch Party wire protocol v1: validators, snapshot and descriptor types, message builders
// and the relay-message parser. Reference: openwatchparty spec/SPEC.md, spec/SDK.md (sections 7-9, 15)
// and spec/schema/*.json. Conformance: names.json, room-check.json, media-check.json.
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "owp/timeline.h"
#include "util/json.h"

namespace owp {

// ---- limits (SPEC.md section 13)
inline constexpr int64_t kMaxPositionMs = 604800000;   // 7 days
inline constexpr int64_t kMaxInt = 9007199254740991;   // 2^53 - 1
inline constexpr size_t kMaxMediaBytes = 4096, kMaxExtBytes = 1024;

// ---- validators
bool is_forbidden_codepoint(uint32_t cp);
bool valid_text(std::string_view s, size_t min_cp, size_t max_cp);  // length in code points, no forbidden characters, valid UTF-8
bool valid_name(std::string_view s);    // 1-32 code points
bool valid_client(std::string_view s);  // 1-64 code points, "app/version" with both sides non-empty
bool valid_peer_id(std::string_view s); // ^[A-Za-z0-9_-]{1,16}$
bool valid_token(std::string_view s);   // ^[A-Za-z0-9_-]{43}$
bool valid_room_code(std::string_view s);  // already normalised: six symbols of the code alphabet
// "int": a JSON number integral as a double within +/-(2^53-1). 42.0 is an int; "42", true, null and 1e400 are not.
bool json_int(const util::Json& j, int64_t* out);

// ---- room snapshot
enum class PlayerState { Idle, Loading, Ready, Buffering };
enum class MatchState { Searching, Matched, Mismatched, Unavailable };
struct Match { MatchState state = MatchState::Searching; std::optional<int64_t> delta_ms; };
struct Participant {
    std::string peer_id, name, client;
    bool host = false, connected = false;
    PlayerState player = PlayerState::Idle;
    std::optional<Match> match;  // null while the participant has no media to match
    int64_t offset_ms = 0;
};
struct RoomAction { std::string kind; std::optional<std::string> by; };
struct Room {
    int64_t rev = 0, epoch = 0, position_ms = 0, at_ms = 0;
    std::string code;
    Phase phase = Phase::Idle;
    double rate = 1.0;
    bool everyone_controls = false, locked = false;
    std::vector<std::string> waiting_on;
    std::vector<Participant> participants;
    std::optional<RoomAction> action;  // only on `room` messages

    const Participant* find(std::string_view peer_id) const;
    const Participant* host() const;
};
// nullopt = malformed (SDK.md section 8). allow_action: the object may carry an `action` (a `room`, not `joined.room`).
std::optional<Room> parse_room(const util::Json& j, bool allow_action);

// ---- media descriptor (SPEC.md section 10, SDK.md section 9.7)
using IdMap = std::vector<std::pair<std::string, std::string>>;
struct Series { std::string title; std::optional<int64_t> year; IdMap ids; };
struct FileHints { std::optional<int64_t> size_bytes; std::string oshash, name; };
struct Media {
    std::string kind, title;  // kind: movie | episode | video
    std::optional<int64_t> year, season, episode;
    IdMap ids;
    std::optional<Series> series;
    int64_t duration_ms = 0;
    std::optional<FileHints> file;
    std::optional<util::Json> ext;  // object; names like "com.example"
};
// nullopt when the descriptor breaks a rule of section 9.7 (shape and values; sizes are send-only).
std::optional<Media> parse_media(const util::Json& j);
util::Json media_to_json(const Media& m);  // compact form: known members only, absent ones omitted
// Send-side check: shape/values plus the 4096-byte descriptor and 1024-byte ext limits.
bool check_media_for_send(const util::Json& j);

// ---- messages we send (compact JSON text, ready for a WebSocket text frame)
std::string msg_create(const std::string& name, const std::string& client);
std::string msg_join(const std::string& code, const std::string& name, const std::string& client, bool create = false);
std::string msg_resume(const std::string& code, const std::string& peer_id, const std::string& token);
std::string msg_ping(int64_t id);
std::string msg_status(int64_t epoch, PlayerState player, const std::optional<Match>& match, int64_t offset_ms, std::optional<int64_t> rtt_ms);
std::string msg_play();
std::string msg_pause(std::optional<int64_t> position_ms = std::nullopt);
std::string msg_seek(int64_t position_ms);
std::string msg_rate(double rate);
std::string msg_set_media(const Media& m, std::optional<int64_t> position_ms = std::nullopt);
std::string msg_clear_media();
std::string msg_set_control(bool everyone);
std::string msg_transfer_host(const std::string& peer_id);
std::string msg_kick(const std::string& peer_id);
std::string msg_lock(bool locked);
std::string msg_leave();
std::string msg_end();

// ---- messages we receive
struct Joined {
    std::string code, peer_id, token;
    Room room;
    std::optional<Media> media;  // nullopt = no media (the member was null)
    int64_t server_time = 0;
};
struct RoomUpdate {
    Room room;
    bool has_media = false;      // the `media` member was present (it must be, on a new epoch)
    std::optional<Media> media;  // meaningful when has_media; nullopt = null
    bool media_malformed = false;
};
struct Pong { util::Json id; int64_t server_time = 0; };
struct ServerError { std::string code, message; std::optional<std::string> re; };
struct Closed { std::string reason; };

struct RelayMessage {
    enum class Kind { Joined, Room, Pong, Error, Closed, Ignored, Malformed } kind = Kind::Ignored;
    std::string type;  // the message's `type` when it parsed as an object with a string type
    Joined joined;
    RoomUpdate room;
    Pong pong;
    ServerError error;
    Closed closed;
};
// Parses one text frame. `Ignored` = unknown type or a message that fails its schema where the SDK
// ignores it (pong/error/closed); `Malformed` = a joined/room the SDK must treat as invalid_message.
RelayMessage parse_relay_message(std::string_view text);

}  // namespace owp
