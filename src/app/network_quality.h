// Quality advice is deliberately non-mutating and connection-scoped.
#pragma once
#include "app/settings.h"
#include "provider/catalog.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <map>
#include <memory>
#include <optional>

namespace app {
// Conservative allowance for bitrate peaks and other traffic. Return 0 when
// even the lowest preset is above the budget; never call that preset safe.
inline int quality_for_speed(double mbps){
    if(!std::isfinite(mbps)||mbps<=0)return 0;
    const auto& q=quality_options();
    int best=0;
    for(size_t i=1;i<q.size();++i)if(q[i].max_kbps<=mbps*700.0&&q[i].max_kbps>q[best].max_kbps)best=static_cast<int>(i);
    return best;
}
// Original has no cap; only suggest it when the conservative budget exceeds
// every capped preset. Keep lower-quality advice separate and always capped.
inline bool original_quality_headroom(double mbps){
    const auto& q=quality_options();
    const auto highest=std::max_element(q.begin(),q.end(),[](const auto& a,const auto& b){return a.max_kbps<b.max_kbps;});
    return std::isfinite(mbps)&&mbps*700.0>highest->max_kbps;
}
inline int stream_bitrate(int quality,int source_kbps){
    const auto& q=quality_options();
    if(quality<=0||quality>=static_cast<int>(q.size()))return std::max(0,source_kbps);
    return source_kbps>0?std::min(q[quality].max_kbps,source_kbps):q[quality].max_kbps;
}
inline int lower_quality(int quality,int source_kbps,std::optional<double> speed={}){
    const auto& q=quality_options();
    int limit=stream_bitrate(quality,source_kbps);
    if(speed){const int safe=quality_for_speed(*speed);if(!safe)return 0;limit=limit>0?std::min(limit-1,q[safe].max_kbps):q[safe].max_kbps;}
    else if(limit>0)--limit;
    if(limit<=0)return 0;
    int best=0;
    for(size_t i=1;i<q.size();++i)
        if(q[i].max_kbps<=limit&&q[i].max_kbps>q[best].max_kbps)best=static_cast<int>(i);
    return best;
}
class ConnectionMeasurements {
    using Clock=std::chrono::steady_clock;
    struct Entry {std::weak_ptr<provider::Catalog> connection;double mbps=0;Clock::time_point at;};
    std::map<provider::Kind,Entry> measurements_;
public:
    void record(const std::shared_ptr<provider::Catalog>& connection,const net::ConnectionSpeed& result,Clock::time_point now=Clock::now()){
        if(!connection)return;
        if(result.valid())measurements_[connection->scope().kind]={connection,result.mbps,now};
        else measurements_.erase(connection->scope().kind);
    }
    std::optional<double> recent(const std::shared_ptr<provider::Catalog>& connection,Clock::time_point now=Clock::now())const{
        if(!connection)return {};
        auto it=measurements_.find(connection->scope().kind);
        if(it==measurements_.end()||it->second.connection.lock()!=connection||now<it->second.at||now-it->second.at>std::chrono::minutes(10))return {};
        return it->second.mbps;
    }
    void clear(){measurements_.clear();}
};
inline int lowest_quality_bitrate(){
    const auto& q=quality_options();
    return std::min_element(q.begin()+1,q.end(),[](const auto& a,const auto& b){return a.max_kbps<b.max_kbps;})->max_kbps;
}
class NetworkAdvisor {
public:
    void reset(){*this=NetworkAdvisor{};}
    // Only after a frame has been presented; normal startup, pause and seeks
    // must not be interpreted as a slow connection. One advisory per stream.
    void update(int dt,bool eligible,bool buffering,bool paused_or_seeking,int quality,int source_kbps,std::optional<double> speed){
        const int elapsed=std::clamp(dt,0,1000);
        remaining_=std::max(0,remaining_-elapsed);
        if(!eligible||paused_or_seeking){stall_=observed_=remaining_=0;return;}
        if(warned_)return;
        if(quality>0&&quality<static_cast<int>(quality_options().size())&&quality_options()[quality].max_kbps<=lowest_quality_bitrate())return;
        observed_=std::min(5000,observed_+elapsed);
        stall_=buffering?std::min(8000,stall_+elapsed):0;
        const int bitrate=stream_bitrate(quality,source_kbps);
        const bool measured=observed_>=5000&&speed&&bitrate>0&&bitrate>*speed*700.0;
        if(!measured&&stall_<8000)return;
        if(bitrate>0&&bitrate<=lowest_quality_bitrate())return;
        const int next=lower_quality(quality,source_kbps,measured?speed:std::nullopt);
        headline_=measured?"Recent server connection: "+net::speed_label(*speed):"Playback is buffering";
        if(measured&&!next&&quality_for_speed(*speed)==0)detail_="Connection may be too slow even for the lowest quality.";
        else if(next)detail_="Try "+std::string(quality_options()[next].label)+" in Quality.";
        else detail_="Connection or server may be slow. Try a lower Quality.";
        if(!measured&&next)detail_="Connection or server may be slow. Try "+std::string(quality_options()[next].label)+" in Quality.";
        warned_=true;remaining_=12000;
    }
    bool visible()const{return remaining_>0;}
    const std::string& headline()const{return headline_;}
    const std::string& detail()const{return detail_;}
private:
    int stall_=0,observed_=0,remaining_=0;
    bool warned_=false;
    std::string headline_,detail_;
};
} // namespace app
