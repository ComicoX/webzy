#include "screens/screens.h"
#include "plex/resume_selection.h"
#include <algorithm>

namespace screens {
using namespace ui;
namespace {
using ItemResult=util::Result<provider::MediaItem>;
using ChildrenResult=util::Result<std::vector<provider::MediaItem>>;
void retain_preview(provider::MediaItem& fresh,const provider::MediaItem& old){
    if(fresh.thumb.empty())fresh.thumb=old.thumb;
    if(fresh.art.empty())fresh.art=old.art;
    if(fresh.grandparent_thumb.empty())fresh.grandparent_thumb=old.grandparent_thumb;
    if(fresh.grandparent_title.empty())fresh.grandparent_title=old.grandparent_title;
    if(fresh.grandparent_rating_key.empty())fresh.grandparent_rating_key=old.grandparent_rating_key;
    if(fresh.parent_title.empty())fresh.parent_title=old.parent_title;
    if(fresh.parent_rating_key.empty())fresh.parent_rating_key=old.parent_rating_key;
    if(!fresh.parent_index_known){fresh.parent_index=old.parent_index;fresh.parent_index_known=old.parent_index_known;}
    if(!fresh.index_known){fresh.index=old.index;fresh.index_known=old.index_known;}
    fresh.episode_numbers_known=fresh.index_known&&fresh.parent_index_known;
}
}
// Emby uses the same detail, shelf and episode-browser presentation as Plex.
// User-state mutations remain separate from library browsing.
void DetailScreen::load_emby(){
    if(emby_loading_)return;
    auto catalog=ctx_.providers.find(item_.source);if(!catalog)return;
    emby_detail_catalog_=catalog;auto preview=item_;emby_loading_=true;error_.clear();
    struct Data{ItemResult item;ItemResult show;ChildrenResult children,related;};
    ctx_.exec.async<Data>([catalog,preview]{
        auto item=catalog->item(preview.ref());auto show=ItemResult::fail("");auto children=ChildrenResult::ok({});
        if(item&&item->type==preview.type){
            retain_preview(*item,preview);
            if(item->type=="show"){show=ItemResult::ok(*item);children=catalog->child_items(item->ref());}
            else if(item->type=="season"||item->type=="episode"){
                auto id=item->grandparent_rating_key;
                if(id.empty()&&item->type=="season")id=item->parent_rating_key;
                if(!id.empty()){
                    provider::Ref ref{catalog->scope(),provider::Resource::Item,id};show=catalog->item(ref);
                    if(show&&show->type=="show")children=catalog->child_items(ref);
                }
                // A server can omit the series from the item response. Keep the actual season,
                // not an invented season ID, available for browsing in that case.
                if(item->type=="season"&&(!show||!children)){children=ChildrenResult::ok({*item});}
            }
        }
        auto related=item&&(item->type=="movie"||item->type=="show")?emby::similar(*catalog,item->ref()):ChildrenResult::ok({});
        return Data{std::move(item),std::move(show),std::move(children),std::move(related)};
    },[this,catalog,preview](Data data){
        if(!ctx_.providers.current(catalog))return;
        emby_loading_=false;
        if(!data.item||data.item->type!=preview.type||data.item->ref()!=preview.ref()){error_=data.item?"Unexpected Emby metadata":data.item.error;return;}
        item_=std::move(*data.item);related_=data.related?std::move(*data.related):std::vector<provider::MediaItem>{};restore_emby_choice();loaded_=true;kids_loaded_=true;
        if(!data.children){error_=data.children.error;return;}
        if(item_.type=="movie"||item_.type=="clip")return;
        if(data.show&&data.show->type=="show")series_=std::move(*data.show);
        else {series_={};series_.source=item_.source;series_.type="show";series_.rating_key=item_.grandparent_rating_key;series_.title=item_.grandparent_title;series_.thumb=item_.grandparent_thumb;series_.art=item_.art;}
        seasons_.clear();std::vector<provider::MediaItem> direct;
        for(auto& child:*data.children){if(!catalog->owns(child.ref(),provider::Resource::Item))continue;if(child.type=="season")seasons_.push_back(std::move(child));else if(child.type=="episode")direct.push_back(std::move(child));}
        if(item_.type=="show"){
            auto selected=children_.empty()||kids_.index()>=int(children_.size())?std::string{}:children_[kids_.index()].rating_key;
            children_=seasons_.empty()?std::move(direct):seasons_;
            if(shelf_==0){kids_.set_count(int(children_.size()));if(!shelf_interacted_&&!children_.empty())in_children_=true;
                auto it=std::find_if(children_.begin(),children_.end(),[&](const auto& m){return m.rating_key==selected;});if(it!=children_.end())kids_.set_index(int(it-children_.begin()));}
            if(arr_entry())reconcile_arr();
            return;
        }
        const auto season_id=item_.type=="season"?item_.rating_key:item_.parent_rating_key;
        const auto episode_id=item_.type=="episode"?item_.rating_key:preferred_episode_;
        auto it=std::find_if(seasons_.begin(),seasons_.end(),[&](const auto& s){return s.rating_key==season_id;});
        if(it!=seasons_.end()){
            tv_view_=true;in_children_=true;load_emby_season(int(it-seasons_.begin()),episode_id);return;
        }
        if(!direct.empty()&&item_.type=="episode"){
            tv_view_=true;in_children_=true;children_=std::move(direct);kids_.set_count(int(children_.size()));
            auto episode=std::find_if(children_.begin(),children_.end(),[&](const auto& e){return e.rating_key==episode_id;});
            kids_.set_index(episode==children_.end()?0:int(episode-children_.begin()));select_episode(kids_.index());
        }
    },life_);
}
void DetailScreen::load_emby_season(int index,const std::string& preferred){
    auto catalog=emby_detail_catalog_;if(!ctx_.providers.current(catalog)||index<0||index>=int(seasons_.size()))return;
    ++episode_generation_;auto generation=++season_generation_;season_index_=index;children_.clear();kids_.set_count(0);shelf_=0;shelf_first_[0]=0;item_=seasons_[index];loaded_=false;kids_loaded_=false;error_.clear();hint_.clear();
    auto ref=item_.ref();
    ctx_.exec.async<ChildrenResult>([catalog,ref]{return catalog->child_items(ref);},[this,catalog,generation,preferred](auto result){
        if(!ctx_.providers.current(catalog)||generation!=season_generation_)return;
        kids_loaded_=true;
        if(!result){error_=result.error;loaded_=true;return;}
        for(auto& e:*result)if(e.type=="episode"&&catalog->owns(e.ref(),provider::Resource::Item))children_.push_back(std::move(e));
        merge_arr_season_children();
        kids_.set_count(int(children_.size()));if(children_.empty()){loaded_=true;in_children_=false;hint_="No episodes in this season";return;}
        int best=plex::preferred_episode_index(children_);
        for(int i=0;i<int(children_.size());++i)if(children_[i].rating_key==preferred){best=i;break;}
        kids_.set_index(std::max(0,best));select_episode(kids_.index());
    },life_);
}
void DetailScreen::load_emby_episode(){
    auto catalog=emby_detail_catalog_;if(!ctx_.providers.current(catalog))return;
    auto preview=item_;auto generation=++episode_generation_;
    ctx_.exec.async<ItemResult>([catalog,ref=preview.ref()]{return catalog->item(ref);},[this,catalog,preview,generation](auto result){
        if(!ctx_.providers.current(catalog)||generation!=episode_generation_)return;
        if(!result||result->type!="episode"||result->ref()!=preview.ref()){error_=result?"Unexpected Emby episode":result.error;return;}
        retain_preview(*result,preview);item_=std::move(*result);restore_emby_choice();loaded_=true;
        if(in_children_&&shelf_!=0){if(shelf_count()==0)select_shelf(0);else kids_.set_count(shelf_count());}
        for(auto& e:children_)if(e.ref()==item_.ref())e=item_;
    },life_);
}
} // namespace screens
