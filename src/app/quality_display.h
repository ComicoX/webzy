// Display order is independent of the persisted quality IDs in settings.cpp.
#pragma once
#include <algorithm>
#include <numeric>
#include "app/settings.h"

namespace app {
inline const std::vector<int>& quality_display_order(){
    static const auto order=[] {
        const auto& q=quality_options();
        std::vector<int> ids(q.size());
        std::iota(ids.begin(),ids.end(),0);
        std::stable_sort(ids.begin()+1,ids.end(),[&](int a,int b){return q[a].max_kbps>q[b].max_kbps;});
        return ids;
    }();
    return order;
}
inline int quality_display_position(int id){
    const auto& order=quality_display_order();
    const auto it=std::find(order.begin(),order.end(),id);
    return it==order.end()?0:static_cast<int>(it-order.begin());
}
} // namespace app
