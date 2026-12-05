#pragma once
// Fixed local protocol; no release URLs, shell commands or arbitrary paths.
#include "app/storage.h"
#include "app/auth_state.h"
#include "util/json.h"
#include <cstdint>
#include <string>
namespace app {
struct LauncherManagementStatus {
    bool available=false,enabled=false,ready=false,busy=false,official=false,live_enabled=false,live_configured=false,live_known=false;
    std::string installed,id,message;
};
inline LauncherManagementStatus launcher_management_status(Storage& storage,int64_t now){
    LauncherManagementStatus out;
    auto raw=storage.read("launcher-manager-status.json");
    if(!raw||raw->size()>4096)return out;
    auto j=util::parse_json(*raw);if(!j||!j->is_object()||j->get("protocol").as_int()!=1)return out;
    const auto updated=j->get("updated").as_int();
    if(updated<now-15||updated>now+5)return out;
    if(!j->get("enabled").is_bool()||!j->get("busy").is_bool())return out;
    out.available=true;out.enabled=j->get("enabled").as_bool();out.ready=j->get("ready").as_bool();out.busy=j->get("busy").as_bool();out.official=j->get("official").as_bool();
    out.live_known=j->get("liveEnabled").is_bool();out.live_enabled=j->get("liveEnabled").as_bool();out.live_configured=j->get("liveConfigured").as_bool();
    out.installed=j->get("installed").as_string().substr(0,32);out.id=j->get("id").as_string().substr(0,32);out.message=j->get("message").as_string().substr(0,240);
    return out;
}
inline bool launcher_management_pending(Storage& storage,int64_t now){
    if(auto existing=storage.read("launcher-manager-request.json");existing&&existing->size()<=2048){
        if(auto j=util::parse_json(*existing);j&&j->get("protocol").as_int()==1&&j->get("expires").as_int()>=now&&j->get("expires").as_int()<=now+120)return true;
    }
    return false;
}
inline std::string request_launcher_management(Storage& storage,int64_t now,const std::string& action){
    if(action!="install"&&action!="enable"&&action!="disable"&&action!="update"&&action!="live-enable"&&action!="live-disable")return {};
    auto status=launcher_management_status(storage,now);if(!status.available||status.busy)return {};
    if(launcher_management_pending(storage,now))return {};
    auto id=random_client_id();auto j=util::Json::object();
    j.set("protocol",util::Json::integer(1));j.set("id",util::Json::string(id));j.set("expires",util::Json::integer(now+120));j.set("action",util::Json::string(action));
    if(!storage.write("launcher-manager-request.json",j.dump()))return {};
    return id;
}
inline bool launcher_mode(Storage& storage,bool fallback){auto mode=storage.read("launcher-mode");return mode&&(*mode=="on"||*mode=="off")?*mode=="on":fallback;}
}
