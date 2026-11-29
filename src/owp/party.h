// Open Watch Party client session ("Party"), a port of the SDK's behaviour (SDK.md sections 5, 7, 8,
// 10-15). A single-threaded state machine: the app feeds it connection events and the passage of time,
// and it calls back to send messages, open/close connections and command the local player.
// No sockets, threads or wall clock inside, so it is driven in virtual time by the tests.
//
// Matching is driven by an optional backend-neutral resolver. Public relay routing
// uses the supplied asynchronous HTTP driver.
#pragma once
#include <cstdint>
#include <functional>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "owp/clock.h"
#include "owp/matching.h"
#include "owp/protocol.h"
#include "owp/reconcile.h"
#include "owp/relay_list.h"

namespace owp {

enum class ConnState { Idle, Connecting, Connected, Reconnecting, Ended };
enum class EndReason { None, Left, Ended, Kicked, Expired, Replaced, Lost };

struct PartyError { std::string code, re, message; };

struct PartyEvent {
    enum class Type { Action, ParticipantJoined, ParticipantLeft, Error, Ended, ResolveFailed, PlayBlocked } type = Type::Error;
    std::string kind;                        // Action: the action kind (play, pause, seek, ...)
    std::optional<std::string> by_peer_id;   // Action
    bool by_me = false;                      // Action
    int64_t rev = 0;                         // Action
    std::string peer_id;                     // ParticipantJoined/Left
    PartyError error;                        // Error, and Ended when it was a `lost` ending
    EndReason reason = EndReason::None;
    bool timeout = false;      // Ended
};

// The local player, as the SDK's adapter. Existing synchronous adapters can use
// the default command implementation; native engines can override start_command.
// All operations and completions must be on the Party owner thread.
// Adapter and Party callbacks must not call back into Party synchronously;
// dispatch new inputs/completions through the owning event loop.
class IPlayerAdapter {
public:
    virtual ~IPlayerAdapter() = default;
    virtual int64_t position_ms() const = 0;
    virtual bool paused() const = 0;
    virtual bool buffering() const = 0;
    virtual std::optional<int64_t> duration_ms() const = 0;
    virtual bool first_frame_shown() const { return true; }
    virtual bool can_set_rate() const = 0;
    virtual int64_t seek_accuracy_ms() const { return 0; }
    virtual void play() = 0;
    virtual void pause() = 0;
    virtual void seek(int64_t position_ms) = 0;
    virtual void set_rate(double rate) = 0;
    // Return true/false for synchronous success/failure; nullopt means pending.
    // For a pending command report completion via Party::player_command_finished
    // with the same adapter and command ID, AFTER start_command returns.
    virtual std::optional<bool> start_command(uint64_t id, const StepAction& action);

};

// Network and randomness, supplied by the app (a WebSocket in production, a script in tests).
class IPartyHost {
public:
    virtual ~IPartyHost() = default;
    virtual int open(const std::string& url) = 0;                // returns a connection id; the app reports the outcome
    virtual void send(int conn, const std::string& text) = 0;
    virtual void close(int conn, int code) = 0;
    // Fetch kPublicRelaySource with TLS verification, no redirects, HTTP 200 only,
    // a 64 KiB body limit and cancellation. Dispatch on the owner thread; never inline.
    // If not implemented, the Party times out the request after 5 s.
    virtual void get_relay_list(int request) { (void)request; }
    virtual void cancel_relay_list(int request) { (void)request; }
    virtual double random() = 0;                                  // [0, 1)
};

// All calls are on the owning application thread. The resolver must return promptly,
// then deliver completions with their request IDs; cancel invalidates that ID.
class IPartyResolver {
public:
    virtual ~IPartyResolver() = default;
    virtual void resolve(int request, const Media& media) = 0;
    virtual void probe(int request, const Candidate& candidate) = 0;
    virtual void cancel(int request) = 0;
};

class Party {
public:
    struct Config { std::string name, client; bool external_matching = false; };
    Party(IPartyHost& host, Config cfg, IPartyResolver* resolver = nullptr);

    // ---- observable state
    ConnState connection() const { return conn_state_; }
    EndReason end_reason() const { return end_reason_; }
    const std::optional<Room>& room() const { return room_; }
    const std::optional<Media>& media() const { return media_; }
    const std::string& code() const { return code_; }
    const std::string& peer_id() const { return peer_id_; }
    int64_t epoch() const { return epoch_; }
    int64_t offset_ms() const { return offset_ms_; }
    bool bound() const;
    bool is_host() const;
    bool is_controller() const;
    std::optional<int64_t> relay_now() const;                    // relay time, once a clock sample exists
    std::optional<int64_t> room_position_ms() const;             // P(now) without the offset
    int64_t now() const { return now_; }
    std::optional<int64_t> next_deadline() const;
    PlayerState player_state() const { return derive_player(); }
    const std::optional<Match>& match() const { return match_; }
    const PartyError& attempt_error() const { return attempt_error_; }
    const std::optional<Candidate>& choice() const { return choice_; }
    const std::optional<RankedCandidate>& mismatch() const { return mismatch_; }
    const std::vector<RankedCandidate>& candidates() const { return candidates_; }

    // ---- callbacks
    std::function<void(const PartyEvent&)> on_event;
    // Result of create/join: empty error = joined. Codes: invalid_code, already_in_room, unreachable,
    // invalid_message, cancelled, or the relay's own (room_not_found, room_full, room_locked, ...).
    std::function<void(const std::string& error_code)> on_attempt_result;

    // ---- session
    std::string create(const std::string& relay_url);                          // returns an error code, or "" when started
    std::string join(const std::string& relay_url, const std::string& code, bool create_if_missing = false);
    void leave();
    // Explicit public directory refresh (independent of current room); fixed-relay
    // callers should not request a public refresh.
    void refresh_relays(std::function<void(bool)> done);
    void on_relay_list(int request, std::optional<std::string> body);
    void end_session_for_close() { leave(); }

    // ---- driver: connection events and time (milliseconds on any monotonic clock)
    void on_open(int conn);
    void on_text(int conn, const std::string& text);
    void on_closed(int conn, int code);        // 1006 for a drop without a close frame
    void advance(int64_t now_ms);

    // ---- player
    void attach_player(IPlayerAdapter* player, const std::string& ref);
    void detach_player();
    // A detached adapter must remain alive until released_players_settled calls back.
    // No adapter callbacks may outlive Party. Stale command IDs are ignored.
    void player_command_finished(IPlayerAdapter* adapter, uint64_t id, bool success);
    void released_players_settled(std::function<void()> done);
    void player_changed();                     // the player's state changed: report and step now
    // The app's matcher reports how the local file relates to the room's media (SDK section 9).
    void set_match(const std::string& ref, MatchState state, std::optional<int64_t> delta_ms = std::nullopt);
    void on_resolved(int request, std::optional<std::vector<Candidate>> candidates);
    void on_probed(int request, std::optional<int64_t> duration);
    void resolve_again();
    void choose(Candidate candidate, std::function<void(bool)> done);
    void accept_mismatch();
    void decline_mismatch();
    std::string set_offset(int64_t ms);

    // ---- commands: return "" on success, else not_in_room | forbidden | invalid_message
    std::string play();
    std::string pause();
    std::string seek(int64_t ms);
    std::string set_rate(double rate);
    std::string set_media(const Media& media, const std::string& ref, int64_t position_ms = 0);
    std::string clear_media();
    std::string set_control(bool everyone);
    std::string transfer_host(const std::string& peer_id);
    std::string kick(const std::string& peer_id);
    std::string lock(bool locked);
    std::string end();

    static constexpr std::string_view kPublicRelaySource = "https://openwatch.party/relays.json";
    static constexpr int64_t kConnectTimeoutMs = 10000, kHeartbeatMs = 15000, kStatusSpacingMs = 250, kTickMs = 500,
                             kSilenceMs = 15000, kResumeWindowMs = 300000, kHoldMs = 2000;

private:
    struct Conn {
        int id = 0;
        bool opened = false, closing = false, resume = false, cancelled = false;
        std::string request_kind, url;
        bool racing = false;
        int64_t open_ms = 0, last_rev = 0;
        ClockSync clock;
        std::optional<RelayMessage> joined;   // reconnect: held until the first clock sample
        std::vector<std::string> early;       // messages that arrived before the switch
    };
    enum class T { Connect, Answer, Ping, Silence, Heartbeat, StatusSpacing, Tick, PlayTimer, HoldEnd, Attempt, ResumeWindow, ResumeAnswer, ResolveTimeout, ProbeTimeout, RaceTimeout, DirectoryTimeout };
    struct Timer { int64_t due, seq; T kind; int arg, arg2; };

    // timers
    void set_timer(T kind, int64_t delay, int arg = 0, int arg2 = 0);
    void cancel(T kind, int arg = -1);
    void schedule_ping(Conn& c, int n);
    void on_pong(Conn& c, const Pong& p);
    void try_finish_resume(Conn& c);
    void erase_conn(int id);
    void fire(const Timer& t);
    // connections
    Conn* conn(int id);
    void stop_race();
    void start_race();
    void select_race(Conn& c);
    void public_join_route(const std::string& previous, PartyError error);
    void refresh_on_connected();
    void start_attempt(const std::string& url, const std::string& first_message_type, std::function<std::string(Conn&)> first);
    void attempt_failed(const std::string& code, const std::string& re = {}, const std::string& message = {});
    void cancel_attempt();
    void drop(int code);
    void begin_reconnect();
    void schedule_attempt();
    void start_resume_attempt();
    void switch_to(Conn& c, const RelayMessage& joined, bool is_resume);
    void handle_member(const std::string& text);
    void handle_joined_for_attempt(Conn& c, RelayMessage&& m);
    void accept_room(RoomUpdate&& u);
    void on_new_epoch(int64_t epoch, std::optional<Media> media);
    void end_party(EndReason r, const std::optional<PartyError>& err = std::nullopt);
    void close_conn(Conn& c, int code);
    void emit(const PartyEvent& e) { if (on_event) on_event(e); }
    void diff_participants(const Room* before, const Room& after);
    // status / follow
    PlayerState derive_player() const;
    void maybe_send_status(bool right_after_joined);
    void send_status_now();
    void step();
    void bind_changed();
    struct Job { StepAction action; bool restore = false; };
    struct Lane { std::deque<Job> jobs; std::optional<Job> running; uint64_t id = 0; };
    void enqueue(IPlayerAdapter* adapter, StepAction action, bool restore = false);
    void drain(IPlayerAdapter* adapter);
    void command_result(IPlayerAdapter* adapter, const Job& job, bool success);
    void release_player();
    void settle_released();
    bool player_busy() const;
    bool player_seeking() const;
    bool play_blocked_ = false, step_wanted_ = false;
    uint64_t command_seq_ = 0;
    std::map<IPlayerAdapter*, Lane> lanes_;
    std::vector<std::function<void()>> release_waiters_;

    void cancel_matching();
    void cancel_choice();
    void start_matching(bool walk);
    void walk_matching();
    void select_candidate(Candidate candidate, int64_t delta);
    void send_member(const std::string& text);
    std::string check_member() const;
    std::string check_controller_cmd(bool need_media) const;
    void start_hold(const std::string& kind);
    void end_hold();

    IPartyHost& host_;
    Config cfg_;
    IPartyResolver* resolver_;
    int64_t now_ = 0, seq_ = 0;
    std::vector<Timer> timers_;
    std::vector<std::unique_ptr<Conn>> conns_;
    int member_id_ = 0, attempt_id_ = 0;

    ConnState conn_state_ = ConnState::Idle;
    EndReason end_reason_ = EndReason::None;
    std::string url_, code_, peer_id_, token_, attempt_kind_, attempt_url_;
    std::string attempt_request_;
    PartyError attempt_error_;
    int resume_attempt_ = 0;
    int64_t drop_ms_ = 0;
    bool attempt_is_create_or_join_ = false;
    bool public_mode_ = false, join_refreshed_ = false, join_create_ = false;
    bool background_refresh_ = false;
    int generation_ = 0, directory_seq_ = 0;
    std::string join_code_;
    std::vector<Relay> directory_ = {
        {"na", "North America", "wss://na.relay.openwatch.party/v1/ws", "2345678"},
        {"eu", "Europe", "wss://eu.relay.openwatch.party/v1/ws", "9ABCDEF"},
        {"asia", "Asia", "wss://asia.relay.openwatch.party/v1/ws", "GHJKMNP"}};
    std::vector<std::string> create_remaining_;
    std::optional<int64_t> last_refresh_;
    std::map<int, std::function<void(bool)>> directory_requests_;

    std::optional<Room> room_;
    std::optional<Media> media_;
    int64_t epoch_ = 0, offset_ms_ = 0;
    bool away_ = false, pending_media_ = false, ticking_ = false;
    std::string pending_ref_;
    std::optional<Media> own_media_;
    std::string own_ref_;
    bool is_own_media_ = false;
    std::optional<Candidate> choice_;
    std::optional<RankedCandidate> mismatch_;
    std::vector<RankedCandidate> candidates_;
    std::optional<MatchWalk> walk_;
    int request_seq_ = 0, resolve_request_ = 0, probe_request_ = 0, choose_request_ = 0;
    int64_t probe_started_ = 0;
    bool resolve_walk_ = true;
    Candidate manual_candidate_;
    std::function<void(bool)> choose_done_;

    IPlayerAdapter* player_ = nullptr;
    std::string player_ref_, choice_ref_;
    std::optional<Match> match_;
    double applied_rate_ = 1.0;
    bool nudging_ = false, was_bound_ = false;
    std::string last_set_media_msg_;
    std::optional<int64_t> last_seek_ms_;
    int64_t hold_until_ = 0;
    bool in_hold_ = false;
    std::string hold_kind_;

    struct SentStatus { int64_t epoch = -1; PlayerState player = PlayerState::Idle; std::optional<Match> match; int64_t offset = 0; bool valid = false; };
    SentStatus last_status_;
    int64_t last_status_ms_ = -1000000;
    bool status_pending_ = false;
};

}  // namespace owp
