#pragma once
#include "provider/catalog.h"
#include "plex/plex_server.h"

namespace emby {
// Blocking, authenticated operations bound to a single verified Emby catalog.
// The shared guide models carry the provider's original opaque IDs; no Plex
// subscription or capture-window interpretation is applied to Emby.
util::Result<std::vector<plex::Channel>> live_channels(provider::Catalog&);
util::Result<std::vector<plex::Program>> live_programs(provider::Catalog&,int64_t from,int64_t to);
util::Result<plex::TuneResult> live_tune(provider::Catalog&,const std::string& channel);
util::Result<plex::PlexServer::PlaybackDecision> live_stream(provider::Catalog&,const plex::TuneResult&,int kbps,const std::string& resolution,bool native,std::optional<int> offset);
util::Result<plex::PlexServer::TimelineReply> live_checkin(provider::Catalog&,const plex::TuneResult&,const std::string& state,int64_t position);
util::Result<std::vector<plex::Grab>> live_timers(provider::Catalog&);
util::Result<std::vector<plex::RecordingRule>> live_series_timers(provider::Catalog&);
util::Result<std::vector<plex::MediaItem>> live_recordings(provider::Catalog&);
util::Result<std::vector<plex::RuleTemplate>> live_recording_templates(provider::Catalog&,const std::string& program);
util::Result<bool> live_create_timer(provider::Catalog&,const plex::RuleTemplate&);
util::Result<plex::RecordingRule> live_series_timer(provider::Catalog&,const std::string&);
util::Result<bool> live_edit_series(provider::Catalog&,const std::string&,const std::vector<std::pair<std::string,std::string>>&);
util::Result<bool> live_delete_timer(provider::Catalog&,const std::string&,bool series);
}
