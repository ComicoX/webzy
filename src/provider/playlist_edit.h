#pragma once
#include "provider/models.h"
#include <algorithm>
#include <set>

namespace provider::playlist {
enum class Action { Create, Add, Rename, Delete, Remove, MoveUp, MoveDown };
struct Edit {
    Action action=Action::Create;
    Ref playlist, media;
    std::string name;
    std::vector<MediaItem> expected;
    size_t index=0;
};
inline bool safe_id(const std::string& id){return !id.empty()&&id.size()<=512&&id.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_")==std::string::npos;}
inline bool valid_name(const std::string& s){return !s.empty()&&s.size()<=160&&s.find_first_not_of(' ')!=s.npos&&std::none_of(s.begin(),s.end(),[](unsigned char c){return c<32||c==127;});}
inline bool entry_action(Action a){return a==Action::Remove||a==Action::MoveUp||a==Action::MoveDown;}
inline bool matches(const std::vector<MediaItem>& a,const std::vector<MediaItem>& b){
    if(a.size()!=b.size())return false;
    std::set<std::string> ids;
    for(size_t i=0;i<a.size();++i)if(a[i].ref()!=b[i].ref()||!safe_id(a[i].playlist_item_id)||a[i].playlist_item_id!=b[i].playlist_item_id||!ids.insert(a[i].playlist_item_id).second)return false;
    return true;
}
inline bool valid_index(const Edit& e){return e.index<e.expected.size()&&(e.action!=Action::MoveUp||e.index>0)&&(e.action!=Action::MoveDown||e.index+1<e.expected.size());}
inline bool eligible(const MediaItem& m){return !m.arr_placeholder&&(m.type=="movie"||m.type=="episode")&&m.ref().valid()&&safe_id(m.rating_key);}
}
