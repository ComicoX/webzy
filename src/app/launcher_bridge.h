#pragma once
#include "app/auth_state.h"
#include "plex/models.h"
#include "plex/livetv.h"
#include "util/result.h"
#include "plex/catalog_identity.h"
#include "provider/merged.h"
#include <algorithm>
#include <functional>
#include <set>
namespace app {
// Versioned, private device-local IPC; private Webzy launcher mailbox.
inline constexpr int kLauncherVersion=1;
inline std::string launcher_scope(const AuthState& auth,const provider::Scope& emby={}){
    auto a=util::Json::array();a.push(util::Json::string(auth.server_id));a.push(util::Json::string(auth.profile_uuid));if(emby.valid())a.push(util::Json::string(emby.key()));return a.dump();
}
inline bool launcher_live_configured(Storage& st,const AuthState& auth){
    if(auth.token.empty()||auth.server_id.empty())return false;
    if(auto raw=st.read("launcher-live-setup.json");raw&&raw->size()<=2048){
        if(auto j=util::parse_json(*raw);j&&j->get("scope").as_string()==launcher_scope(auth)&&j->get("account").as_string()==auth.account_scope)return j->get("available").as_bool();
    }
    return false;
}
// A recent successful discovery for this exact scope may cover a temporary
// failure of a redundant verification request, but never a denial or empty list.
inline bool recent_launcher_live_setup(Storage& st,const AuthState& auth,int64_t now){
    if(!launcher_live_configured(st,auth))return false;
    if(auto raw=st.read("launcher-live-setup.json");raw&&raw->size()<=2048){
        if(auto j=util::parse_json(*raw);j&&j->get("checkedAt").is_integer()){
            const auto checked=j->get("checkedAt").as_int();return checked>0&&checked<=now&&checked>=now-120;
        }
    }
    return false;
}
inline bool temporary_dvr_failure(const util::Result<std::vector<plex::Dvr>>& r){
    return !r&&(r.http_status==502||r.http_status==503||r.http_status==504||(r.http_status==0&&r.error.starts_with("network: ")));
}
inline bool publish_launcher_live_setup(Storage& st,const AuthState& auth,bool available,int64_t now=0){
    auto j=util::Json::object();j.set("scope",util::Json::string(launcher_scope(auth)));j.set("account",util::Json::string(auth.account_scope));j.set("available",util::Json::boolean(available&&!auth.token.empty()&&!auth.server_id.empty()));
    j.set("checkedAt",util::Json::integer(now));
    // Rewrite even identical content: webOS may have reset file permissions.
    return st.write("launcher-live-setup.json",j.dump());
}
inline std::string last_live_channel(Storage& st,const AuthState& auth){
    if(auth.server_id.empty())return {};
    if(auto raw=st.read("last-live-channel.json"))if(auto j=util::parse_json(*raw))return j->get(launcher_scope(auth)).as_string();
    return {};
}
inline void remember_live_channel(Storage& st,const AuthState& auth,const std::string& id){
    if(auth.server_id.empty()||id.empty())return;
    auto j=util::Json::object();if(auto raw=st.read("last-live-channel.json"))if(auto old=util::parse_json(*raw);old&&old->is_object())j=std::move(*old);
    if(j.get(launcher_scope(auth)).as_string()==id)return;
    j.set(launcher_scope(auth),util::Json::string(id));st.write("last-live-channel.json",j.dump());
}
inline bool launcher_media_id(const std::string& id){
    const bool emby=id.starts_with("e-");const auto value=emby?id.substr(2):id;
    return !value.empty()&&value.size()<=64&&std::all_of(value.begin(),value.end(),[emby](char ch){return (ch>='0'&&ch<='9')||(emby&&((ch>='A'&&ch<='Z')||(ch>='a'&&ch<='z')||ch=='-'||ch=='_'));});
}
inline std::string launcher_item_id(const plex::MediaItem& item){return item.source.kind==provider::Kind::Emby?"e-"+item.rating_key:item.rating_key;}
struct LauncherCommand {std::string action,id,request_id,scope;int64_t expires=0;};
inline std::optional<LauncherCommand> parse_launcher_command(const std::string& raw,int64_t now){
    if(raw.size()>4096)return {};
    auto j=util::parse_json(raw);if(!j||!j->is_object()||!j->get("version").is_integer()||j->get("version").as_int()!=kLauncherVersion||!j->get("expires").is_integer())return {};
    const auto expiry=j->get("expires").as_int();if(expiry<now||expiry>now+120)return {};
    LauncherCommand c{j->get("action").as_string(),j->get("id").as_string(),j->get("requestId").as_string(),j->get("scope").as_string(),expiry};
    if(c.request_id.empty()||c.request_id.size()>64||!std::all_of(c.request_id.begin(),c.request_id.end(),[](char ch){return (ch>='0'&&ch<='9')||(ch>='a'&&ch<='z')||(ch>='A'&&ch<='Z')||ch=='-'||ch=='_';})||c.scope.size()>512)return {};
    if(c.action=="open"){if(!launcher_media_id(c.id)||c.scope.empty())return {};}
    else if(c.action!="liveService"&&c.action!="browse"&&c.action!="suspendLive")return {};
    return c;
}
inline void publish_launcher_home(Storage& st,const AuthState& auth,const std::vector<plex::MediaItem>& cw,std::vector<plex::MediaItem> recent,int64_t now,const std::function<std::string(const plex::MediaItem&)>& artwork={},bool cw_ready=true,bool recent_ready=true,const provider::Scope& emby={}){
    if((auth.server_id.empty()||auth.token.empty())&&!emby.valid())return;
    const auto scope=launcher_scope(auth,emby);if(scope.size()>512)return;
    auto root=util::Json::object();root.set("version",util::Json::integer(kLauncherVersion));root.set("updated",util::Json::integer(now));root.set("scope",util::Json::string(scope));
    std::stable_sort(recent.begin(),recent.end(),[](const auto& a,const auto& b){return a.added_at>b.added_at;});
    auto row=[&](const std::vector<plex::MediaItem>& items,bool recent_row){auto list=util::Json::array();std::set<std::string> seen;std::vector<const plex::MediaItem*> included;
        for(const auto& i:items){if(list.size()>=50)break;if((i.source.kind==provider::Kind::Emby?(!emby.valid()||i.source!=emby):(auth.token.empty()||(!i.source.legacy_plex()&&i.source!=auth.scope())))||!launcher_media_id(launcher_item_id(i))||(i.type!="movie"&&i.type!="show"&&i.type!="episode"&&i.type!="season"))continue;
            const auto key=recent_row&&i.type=="episode"&&!i.grandparent_rating_key.empty()?i.grandparent_rating_key:recent_row&&i.type=="season"&&!i.parent_rating_key.empty()?i.parent_rating_key:i.rating_key;
            const auto scoped_key=i.source.key()+":"+key;
            if(seen.contains(scoped_key))continue;
            if(recent_row&&std::any_of(included.begin(),included.end(),[&](auto prior){return i.edition_title==prior->edition_title&&((i.year<=0||prior->year<=0)||i.year==prior->year)&&plex::same_catalog_identity(i,*prior);}))continue;
            seen.insert(scoped_key);included.push_back(&i);
            auto x=util::Json::object();x.set("id",util::Json::string(launcher_item_id(i)));x.set("type",util::Json::string(i.type));x.set("title",util::Json::string(i.title));x.set("showTitle",util::Json::string(i.grandparent_title.empty()?i.parent_title:i.grandparent_title));x.set("year",util::Json::integer(i.year));x.set("duration",util::Json::integer(i.duration_ms));x.set("offset",util::Json::integer(i.view_offset_ms));x.set("addedAt",util::Json::integer(i.added_at));if(artwork)x.set("artwork",util::Json::string(artwork(i)));list.push(std::move(x));}
        return list;};
    auto previous=util::Json::object();
    if(auto raw=st.read("glasshouse-home.json"))if(auto j=util::parse_json(*raw);j&&j->get("version").as_int()==kLauncherVersion&&j->get("scope").as_string()==scope)previous=std::move(*j);
    auto save_row=[&](const char* key,const char* ready_key,bool ready,util::Json fresh){
        auto old=previous.get(key);const bool keep=!ready&&old.is_array();
        root.set(key,keep?std::move(old):std::move(fresh));
        root.set(ready_key,util::Json::boolean(ready||(keep&&previous.get(ready_key).as_bool(true))));
    };
    save_row("continueWatching","continueReady",cw_ready,row(cw,false));
    save_row("recentlyAdded","recentReady",recent_ready,row(recent,true));
    st.write("glasshouse-home.json",root.dump());
}
}
