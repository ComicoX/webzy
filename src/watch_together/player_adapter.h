#pragma once
#include "owp/party.h"
#include "playback/playback_engine.h"
namespace watch_together {
// Direct-play adapter. The screen pumps the engine and completions on the owner thread.
class PlayerAdapter final : public owp::IPlayerAdapter {
public:
    explicit PlayerAdapter(webzy::IPlaybackEngine& e):engine_(e){}
    int64_t position_ms() const override{return engine_.position_ms();}
    bool paused() const override{return engine_.paused_for_sync();}
    bool buffering() const override{return engine_.buffering();}
    bool first_frame_shown() const override{return engine_.first_frame_shown();}
    std::optional<int64_t> duration_ms() const override{auto d=engine_.duration_ms();return d>0?std::optional<int64_t>(d):std::nullopt;}
    bool can_set_rate() const override{return engine_.can_set_rate();}
    void play() override{engine_.play();}
    void pause() override{engine_.pause();}
    void seek(int64_t p) override{engine_.seek_ms(p);}
    void set_rate(double r) override{engine_.set_rate(r);}
    std::optional<bool> start_command(uint64_t id,const owp::StepAction& a) override{
        if(a.kind==owp::StepAction::Kind::Play)return engine_.try_play();
        if(a.kind!=owp::StepAction::Kind::Seek)return IPlayerAdapter::start_command(id,a);
        if(!engine_.try_seek_ms(a.position_ms))return false;
        if(!engine_.seek_pending())return true;
        pending_=id;elapsed_=0;return {};
    }
    bool command_pending() const { return pending_.has_value(); }
    void pump(owp::Party& p,int dt){if(!pending_)return;elapsed_+=dt;if(!engine_.seek_pending()||elapsed_>=10000||engine_.state()==webzy::PlaybackState::Error){auto id=*pending_;pending_.reset();p.player_command_finished(this,id,!engine_.seek_pending()&&engine_.first_frame_shown()&&engine_.state()!=webzy::PlaybackState::Error);}}
    void abort(owp::Party& p){if(pending_){auto id=*pending_;pending_.reset();p.player_command_finished(this,id,false);}}
private:
    webzy::IPlaybackEngine& engine_;
    std::optional<uint64_t> pending_;
    int elapsed_=0;
};
}
