#pragma once
#include "arr/status.h"
#include <set>

namespace seerr {
// Seerr availability never grants playback: the provider inventory remains authoritative.
struct Season {
    int number=0;
    int status=0;
    bool requestable=false;
};
struct Details {
    int id=0;
    bool tv=false;
    int status=0;
    bool requestable=false;
    std::vector<Season> seasons;
    std::string error;
    bool valid() const { return id>0&&error.empty(); }
};
std::string status_label(int status);
struct MediaStatus {int status=0;bool requested=false;};
struct MediaRecord {int tmdb=0,tvdb=0;std::string imdb;MediaStatus state;};
struct MediaSnapshot {
    bool available=false;
    std::vector<MediaRecord> records;
    std::map<std::string,size_t> index;
    MediaStatus match(const provider::MediaItem&) const;
};
MediaSnapshot fetch_media(net::IHttpClient&,const arr::Connection&,net::Cancelled={});
Details fetch(net::IHttpClient&,const arr::Connection&,const provider::MediaItem&,net::Cancelled={});
// Revalidate the exact media ID and requested seasons before a single POST. No automatic retry.
struct RequestResult { bool accepted=false; std::string message; };
RequestResult submit(net::IHttpClient&,const arr::Connection&,const provider::MediaItem&,int expected_id,const std::set<int>& seasons,net::Cancelled={});
}
