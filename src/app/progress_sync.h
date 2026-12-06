// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "app/storage.h"
#include "provider/merged.h"
#include "plex/plex_server.h"
#include "emby/auth.h"
#include <cstdlib>
namespace app {
inline constexpr const char* progress_sync_file="progress-sync.json";
inline bool safe_sync_pair(const provider::MediaItem& a,const provider::MediaItem& b){
    if((a.type!="movie"&&a.type!="episode")||a.type!=b.type||!provider::same_external_title(a,b)||a.edition_title!=b.edition_title||(a.year>0&&b.year>0&&a.year!=b.year)||a.duration_ms<=0||b.duration_ms<=0)return false;
    if(a.type=="episode"&&(!a.episode_numbers_known||!b.episode_numbers_known||a.index!=b.index||a.parent_index!=b.parent_index))return false;
    return std::abs(a.duration_ms-b.duration_ms)<=std::min<int64_t>(90000,std::min(a.duration_ms,b.duration_ms)/50);
}
inline util::Json sync_links(Storage& s){if(auto raw=s.read(progress_sync_file);raw&&raw->size()<=512*1024)if(auto j=util::parse_json(*raw);j&&j->is_array()&&j->size()<=256)return std::move(*j);return util::Json::array();}
inline bool sync_enabled(Storage& s,const provider::Ref& a,const provider::Ref& b){const auto links=sync_links(s);for(const auto& j:links.items())if(j.get("plex").as_string()==a.key()&&j.get("emby").as_string()==b.key())return true;return false;}
inline bool set_sync(Storage& s,const provider::Ref& a,const provider::Ref& b,bool on){
    if(!a.valid()||!b.valid()||a.scope.kind!=provider::Kind::Plex||b.scope.kind!=provider::Kind::Emby)return false;
    auto old=sync_links(s),out=util::Json::array();for(const auto& j:old.items())if(j.get("plex").as_string()!=a.key()&&j.get("emby").as_string()!=b.key()&&out.size()<255)out.push(j);
    if(on){auto j=util::Json::object();j.set("plex",util::Json::string(a.key()));j.set("emby",util::Json::string(b.key()));j.set("plexId",util::Json::string(a.id));j.set("embyId",util::Json::string(b.id));out.push(std::move(j));}
    auto text=out.dump();return text.size()<=512*1024&&s.write(progress_sync_file,text);
}
inline std::optional<provider::Ref> sync_target(Storage& s,const provider::Ref& source,const provider::Scope& target){
    if(!source.valid()||!target.valid()||source.scope.kind==target.kind)return {};
    const bool p=source.scope.kind==provider::Kind::Plex;const auto links=sync_links(s);for(const auto& j:links.items()){
        if(j.get(p?"plex":"emby").as_string()!=source.key())continue;
        provider::Ref r{target,provider::Resource::Item,j.get(p?"embyId":"plexId").as_string()};if(r.valid()&&r.key()==j.get(p?"emby":"plex").as_string())return r;
    }return {};
}
struct SyncPlan {std::shared_ptr<provider::Catalog> source,target;provider::MediaItem before,other;};
inline bool sync_unchanged(const provider::MediaItem& a,const provider::MediaItem& b){return a.ref()==b.ref()&&a.view_offset_ms==b.view_offset_ms&&a.view_count==b.view_count&&a.last_viewed_at==b.last_viewed_at;}
inline std::shared_ptr<SyncPlan> prepare_sync(std::shared_ptr<provider::Catalog> source,std::shared_ptr<provider::Catalog> target,provider::Ref a,provider::Ref b){
    auto x=source->item(a),y=target->item(b);if(!x||!y||x->ref()!=a||y->ref()!=b||!safe_sync_pair(*x,*y)||x->parts.size()>1||y->parts.size()>1||x->emby_part_count>1||y->emby_part_count>1)return {};
    return std::make_shared<SyncPlan>(SyncPlan{std::move(source),std::move(target),std::move(*x),std::move(*y)});
}
inline void apply_sync(const SyncPlan& plan,int64_t at,int64_t duration,bool credits){
    if(at<=0||duration<=0||std::abs(duration-plan.before.duration_ms)>std::min<int64_t>(90000,duration/50))return;
    auto a=plan.source->item(plan.before.ref()),b=plan.target->item(plan.other.ref());
    if(!a||!b||a->ref()!=plan.before.ref()||!safe_sync_pair(*a,*b)||!sync_unchanged(*b,plan.other)||sync_unchanged(*a,plan.before)||a->last_viewed_at<=0||b->last_viewed_at>a->last_viewed_at)return;
    // Never automatically clear watched status or overwrite progress that changed during playback.
    if(b->watched())return;
    const bool watched=a->watched()&&(credits||at>=duration-duration/10);
    if(!watched&&(a->watched()||a->view_offset_ms<=0||a->view_offset_ms>=b->duration_ms-b->duration_ms/10||std::abs(a->view_offset_ms-at)>5000))return;
    if(auto p=std::dynamic_pointer_cast<plex::PlexServer>(plan.target)){if(watched)p->mark_watched(b->rating_key);else p->set_resume(b->rating_key,a->view_offset_ms);}
    else if(watched)emby::set_watched(*plan.target,b->ref(),true);else emby::set_resume(*plan.target,*b,a->view_offset_ms);
}
}
