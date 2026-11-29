#pragma once
#include <string>
#include "util/strutil.h"
namespace plex {
inline std::string cloud_artwork(const std::string& path,const std::string& token){
    if(path.starts_with("https://metadata-static.plex.tv/")||path.starts_with("https://images.plex.tv/")||path.starts_with("https://image.tmdb.org/")||path.starts_with("https://artworks.thetvdb.com/"))return path;
    if(path.starts_with("/library/metadata/")&&path.find_first_of("\\\r\n#")==std::string::npos&&path.find("..") == std::string::npos&&path.find('%')==std::string::npos)
        return util::with_query("https://discover.provider.plex.tv"+path,{{"X-Plex-Token",token}});
    return {};
}
}
