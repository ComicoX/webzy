#include "screens/screens.h"
#include <algorithm>
#include <cmath>

namespace screens {

std::string item_title(const plex::MediaItem& it) {
    return (it.type == "episode" && !it.grandparent_title.empty()&&!util::looks_like_media_filename(it.grandparent_title)) ? it.grandparent_title : it.pretty_title();
}

std::string item_subtitle(const plex::MediaItem& it) {
    if (it.type == "episode") return "S" + std::to_string(it.parent_index) + "E" + std::to_string(it.index) + "  " + it.pretty_title();
    if (it.type == "playlist" || it.type == "collection") return it.leaf_count>0?std::to_string(it.leaf_count)+" items":std::string();
    if (it.type == "movie") {auto year=it.year>0?std::to_string(it.year):std::string{};return it.edition_title.empty()?year:it.edition_title+(year.empty()?"":" · "+year);}
    if (it.type == "season" && it.leaf_count > 0) return std::to_string(it.leaf_count) + " episodes";
    if (it.type == "show" && it.leaf_count > 0) return std::to_string(it.leaf_count) + " episodes";
    return {};
}

std::string item_ratings(const plex::MediaItem& it,bool include_personal) {
    std::string ratings;
    auto score=[&](double v,const std::string& source,std::string label){
        if(!std::isfinite(v)||v<0||v>10)return;
        const bool rt=source.find("rottentomatoes")!=std::string::npos;
        if(rt)label="Rotten Tomatoes "+label;
        else if(source.find("imdb")!=std::string::npos)label="IMDb";
        else if(source.find("themoviedb")!=std::string::npos||source.find("tmdb")!=std::string::npos)label="TMDb";
        else if(source.find("thetvdb")!=std::string::npos||source.find("tvdb")!=std::string::npos)label="TVDB";
        if(!ratings.empty())ratings+="   |   ";
        int n=int(std::lround(v*10));
        ratings+=label+" "+(rt?std::to_string(n)+"%":std::to_string(n/10)+"."+std::to_string(n%10)+"/10");
    };
    score(it.rating,it.rating_image,"Critic");score(it.audience_rating,it.audience_rating_image,"Audience");if(include_personal)score(it.user_rating,"","Your rating");
    return ratings;
}

double item_progress(const plex::MediaItem& it) {
    if (it.duration_ms > 0 && it.view_offset_ms > 0) return static_cast<double>(it.view_offset_ms) / static_cast<double>(it.duration_ms);
    return -1.0;
}

}  // namespace screens
