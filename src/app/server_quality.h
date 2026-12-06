// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "app/settings.h"
#include "provider/identity.h"
#include "util/json.h"
namespace app {
inline constexpr const char* server_quality_file="server-quality.json";
inline util::Json read_server_qualities(Storage& st){
    if(auto raw=st.read(server_quality_file);raw&&raw->size()<=128*1024)
        if(auto j=util::parse_json(*raw);j&&j->is_object()&&j->size()<=128)return std::move(*j);
    return util::Json::object();
}
inline int server_quality(Storage& st,const provider::Scope& scope){
    if(!scope.valid())return -1;
    auto j=read_server_qualities(st);auto v=j.get(scope.key()).as_int(-1);
    return v>=0&&v<int(quality_options().size())?int(v):-1;
}
inline bool save_server_quality(Storage& st,const provider::Scope& scope,int quality){
    if(!scope.valid()||quality< -1||quality>=int(quality_options().size()))return false;
    auto old=read_server_qualities(st),next=util::Json::object();auto key=scope.key();
    for(const auto& k:old.keys())if(k!=key&&next.size()<127)next.set(k,old.get(k));
    if(quality>=0)next.set(key,util::Json::integer(quality));
    auto text=next.dump();return text.size()<=128*1024&&st.write(server_quality_file,text);
}
inline int effective_quality(Storage& st,const provider::Scope& scope,const PlaybackSettings& s,bool live=false){
    if(live&&s.live_quality>=0)return s.live_quality;
    const int q=server_quality(st,scope);return q<0?s.quality:q;
}
}
