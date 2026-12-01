// A timer belongs to the current continuous playback session, not the saved profile.
#pragma once
#include <array>
#include <atomic>
#include <chrono>
#include <memory>
#include <string>
#include <algorithm>
#include "util/strutil.h"

namespace app {
class SleepTimer {
public:
    using Clock=std::chrono::steady_clock;
    using TimePoint=Clock::time_point;
    static constexpr int EndOfTitle=-1;
    static constexpr std::array<int,7> minutes{0,15,30,45,60,90,120};
    int choice() const { return choice_; }
    bool active() const { return choice_!=0; }
    bool at_end() const { return choice_==EndOfTitle; }
    bool turn_off_tv() const { return turn_off_; }
    void set_turn_off_tv(bool enabled) { turn_off_=enabled; }
    bool set(int choice, TimePoint now, bool allow_end=true) {
        if(!(choice==EndOfTitle&&allow_end)&&std::find(minutes.begin(),minutes.end(),choice)==minutes.end())return false;
        choice_=choice;
        deadline_=now+std::chrono::minutes(std::max(0,choice));
        return true;
    }
    bool due(TimePoint now) const { return choice_>0&&now>=deadline_; }
    void reset(){choice_=0;turn_off_=false;deadline_={};}
    std::string remaining(TimePoint now) const {
        if(!active())return "Off";
        if(at_end())return "End of current title";
        const auto ms=std::max<int64_t>(0,std::chrono::duration_cast<std::chrono::milliseconds>(deadline_-now).count());
        return util::format_clock(ms+999);
    }
    // Keep power-off behind the actual asynchronous session retirement and any
    // in-flight decisions/tunes that may still produce a resource to retire.
    class Ticket {
    public:
        explicit Ticket(std::shared_ptr<std::atomic<unsigned>> count):count_(std::move(count)){++*count_;}
        ~Ticket(){--*count_;}
        Ticket(const Ticket&)=delete;
        Ticket& operator=(const Ticket&)=delete;
    private:
        std::shared_ptr<std::atomic<unsigned>> count_;
    };
    std::shared_ptr<Ticket> track_cleanup() const {return std::make_shared<Ticket>(pending_);}
    bool cleanup_pending() const {return pending_->load()!=0;}
private:
    int choice_=0;
    bool turn_off_=false;
    TimePoint deadline_{};
    std::shared_ptr<std::atomic<unsigned>> pending_=std::make_shared<std::atomic<unsigned>>(0);
};
} // namespace app
