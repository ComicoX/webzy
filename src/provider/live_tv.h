#pragma once
#include "emby/live_tv.h"

namespace provider {
// Shared screen-facing adapter. The Plex path retains its existing server
// requests and tuner semantics; Emby has independent stream/timer identities.
class LiveTv {
public:
    explicit LiveTv(std::shared_ptr<plex::PlexServer> server):plex_(std::move(server)),catalog_(plex_){}
    explicit LiveTv(std::shared_ptr<Catalog> emby):catalog_(std::move(emby)){}
    bool is_emby() const {return catalog_&&catalog_->scope().kind==Kind::Emby;}
    std::shared_ptr<Catalog> catalog() const {return catalog_;}
    const std::string& name() const {return catalog_->name();}
    util::Result<std::vector<plex::Dvr>> dvrs(){
        if(!is_emby())return plex_->dvrs(false);
        auto c=emby::live_channels(*catalog_);if(!c)return util::Result<std::vector<plex::Dvr>>::fail(c.error,c.http_status);
        std::vector<plex::Dvr> out;if(!c->empty()){plex::Dvr d;d.key="emby";d.lineup_title=name();out.push_back(std::move(d));}return util::Result<std::vector<plex::Dvr>>::ok(std::move(out));
    }
    util::Result<std::vector<plex::EpgProvider>> epg_providers(){if(!is_emby())return plex_->epg_providers();return util::Result<std::vector<plex::EpgProvider>>::ok({{"emby","","emby"}});}
    util::Result<std::vector<plex::Channel>> channels(const std::vector<plex::EpgProvider>& p){return is_emby()?emby::live_channels(*catalog_):plex_->channels(p);}
    util::Result<std::vector<plex::Program>> guide(const std::vector<plex::EpgProvider>& p,int64_t from,int64_t to){return is_emby()?emby::live_programs(*catalog_,from,to):plex_->guide(p,from,to);}
    util::Result<plex::TuneResult> tune(const std::string& dvr,const std::string& chan){return is_emby()?emby::live_tune(*catalog_,chan):plex_->tune(dvr,chan);}
    util::Result<plex::PlexServer::PlaybackDecision> live_stream_decision(const plex::TuneResult& t,std::optional<int> off,bool hevc,int kbps,const std::string& res,bool native,int boost,const std::string& session){
        if(!is_emby())return plex_->live_stream_decision(t,off,hevc,kbps,res,native,boost,session);
        return emby::live_stream(*catalog_,t,kbps,res,native,off);
    }
    util::Result<plex::PlexServer::TimelineReply> live_timeline(const plex::TuneResult& t,const std::string& state,int64_t pos,int64_t playback){return is_emby()?emby::live_checkin(*catalog_,t,state,pos):plex_->live_timeline(t,state,pos,playback);}
    util::Result<bool> stop_transcode(const std::string& sid){if(!is_emby())return plex_->stop_transcode(sid);return util::Result<bool>::ok(true); /* Emby live_checkin closes both stream and encoding. */}
    util::Result<std::vector<plex::RuleTemplate>> recording_templates(const std::string& id){return is_emby()?emby::live_recording_templates(*catalog_,id):plex_->recording_templates(id);}
    util::Result<std::vector<plex::Library>> libraries(){if(!is_emby())return plex_->libraries();return util::Result<std::vector<plex::Library>>::ok({});}
    util::Result<bool> create_recording(const plex::RuleTemplate& t){return is_emby()?emby::live_create_timer(*catalog_,t):plex_->create_recording(t);}
    util::Result<bool> edit_recording(const std::string& key,const std::vector<std::pair<std::string,std::string>>& prefs){return is_emby()?emby::live_edit_series(*catalog_,key,prefs):plex_->edit_recording(key,prefs);}
    util::Result<bool> move_recording(const std::string& key,const std::string& after){return is_emby()?util::Result<bool>::fail("Priority changes are managed by Emby"):plex_->move_recording(key,after);}
    util::Result<std::vector<plex::RecordingRule>> recording_rules(){return is_emby()?emby::live_series_timers(*catalog_):plex_->recording_rules();}
    util::Result<plex::RecordingRule> recording_rule(const std::string& key){return is_emby()?emby::live_series_timer(*catalog_,key):plex_->recording_rule(key);}
    util::Result<std::vector<plex::Grab>> scheduled_recordings(){return is_emby()?emby::live_timers(*catalog_):plex_->scheduled_recordings();}
    util::Result<std::vector<plex::MediaItem>> completed_recordings(const std::vector<plex::RecordingRule>& rules,const std::vector<plex::Grab>& grabs){return is_emby()?emby::live_recordings(*catalog_):plex_->completed_recordings(rules,grabs);}
    util::Result<bool> delete_recording_rule(const std::string& key){return is_emby()?emby::live_delete_timer(*catalog_,key,true):plex_->delete_recording_rule(key);}
    util::Result<bool> cancel_grab(const std::string& id){return is_emby()?emby::live_delete_timer(*catalog_,id,false):plex_->cancel_grab(id);}
private:
    std::shared_ptr<plex::PlexServer> plex_;
    std::shared_ptr<Catalog> catalog_;
};
}
