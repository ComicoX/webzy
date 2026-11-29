#include "owp/party.h"

#include <algorithm>
#include <cmath>

#include "owp/room_code.h"

namespace owp {

std::optional<bool> IPlayerAdapter::start_command(uint64_t, const StepAction& a) {
    switch (a.kind) {
        case StepAction::Kind::Pause: pause(); break;
        case StepAction::Kind::Play: play(); break;
        case StepAction::Kind::Seek: seek(a.position_ms); break;
        case StepAction::Kind::SetRate: set_rate(a.rate); break;
    }
    return true;
}


Party::Party(IPartyHost& host, Config cfg, IPartyResolver* resolver) : host_(host), cfg_(std::move(cfg)), resolver_(resolver) {}

// ---------------------------------------------------------------- derived state
bool Party::is_host() const {
    const Participant* h = room_ ? room_->host() : nullptr;
    return h && h->peer_id == peer_id_;
}
bool Party::is_controller() const {
    if (is_host()) return true;
    return room_ && room_->everyone_controls && room_->find(peer_id_);
}
bool Party::bound() const {
    return player_ && media_ && !choice_ref_.empty() && choice_ref_ == player_ref_ && match_ &&
           (match_->state == MatchState::Matched || match_->state == MatchState::Mismatched) && !pending_media_;
}
std::optional<int64_t> Party::relay_now() const {
    for (const auto& c : conns_) if (c->id == member_id_) return c->clock.relay_time_at(now_);
    return std::nullopt;
}
std::optional<int64_t> Party::room_position_ms() const {
    auto t = relay_now();
    if (!media_ || !room_ || !t) return std::nullopt;
    return position_at(room_->phase == Phase::Playing, room_->position_ms, room_->at_ms, room_->rate, media_->duration_ms, *t);
}

// ---------------------------------------------------------------- timers
void Party::set_timer(T kind, int64_t delay, int arg, int arg2) { timers_.push_back({now_ + std::max<int64_t>(0, delay), ++seq_, kind, arg, arg2}); }
void Party::cancel(T kind, int arg) {
    timers_.erase(std::remove_if(timers_.begin(), timers_.end(), [&](const Timer& t) { return t.kind == kind && (arg < 0 || t.arg == arg); }), timers_.end());
}

std::optional<int64_t> Party::next_deadline() const {
    std::optional<int64_t> due;
    for (const auto& t : timers_) if (!due || t.due < *due) due = t.due;
    return due;
}

void Party::advance(int64_t t) {
    for (;;) {
        auto it = std::min_element(timers_.begin(), timers_.end(), [](const Timer& a, const Timer& b) { return a.due != b.due ? a.due < b.due : a.seq < b.seq; });
        if (it == timers_.end() || it->due > t) break;
        const Timer tm = *it;
        timers_.erase(it);
        now_ = std::max(now_, tm.due);
        fire(tm);
    }
    now_ = std::max(now_, t);
}

void Party::fire(const Timer& t) {
    switch (t.kind) {
        case T::Connect: {
            Conn* c = conn(t.arg);
            if (c && !c->opened) { if (c->id == attempt_id_ && attempt_is_create_or_join_) attempt_failed("unreachable"); else if (c->id == attempt_id_) attempt_failed("unreachable"); }
            break;
        }
        case T::RaceTimeout:
            stop_race(); attempt_failed("unreachable"); break;
        case T::DirectoryTimeout:
            if (directory_requests_.count(t.arg)) {
                host_.cancel_relay_list(t.arg); on_relay_list(t.arg, std::nullopt);
            }
            break;
        case T::Answer:
        case T::ResumeAnswer:
            if (auto* c = conn(t.arg); c && c->cancelled) close_conn(*c, 1000);
            else if (t.arg == attempt_id_ && attempt_id_) attempt_failed("unreachable");
            break;
        case T::Ping: {
            Conn* c = conn(t.arg);
            if (!c || !c->opened || c->closing) break;
            c->clock.ping(t.arg2, now_);  // register the send time so the pong yields a sample
            host_.send(c->id, msg_ping(t.arg2));
            schedule_ping(*c, t.arg2 + 1);
            break;
        }
        case T::Silence:
            if (t.arg == member_id_ && conn_state_ == ConnState::Connected) {
                if (Conn* c = conn(member_id_)) { c->closing = true; host_.close(c->id, 1000); }
                drop(1006);  // 15 s without a message counts as a drop with no status
            }
            break;
        case T::Heartbeat: if (conn_state_ == ConnState::Connected) send_status_now(); break;
        case T::StatusSpacing: status_pending_ = false; maybe_send_status(false); break;
        case T::Tick:
            if (!ticking_) break;
            step();
            maybe_send_status(false);
            set_timer(T::Tick, kTickMs);
            break;
        case T::PlayTimer: step(); break;
        case T::HoldEnd: end_hold(); break;
        case T::Attempt: start_resume_attempt(); break;
        case T::ResumeWindow: if (conn_state_ == ConnState::Reconnecting) end_party(EndReason::Lost, PartyError{"unreachable", "", ""}); break;
        case T::ResolveTimeout:
            if (resolve_request_ == t.arg && resolver_) {
                resolver_->cancel(t.arg);
                PartyEvent e; e.type = PartyEvent::Type::ResolveFailed; e.timeout = true; emit(e);
                on_resolved(t.arg, std::vector<Candidate>{});
            }
            break;
        case T::ProbeTimeout:
            if (probe_request_ == t.arg && resolver_) {
                resolver_->cancel(t.arg);
                on_probed(t.arg, std::nullopt);
            }
            break;
    }
}

void Party::schedule_ping(Conn& c, int n) {
    const int64_t at = c.open_ms + (n <= 3 ? (n - 1) * 500 : 5000 * (n - 3));
    set_timer(T::Ping, at - now_, c.id, n);
}

// ---------------------------------------------------------------- connections
Party::Conn* Party::conn(int id) {
    for (auto& c : conns_) if (c->id == id) return c.get();
    return nullptr;
}
void Party::erase_conn(int id) {
    cancel(T::Ping, id); cancel(T::Silence, id); cancel(T::Connect, id); cancel(T::Answer, id); cancel(T::ResumeAnswer, id);
    conns_.erase(std::remove_if(conns_.begin(), conns_.end(), [&](const std::unique_ptr<Conn>& c) { return c->id == id; }), conns_.end());
}
void Party::close_conn(Conn& c, int code) {
    if (c.closing) return;
    c.closing = true;
    host_.close(c.id, code);
}

void Party::start_attempt(const std::string& url, const std::string& kind, std::function<std::string(Conn&)> first) {
    auto c = std::make_unique<Conn>();
    c->id = host_.open(url);
    c->request_kind = kind;
    c->url = url;
    attempt_error_ = {};
    attempt_id_ = c->id;
    attempt_url_ = url;
    attempt_request_ = first(*c);
    conns_.push_back(std::move(c));
    set_timer(T::Connect, kConnectTimeoutMs, attempt_id_);
}

std::string Party::create(const std::string& relay_url) {
    if (!valid_name(cfg_.name) || !valid_client(cfg_.client)) return "invalid_message";
    if (conn_state_ == ConnState::Connecting || conn_state_ == ConnState::Connected || conn_state_ == ConnState::Reconnecting) return "already_in_room";
    end_reason_ = EndReason::None; away_ = false; room_.reset(); media_.reset(); epoch_ = 0; offset_ms_ = 0; code_.clear(); pending_media_ = false;
    conn_state_ = ConnState::Connecting;
    attempt_is_create_or_join_ = true;
    ++generation_; attempt_error_ = {}; public_mode_ = relay_url.empty(); create_remaining_.clear();
    if (public_mode_) {
        for (const auto& r : directory_) create_remaining_.push_back(r.url);
        if (create_remaining_.size() > 1) start_race();
        else if (!create_remaining_.empty()) {
            auto url = create_remaining_.front(); create_remaining_.clear();
            start_attempt(url, "create", [&](Conn&) { return msg_create(cfg_.name, cfg_.client); });
        } else attempt_failed("unreachable");
    } else start_attempt(relay_url, "create", [&](Conn&) { return msg_create(cfg_.name, cfg_.client); });
    return "";
}

std::string Party::join(const std::string& relay_url, const std::string& code, bool create_if_missing) {
    auto n = normalize_code(code);
    if (!n) return "invalid_code";
    if (!valid_name(cfg_.name) || !valid_client(cfg_.client)) return "invalid_message";
    if (conn_state_ == ConnState::Connecting || conn_state_ == ConnState::Connected || conn_state_ == ConnState::Reconnecting) return "already_in_room";
    end_reason_ = EndReason::None; away_ = false; room_.reset(); media_.reset(); epoch_ = 0; offset_ms_ = 0; code_.clear(); pending_media_ = false;
    conn_state_ = ConnState::Connecting;
    attempt_is_create_or_join_ = true;
    ++generation_; attempt_error_ = {}; public_mode_ = relay_url.empty(); join_refreshed_ = false;
    join_code_ = *n; join_create_ = create_if_missing; create_remaining_.clear();
    if (public_mode_) public_join_route("", {"room_not_found", "", ""});
    else start_attempt(relay_url, "join", [&](Conn&) { return msg_join(*n, cfg_.name, cfg_.client, create_if_missing); });
    return "";
}

void Party::refresh_relays(std::function<void(bool)> done) {
    int id = ++directory_seq_;
    directory_requests_.emplace(id, std::move(done));
    set_timer(T::DirectoryTimeout, 5000, id);
    host_.get_relay_list(id);
}
void Party::on_relay_list(int request, std::optional<std::string> body) {
    auto it = directory_requests_.find(request);
    if (it == directory_requests_.end()) return;
    auto done = std::move(it->second); directory_requests_.erase(it);
    cancel(T::DirectoryTimeout, request);
    bool ok = false;
    std::vector<uint32_t> codepoints;
    if (body && body->size() <= 65536 && decode_utf8(*body, codepoints)) {
        auto json = util::parse_json(*body, {true, true});
        if (json) if (auto list = parse_relay_list(*json)) {
            directory_ = std::move(*list); last_refresh_ = now_; ok = true;
        }
    }
    if (done) done(ok);
}
void Party::refresh_on_connected() {
    if (!public_mode_ || background_refresh_ || (last_refresh_ && now_ - *last_refresh_ < 86400000)) return;
    background_refresh_ = true;
    refresh_relays([this](bool) { background_refresh_ = false; });
}
void Party::public_join_route(const std::string& previous, PartyError error) {
    auto it = std::find_if(directory_.begin(), directory_.end(), [&](const Relay& r) {
        return r.prefixes.find(join_code_.front()) != std::string::npos;
    });
    if (it != directory_.end() && it->url != previous) {
        start_attempt(it->url, "join", [&](Conn&) { return msg_join(join_code_, cfg_.name, cfg_.client, join_create_); });
        return;
    }
    if (join_refreshed_) { attempt_failed(error.code, error.re, error.message); return; }
    join_refreshed_ = true;
    int gen = generation_;
    refresh_relays([this, gen, previous, error](bool) {
        if (generation_ == gen && conn_state_ == ConnState::Connecting) public_join_route(previous, error);
    });
}
void Party::start_race() {
    for (const auto& url : create_remaining_) {
        auto c = std::make_unique<Conn>();
        c->id = host_.open(url); c->url = url; c->racing = true; c->request_kind = "create";
        conns_.push_back(std::move(c));
    }
    set_timer(T::RaceTimeout, kConnectTimeoutMs);
}
void Party::stop_race() {
    cancel(T::RaceTimeout);
    for (auto& c : conns_) if (c->racing) {
        c->racing = false; cancel(T::Ping, c->id); close_conn(*c, 1000);
    }
}
void Party::select_race(Conn& c) {
    c.racing = false; stop_race();
    attempt_id_ = c.id; attempt_url_ = c.url;
    create_remaining_.erase(std::remove(create_remaining_.begin(), create_remaining_.end(), c.url), create_remaining_.end());
    attempt_request_ = msg_create(cfg_.name, cfg_.client);
    host_.send(c.id, attempt_request_); set_timer(T::Answer, kConnectTimeoutMs, c.id);
}
void Party::attempt_failed(const std::string& code, const std::string& re, const std::string& message) {
    stop_race();
    attempt_error_ = {code, re, message};
    Conn* c = conn(attempt_id_);
    if (c) close_conn(*c, 1000);
    const bool initial = attempt_is_create_or_join_ && conn_state_ == ConnState::Connecting;
    if (attempt_id_) { cancel(T::Connect, attempt_id_); cancel(T::Answer, attempt_id_); cancel(T::ResumeAnswer, attempt_id_); cancel(T::Ping, attempt_id_); }
    attempt_id_ = 0;
    if (initial) {
        conn_state_ = ConnState::Idle;  // back to idle, without an Ended event
        if (on_attempt_result) on_attempt_result(code);
    } else if (conn_state_ == ConnState::Reconnecting) {
        schedule_attempt();
    }
}

// If a hello already went out, the relay may still create a participant.
// Keep only this connection's answer deadline and leave if its late reply joins us.
void Party::cancel_attempt() {
    ++generation_; stop_race();
    auto* c = conn(attempt_id_);
    if (c) {
        if (c->opened && !c->joined) {
            c->cancelled = true;
            cancel(T::Ping, c->id);
        } else {
            if (c->joined) host_.send(c->id, msg_leave());
            cancel(T::Connect, c->id); cancel(T::Answer, c->id);
            cancel(T::ResumeAnswer, c->id); cancel(T::Ping, c->id);
            close_conn(*c, 1000);
        }
    }
    attempt_id_ = 0;
}

void Party::on_open(int id) {
    Conn* c = conn(id);
    if (!c || c->closing) return;
    c->opened = true;
    c->open_ms = now_;
    cancel(T::Connect, id);
    fire({now_, 0, T::Ping, id, 1});  // ping 1 goes out at the open itself (and schedules ping 2)
    if (c->racing) return;
    if (c->resume) { host_.send(id, msg_resume(code_, peer_id_, token_)); set_timer(T::ResumeAnswer, kConnectTimeoutMs, id); }
    else { host_.send(id, attempt_request_); set_timer(T::Answer, kConnectTimeoutMs, id); }
}

void Party::on_closed(int id, int code) {
    Conn* c = conn(id);
    if (!c) return;
    if (c->closing) { erase_conn(id); return; }
    if (c->racing) {
        erase_conn(id);
        if (std::none_of(conns_.begin(), conns_.end(), [](const auto& p) { return p->racing; })) attempt_failed("unreachable");
        return;
    }
    if (id == member_id_) {
        if (code == 4000) { erase_conn(id); member_id_ = 0; end_party(EndReason::Replaced); return; }
        drop(code);
        return;
    }
    if (id == attempt_id_) {
        const bool resume = c->resume;
        erase_conn(id);
        attempt_id_ = 0;
        if (!resume && conn_state_ == ConnState::Connecting) { conn_state_ = ConnState::Idle; attempt_error_ = {"unreachable", "", ""}; if (on_attempt_result) on_attempt_result("unreachable"); }
        else if (conn_state_ == ConnState::Reconnecting) schedule_attempt();
        return;
    }
    erase_conn(id);
}

void Party::on_text(int id, const std::string& text) {
    Conn* c = conn(id);
    if (!c || c->closing) return;
    if (c->cancelled) {
        // Handle a late answer without touching the new/current session.
        const auto j = util::parse_json(text);
        if (!j) return;
        const auto& type = j->get("type").as_string();
        if (type == "joined") host_.send(id, msg_leave());
        if (type == "joined" || (type == "error" && j->get("re").as_string() == c->request_kind)) {
            cancel(T::Answer, id); cancel(T::ResumeAnswer, id);
            close_conn(*c, 1000);
        }
        return;
    }
    if (id == member_id_) {
        cancel(T::Silence, id);
        set_timer(T::Silence, kSilenceMs, id);
        handle_member(text);
        return;
    }
    if (c->racing) {
        auto m = parse_relay_message(text);
        if (m.kind == RelayMessage::Kind::Pong) on_pong(*c, m.pong);
        return;
    }
    if (id != attempt_id_) return;
    RelayMessage m = parse_relay_message(text);
    using K = RelayMessage::Kind;
    if (m.kind == K::Pong) { on_pong(*c, m.pong); return; }
    if (c->resume) {
        if (m.kind == K::Joined || (m.kind == K::Malformed && m.type == "joined")) {
            if (m.kind == K::Malformed) { attempt_failed("invalid_message"); return; }  // closes 1000 without leave
            c->joined = std::move(m);
            try_finish_resume(*c);
        } else if (m.kind == K::Error && m.error.re && *m.error.re == "resume") {
            if (m.error.code == "resume_failed" || m.error.code == "client_blocked") { close_conn(*c, 1000); attempt_id_ = 0; end_party(EndReason::Lost, PartyError{m.error.code, "resume", m.error.message}); }
            else attempt_failed(m.error.code);
        } else if (m.kind == K::Room || m.kind == K::Closed) {
            c->early.push_back(text);  // handled after the switch
        }
        return;
    }
    // create / join
    if (m.kind == K::Joined) {
        c->last_rev = m.joined.room.rev;
        switch_to(*c, m, false);
        if (on_attempt_result) on_attempt_result("");
    } else if (m.kind == K::Malformed && m.type == "joined") {
        host_.send(c->id, msg_leave());
        attempt_failed("invalid_message");
    } else if (m.kind == K::Error && m.error.re && *m.error.re == c->request_kind) {
        if (public_mode_ && c->request_kind == "create" && m.error.code == "relay_full" && !create_remaining_.empty()) {
            close_conn(*c, 1000); cancel(T::Ping, id); cancel(T::Answer, id);
            auto url = create_remaining_.front(); create_remaining_.erase(create_remaining_.begin());
            start_attempt(url, "create", [&](Conn&) { return msg_create(cfg_.name, cfg_.client); });
        } else if (public_mode_ && c->request_kind == "join" && m.error.code == "room_not_found" && !join_refreshed_) {
            auto previous = attempt_url_;
            close_conn(*c, 1000); cancel(T::Ping, id); cancel(T::Answer, id); attempt_id_ = 0;
            join_refreshed_ = true;
            int gen = generation_; PartyError error{m.error.code, *m.error.re, m.error.message};
            refresh_relays([this, gen, previous, error](bool) {
                if (generation_ == gen && conn_state_ == ConnState::Connecting) public_join_route(previous, error);
            });
        } else attempt_failed(m.error.code, *m.error.re, m.error.message);
    }  // other errors are ignored while waiting
}

void Party::on_pong(Conn& c, const Pong& p) {
    int64_t pid;
    if (!json_int(p.id, &pid)) return;
    const bool had_sample = c.clock.best().has_value();
    c.clock.pong(pid, p.server_time, now_);  // unknown or already-answered ids are ignored by the clock
    if (c.racing && c.clock.best()) { select_race(c); return; }
    if (c.resume && c.id != member_id_) try_finish_resume(c);
    else if (c.id == member_id_ && !had_sample && c.clock.best()) maybe_send_status(false);
}

void Party::try_finish_resume(Conn& c) {
    if (c.joined && c.clock.best()) {
        RelayMessage m = std::move(*c.joined);
        c.joined.reset();
        c.last_rev = m.joined.room.rev;
        switch_to(c, m, true);
    }
}

// ---------------------------------------------------------------- joined
void Party::switch_to(Conn& c, const RelayMessage& m, bool is_resume) {
    const Joined& j = m.joined;
    std::optional<Room> before = room_;
    const int old_member = member_id_;
    member_id_ = c.id;
    attempt_id_ = 0;
    cancel(T::Connect, c.id); cancel(T::Answer, c.id); cancel(T::ResumeAnswer, c.id);
    url_ = attempt_url_;
    code_ = j.code; peer_id_ = j.peer_id; token_ = j.token;
    room_ = j.room;
    const bool epoch_changed = !is_resume || j.room.epoch != epoch_;
    if (epoch_changed) on_new_epoch(j.room.epoch, j.media);
    else if (pending_media_ && !is_host()) { pending_media_ = false; pending_ref_.clear(); bind_changed(); }
    conn_state_ = ConnState::Connected;
    refresh_on_connected();
    cancel(T::Attempt); cancel(T::ResumeWindow);
    resume_attempt_ = 0;
    if (old_member && old_member != c.id) erase_conn(old_member);
    set_timer(T::Silence, kSilenceMs, c.id);
    if (!ticking_) { ticking_ = true; set_timer(T::Tick, kTickMs); }
    if (is_resume && before) diff_participants(&*before, *room_);
    last_status_.valid = false;
    maybe_send_status(true);
    if (is_resume && pending_media_ && !last_set_media_msg_.empty()) send_member(last_set_media_msg_);
    auto early = std::move(c.early);
    c.early.clear();
    for (const auto& t : early) handle_member(t);
    step();
}

void Party::on_new_epoch(int64_t epoch, std::optional<Media> media) {
    cancel_matching();
    epoch_ = epoch;
    media_ = std::move(media);
    offset_ms_ = 0;
    nudging_ = false; play_blocked_ = false;
    cancel(T::PlayTimer);
    was_bound_ = false;
    pending_media_ = false;
    pending_ref_.clear();
    choice_.reset(); choice_ref_.clear(); mismatch_.reset(); candidates_.clear();
    is_own_media_ = media_ && own_media_ && same_media(*media_, *own_media_);
    if (is_own_media_) {
        choice_ = Candidate{"", own_ref_, own_media_->duration_ms, std::nullopt, {}, {}, false};
        choice_ref_ = own_ref_;
        match_ = Match{MatchState::Matched, 0};
    } else {
        if (player_) enqueue(player_, StepAction::pause());
        match_.reset();
        if (media_) {
            match_ = Match{MatchState::Searching, std::nullopt};
            start_matching(true);
        }
        drain(player_);
    }
    bind_changed();
}

void Party::cancel_choice() {
    if (!choose_request_) return;
    const int id = choose_request_;
    choose_request_ = 0;
    if (resolver_) resolver_->cancel(id);
    auto done = std::move(choose_done_);
    if (done) done(false);
}
void Party::cancel_matching() {
    const int resolve = resolve_request_, probe = probe_request_;
    resolve_request_ = probe_request_ = 0;
    cancel(T::ResolveTimeout); cancel(T::ProbeTimeout);
    walk_.reset();
    if (resolver_) {
        if (resolve) resolver_->cancel(resolve);
        if (probe) resolver_->cancel(probe);
    }
    cancel_choice();
}
void Party::start_matching(bool walk) {
    if (!media_) return;
    if (!resolver_) {
        if (walk && !cfg_.external_matching) match_ = Match{MatchState::Unavailable, std::nullopt};
        return;
    }
    resolve_walk_ = walk;
    resolve_request_ = ++request_seq_;
    set_timer(T::ResolveTimeout, 30000, resolve_request_);
    resolver_->resolve(resolve_request_, *media_);
}
void Party::on_resolved(int request, std::optional<std::vector<Candidate>> found) {
    if (!request || request != resolve_request_ || !media_) return;
    resolve_request_ = 0;
    cancel(T::ResolveTimeout, request);
    if (!found) {
        PartyEvent e; e.type = PartyEvent::Type::ResolveFailed; emit(e);
        found.emplace();
    }
    if (!resolve_walk_) { candidates_ = rank_candidates(*media_, std::move(*found)); return; }
    walk_.emplace(*media_, std::move(*found));
    walk_matching();
}
void Party::walk_matching() {
    if (!walk_) return;
    auto probe = walk_->next_probe();
    candidates_ = walk_->candidates();
    if (probe) {
        probe_request_ = ++request_seq_;
        probe_started_ = now_;
        set_timer(T::ProbeTimeout, probe->deadline_ms + 1, probe_request_);
        resolver_->probe(probe_request_, candidates_[probe->index].candidate);
        return;
    }
    if (walk_->result() == MatchWalk::Result::Matched) {
        choice_ = candidates_[*walk_->choice()].candidate;
        choice_ref_ = choice_->ref;
        match_ = Match{MatchState::Matched, walk_->delta_ms()};
    } else if (walk_->result() == MatchWalk::Result::Mismatch) {
        mismatch_ = candidates_[*walk_->choice()];
        match_ = Match{MatchState::Searching, walk_->delta_ms()};
    } else match_ = Match{MatchState::Unavailable, std::nullopt};
    walk_.reset();
    bind_changed();
}
void Party::on_probed(int request, std::optional<int64_t> duration) {
    if (!request || !media_) return;
    if (request == probe_request_ && walk_) {
        probe_request_ = 0;
        cancel(T::ProbeTimeout, request);
        walk_->complete_probe(duration, now_ - probe_started_);
        walk_matching();
    } else if (request == choose_request_) {
        choose_request_ = 0;
        auto done = std::move(choose_done_);
        if (!duration_counts(duration)) { if (done) done(false); return; }
        select_candidate(manual_candidate_, *duration - media_->duration_ms);
        if (done) done(true);
    }
}
void Party::resolve_again() {
    if (!media_ || is_own_media_) return;
    cancel_matching();
    if (!choice_) {
        mismatch_.reset(); candidates_.clear();
        match_ = Match{MatchState::Searching, std::nullopt};
    }
    start_matching(!choice_);
    maybe_send_status(false);
}
void Party::select_candidate(Candidate candidate, int64_t delta) {
    cancel_matching();
    choice_ref_ = candidate.ref;
    choice_ = std::move(candidate);
    mismatch_.reset();
    match_ = Match{std::llabs(delta) <= kMatchToleranceMs ? MatchState::Matched : MatchState::Mismatched, delta};
    bind_changed();
}
void Party::choose(Candidate candidate, std::function<void(bool)> done) {
    if (!media_) { if (done) done(false); return; }
    cancel_choice();
    if (duration_counts(candidate.duration_ms)) {
        const auto delta = *candidate.duration_ms - media_->duration_ms;
        select_candidate(std::move(candidate), delta);
        if (done) done(true);
    } else if (candidate.can_probe && resolver_) {
        manual_candidate_ = std::move(candidate);
        choose_done_ = std::move(done);
        choose_request_ = ++request_seq_;
        resolver_->probe(choose_request_, manual_candidate_);
    } else if (done) done(false);
}
void Party::accept_mismatch() {
    if (!mismatch_ || !mismatch_->delta_ms) return;
    const auto selected = *mismatch_;
    select_candidate(selected.candidate, *selected.delta_ms);
}
void Party::decline_mismatch() {
    if (!mismatch_) return;
    match_ = Match{MatchState::Unavailable, mismatch_->delta_ms};
    mismatch_.reset(); choice_.reset(); choice_ref_.clear();
    bind_changed();
}

void Party::diff_participants(const Room* before, const Room& after) {
    if (!before) return;
    for (const auto& p : after.participants)
        if (!before->find(p.peer_id)) { PartyEvent e; e.type = PartyEvent::Type::ParticipantJoined; e.peer_id = p.peer_id; emit(e); }
    for (const auto& p : before->participants)
        if (!after.find(p.peer_id)) { PartyEvent e; e.type = PartyEvent::Type::ParticipantLeft; e.peer_id = p.peer_id; emit(e); }
}

// ---------------------------------------------------------------- member messages
void Party::handle_member(const std::string& text) {
    RelayMessage m = parse_relay_message(text);
    using K = RelayMessage::Kind;
    switch (m.kind) {
        case K::Room: accept_room(std::move(m.room)); break;
        case K::Pong: if (Conn* c = conn(member_id_)) on_pong(*c, m.pong); break;
        case K::Error: {
            if (m.error.re && *m.error.re == hold_kind_) end_hold();
            if (m.error.re && *m.error.re == "setMedia") { pending_media_ = false; pending_ref_.clear(); bind_changed(); }
            PartyEvent e; e.type = PartyEvent::Type::Error; e.error = {m.error.code, m.error.re.value_or(""), m.error.message}; emit(e);
            break;
        }
        case K::Closed: {
            const std::string& r = m.closed.reason;
            const EndReason er = r == "kicked" ? EndReason::Kicked : (r == "expired" ? EndReason::Expired : EndReason::Ended);
            if (Conn* c = conn(member_id_)) close_conn(*c, 1000);
            end_party(er);
            break;
        }
        default: break;  // joined on the member connection, malformed room, unknown types: ignored
    }
}

void Party::accept_room(RoomUpdate&& u) {
    Conn* c = conn(member_id_);
    if (!c || !room_) return;
    if (!(u.room.rev > c->last_rev)) return;  // per connection, rev must increase
    const bool new_epoch = u.room.epoch != epoch_;
    if (new_epoch && (!u.has_media || u.media_malformed)) {
        send_member(msg_leave());
        if (Conn* m = conn(member_id_)) close_conn(*m, 1000);
        end_party(EndReason::Lost, PartyError{"invalid_message", "", ""});
        return;
    }
    c->last_rev = u.room.rev;
    std::optional<Room> before = room_;
    room_ = u.room;
    if (new_epoch) on_new_epoch(u.room.epoch, u.media);
    diff_participants(&*before, *room_);
    if (room_->action) {
        PartyEvent e;
        e.type = PartyEvent::Type::Action;
        e.kind = room_->action->kind;
        e.by_peer_id = room_->action->by;
        e.by_me = room_->action->by && *room_->action->by == peer_id_;
        e.rev = room_->rev;
        emit(e);
        end_hold();  // the room answered: stop holding
    }
    step();
    maybe_send_status(false);
}

// ---------------------------------------------------------------- reconnect
void Party::drop(int) {
    if (conn_state_ != ConnState::Connected) return;
    conn_state_ = ConnState::Reconnecting;
    // Keep the old clock for following, but never send on a dropped socket.
    if (auto* c = conn(member_id_)) { c->opened = false; c->closing = true; cancel(T::Ping, c->id); }
    cancel(T::Heartbeat); cancel(T::StatusSpacing); cancel(T::Silence);
    status_pending_ = false;
    drop_ms_ = now_;
    set_timer(T::ResumeWindow, kResumeWindowMs);
    resume_attempt_ = 0;
    schedule_attempt();
}

void Party::schedule_attempt() {
    ++resume_attempt_;
    const double base = std::min(8000.0, 500.0 * std::pow(2.0, resume_attempt_ - 1));
    set_timer(T::Attempt, static_cast<int64_t>(std::floor(base * (0.5 + 0.5 * host_.random()))));
}

void Party::start_resume_attempt() {
    if (conn_state_ != ConnState::Reconnecting) return;
    auto c = std::make_unique<Conn>();
    c->id = host_.open(url_);
    c->resume = true;
    c->request_kind = "resume";
    attempt_id_ = c->id;
    attempt_url_ = url_;
    attempt_is_create_or_join_ = false;
    conns_.push_back(std::move(c));
    set_timer(T::Connect, kConnectTimeoutMs, attempt_id_);
}

// ---------------------------------------------------------------- ending
void Party::end_party(EndReason r, const std::optional<PartyError>& err) {
    if (conn_state_ == ConnState::Ended) return;
    cancel_matching();
    release_player();
    if (conn_state_ == ConnState::Reconnecting) cancel_attempt();
    for (auto& c : conns_) if (!c->closing && !c->cancelled) close_conn(*c, 1000);
    timers_.erase(std::remove_if(timers_.begin(), timers_.end(), [&](const Timer& t) {
        auto* c = conn(t.arg);
        if (t.kind == T::DirectoryTimeout) return false;
        return !(c && c->cancelled && (t.kind == T::Answer || t.kind == T::ResumeAnswer));
    }), timers_.end());
    member_id_ = attempt_id_ = 0;
    ticking_ = false;
    room_.reset(); media_.reset(); choice_ref_.clear(); match_.reset(); pending_media_ = false; pending_ref_.clear();
    code_.clear(); peer_id_.clear(); token_.clear(); epoch_ = 0; offset_ms_ = 0; away_ = false;
    own_media_.reset(); own_ref_.clear(); is_own_media_ = false;
    choice_.reset(); mismatch_.reset(); candidates_.clear(); last_set_media_msg_.clear();
    last_status_ = SentStatus{}; in_hold_ = false; nudging_ = false;
    conn_state_ = ConnState::Ended;
    end_reason_ = r;
    PartyEvent e; e.type = PartyEvent::Type::Ended; e.reason = r;
    if (err) e.error = *err;
    emit(e);
}

void Party::leave() {
    switch (conn_state_) {
        case ConnState::Connecting: {
            cancel_attempt();
            attempt_error_ = {"cancelled", "", ""};
            conn_state_ = ConnState::Idle;
            if (on_attempt_result) on_attempt_result("cancelled");
            break;
        }
        case ConnState::Connected:
            send_member(msg_leave());
            if (Conn* c = conn(member_id_)) close_conn(*c, 1000);
            end_party(EndReason::Left);
            break;
        case ConnState::Reconnecting: end_party(EndReason::Left); break;
        default: break;
    }
}

void Party::send_member(const std::string& text) {
    if (member_id_) host_.send(member_id_, text);
}

// ---------------------------------------------------------------- status
PlayerState Party::derive_player() const {
    if (!media_) return PlayerState::Idle;
    if (match_ && match_->state == MatchState::Unavailable) return PlayerState::Idle;
    if (away_) return PlayerState::Idle;
    if (!bound()) return PlayerState::Loading;
    if (!player_->first_frame_shown() || player_seeking()) return PlayerState::Loading;
    const auto t = relay_now();
    if (room_ && room_->phase == Phase::Playing && !t) return PlayerState::Loading;
    const auto hold = room_ ? hold_position(room_->phase, room_->position_ms, room_->at_ms, room_->rate,
                                             offset_ms_, t.value_or(0), player_->duration_ms()) : std::nullopt;
    if (hold && std::llabs(player_->position_ms() - *hold) > std::max<int64_t>(500, player_->seek_accuracy_ms())) return PlayerState::Loading;
    if (play_blocked_ && player_->paused() && room_ && room_->phase == Phase::Playing) return PlayerState::Loading;
    if (player_->buffering()) {
        const bool running = room_ && t && running_phase(room_->phase, room_->at_ms, *t);
        return (running && !hold) ? PlayerState::Buffering : PlayerState::Loading;
    }
    return PlayerState::Ready;
}

void Party::send_status_now() {
    if (conn_state_ != ConnState::Connected) return;
    const PlayerState ps = derive_player();
    std::optional<int64_t> rtt;
    for (const auto& c : conns_) if (c->id == member_id_) if (auto b = c->clock.best()) rtt = b->rtt_ms;
    send_member(msg_status(epoch_, ps, match_, offset_ms_, rtt));
    last_status_ = {epoch_, ps, match_, offset_ms_, true};
    last_status_ms_ = now_;
    cancel(T::Heartbeat);
    set_timer(T::Heartbeat, kHeartbeatMs);
}

void Party::maybe_send_status(bool right_after_joined) {
    if (play_blocked_ && (!bound() || !player_->paused() || !room_ || room_->phase != Phase::Playing)) play_blocked_ = false;
    if (conn_state_ != ConnState::Connected) return;
    if (right_after_joined) { send_status_now(); return; }
    const PlayerState ps = derive_player();
    auto same_match = [&](const std::optional<Match>& a, const std::optional<Match>& b) {
        if (a.has_value() != b.has_value()) return false;
        return !a || (a->state == b->state && a->delta_ms == b->delta_ms);
    };
    const bool changed = !last_status_.valid || last_status_.epoch != epoch_ || last_status_.player != ps || !same_match(last_status_.match, match_) || last_status_.offset != offset_ms_;
    if (!changed) return;
    const bool epoch_differs = last_status_.epoch != epoch_;
    const int64_t wait = kStatusSpacingMs - (now_ - last_status_ms_);
    if (epoch_differs || wait <= 0) { status_pending_ = false; cancel(T::StatusSpacing); send_status_now(); return; }
    if (!status_pending_) { status_pending_ = true; set_timer(T::StatusSpacing, wait); }  // goes out with the values of that moment
}

// ---------------------------------------------------------------- following
void Party::bind_changed() {
    const bool now_bound = bound();
    if (now_bound && !was_bound_) {
        nudging_ = false;
        applied_rate_ = room_ ? room_->rate : 1.0;
        if (player_->can_set_rate()) { enqueue(player_, StepAction::set_rate(applied_rate_)); drain(player_); }
    } else if (!now_bound && was_bound_) {
        cancel(T::PlayTimer);
    }
    was_bound_ = now_bound;
    if (!now_bound) play_blocked_ = false;
    maybe_send_status(false);
    step();
}

void Party::step() {
    if (in_hold_ || !room_ || !media_ || !bound()) return;
    auto t = relay_now();
    if (!t) return;
    if (player_busy()) { step_wanted_ = true; return; }
    PlayerReading r;
    r.position_ms = player_->position_ms();
    r.paused = player_->paused();
    r.buffering = player_->buffering();
    r.duration_ms = player_->duration_ms();
    r.can_set_rate = player_->can_set_rate();
    r.applied_rate = applied_rate_;
    r.seek_accuracy_ms = std::max<int64_t>(0, player_->seek_accuracy_ms());
    std::optional<int64_t> since = last_seek_ms_ ? std::optional<int64_t>(now_ - *last_seek_ms_) : std::nullopt;
    const StepResult res = reconcile_step(room_->phase, room_->position_ms, room_->at_ms, room_->rate, media_->duration_ms, *t, offset_ms_, r, nudging_, since);
    for (const StepAction& a : res.actions) {
        switch (a.kind) {
            case StepAction::Kind::Pause: break;
            case StepAction::Kind::SetRate: applied_rate_ = a.rate; break;
            case StepAction::Kind::Seek: last_seek_ms_ = now_; break;
            case StepAction::Kind::Play: break;
        }
        enqueue(player_, a);
    }
    nudging_ = res.nudging;
    cancel(T::PlayTimer);
    if (res.play_in_ms) set_timer(T::PlayTimer, std::min<int64_t>(*res.play_in_ms, 2147483647));
    maybe_send_status(false);
    drain(player_);
}

void Party::start_hold(const std::string& kind) { hold_kind_ = kind; in_hold_ = true; cancel(T::HoldEnd); set_timer(T::HoldEnd, kHoldMs); }
void Party::end_hold() { if (!in_hold_) return; in_hold_ = false; hold_kind_.clear(); cancel(T::HoldEnd); step(); }

void Party::attach_player(IPlayerAdapter* p, const std::string& ref) {
    if (player_ && player_ != p) release_player();
    if (player_ != p) { last_seek_ms_.reset(); was_bound_ = false; }
    player_ = p;
    player_ref_ = ref;
    away_ = false;
    bind_changed();
    settle_released();
}

void Party::detach_player() {
    release_player();
    away_ = true;
    was_bound_ = false;
    cancel(T::PlayTimer);
    nudging_ = false;
    maybe_send_status(false);
}

void Party::player_changed() { maybe_send_status(false); step(); }

bool Party::player_busy() const { return lanes_.count(player_) != 0; }
bool Party::player_seeking() const {
    auto it = lanes_.find(player_);
    if (it == lanes_.end()) return false;
    const auto is_seek = [](const Job& job) { return job.action.kind == StepAction::Kind::Seek; };
    return (it->second.running && is_seek(*it->second.running)) ||
        std::any_of(it->second.jobs.begin(), it->second.jobs.end(), is_seek);
}
void Party::enqueue(IPlayerAdapter* adapter, StepAction action, bool restore) {
    if (adapter) lanes_[adapter].jobs.push_back({action, restore});
}
void Party::command_result(IPlayerAdapter* adapter, const Job& job, bool success) {
    if (!success && job.action.kind == StepAction::Kind::Play && adapter == player_ && bound() &&
        adapter->paused() && room_ && room_->phase == Phase::Playing && !play_blocked_) {
        play_blocked_ = true;
        maybe_send_status(false);
        PartyEvent e; e.type = PartyEvent::Type::PlayBlocked; emit(e);
    }
}
void Party::drain(IPlayerAdapter* adapter) {
    auto it = lanes_.find(adapter);
    if (it == lanes_.end() || it->second.running) return;
    auto& lane = it->second;
    while (!lane.jobs.empty()) {
        lane.running = lane.jobs.front(); lane.jobs.pop_front();
        lane.id = ++command_seq_;
        std::optional<bool> result;
        try { result = adapter->start_command(lane.id, lane.running->action); }
        catch (...) { result = false; }
        if (!result) return;
        const Job job = *lane.running; lane.running.reset();
        command_result(adapter, job, *result);
    }
    lanes_.erase(it);
    if (adapter == player_) {
        maybe_send_status(false);
        if (step_wanted_) { step_wanted_ = false; step(); }
    } else settle_released();
}
void Party::player_command_finished(IPlayerAdapter* adapter, uint64_t id, bool success) {
    auto it = lanes_.find(adapter);
    if (it == lanes_.end() || !it->second.running || it->second.id != id) return;
    const Job job = *it->second.running; it->second.running.reset();
    command_result(adapter, job, success);
    drain(adapter);
}
void Party::release_player() {
    auto* adapter = player_;
    if (!adapter) return;
    const bool restore = nudging_ && adapter->can_set_rate() && room_;
    player_ = nullptr; was_bound_ = false; play_blocked_ = false; step_wanted_ = false; nudging_ = false;
    auto it = lanes_.find(adapter);
    if (it != lanes_.end()) {
        auto& jobs = it->second.jobs;
        jobs.erase(std::remove_if(jobs.begin(), jobs.end(), [](const Job& job) { return !job.restore; }), jobs.end());
    }
    if (restore) enqueue(adapter, StepAction::set_rate(room_->rate), true);
    drain(adapter);
    settle_released();
}
void Party::released_players_settled(std::function<void()> done) {
    if (!done) return;
    release_waiters_.push_back(std::move(done));
    settle_released();
}
void Party::settle_released() {
    for (const auto& [adapter, lane] : lanes_) if (adapter != player_) return;
    auto waiters = std::move(release_waiters_); release_waiters_.clear();
    for (auto& done : waiters) done();
}


void Party::set_match(const std::string& ref, MatchState state, std::optional<int64_t> delta) {
    if (!media_) return;
    choice_ref_ = ref;
    choice_ = Candidate{ref, ref, std::nullopt, std::nullopt, {}, {}, false};
    match_ = Match{state, delta};
    bind_changed();
}

std::string Party::set_offset(int64_t ms) {
    if (ms < -kMaxPositionMs || ms > kMaxPositionMs) return "invalid_message";
    offset_ms_ = ms;
    step();
    maybe_send_status(false);
    return "";
}

// ---------------------------------------------------------------- commands
std::string Party::check_member() const { return conn_state_ == ConnState::Connected ? "" : "not_in_room"; }

std::string Party::check_controller_cmd(bool need_media) const {
    if (auto e = check_member(); !e.empty()) return e;
    if (need_media && !media_) return "invalid_message";
    if (!is_controller()) return "forbidden";
    return "";
}

std::string Party::play() {
    if (auto e = check_controller_cmd(true); !e.empty()) return e;
    send_member(msg_play());
    return "";
}

std::string Party::pause() {
    if (auto e = check_controller_cmd(true); !e.empty()) return e;
    std::optional<int64_t> pos;
    if (bound()) {
        pos = std::max<int64_t>(0, player_->position_ms() - offset_ms_);
        if (*pos > kMaxPositionMs) return "invalid_message";
        enqueue(player_, StepAction::pause()); drain(player_);
    }
    start_hold("pause");
    send_member(msg_pause(pos));
    return "";
}

std::string Party::seek(int64_t ms) {
    if (auto e = check_controller_cmd(true); !e.empty()) return e;
    if (ms < 0 || ms > kMaxInt) return "invalid_message";
    const int64_t pos = std::max<int64_t>(0, ms - offset_ms_);
    if (pos > kMaxPositionMs) return "invalid_message";
    if (bound()) { last_seek_ms_ = now_; enqueue(player_, StepAction::seek(ms)); maybe_send_status(false); drain(player_); }
    start_hold("seek");
    send_member(msg_seek(pos));
    return "";
}

std::string Party::set_rate(double rate) {
    if (auto e = check_controller_cmd(true); !e.empty()) return e;
    if (std::isnan(rate) || rate < 0.5 || rate > 2.0) return "invalid_message";
    if (bound() && player_->can_set_rate()) { enqueue(player_, StepAction::set_rate(rate)); applied_rate_ = rate; drain(player_); }
    start_hold("rate");
    send_member(msg_rate(rate));
    return "";
}

std::string Party::set_media(const Media& media, const std::string& ref, int64_t position_ms) {
    if (auto e = check_member(); !e.empty()) return e;
    if (!is_host()) return "forbidden";
    if (!check_media_for_send(media_to_json(media)) || position_ms < 0 || position_ms > kMaxPositionMs) return "invalid_message";
    pending_media_ = true;
    pending_ref_ = ref;
    own_media_ = media; own_ref_ = ref;
    last_set_media_msg_ = msg_set_media(media, position_ms);
    send_member(last_set_media_msg_);
    bind_changed();  // unbinds without a pause until the new epoch arrives
    return "";
}

std::string Party::clear_media() {
    if (auto e = check_member(); !e.empty()) return e;
    if (!is_host()) return "forbidden";
    send_member(msg_clear_media());
    return "";
}
std::string Party::set_control(bool everyone) {
    if (auto e = check_member(); !e.empty()) return e;
    if (!is_host()) return "forbidden";
    send_member(msg_set_control(everyone));
    return "";
}
std::string Party::transfer_host(const std::string& id) {
    if (auto e = check_member(); !e.empty()) return e;
    if (!is_host()) return "forbidden";
    if (!room_ || !room_->find(id)) return "invalid_message";
    send_member(msg_transfer_host(id));
    return "";
}
std::string Party::kick(const std::string& id) {
    if (auto e = check_member(); !e.empty()) return e;
    if (!is_host()) return "forbidden";
    if (!room_ || !room_->find(id)) return "invalid_message";
    send_member(msg_kick(id));
    return "";
}
std::string Party::lock(bool locked) {
    if (auto e = check_member(); !e.empty()) return e;
    if (!is_host()) return "forbidden";
    send_member(msg_lock(locked));
    return "";
}
std::string Party::end() {
    if (auto e = check_member(); !e.empty()) return e;
    if (!is_host()) return "forbidden";
    send_member(msg_end());
    return "";
}

}  // namespace owp
