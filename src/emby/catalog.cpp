#include "emby/auth.h"
#include "emby/live_tv.h"
#include "media/hls_playlist.h"
#include <charconv>
#include "util/strutil.h"
#include "util/media_info.h"
#include <algorithm>
#include <unordered_set>
#include <limits>
#include <chrono>
#include <random>
#include <tuple>
#include <mutex>
#include <deque>

namespace emby {
namespace {
using namespace provider;
constexpr int page_limit=100, child_limit=10000;
bool safe_id(const std::string& id){return !id.empty()&&id.size()<=512&&id.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_")==std::string::npos;}
std::string image(const std::string& id,const std::string& kind){return safe_id(id)?"/Items/"+id+"/Images/"+kind:std::string{};}
std::string text(const util::Json& j,const char* key){return j.get(key).as_string();}
int number(const util::Json& j,const char* key){const auto& n=j.get(key);return n.is_integer()?int(std::clamp<int64_t>(n.as_int(),0,std::numeric_limits<int>::max())):0;}
int64_t ticks(const util::Json& j,const char* key){const auto& n=j.get(key);return n.is_integer()?std::max<int64_t>(0,n.as_int())/10000:0;}
int64_t created_at(const std::string& value){
    // Emby sends UTC ISO 8601 timestamps, optionally with fractional seconds.
    if(value.size()<20||value.back()!='Z'||value[4]!='-'||value[7]!='-'||
       value[10]!='T'||value[13]!=':'||value[16]!=':')return 0;
    auto digits=[&](size_t pos,size_t count){
        int result=0;
        for(size_t i=pos;i<pos+count;++i){
            if(value[i]<'0'||value[i]>'9')return -1;
            result=result*10+(value[i]-'0');
        }
        return result;
    };
    const int y=digits(0,4),m=digits(5,2),d=digits(8,2),h=digits(11,2),
              min=digits(14,2),sec=digits(17,2);
    if(y<1970||m<1||d<1||h<0||h>23||min<0||min>59||sec<0||sec>60)return 0;
    if(value.size()!=20){
        if(value[19]!='.'||value.size()<22)return 0;
        for(size_t i=20;i+1<value.size();++i)if(value[i]<'0'||value[i]>'9')return 0;
    }
    using namespace std::chrono;
    const year_month_day date{year{y},month{static_cast<unsigned>(m)},day{static_cast<unsigned>(d)}};
    if(!date.ok())return 0;
    return duration_cast<seconds>(sys_days{date}.time_since_epoch()).count()+h*3600+min*60+sec;
}
std::optional<MediaItem> parse_item(const util::Json& j,const Scope& scope){
    MediaItem m;m.emby_part_count=std::max(1,number(j,"PartCount"));m.source=scope;m.rating_key=text(j,"Id");if(!safe_id(m.rating_key))return {};
    auto type=text(j,"Type");if(type=="Movie")m.type="movie";else if(type=="Series")m.type="show";else if(type=="Season")m.type="season";else if(type=="Episode")m.type="episode";else if(type=="Trailer"||((type=="Video"||type=="Recording")&&text(j,"MediaType")=="Video")){m.type="clip";if(type=="Trailer")m.subtype="trailer";}else if(type=="BoxSet")m.type="collection";else if(type=="Playlist"&&text(j,"MediaType")=="Video")m.type="playlist";else return {};
    auto server=text(j,"ServerId");if(!server.empty()&&server!=scope.server)return {};
    for(const auto& [key,prefix]:std::vector<std::pair<std::string,std::string>>{{"Imdb","imdb://"},{"Tmdb","tmdb://"},{"Tvdb","tvdb://"}}){
        auto id=util::lowercase_trimmed(j.get("ProviderIds").get(key).as_string());if(id.empty())for(const auto& field:j.get("ProviderIds").keys())if(util::lowercase_trimmed(field)==util::lowercase_trimmed(key)){id=util::lowercase_trimmed(j.get("ProviderIds").get(field).as_string());break;}
        if(!id.empty()&&id.size()<=64&&id.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789")==std::string::npos)m.guids.push_back(prefix+id);
    }
    m.release_date=text(j,"PremiereDate");m.added_at=created_at(text(j,"DateCreated"));m.title=text(j,"Name");m.summary=text(j,"Overview");m.content_rating=text(j,"OfficialRating");m.year=number(j,"ProductionYear");m.index=number(j,"IndexNumber");m.parent_index=number(j,"ParentIndexNumber");m.index_known=j.get("IndexNumber").is_integer();m.parent_index_known=j.get("ParentIndexNumber").is_integer();m.episode_numbers_known=m.index_known&&m.parent_index_known;
    m.parent_rating_key=text(j,"SeasonId");if(m.parent_rating_key.empty())m.parent_rating_key=text(j,"ParentId");m.parent_title=text(j,"SeasonName");m.grandparent_rating_key=text(j,"SeriesId");m.grandparent_title=text(j,"SeriesName");m.duration_ms=ticks(j,"RunTimeTicks");
    const auto& u=j.get("UserData");m.last_viewed_at=created_at(text(u,"LastPlayedDate"));m.view_offset_ms=ticks(u,"PlaybackPositionTicks");if(m.duration_ms)m.view_offset_ms=std::min(m.view_offset_ms,m.duration_ms);m.view_count=u.get("Played").as_bool()?std::max(1,number(u,"PlayCount")):0;m.watchlist_known=u.get("IsFavorite").is_bool();m.watchlisted=u.get("IsFavorite").as_bool();m.playlist_item_id=text(j,"PlaylistItemId");if(u.get("Likes").is_bool())m.user_rating=u.get("Likes").as_bool()?10:0;
    m.leaf_count=number(j,"RecursiveItemCount");if(m.leaf_count&&u.get("UnplayedItemCount").is_integer())m.viewed_leaf_count=std::max(0,m.leaf_count-number(u,"UnplayedItemCount"));else if(u.get("Played").as_bool())m.viewed_leaf_count=m.leaf_count;
    if(j.get("CommunityRating").is_number())m.audience_rating=std::clamp(j.get("CommunityRating").as_double(),0.,10.);
    for(const auto& g:j.get("Genres").items())if(g.is_string()&&m.genres.size()<32)m.genres.push_back(g.as_string());
    if(m.genres.empty())for(const auto& g:j.get("GenreItems").items())if(m.genres.size()<32&&!text(g,"Name").empty())m.genres.push_back(text(g,"Name"));
    if(!text(j.get("ImageTags"),"Primary").empty())m.thumb=image(m.rating_key,"Primary");
    else if(!text(j,"PrimaryImageTag").empty())m.thumb=image(text(j,"PrimaryImageItemId").empty()?m.rating_key:text(j,"PrimaryImageItemId"),"Primary");
    if(j.get("BackdropImageTags").size())m.art=image(m.rating_key,"Backdrop/0");else if(j.get("ParentBackdropImageTags").size())m.art=image(text(j,"ParentBackdropItemId"),"Backdrop/0");
    if(!text(j,"SeriesPrimaryImageTag").empty())m.grandparent_thumb=image(m.grandparent_rating_key,"Primary");
    if(m.thumb.empty()&&m.type=="season")m.thumb=m.grandparent_thumb;
    for(const auto& p:j.get("People").items()){
        if(m.people.size()>=64)break;
        auto id=text(p,"Id"),name=text(p,"Name");if(name.empty())continue;
        auto role=text(p,"Role");if(role.empty())role=text(p,"Type");m.people.push_back({id,name,role,text(p,"PrimaryImageTag").empty()?std::string{}:image(id,"Primary"),{},scope});
    }
    return m;
}
// Only presentation metadata: do not copy source URLs or file paths into the catalog.
void describe_media(MediaItem& item,const util::Json* media,const util::Json& streams){
    item.width=0;item.height=0;item.frame_rate=0;item.video_resolution.clear();item.video_codec.clear();item.audio_codec.clear();item.hdr.clear();item.container.clear();item.bitrate_kbps=0;item.parts.clear();
    if(media){item.container=text(*media,"Container");const auto bitrate=media->get("Bitrate").as_int();if(bitrate>0&&bitrate<=2000000000)item.bitrate_kbps=int(bitrate/1000);}
    MediaPart part;bool video_seen=false;
    for(const auto& stream:streams.items()){
        auto type=text(stream,"Type");
        if(type=="Video"&&!video_seen){
            video_seen=true;item.width=number(stream,"Width");item.height=number(stream,"Height");item.video_codec=text(stream,"Codec");
            const auto fps=stream.get("AverageFrameRate").as_double();if(fps>0&&fps<=1000)item.frame_rate=fps;
            auto range=util::lowercase_trimmed(text(stream,"VideoRangeType"));if(range.empty())range=util::lowercase_trimmed(text(stream,"ExtendedVideoType"));
            if(range.starts_with("dovi")||(range=="dolby vision"||range=="dolbyvision")||stream.get("DvProfile").as_int()>0)item.hdr="Dolby Vision";
            else if(range=="hdr10plus"||range=="hdr10+")item.hdr="HDR10+";
            else if(range=="hdr10")item.hdr="HDR10";
            else if(range=="hlg"||range=="hyperloggamma")item.hdr="HLG";
            else if(util::lowercase_trimmed(text(stream,"VideoRange"))=="hdr")item.hdr="HDR";
            else if(range=="sdr"||util::lowercase_trimmed(text(stream,"VideoRange"))=="sdr")item.hdr="SDR";
        }
        if((type!="Audio"&&type!="Subtitle")||part.streams.size()>=128)continue;
        MediaStream audio;audio.type=type=="Audio"?2:3;audio.display_title=text(stream,"DisplayTitle");audio.title=text(stream,"Title");audio.language=text(stream,"DisplayLanguage");if(audio.language.empty())audio.language=text(stream,"Language");audio.forced=stream.get("IsForced").as_bool();audio.codec=text(stream,"Codec");audio.channels=number(stream,"Channels");audio.language_code=util::lowercase_trimmed(text(stream,"Language"));
        audio.is_default=stream.get("IsDefault").as_bool();
        const auto& idx=stream.get("Index");if(idx.is_integer()&&idx.as_int()>=0&&idx.as_int()<65536)audio.index=int(idx.as_int());
        const char* def=audio.type==2?"DefaultAudioStreamIndex":"DefaultSubtitleStreamIndex";
        if(media&&media->get(def).is_integer()&&audio.index>=0)audio.selected=audio.index==media->get(def).as_int();
        part.streams.push_back(std::move(audio));
    }
    if(!part.streams.empty())item.parts.push_back(std::move(part));
}
void describe_source(MediaItem& item,const util::Json& j){
    const util::Json* media=nullptr;
    for(const auto& source:j.get("MediaSources").items()){
        auto protocol=text(source,"Protocol");
        if((!protocol.empty()&&protocol!="File")||source.get("IsRemote").as_bool()||source.get("RequiresOpening").as_bool())continue;
        media=&source;break;
    }
    describe_media(item,media,media&&media->get("MediaStreams").is_array()?media->get("MediaStreams"):j.get("MediaStreams"));
}
std::vector<Chapter> chapters(const util::Json& arr,int64_t duration,const std::string& item_id,bool images){
    std::vector<Chapter> out;int index=0;
    for(const auto& row:arr.items()){
        if(index>=1000)break;
        const int n=index++;const auto& t=row.get("StartPositionTicks");auto marker=text(row,"MarkerType");
        if(!t.is_integer()||t.as_int()<0||(!marker.empty()&&marker!="Chapter")||(row.get("MarkerType").is_integer()&&row.get("MarkerType").as_int()!=0))continue;
        const auto ms=t.as_int()/10000;if(duration>0&&ms>=duration)continue;
        auto title=text(row,"Name");if(title.empty())title="Chapter "+std::to_string(n+1);
        const auto& idx=row.get("ChapterIndex");int image_index=idx.is_integer()&&idx.as_int()>=0&&idx.as_int()<1000?int(idx.as_int()):n;
        out.push_back({ms,title,images&&!text(row,"ImageTag").empty()?image(item_id,"Chapter/"+std::to_string(image_index)):std::string{}});
    }
    std::stable_sort(out.begin(),out.end(),[](auto& a,auto& b){return a.start_ms<b.start_ms;});
    out.erase(std::unique(out.begin(),out.end(),[](auto& a,auto& b){return a.start_ms==b.start_ms;}),out.end());return out;
}
// Emby ChapterInfo markers are source-relative ticks, not ordinary chapter names.
std::vector<PlaybackMarker> playback_markers(const util::Json& arr,int64_t duration){
    using Kind=PlaybackMarker::Kind;
    std::vector<std::pair<std::string,int64_t>> points;
    if(duration<=0||arr.size()>1000)return {};
    for(const auto& row:arr.items()){
        auto type=text(row,"MarkerType");const auto& t=row.get("StartPositionTicks");
        if(!t.is_integer()||t.as_int()<0||t.as_int()/10000>duration){if(type=="IntroStart"||type=="IntroEnd"||type=="CreditsStart"||type=="CreditsEnd"||type=="CommercialsStart"||type=="CommercialsEnd")return {};continue;}
        if(type=="IntroStart"||type=="IntroEnd"||type=="CreditsStart"||type=="CreditsEnd"||type=="CommercialsStart"||type=="CommercialsEnd")points.emplace_back(type,t.as_int()/10000);
    }
    std::stable_sort(points.begin(),points.end(),[](const auto& a,const auto& b){return a.second<b.second;});
    points.erase(std::unique(points.begin(),points.end()),points.end());
    std::vector<PlaybackMarker> out;
    for(const auto& [start,end,kind]:std::vector<std::tuple<std::string,std::string,Kind>>{{"IntroStart","IntroEnd",Kind::Intro},{"CreditsStart","CreditsEnd",Kind::Credits},{"CommercialsStart","CommercialsEnd",Kind::Commercial}}){
        int64_t pending=-1;
        for(const auto& [type,at]:points){
            if(type==start)pending=at;
            else if(type==end&&pending>=0){
                if(at>pending)out.push_back({kind,pending,at,kind==Kind::Credits&&at==duration});
                pending=-1;
            }
        }
        if(kind==Kind::Credits&&pending>=0&&pending<duration)out.push_back({kind,pending,duration,true});
    }
    std::stable_sort(out.begin(),out.end(),[](const auto& a,const auto& b){return a.start_ms<b.start_ms;});
    return out;
}
// Shared source admission for playback and room matching. Relay data never becomes
// a stream URL, path, header or server address.
bool local_source(const util::Json& media,const Ref& ref){
    const auto id=text(media,"Id"),protocol=text(media,"Protocol");
    const auto source_item=text(media,"ItemId"),source_server=text(media,"ServerId");
    return safe_id(id)&&(protocol.empty()||protocol=="File")&&!media.get("IsRemote").as_bool()
        &&!media.get("RequiresOpening").as_bool()&&!media.get("RequiresClosing").as_bool()
        &&!media.get("IsInfiniteStream").as_bool()&&!media.get("RequiredHttpHeaders").size()
        &&(source_item.empty()||source_item==ref.id)&&(source_server.empty()||source_server==ref.scope.server);
}
void describe_versions(MediaItem& item,const util::Json& j){
    const auto& sources=j.get("MediaSources");
    if(sources.size()>128)return;
    std::unordered_set<std::string> ids;
    for(const auto& media:sources.items())if(local_source(media,item.ref())&&!ids.insert(text(media,"Id")).second)return;
    for(const auto& media:sources.items()){
        if(!local_source(media,item.ref()))continue;
        MediaItem description;describe_media(description,&media,media.get("MediaStreams"));
        MediaVersion v;v.id=text(media,"Id");v.duration_ms=ticks(media,"RunTimeTicks");
        v.parts=std::move(description.parts);v.width=description.width;v.height=description.height;v.hdr=description.hdr;
        v.video_codec=description.video_codec;v.audio_codec=description.audio_codec;
        if(!v.parts.empty()){for(const auto& t:v.parts.front().streams)if(t.type==2&&(v.audio_codec.empty()||t.selected))v.audio_codec=t.codec;}v.container=description.container;
        v.bitrate_kbps=description.bitrate_kbps;v.frame_rate=description.frame_rate;
        item.versions.push_back(std::move(v));
    }
}
bool original_source(const util::Json& media){
    const auto c=util::lowercase_trimmed(text(media,"Container"));
    const bool container=c=="mkv"||c=="mp4"||c=="mov"||c=="m4v"||c=="webm"||c=="ts"||c=="mpegts"||c=="m2ts"||c=="avi"||c=="asf"||c=="wmv"||c=="mpeg"||c=="mpg";
    return container&&media.get("SupportsDirectPlay").as_bool(media.get("SupportsDirectStream").as_bool());
}
std::optional<int64_t> file_size(const util::Json& media){
    const auto& size=media.get("Size");if(size.is_integer()&&size.as_int()>0&&size.as_int()<=9007199254740991LL)return size.as_int();return {};
}
class EmbyCatalog final: public Catalog {
    net::IHttpClient& http_; plex::ClientIdentity identity_;Session session_;Scope scope_;
    struct Job {CheckIn kind;PlaybackReport report;bool retire;std::function<void()> done;std::function<void(bool)> after_report;};
    std::mutex report_mutex_;std::deque<Job> reports_;bool report_running_=false;
    std::string user_path() const{return "/Users/"+session_.user_id;}
    util::Result<util::Json> get(const std::string& path,const util::Params& q={},net::Cancelled cancelled={},bool array=false){
        net::HttpRequest req;req.url=util::with_query(session_.endpoint+path,q);req.headers=artwork_headers();req.headers.emplace_back("Accept","application/json");req.follow_redirects=false;req.https_only=session_.endpoint.starts_with("https://");req.max_body_bytes=8*1024*1024;req.timeout_ms=10000;req.cancelled=std::move(cancelled);
        auto res=http_.send(req);if(!res.ok())return util::Result<util::Json>::fail(res.status==401||res.status==403?"Emby denied access. Reconnect in Settings.":res.status==0?"Cannot reach Emby.":"Emby request failed (HTTP "+std::to_string(res.status)+").",res.status);
        auto j=util::parse_json(res.body);if(!j||(array?!j->is_array():!j->is_object()))return util::Result<util::Json>::fail("Invalid Emby response.");return util::Result<util::Json>::ok(std::move(*j));
    }
    util::Result<Page> page(const Ref& ref,int start,int size,bool children,const util::Params& filters,net::Cancelled cancel={}){
        if(!owns(ref,children?Resource::Item:Resource::Library)||!safe_id(ref.id)||start<0||size<1||size>page_limit)return util::Result<Page>::fail("Invalid Emby library request.");
        util::Params q{{"ParentId",ref.id},{"Recursive",children?"false":"true"},{"IncludeItemTypes",children?"Season,Episode":"Movie,Series"},{"StartIndex",std::to_string(start)},{"Limit",std::to_string(size)},{"Fields","Overview,Genres,ParentId,ProviderIds,DateCreated"},{"EnableUserData","true"},{"EnableImages","true"},{"ImageTypeLimit","1"}};
        std::string sort="SortName",order="Ascending";bool technical=false;
        for(const auto& [key,v]:filters){if(key=="mediaMetadata"&&v=="1"){technical=true;for(auto& [name,value]:q)if(name=="Fields")value+=",MediaSources,MediaStreams";}else if(key=="sort"&&v=="titleSort:desc")order="Descending";else if(key=="sort"&&v=="addedAt:desc"){sort="DateCreated";order="Descending";}else if(key=="sort"&&v=="year:desc"){sort="ProductionYear,SortName";order="Descending";}else if(key=="sort"&&v=="year:asc")sort="ProductionYear,SortName";else if(key=="sort"&&v=="lastViewedAt:desc"){sort="DatePlayed";order="Descending";}else if(key=="sort"&&v=="audienceRating:desc"){sort="CommunityRating";order="Descending";}else if(key=="genre"&&!v.empty()&&v.find('|')==v.npos)q.emplace_back("Genres",v);else if(key=="year"&&v.size()==4&&v.find_first_not_of("0123456789")==v.npos)q.emplace_back("Years",v);else if(key=="contentRating"&&!v.empty()&&v.find('|')==v.npos)q.emplace_back("OfficialRatings",v);else if(key=="title<"&&v.size()==1)q.emplace_back("NameStartsWith",v);else if(key=="videoCodec"&&(v=="h264"||v=="hevc"||v=="av1"||v=="vp9"))q.emplace_back("VideoCodecs",v);else if(key=="unwatched"&&(v=="1"||v=="0"))q.emplace_back("IsPlayed",v=="1"?"false":"true");else if(key=="inProgress"&&v=="1")q.emplace_back("Filters","IsResumable");else return util::Result<Page>::fail("Unsupported Emby filter.");}
        q.emplace_back("SortBy",sort);q.emplace_back("SortOrder",order);
        auto j=get(user_path()+"/Items",q,cancel);if(!j)return util::Result<Page>::fail(j.error,j.http_status);
        const auto& arr=j->get("Items");if(!arr.is_array()||arr.size()>size_t(size)||!j->get("TotalRecordCount").is_integer())return util::Result<Page>::fail("Invalid Emby page.");
        Page out;out.total=number(*j,"TotalRecordCount");std::unordered_set<std::string> seen;
        for(const auto& entry:arr.items()){auto m=parse_item(entry,scope_);if(!m||!(children?(m->type=="season"||m->type=="episode"):(m->type=="movie"||m->type=="show"))||!seen.insert(m->rating_key).second)return util::Result<Page>::fail("Unexpected Emby library item.");if(technical&&m->playable()){describe_source(*m,entry);describe_versions(*m,entry);}out.items.push_back(std::move(*m));}
        if(int64_t(start)+int(out.items.size())>out.total||(out.items.empty()&&start<out.total))return util::Result<Page>::fail("Incomplete Emby page.");
        return util::Result<Page>::ok(std::move(out));
    }
    util::Result<std::vector<MediaItem>> video_items(const std::string& types,int limit,util::Params extra,net::Cancelled cancel={}){
        using R=util::Result<std::vector<MediaItem>>;
        limit=std::clamp(limit,1,page_limit);
        util::Params q{{"Recursive","true"},{"IncludeItemTypes",types},{"StartIndex","0"},{"Limit",std::to_string(limit)},{"Fields","Overview,Genres,ParentId,ProviderIds,DateCreated"},{"EnableUserData","true"},{"EnableImages","true"},{"ImageTypeLimit","1"}};
        q.insert(q.end(),extra.begin(),extra.end());
        auto j=get(user_path()+"/Items",q,cancel);if(!j)return R::fail(j.error,j.http_status);
        const auto& arr=j->get("Items");if(!arr.is_array()||arr.size()>size_t(limit))return R::fail("Invalid Emby items response.");
        std::vector<MediaItem> out;std::unordered_set<std::string> seen;
        for(const auto& entry:arr.items()){
            auto m=parse_item(entry,scope_);
            if(!m||m->type=="season"||!seen.insert(m->rating_key).second)return R::fail("Unexpected Emby item.");
            if((m->type=="movie"&&types.find("Movie")!=types.npos)||(m->type=="show"&&types.find("Series")!=types.npos)||(m->type=="episode"&&types.find("Episode")!=types.npos))out.push_back(std::move(*m));
            else return R::fail("Unexpected Emby item type.");
        }
        return R::ok(std::move(out));
    }

public:
    // Live TV requests are separate from file playback: an opened stream must
    // be retired even if the screen disappears before the decoder starts.
    struct LiveSession {
        std::string item,source,session,stream,master_url,media_url;
        bool started=false,native=false,clock_initialized=false,window_available=false;
        int64_t position_ms=0,offset_ms=0;
        double origin_epoch=0,first_offset=0;
        media::hls::Playlist playlist;
        std::chrono::steady_clock::time_point last_probe{};
    };
    std::optional<media::hls::Playlist> fetch_live_playlist(const std::string& url){
        if(media::hls::origin(url)!=media::hls::origin(session_.endpoint))return {};
        net::HttpRequest req;req.url=url;req.headers=artwork_headers();req.timeout_ms=5000;req.max_body_bytes=1024*1024;req.follow_redirects=false;req.https_only=session_.endpoint.starts_with("https://");
        auto res=http_.send(req);media::hls::Playlist list;if(!res.ok()||!media::hls::parse(res.body,list))return {};return list;
    }
    bool refresh_live_window(LiveSession& s){
        s.window_available=false;
        auto url=s.media_url.empty()?s.master_url:s.media_url;
        auto list=fetch_live_playlist(url);s.last_probe=std::chrono::steady_clock::now();if(!list)return false;
        if(!list->variants.empty()){
            if(!s.media_url.empty())return false;
            url=media::hls::resolve(url,list->variants.front());if(url.empty())return false;
            const auto token=media::hls::token(s.master_url);if(!token.empty()&&media::hls::token(url).empty())url+=(url.find('?')==url.npos?"?":"&")+token;
            list=fetch_live_playlist(url);if(!list||!list->variants.empty())return false;
        }
        if(!media::hls::timed(*list)||list->end)return false;
        // Only use actually advertised segments. Keep the mapping stable across
        // overlapping windows; if segments disappear without overlap, do not
        // estimate how much media was lost using the target segment duration.
        double first=0;
        if(s.clock_initialized){
            if(list->sequence<s.playlist.sequence)return false;
            auto delta=list->sequence-s.playlist.sequence;
            if(delta>static_cast<int64_t>(s.playlist.durations.size()))return false;
            first=s.first_offset;
            for(int64_t i=0;i<delta;++i)first+=s.playlist.durations[static_cast<size_t>(i)];
            // A sequence number must identify the same segment within this encoding.
            const auto overlap=std::min(list->segments.size(),s.playlist.segments.size()-static_cast<size_t>(delta));
            for(size_t i=0;i<overlap;++i)if(list->segments[i]!=s.playlist.segments[static_cast<size_t>(delta)+i]||std::abs(list->durations[i]-s.playlist.durations[static_cast<size_t>(delta)+i])>0.001)return false;
        }else{
            double total=0;for(double d:list->durations)total+=d;
            // Wall clock is a display anchor only. Seek positions use measured
            // EXTINF durations, not EPG start times or assumed media bitrates.
            s.origin_epoch=std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count()-total;
            s.clock_initialized=true;
        }
        s.media_url=std::move(url);s.first_offset=first;s.playlist=std::move(*list);s.window_available=true;return true;
    }
    static plex::CaptureBuffer capture_window(const LiveSession& s){
        double end=s.first_offset;for(double d:s.playlist.durations)end+=d;
        return {s.origin_epoch,s.first_offset,end};
    }
    static plex::PlexServer::PlaybackDecision select_live_segment(LiveSession& s,std::optional<int> offset){
        size_t selected=s.playlist.durations.size()-1;double start=s.first_offset;
        for(size_t i=0;i<selected;++i)start+=s.playlist.durations[i];
        if(offset){
            const double target=std::clamp(static_cast<double>(*offset),s.first_offset,capture_window(s).seek_end_s);
            start=s.first_offset;selected=0;
            while(selected+1<s.playlist.durations.size()&&start+s.playlist.durations[selected]<=target){start+=s.playlist.durations[selected];++selected;}
        }
        plex::PlexServer::PlaybackDecision result;result.url=s.media_url;result.container="ts";result.transcode_session=s.session;result.hls_sequence=s.playlist.sequence+static_cast<int64_t>(selected);result.live_origin_epoch=s.origin_epoch+start;result.live_window=capture_window(s);
        s.offset_ms=static_cast<int64_t>(std::llround(start*1000));return result;
    }
    std::mutex live_mutex_;
    std::map<std::string,LiveSession> live_sessions_;
    util::Result<std::vector<util::Json>> live_list(const std::string& path,util::Params q,int max=10000,bool paged=true){
        using R=util::Result<std::vector<util::Json>>;
        q.emplace_back("UserId",session_.user_id);
        std::vector<util::Json> out;std::unordered_set<std::string> seen;
        for(int page_index=0;page_index<101;++page_index){
            auto params=q;if(paged){params.emplace_back("StartIndex",std::to_string(out.size()));params.emplace_back("Limit","200");}
            auto j=get(path,params);if(!j)return R::fail(j.error,j.http_status);
            const auto& arr=j->get("Items");const auto& total=j->get("TotalRecordCount");
            if(!arr.is_array()||arr.size()>size_t(max)||!total.is_integer()||total.as_int()<0||total.as_int()>max||out.size()+arr.size()>size_t(total.as_int())||(paged&&arr.size()>200))return R::fail("Incomplete Emby Live TV list.");
            for(const auto& row:arr.items()){
                auto id=text(row,"Id"),server=text(row,"ServerId");
                if(!safe_id(id)||(!server.empty()&&server!=scope_.server)||!seen.insert(id).second)return R::fail("Invalid Emby Live TV item identity.");
                out.push_back(row);
            }
            if(out.size()==size_t(total.as_int()))return R::ok(std::move(out));
            if(!paged||arr.size()==0)return R::fail("Incomplete Emby Live TV list.");
        }
        return R::fail("Emby Live TV list exceeds browsing limit.");
    }
    util::Result<std::vector<plex::Channel>> tv_channels(){
        using R=util::Result<std::vector<plex::Channel>>;
        auto info=get("/LiveTv/Info");if(!info)return R::fail(info.error,info.http_status);
        if(!info->get("IsEnabled").as_bool())return R::ok({});
        const auto& users=info->get("EnabledUsers");
        if(!users.is_array()||std::none_of(users.items().begin(),users.items().end(),[&](const auto& u){return u.as_string()==session_.user_id;}))return R::ok({});
        auto rows=live_list("/LiveTv/Channels",{},10000);if(!rows)return R::fail(rows.error,rows.http_status);
        std::vector<plex::Channel> out;
        for(const auto& row:*rows){
            auto id=text(row,"Id"),name=text(row,"Name"),type=text(row,"ChannelType");
            if(name.empty()||type=="Radio"||text(row,"MediaType")=="Audio")continue;
            plex::Channel c;c.key=c.identifier=id;c.title=name;c.number=text(row,"ChannelNumber");if(c.number.empty())c.number=text(row,"Number");c.hd=row.get("IsHD").as_bool();
            if(!text(row.get("ImageTags"),"Primary").empty())c.thumb=image(id,"Primary");
            out.push_back(std::move(c));
        }
        return R::ok(std::move(out));
    }
    static std::string iso_time(int64_t epoch){
        using namespace std::chrono;const sys_seconds time{seconds{epoch}};const auto days=floor<std::chrono::days>(time);const year_month_day date{days};const hh_mm_ss clock{time-days};
        auto two=[](unsigned n){return (n<10?"0":"")+std::to_string(n);};
        return std::to_string(int(date.year()))+"-"+two(unsigned(date.month()))+"-"+two(unsigned(date.day()))+"T"+two(unsigned(clock.hours().count()))+":"+two(unsigned(clock.minutes().count()))+":"+two(unsigned(clock.seconds().count()))+"Z";
    }
    util::Result<std::vector<plex::Program>> tv_programs(int64_t from,int64_t to){
        using R=util::Result<std::vector<plex::Program>>;
        if(from<=0||to<=from||to-from>86400)return R::fail("Invalid guide time range.");
        auto rows=live_list("/LiveTv/Programs",{{"MinEndDate",iso_time(from)},{"MaxStartDate",iso_time(to)},{"Fields","Overview,Genres"}},20000);if(!rows)return R::fail(rows.error,rows.http_status);
        std::vector<plex::Program> out;
        for(const auto& row:*rows){
            plex::Program p;p.key=p.rating_key=p.guid=text(row,"Id");p.channel_id=text(row,"ChannelId");p.begins_at=created_at(text(row,"StartDate"));p.ends_at=created_at(text(row,"EndDate"));
            if(!safe_id(p.channel_id)||p.begins_at<=0||p.ends_at<=p.begins_at||p.ends_at<=from||p.begins_at>=to)continue;
            p.title=text(row,"Name");p.summary=text(row,"Overview");p.live=row.get("IsLive").as_bool();
            if(p.title.empty())continue;
            if(row.get("IsSeries").as_bool()){p.type="episode";auto ep=text(row,"EpisodeTitle");if(!ep.empty()){p.grandparent_title=p.title;p.title=ep;}}
            else if(row.get("IsMovie").as_bool())p.type="movie";else if(row.get("IsSports").as_bool())p.type="sports";else if(row.get("IsNews").as_bool())p.type="news";else if(row.get("IsKids").as_bool())p.type="kids";
            p.index=number(row,"IndexNumber");p.parent_index=number(row,"ParentIndexNumber");p.year=number(row,"ProductionYear");
            for(const auto& g:row.get("Genres").items())if(g.is_string()&&p.genres.size()<32)p.genres.push_back(g.as_string());
            if(!text(row.get("ImageTags"),"Primary").empty())p.thumb=image(p.key,"Primary");
            if(row.get("BackdropImageTags").size())p.art=image(p.key,"Backdrop/0");
            auto timer=text(row,"TimerId"),series=text(row,"SeriesTimerId");if(safe_id(timer))p.subscription_id=timer;if(safe_id(series))p.grandparent_subscription_id=series;
            out.push_back(std::move(p));
        }
        return R::ok(std::move(out));
    }
    util::Result<plex::TuneResult> tv_tune(const std::string& channel){
        using R=util::Result<plex::TuneResult>;
        if(!safe_id(channel))return R::fail("Invalid Emby channel.");
        plex::TuneResult t;t.rating_key=channel;std::random_device random;for(int i=0;i<32;++i)t.session_id+="0123456789abcdef"[random()&15];
        return R::ok(std::move(t));
    }
    util::Result<util::Json> tv_post_info(const std::string& path,const util::Json& body){
        net::HttpRequest req;req.method="POST";req.url=session_.endpoint+path;req.headers=artwork_headers();req.headers.emplace_back("Content-Type","application/json");req.body=body.dump();req.follow_redirects=false;req.https_only=session_.endpoint.starts_with("https://");req.timeout_ms=20000;req.max_body_bytes=8*1024*1024;
        auto res=http_.send(req);if(!res.ok())return util::Result<util::Json>::fail("Could not open Emby live stream.",res.status);
        auto j=util::parse_json(res.body);if(!j||!j->is_object())return util::Result<util::Json>::fail("Invalid Emby live playback information.");return util::Result<util::Json>::ok(std::move(*j));
    }
    static bool live_id(const std::string& id){return !id.empty()&&id.size()<=1024&&std::none_of(id.begin(),id.end(),[](unsigned char c){return c<32||c==127;});}
    void close_live(const LiveSession& s){
        if(safe_id(s.session))stop_encoding(s.session);
        if(live_id(s.stream)&&safe_id(s.session))(void)mutate("POST",util::with_query("/LiveStreams/Close",{{"LiveStreamId",s.stream},{"PlaySessionId",s.session}}));
    }
    util::Result<bool> tv_report(const LiveSession& s,const std::string& state,int64_t pos,bool first){
        auto j=util::Json::object();auto str=[&](const char* key,const std::string& value){j.set(key,util::Json::string(value));};
        str("ItemId",s.item);str("MediaSourceId",s.source);str("PlaySessionId",s.session);str("LiveStreamId",s.stream);str("PlayMethod","Transcode");
        j.set("CanSeek",util::Json::boolean(s.native&&s.window_available));j.set("IsPaused",util::Json::boolean(state=="paused"));
        if(pos>=0&&pos<=std::numeric_limits<int64_t>::max()/10000-s.offset_ms)j.set("PositionTicks",util::Json::integer((pos+s.offset_ms)*10000));
        if(state=="stopped")return mutate("POST","/Sessions/Playing/Stopped",j.dump());
        if(!first)str("EventName","TimeUpdate");
        return mutate("POST",first?"/Sessions/Playing":"/Sessions/Playing/Progress",j.dump());
    }
    util::Result<plex::PlexServer::PlaybackDecision> tv_stream(const plex::TuneResult& t,int kbps,const std::string& resolution,bool native,std::optional<int> offset){
        using R=util::Result<plex::PlexServer::PlaybackDecision>;
        if(!safe_id(t.rating_key)||!safe_id(t.session_id)||kbps<0||kbps>80000)return R::fail("Invalid Emby live stream request.");
        std::lock_guard lock(live_mutex_);
        if(offset){
            auto it=live_sessions_.find(t.session_id);
            if(it==live_sessions_.end()||!it->second.native||it->second.item!=t.rating_key||!it->second.clock_initialized)return R::fail("No seekable Live TV buffer");
            if(!refresh_live_window(it->second))return R::fail("The Live TV buffer is unavailable");
            return R::ok(select_live_segment(it->second,offset));
        }
        if(auto it=live_sessions_.find(t.session_id);it!=live_sessions_.end()){
            if(it->second.started)(void)tv_report(it->second,"stopped",it->second.position_ms,false);
            close_live(it->second);live_sessions_.erase(it);
        }
        if(live_sessions_.size()>=4)return R::fail("Too many open Emby live streams.");
        const auto max_bitrate=kbps?kbps*1000:200000000;
        auto body=util::Json::object();body.set("UserId",util::Json::string(session_.user_id));body.set("AutoOpenLiveStream",util::Json::boolean(true));body.set("IsPlayback",util::Json::boolean(true));body.set("EnableDirectPlay",util::Json::boolean(false));body.set("EnableDirectStream",util::Json::boolean(false));body.set("EnableTranscoding",util::Json::boolean(true));body.set("MaxStreamingBitrate",util::Json::integer(max_bitrate));body.set("MaxAudioChannels",util::Json::integer(2));body.set("SubtitleStreamIndex",util::Json::integer(-1));
        auto profile=util::Json::object();profile.set("Name",util::Json::string("Webzy Live TV"));profile.set("SupportedMediaTypes",util::Json::string("Video"));profile.set("MaxStreamingBitrate",util::Json::integer(max_bitrate));
        auto trans=util::Json::object();for(const auto& [key,value]:util::Params{{"Container","ts"},{"Type","Video"},{"VideoCodec","h264"},{"AudioCodec","aac"},{"Protocol","hls"},{"Context","Streaming"},{"MaxAudioChannels","2"}})trans.set(key,util::Json::string(value));
        if(!resolution.empty()){
            const auto x=resolution.find('x');if(x!=std::string::npos){auto w=resolution.substr(0,x),h=resolution.substr(x+1);if(w.size()<=4&&h.size()<=4&&plex::numeric_path_component(w)&&plex::numeric_path_component(h)){trans.set("MaxWidth",util::Json::integer(std::stoi(w)));trans.set("MaxHeight",util::Json::integer(std::stoi(h)));}}
        }
        auto profiles=util::Json::array();profiles.push(std::move(trans));profile.set("TranscodingProfiles",std::move(profiles));body.set("DeviceProfile",std::move(profile));
        auto info=tv_post_info("/Items/"+t.rating_key+"/PlaybackInfo",body);if(!info)return R::fail(info.error,info.http_status);
        const auto sid=text(*info,"PlaySessionId");const auto& sources=info->get("MediaSources");
        if(!safe_id(sid)||!sources.is_array()||sources.size()>128)return R::fail("Invalid Emby live stream identity.");
        std::optional<LiveSession> selected;std::unordered_set<std::string> opened;
        for(const auto& media:sources.items()){
            LiveSession s;s.item=t.rating_key;s.source=text(media,"Id");s.session=sid;s.stream=text(media,"LiveStreamId");
            if(!live_id(s.stream)||!opened.insert(s.stream).second)continue;
            const auto item=text(media,"ItemId"),server=text(media,"ServerId");
            if(!selected&&info->get("ErrorCode").is_null()&&safe_id(s.source)&&(item.empty()||item==t.rating_key)&&(server.empty()||server==scope_.server)&&media.get("SupportsTranscoding").as_bool())selected=s;
            else (void)mutate("POST",util::with_query("/LiveStreams/Close",{{"LiveStreamId",s.stream},{"PlaySessionId",sid}}));
        }
        if(!selected){stop_encoding(sid);return R::fail("No compatible Emby live stream.");}
        // Construct the known same-server HLS endpoint. Never forward tokens to
        // a tuner URL or arbitrary path returned by the server.
        util::Params q{{"MediaSourceId",selected->source},{"LiveStreamId",selected->stream},{"PlaySessionId",sid},{"DeviceId",identity_.client_id},{"UserId",session_.user_id},{"api_key",session_.token},{"Container","ts"},{"SegmentContainer","ts"},{"VideoCodec","h264"},{"AudioCodec","aac"},{"AudioBitRate","192000"},{"MaxAudioChannels","2"},{"VideoBitRate",std::to_string(kbps?std::max(100000,kbps*1000-192000):80000000)},{"EnableAutoStreamCopy",kbps?"false":"true"},{"SubtitleStreamIndex","-1"}};
        if(!resolution.empty()){auto x=resolution.find('x');if(x!=std::string::npos){q.emplace_back("MaxWidth",resolution.substr(0,x));q.emplace_back("MaxHeight",resolution.substr(x+1));}}
        plex::PlexServer::PlaybackDecision result;result.url=util::with_query(session_.endpoint+"/Videos/"+t.rating_key+"/master.m3u8",q);result.container="ts";result.transcode_session=sid;
        selected->master_url=result.url;selected->native=native;
        if(native&&refresh_live_window(*selected))result=select_live_segment(*selected,{});
        live_sessions_.emplace(t.session_id,std::move(*selected));return R::ok(std::move(result));
    }
    util::Result<plex::PlexServer::TimelineReply> tv_checkin(const plex::TuneResult& t,const std::string& state,int64_t pos){
        using R=util::Result<plex::PlexServer::TimelineReply>;
        std::lock_guard lock(live_mutex_);auto it=live_sessions_.find(t.session_id);
        if(it==live_sessions_.end())return R::ok({});
        auto& s=it->second;
        if(state=="stopped"){if(s.started)(void)tv_report(s,state,pos,false);close_live(s);live_sessions_.erase(it);return R::ok({});}
        if(!s.started&&state=="buffering")return R::ok({});
        s.position_ms=pos;
        auto result=tv_report(s,state,pos,!s.started);if(result)s.started=true;
        if(!result)return R::fail(result.error,result.http_status);
        plex::PlexServer::TimelineReply reply;
        if(s.native&&s.clock_initialized){
            if((std::chrono::steady_clock::now()-s.last_probe<std::chrono::seconds(3)?s.window_available:refresh_live_window(s)))reply.capture_buffer=capture_window(s);
        }
        return R::ok(std::move(reply));
    }
    static std::vector<plex::RecordingPreference> timer_options(const util::Json& j,bool series){
        std::vector<plex::RecordingPreference> out;
        for(const auto& [id,label]:util::Params{{"PrePaddingSeconds","Start early"},{"PostPaddingSeconds","End late"}}){
            const auto& v=j.get(id);if(!v.is_integer()||v.as_int()<0||v.as_int()>86400)continue;
            plex::RecordingPreference p;p.id=id;p.label=label;p.value=std::to_string(v.as_int());
            for(int seconds:{0,60,120,180,300,600,900,1800,3600})p.choices.emplace_back(std::to_string(seconds),std::to_string(seconds/60)+" min");
            if(std::none_of(p.choices.begin(),p.choices.end(),[&](const auto& c){return c.first==p.value;}))p.choices.emplace_back(p.value,p.value+" sec");
            out.push_back(std::move(p));
        }
        if(series){for(const auto& [id,label]:util::Params{{"RecordNewOnly","New episodes only"},{"RecordAnyChannel","Any channel"},{"RecordAnyTime","Any time"}}){const auto& v=j.get(id);if(v.is_bool())out.push_back({id,label,v.as_bool()?"true":"false","",{{"true","Yes"},{"false","No"}}});}}
        return out;
    }
    static bool apply_timer_options(util::Json& j,const std::vector<std::pair<std::string,std::string>>& prefs,bool series){
        for(const auto& [key,value]:prefs){
            if(key=="PrePaddingSeconds"||key=="PostPaddingSeconds"){
                auto v=util::parse_json(value);if(!j.get(key).is_integer()||!v||!v->is_integer()||v->as_int()<0||v->as_int()>86400)return false;j.set(key,*v);
            }else if(series&&(key=="RecordNewOnly"||key=="RecordAnyChannel"||key=="RecordAnyTime")&&j.get(key).is_bool()&&(value=="true"||value=="false"))j.set(key,util::Json::boolean(value=="true"));
            else return false;
        }
        return true;
    }
    static plex::Grab timer_grab(const util::Json& j){
        plex::Grab g;g.id=text(j,"Id");g.title=text(j,"Name");g.channel_id=text(j,"ChannelId");g.channel_name=text(j,"ChannelName");g.subscription_id=text(j,"SeriesTimerId");g.begins_at=created_at(text(j,"StartDate"));g.ends_at=created_at(text(j,"EndDate"));
        const auto& program=j.get("ProgramInfo");g.subtitle=text(program,"EpisodeTitle");if(g.title.empty())g.title=text(program,"Name");
        const auto state=text(j,"Status");if(state=="New")g.status="scheduled";else if(state=="InProgress")g.status="recording";else if(state=="Completed")g.status="completed";else if(state=="Cancelled")g.status="cancelled";else if(state=="Error")g.status="error";else if(state=="ConflictedNotOk"||state=="ConflictedOk")g.status="conflict";
        return g;
    }
    static plex::RecordingRule series_rule(const util::Json& j){
        plex::RecordingRule r;r.key=text(j,"Id");r.title=text(j,"Name");r.channel_id=text(j,"ChannelId");r.channel_name=text(j,"ChannelName");r.type=2;r.options=timer_options(j,true);return r;
    }
    util::Result<std::vector<plex::Grab>> tv_timers(){
        using R=util::Result<std::vector<plex::Grab>>;
        auto rows=live_list("/LiveTv/Timers",{},10000,false);if(!rows)return R::fail(rows.error,rows.http_status);
        std::vector<plex::Grab> out;for(const auto& j:*rows){auto g=timer_grab(j);if(!g.title.empty()&&!g.status.empty()&&g.begins_at>0&&g.ends_at>g.begins_at)out.push_back(std::move(g));}return R::ok(std::move(out));
    }
    util::Result<std::vector<plex::RecordingRule>> tv_series_timers(){
        using R=util::Result<std::vector<plex::RecordingRule>>;
        auto rows=live_list("/LiveTv/SeriesTimers",{{"SortBy","Priority"}});if(!rows)return R::fail(rows.error,rows.http_status);
        std::vector<plex::RecordingRule> out;for(const auto& j:*rows){auto r=series_rule(j);if(!r.title.empty())out.push_back(std::move(r));}return R::ok(std::move(out));
    }
    util::Result<std::vector<plex::MediaItem>> tv_recordings(){
        using R=util::Result<std::vector<plex::MediaItem>>;
        auto rows=live_list("/LiveTv/Recordings",{{"IsInProgress","false"},{"Status","Completed"},{"Fields","Overview,MediaSources,MediaStreams"}});if(!rows)return R::fail(rows.error,rows.http_status);
        std::vector<plex::MediaItem> out;for(const auto& j:*rows)if(auto m=parse_item(j,scope_);m&&m->playable())out.push_back(std::move(*m));return R::ok(std::move(out));
    }
    util::Result<std::vector<plex::RuleTemplate>> tv_templates(const std::string& program){
        using R=util::Result<std::vector<plex::RuleTemplate>>;
        if(!safe_id(program))return R::fail("Invalid program identity.");
        auto defaults=get("/LiveTv/Timers/Defaults",{{"ProgramId",program}});if(!defaults)return R::fail(defaults.error,defaults.http_status);
        if(text(*defaults,"ProgramId")!=program||!safe_id(text(*defaults,"ChannelId")))return R::fail("Emby did not return recording defaults for this program.");
        plex::RuleTemplate once;once.key=program;once.type=4;once.title="Record this program";once.selected=true;once.options=timer_options(*defaults,false);
        for(const auto& p:once.options)once.prefs.emplace_back(p.id,p.value);
        std::vector<plex::RuleTemplate> out{once};
        if(safe_id(text(*defaults,"SeriesId"))){plex::RuleTemplate series;series.key=program;series.type=2;series.title="Record series";series.options=timer_options(*defaults,true);for(const auto& p:series.options)series.prefs.emplace_back(p.id,p.value);out.push_back(std::move(series));}
        return R::ok(std::move(out));
    }
    util::Result<bool> tv_create(const plex::RuleTemplate& t){
        using R=util::Result<bool>;if(!safe_id(t.key)||(t.type!=2&&t.type!=4))return R::fail("Invalid recording selection.");
        auto j=get("/LiveTv/Timers/Defaults",{{"ProgramId",t.key}});if(!j)return R::fail(j.error,j.http_status);
        if(text(*j,"ProgramId")!=t.key||!safe_id(text(*j,"ChannelId"))||(t.type==2&&!safe_id(text(*j,"SeriesId")))||!apply_timer_options(*j,t.prefs,t.type==2))return R::fail("Recording defaults changed. Reopen recording options.");
        return mutate("POST",t.type==2?"/LiveTv/SeriesTimers":"/LiveTv/Timers",j->dump());
    }
    util::Result<plex::RecordingRule> tv_series(const std::string& id){
        using R=util::Result<plex::RecordingRule>;if(!safe_id(id))return R::fail("Invalid series timer.");
        auto j=get("/LiveTv/SeriesTimers/"+id);if(!j)return R::fail(j.error,j.http_status);if(text(*j,"Id")!=id)return R::fail("Series timer identity mismatch.");return R::ok(series_rule(*j));
    }
    util::Result<bool> tv_edit(const std::string& id,const std::vector<std::pair<std::string,std::string>>& prefs){
        using R=util::Result<bool>;if(!safe_id(id))return R::fail("Invalid series timer.");
        auto j=get("/LiveTv/SeriesTimers/"+id);if(!j)return R::fail(j.error,j.http_status);if(text(*j,"Id")!=id||!apply_timer_options(*j,prefs,true))return R::fail("Recording settings changed. Reopen recording options.");return mutate("POST","/LiveTv/SeriesTimers/"+id,j->dump());
    }
    util::Result<bool> tv_delete(const std::string& id,bool series){if(!safe_id(id))return util::Result<bool>::fail("Invalid recording identity.");return mutate("DELETE",std::string(series?"/LiveTv/SeriesTimers/":"/LiveTv/Timers/")+id);}

    EmbyCatalog(net::IHttpClient& http,const plex::ClientIdentity& id,const Session& s):http_(http),identity_(id),session_(s),scope_(s.scope()){}
    const Scope& scope()const override{return scope_;} Capabilities capabilities()const override{return flag(Capability::WatchTogether)|flag(Capability::Collections)|flag(Capability::Playlists)|flag(Capability::AdvancedFilters)|flag(Capability::LiveTv);} const std::string& name()const override{return session_.server_name;}
    net::ConnectionSpeed test_connection(net::Cancelled cancelled)override{
        auto candidates=video_items("Movie,Episode",8,{},cancelled);
        if(!candidates)return {0,"Cannot load Emby videos"};
        int inspected=0;
        for(const auto& item:*candidates){
            if(cancelled&&cancelled())return {0,"Cancelled"};
            const auto ref=item.ref();if(!owns(ref,Resource::Item)||!safe_id(ref.id))continue;
            if(inspected++>=3)break;
            auto info=get("/Items/"+ref.id+"/PlaybackInfo",{{"UserId",session_.user_id}},cancelled);
            if(!info||!info->get("ErrorCode").is_null())continue;
            const auto& sources=info->get("MediaSources");if(!sources.is_array()||sources.size()>128)continue;
            for(const auto& media:sources.items()){
                if(!local_source(media,ref)||!original_source(media))continue;
                if(auto size=file_size(media);size&&*size<static_cast<int64_t>(net::speed_min_file_bytes))continue;
                auto url=util::with_query(session_.endpoint+"/Videos/"+ref.id+"/stream",{{"MediaSourceId",text(media,"Id")},{"Static","true"},{"DeviceId",identity_.client_id}});
                return net::measure_connection(http_,std::move(url),artwork_headers(),cancelled);
            }
        }
        return {0,"No suitable movie or episode found on Emby"};
    }
    net::Headers artwork_headers()const override{return {{"X-Emby-Token",session_.token},{"X-Emby-Authorization","Emby Client=\"Webzy\", Device=\""+util::url_encode(identity_.device_name)+"\", DeviceId=\""+util::url_encode(identity_.client_id)+"\", Version=\""+util::url_encode(identity_.version)+"\""}};}
    util::Result<std::vector<Library>> libraries()override{
        auto j=get(user_path()+"/Views",{{"IncludeExternalContent","false"}});if(!j)return util::Result<std::vector<Library>>::fail(j.error,j.http_status);
        const auto& arr=j->get("Items");if(!arr.is_array()||arr.size()>512)return util::Result<std::vector<Library>>::fail("Invalid Emby libraries.");
        std::vector<Library> out;std::unordered_set<std::string> seen;
        for(const auto& l:arr.items()){auto type=text(l,"CollectionType"),id=text(l,"Id"),name=text(l,"Name"),server=text(l,"ServerId");if(!server.empty()&&server!=scope_.server)continue;if(!safe_id(id)||name.empty()||!seen.insert(id).second)continue;const auto view_type=util::lowercase_trimmed(text(l,"Type"));if(view_type=="livetv"||view_type=="tvchannel"||view_type=="channel"||util::lowercase_trimmed(type)=="livetv"||(type.empty()&&util::lowercase_trimmed(name)=="live tv"))continue;if(type=="movies"||type=="tvshows"||type=="mixed"||type.empty())out.push_back({id,name,type=="movies"?"movie":type=="tvshows"?"show":"mixed",scope_});}return util::Result<std::vector<Library>>::ok(std::move(out));
    }
    util::Result<Page> library_page(const Ref& ref,int start,int size,const util::Params& filters,net::Cancelled cancel={})override{return page(ref,start,size,false,filters,std::move(cancel));}
    std::optional<Page> cached_page(const Ref&,int,const util::Params&)const override{return {};}
    util::Result<MediaItem> item(const Ref& ref,net::Cancelled cancel)override{
        if(!owns(ref,Resource::Item)||!safe_id(ref.id))return util::Result<MediaItem>::fail("Invalid Emby item request.");
        auto j=get(user_path()+"/Items/"+ref.id,{{"Fields","Chapters,MediaSources,MediaStreams,ProviderIds,People"}},cancel);if(!j)return util::Result<MediaItem>::fail(j.error,j.http_status);auto m=parse_item(*j,scope_);if(!m||m->rating_key!=ref.id)return util::Result<MediaItem>::fail("Emby item identity mismatch.");m->chapters=chapters(j->get("Chapters"),m->duration_ms,m->rating_key,true);if(m->playable()){describe_source(*m,*j);describe_versions(*m,*j);}m->markers=playback_markers(j->get("Chapters"),m->duration_ms);
        if(m->type=="movie"||m->type=="show"||m->type=="episode"){
            std::unordered_set<std::string> seen;
            for(const auto& [count,path]:std::vector<std::pair<std::string,std::string>>{{"LocalTrailerCount","LocalTrailers"},{"SpecialFeatureCount","SpecialFeatures"}}){
                if(number(*j,count.c_str())<=0||(cancel&&cancel()))continue;
                auto extras=get(user_path()+"/Items/"+ref.id+"/"+path,{},cancel,true);if(!extras||extras->size()>128)continue;
                for(const auto& row:extras->items())if(auto extra=parse_item(row,scope_);extra&&extra->playable()&&extra->rating_key!=ref.id&&seen.insert(extra->rating_key).second){if(path=="LocalTrailers")extra->subtype="trailer";m->extras.push_back(std::move(*extra));}
            }
        }
        return util::Result<MediaItem>::ok(std::move(*m));
    }
    util::Result<RoomFiles> room_files(const Ref& ref,net::Cancelled cancel){
        using R=util::Result<RoomFiles>;
        auto metadata=item(ref,cancel);
        if(!metadata)return R::fail(metadata.error,metadata.http_status);
        if(!metadata->playable())return R::fail("Not an Emby movie or episode.");
        if(cancel&&cancel())return R::fail("Cancelled.");
        auto info=get("/Items/"+ref.id+"/PlaybackInfo",{{"UserId",session_.user_id}},cancel);
        if(!info)return R::fail(info.error,info.http_status);
        if(!info->get("ErrorCode").is_null())return R::fail("Emby denied playback.");
        const auto& sources=info->get("MediaSources");
        if(!sources.is_array()||sources.size()>128)return R::fail("Invalid Emby playback information.");
        RoomFiles result{std::move(*metadata),{}};
        std::unordered_set<std::string> seen;
        for(const auto& media:sources.items()){
            if(cancel&&cancel())return R::fail("Cancelled.");
            if(!local_source(media,ref)||!original_source(media))continue;
            const auto id=text(media,"Id");if(!seen.insert(id).second)return R::fail("Ambiguous Emby source identity.");
            auto duration=ticks(media,"RunTimeTicks");
            if(!duration&&sources.size()==1)duration=result.item.duration_ms;
            if(duration<=0||duration>604800000)continue;
            result.files.push_back({id,duration,file_size(media)});
        }
        return R::ok(std::move(result));
    }
    util::Result<std::vector<Ref>> additional_parts(const Ref& ref,int count,net::Cancelled cancel){
        using R=util::Result<std::vector<Ref>>;
        if(count<=1)return R::ok({});
        if(count>64||!owns(ref,Resource::Item)||!safe_id(ref.id))return R::fail("Invalid Emby multipart video.");
        auto j=get("/Videos/"+ref.id+"/AdditionalParts",{{"UserId",session_.user_id}},cancel);
        if(!j)return R::fail(j.error,j.http_status);
        const auto& arr=j->get("Items");if(!arr.is_array()||arr.size()!=size_t(count-1))return R::fail("Emby returned incomplete video parts.");
        std::unordered_set<std::string> seen{ref.id};std::vector<Ref> out;
        for(const auto& row:arr.items()){
            auto id=text(row,"Id"),server=text(row,"ServerId");
            if(!safe_id(id)||(!server.empty()&&server!=scope_.server)||!seen.insert(id).second)return R::fail("Invalid Emby video part.");
            out.push_back({scope_,Resource::Item,std::move(id)});
        }return R::ok(std::move(out));
    }
    util::Result<DirectPlayback> prepare_playback(const Ref& ref,bool resume,const PlaybackOptions& opt,net::Cancelled cancel){
        using R=util::Result<DirectPlayback>;
        auto metadata=item(ref,cancel);
        if(!metadata)return R::fail(metadata.error,metadata.http_status);
        if(!metadata->playable()||(opt.room&&metadata->type=="clip"))return R::fail("This Emby item is not a video.");
        if(cancel&&cancel())return R::fail("Cancelled.");
        auto info=get("/Items/"+ref.id+"/PlaybackInfo",{{"UserId",session_.user_id}},cancel);
        if(!info)return R::fail(info.error,info.http_status);
        if(!info->get("ErrorCode").is_null())return R::fail("Emby denied playback or has no compatible stream.");
        const auto& sources=info->get("MediaSources");
        if(!sources.is_array()||sources.size()>128)return R::fail("Invalid Emby playback information.");
        auto sid=text(*info,"PlaySessionId");
        if(!sid.empty()&&!safe_id(sid))return R::fail("Invalid Emby playback session.");
        if(sid.empty()||sid==opt.previous_session){sid.clear();std::random_device random;for(int i=0;i<32;++i)sid+="0123456789abcdef"[random()&15];}
        auto parts=additional_parts(ref,metadata->emby_part_count,cancel);
        if(!parts)return R::fail(parts.error,parts.http_status);
        if(opt.room&&!parts->empty())return R::fail("Multipart videos are not supported in Watch Together.");
        std::optional<DirectPlayback> fallback;
        util::Json config;
        if(opt.account_preferences&&!opt.room){
            auto user=get(user_path(),{},cancel);
            if(user&&text(*user,"Id")==session_.user_id&&
                (text(*user,"ServerId").empty()||text(*user,"ServerId")==session_.server_id))config=user->get("Configuration");
        }
        if(opt.room||!opt.media_source_id.empty()){std::unordered_set<std::string> ids;for(const auto& media:sources.items())if(local_source(media,ref)&&!ids.insert(text(media,"Id")).second)return R::fail("Ambiguous Emby source identity.");}
        for(const auto& media:sources.items()){
            auto id=text(media,"Id");
            if(!local_source(media,ref)||(!opt.media_source_id.empty()&&id!=opt.media_source_id))continue;
            DirectPlayback out;out.additional_parts=*parts;out.item=*metadata;out.media_source_id=id;out.play_session_id=sid;out.size_bytes=file_size(media);
            describe_media(out.item,&media,media.get("MediaStreams"));
            auto duration=ticks(media,"RunTimeTicks");if(!duration&&(!opt.room||sources.size()==1))duration=out.item.duration_ms;
            if(opt.room&&(duration<=0||duration>604800000))continue;
            auto start=opt.position_ms>=0?opt.position_ms:resume?out.item.view_offset_ms:0;
            if(config.is_object()){
                const auto& autoplay=config.get("EnableNextEpisodeAutoPlay");if(autoplay.is_bool())out.account_autoplay=autoplay.as_bool();
                const auto& rewind=config.get("ResumeRewindSeconds");if(resume&&opt.position_ms<0&&rewind.is_integer())start=std::max<int64_t>(0,start-1000*std::clamp<int64_t>(rewind.as_int(),0,600));
            }
            if(duration>0&&start>=duration){if(!opt.media_source_id.empty()&&opt.position_ms<0&&resume)continue;start=opt.position_ms>=0?std::max<int64_t>(0,duration-1):0;}
            if(start>604800000)continue;
            out.duration_ms=duration;
            // Item-level preview resources are ambiguous for alternate versions.
            out.preview_allowed=sources.size()==1;
            if(media.get("Chapters").is_array())out.item.chapters=chapters(media.get("Chapters"),duration,ref.id,out.preview_allowed);
            else if(!out.preview_allowed)out.item.chapters.clear();
            if(media.get("Chapters").is_array())out.item.markers=playback_markers(media.get("Chapters"),duration);
            else if(!out.preview_allowed||duration!=out.item.duration_ms)out.item.markers.clear();
            std::unordered_set<int> indexes;bool invalid=false;
            for(const auto& stream:media.get("MediaStreams").items()){
                auto type=text(stream,"Type");if(type!="Audio"&&type!="Subtitle")continue;
                const auto& idx=stream.get("Index");if(!idx.is_integer()||idx.as_int()<0||idx.as_int()>=65536||!indexes.insert(int(idx.as_int())).second){invalid=true;break;}
                if(out.tracks.size()>=98){invalid=true;break;}
                PlaybackTrack t;t.index=int(idx.as_int());t.type=type=="Audio"?"audio":"sub";t.codec=util::lowercase_trimmed(text(stream,"Codec"));t.language=util::lowercase_trimmed(text(stream,"Language"));t.external=stream.get("IsExternal").as_bool();t.forced=stream.get("IsForced").as_bool();
                // Styled ASS/SSA stays on the existing rendering path; converting it to SRT would discard styles.
                t.local_text=t.external&&stream.get("IsTextSubtitleStream").as_bool()&&(t.codec=="srt"||t.codec=="subrip"||t.codec=="webvtt"||t.codec=="text");
                t.label=text(stream,"DisplayTitle");if(t.label.empty()||util::looks_like_media_filename(t.label))t.label=text(stream,"Title");if(t.label.empty()||util::looks_like_media_filename(t.label))t.label=(t.language.empty()?type:t.language)+(t.codec.empty()?"":" · "+t.codec)+" #"+std::to_string(t.index);
                out.tracks.push_back(std::move(t));
            }
            if(invalid)continue;
            auto find_track=[&](int index,const std::string& type)->const PlaybackTrack*{for(const auto& t:out.tracks)if(t.index==index&&t.type==type)return &t;return nullptr;};
            auto automatic=[&](const std::string& type,const std::string& lang,const char* key){
                if(!lang.empty())for(const auto& t:out.tracks)if(t.type==type&&util::media_language(t.language)==util::media_language(lang))return t.index;
                const auto& def=media.get(key);if(def.is_integer()&&def.as_int()>=0&&def.as_int()<65536&&find_track(int(def.as_int()),type))return int(def.as_int());
                for(const auto& t:out.tracks)if(t.type==type)return t.index;
                return -1;
            };
            const auto preferred_audio=config.is_object()?(config.get("PlayDefaultAudioTrack").as_bool()?std::string{}:util::lowercase_trimmed(text(config,"AudioLanguagePreference"))):opt.audio_lang;
            out.audio_index=opt.audio_index>=0?opt.audio_index:automatic("audio",preferred_audio,"DefaultAudioStreamIndex");
            out.subtitle_index=opt.subtitle_index>=0?opt.subtitle_index:(opt.subtitle_index==-2||!opt.subtitles_on)?-2:automatic("sub",opt.subtitle_lang,"DefaultSubtitleStreamIndex");
            if(opt.subtitle_index==-1&&!opt.subtitles_on&&opt.forced_subtitles&&!opt.room&&!opt.subtitle_lang.empty()){
                for(const auto& t:out.tracks)if(t.type=="sub"&&t.forced&&!t.external&&t.language==opt.subtitle_lang&&webzy::native_text_codec(t.codec)){out.subtitle_index=t.index;break;}
            }
            // In account mode use Emby's selected default; explicit tracks always win.
            if(!opt.room&&opt.subtitle_index==-1&&config.is_object()){
                out.subtitle_index=-2;
                auto mode=text(config,"SubtitleMode");const auto& def=media.get("DefaultSubtitleStreamIndex");
                if(!mode.empty()&&mode!="None"&&def.is_integer()&&def.as_int()>=0&&def.as_int()<65536&&find_track(int(def.as_int()),"sub"))out.subtitle_index=int(def.as_int());
            }
            // A room cannot use server-rendered subtitles. Ignore an incompatible
            // automatic preference, but reject an explicit unsupported selection.
            if(opt.room&&opt.subtitle_index<0){const auto* selected=find_track(out.subtitle_index,"sub");if(selected&&(selected->external||(opt.native&&!webzy::native_text_codec(selected->codec))))out.subtitle_index=-2;}
            if(opt.room&&opt.audio_index<0){const auto* selected=find_track(out.audio_index,"audio");if(selected&&selected->external){out.audio_index=-1;for(const auto& track:out.tracks)if(track.type=="audio"&&!track.external){out.audio_index=track.index;break;}}}
            const auto* audio=find_track(out.audio_index,"audio");const auto* sub=find_track(out.subtitle_index,"sub");
            if((opt.audio_index>=0&&!audio)||(opt.subtitle_index>=0&&!sub))continue;
            if(out.subtitle_index<0)out.subtitle_index=-2;
            if(!out.item.parts.empty())for(auto& t:out.item.parts.front().streams)if(t.type==2)t.selected=t.index==out.audio_index&&out.audio_index>=0;
            const bool local_text=sub&&sub->local_text&&!opt.room;
            const bool wants_direct=opt.direct_play&&!opt.force_hls&&!opt.force_encode&&!opt.quality_kbps&&(!audio||!audio->external)&&original_source(media);
            if(local_text&&wants_direct){
                net::HttpRequest req;req.url=session_.endpoint+"/Videos/"+ref.id+"/"+id+"/Subtitles/"+std::to_string(sub->index)+"/Stream.srt";
                req.headers=artwork_headers();req.follow_redirects=false;req.https_only=session_.endpoint.starts_with("https://");req.timeout_ms=10000;req.max_body_bytes=4*1024*1024;req.cancelled=cancel;
                auto response=http_.send(req);if(response.ok())out.external_cues=::media::parse_srt(response.body);
                if(cancel&&cancel())return R::fail("Cancelled.");
            }
            const bool burn=sub&&((sub->external&&out.external_cues.empty())||(opt.native&&!webzy::native_text_codec(sub->codec)));
            util::Params q{{"MediaSourceId",id},{"PlaySessionId",sid},{"DeviceId",identity_.client_id},{"api_key",session_.token}};
            const bool copy_allowed=media.get("SupportsDirectStream").as_bool();
            const bool direct=opt.direct_play&&!opt.force_hls&&!opt.force_encode&&!opt.quality_kbps&&!burn&&(!audio||!audio->external)&&original_source(media);
            if(direct){
                q.emplace_back("Static","true");out.source={util::with_query(session_.endpoint+"/Videos/"+ref.id+"/stream",q),start,duration};
                out.source.preferred_audio_index=out.audio_index;out.source.preferred_subtitle_index=out.external_cues.empty()?out.subtitle_index:-2;
                return R::ok(std::move(out));
            }
            const bool encode_allowed=media.get("SupportsTranscoding").as_bool();
            const bool can_copy=opt.direct_stream&&copy_allowed&&!opt.quality_kbps&&!sub&&!opt.force_encode;
            if(opt.room||!opt.transcode||!opt.hls||(!encode_allowed&&!can_copy))continue;
            // HLS uses a conservative MPEG-TS H.264/AAC target. At Original allow
            // compatible stream copy if Direct Stream is permitted; a bitrate cap
            // or explicit burn-in requires encoding. The server decides actual copy.
            out.external_cues.clear();out.remux_requested=can_copy;
            const int audio_bitrate=opt.downmix?192000:384000;
            const int video_bitrate=opt.quality_kbps?std::max(100000,opt.quality_kbps*1000-audio_bitrate):40000000;
            q.insert(q.end(),{{"Static","false"},{"Container","ts"},{"VideoCodec","h264"},{"AudioCodec","aac"},{"AudioBitRate",std::to_string(audio_bitrate)},{"VideoBitRate",std::to_string(video_bitrate)},{"MaxAudioChannels",opt.downmix?"2":"8"},{"EnableAutoStreamCopy",out.remux_requested?"true":"false"},{"StartTimeTicks",std::to_string(start*10000)},{"CopyTimestamps","false"},{"SegmentContainer","ts"}});
            if(opt.max_width>0)q.emplace_back("MaxWidth",std::to_string(opt.max_width));
            if(opt.max_height>0)q.emplace_back("MaxHeight",std::to_string(opt.max_height));
            if(audio)q.emplace_back("AudioStreamIndex",std::to_string(audio->index));
            if(sub){q.emplace_back("SubtitleStreamIndex",std::to_string(sub->index));q.emplace_back("SubtitleMethod","Encode");}
            else q.emplace_back("SubtitleStreamIndex","-1");
            out.offset_ms=start;out.source={util::with_query(session_.endpoint+"/Videos/"+ref.id+"/master.m3u8",q),0,std::max<int64_t>(0,duration-start),true};out.source.preferred_subtitle_index=-2;
            if(!fallback||(out.remux_requested&&!fallback->remux_requested))fallback=std::move(out);
        }
        if(fallback)return R::ok(std::move(*fallback));
        return R::fail(opt.transcode?"No compatible Emby stream for the selected quality or tracks.":"No compatible original Emby file. Server transcoding is disabled.");
    }
    util::Result<std::vector<RemoteSubtitle>> remote_subtitles(const Ref& ref,const std::string& source,const std::string& lang,net::Cancelled cancel){
        using R=util::Result<std::vector<RemoteSubtitle>>;
        if(!owns(ref,Resource::Item)||!safe_id(ref.id)||!safe_id(source)||lang.size()<2||lang.size()>3||lang.find_first_not_of("abcdefghijklmnopqrstuvwxyz")!=lang.npos)return R::fail("Invalid subtitle search.");
        auto j=get("/Items/"+ref.id+"/RemoteSearch/Subtitles/"+lang,{{"MediaSourceId",source}},cancel,true);
        if(!j)return R::fail(j.error,j.http_status);
        std::vector<RemoteSubtitle> out;std::unordered_set<std::string> seen;
        for(const auto& row:j->items()){
            auto id=text(row,"Id"),name=text(row,"Name"),provider=text(row,"ProviderName"),format=text(row,"Format");
            if(id.empty()||id.size()>1024||id=="."||id==".."||id.find_first_of("\r\n\0",0,3)!=id.npos||!seen.insert(id).second)continue;
            if(name.empty())name=provider.empty()?"Subtitle":provider;
            if(!provider.empty()&&provider!=name)name+=" · "+provider;
            if(!format.empty())name+=" · "+format;
            if(row.get("IsHashMatch").as_bool())name+=" · Exact match";
            out.push_back({std::move(id),std::move(name)});if(out.size()>=80)break;
        }return R::ok(std::move(out));
    }
    util::Result<int> remote_download(const Ref& ref,const std::string& source,const std::string& id,net::Cancelled cancel){
        using R=util::Result<int>;
        if(!owns(ref,Resource::Item)||!safe_id(ref.id)||!safe_id(source)||id.empty()||id.size()>1024||id=="."||id==".."||id.find_first_of("\r\n\0",0,3)!=id.npos)return R::fail("Invalid subtitle selection.");
        net::HttpRequest req;req.method="POST";req.url=util::with_query(session_.endpoint+"/Items/"+ref.id+"/RemoteSearch/Subtitles/"+util::url_encode(id),{{"MediaSourceId",source}});req.headers=artwork_headers();req.headers.emplace_back("Accept","application/json");req.follow_redirects=false;req.https_only=session_.endpoint.starts_with("https://");req.timeout_ms=20000;req.max_body_bytes=64*1024;req.cancelled=std::move(cancel);
        auto res=http_.send(req);if(!res.ok())return R::fail("Emby could not download the subtitle.",res.status);
        auto j=util::parse_json(res.body);if(!j||!j->get("NewIndex").is_integer()||j->get("NewIndex").as_int()<0||j->get("NewIndex").as_int()>=65536)return R::fail("Subtitle downloaded. Reopen playback to refresh tracks.");
        return R::ok(int(j->get("NewIndex").as_int()));
    }
    util::Result<bool> mutate(const std::string& method,const std::string& path,const std::string& body={}){
        net::HttpRequest req;req.method=method;req.url=session_.endpoint+path;req.headers=artwork_headers();
        if(!body.empty()){req.headers.emplace_back("Content-Type","application/json");req.body=body;}
        req.follow_redirects=false;req.https_only=session_.endpoint.starts_with("https://");req.timeout_ms=5000;req.max_body_bytes=64*1024;
        auto res=http_.send(req);return res.ok()?util::Result<bool>::ok(true):util::Result<bool>::fail("Emby update failed.",res.status);
    }
    util::Result<bool> report(CheckIn kind,const PlaybackReport& r){
        if(!owns(r.item,Resource::Item)||!safe_id(r.item.id)||!safe_id(r.media_source_id)||!safe_id(r.play_session_id))return util::Result<bool>::fail("Invalid Emby playback identity.");
        auto j=util::Json::object();auto str=[&](const char* key,const std::string& value){j.set(key,util::Json::string(value));};
        str("ItemId",r.item.id);str("MediaSourceId",r.media_source_id);str("PlaySessionId",r.play_session_id);
        str("PlayMethod",r.hls?(r.remux_requested?"DirectStream":"Transcode"):"DirectPlay");
        j.set("CanSeek",util::Json::boolean(true));j.set("IsPaused",util::Json::boolean(r.paused));
        if(r.position_ms&&*r.position_ms>=0&&*r.position_ms<=std::numeric_limits<int64_t>::max()/10000)j.set("PositionTicks",util::Json::integer(*r.position_ms*10000));else if(kind==CheckIn::Stopped)j.set("PositionTicks",util::Json::integer(0));
        if(r.audio_index>=0)j.set("AudioStreamIndex",util::Json::integer(r.audio_index));
        if(r.subtitle_index!=-1)j.set("SubtitleStreamIndex",util::Json::integer(r.subtitle_index==-2?-1:r.subtitle_index));
        if(!r.hls)j.set("SubtitleOffset",util::Json::number(r.subtitle_delay_ms/1000.0));
        if(kind==CheckIn::Progress)str("EventName",r.event);
        if(kind==CheckIn::Stopped)j.set("Failed",util::Json::boolean(r.failed));
        auto types=util::Json::array();types.push(util::Json::string("Video"));j.set("QueueableMediaTypes",std::move(types));
        return mutate("POST",kind==CheckIn::Started?"/Sessions/Playing":kind==CheckIn::Progress?"/Sessions/Playing/Progress":"/Sessions/Playing/Stopped",j.dump());
    }
    util::Result<bool> preference(const Ref& ref,const std::string& action,int value){
        if(!owns(ref,Resource::Item)||!safe_id(ref.id))return util::Result<bool>::fail("Invalid Emby item identity.");
        const auto base=user_path()+"/Items/"+ref.id;
        if(action=="favorite")return mutate("POST",user_path()+"/FavoriteItems/"+ref.id+(value?"":"/Delete"));
        if(action=="hide")return mutate("POST",base+"/HideFromResume?Hide=true");
        if(action=="rate")return mutate("POST",base+(value<0?"/Rating/Delete":value?"/Rating?Likes=true":"/Rating?Likes=false"));
        return util::Result<bool>::fail("Unknown Emby action.");
    }
    util::Result<bool> edit_playlist(const provider::playlist::Edit& e,net::Cancelled cancel){
        namespace pl=provider::playlist;using A=pl::Action;using R=util::Result<bool>;
        auto valid_ref=[this](const Ref& ref){return owns(ref,Resource::Item)&&safe_id(ref.id);};
        if((e.action==A::Create||e.action==A::Rename)&&!pl::valid_name(e.name))return R::fail("Invalid playlist name");
        if(e.action==A::Create||e.action==A::Add){
            if(!valid_ref(e.media))return R::fail("Invalid playlist media identity");
            auto m=item(e.media,cancel);if(!m||!pl::eligible(*m))return R::fail("Movie or episode is unavailable");
        }
        std::string path="/Playlists",method="POST",body;util::Params q;
        if(e.action==A::Create)q={{"UserId",session_.user_id},{"Name",e.name},{"MediaType","Video"},{"Ids",e.media.id}};
        else{
            if(!valid_ref(e.playlist))return R::fail("Invalid playlist identity");
            auto lists=browse_items(Browse::Playlists,{},cancel);if(!lists)return R::fail("Could not verify playlist",lists.http_status);
            if(std::none_of(lists->begin(),lists->end(),[&](const auto& m){return m.ref()==e.playlist&&m.type=="playlist";}))return R::fail("Playlist is unavailable");
            path+="/";path+=e.playlist.id;
            if(e.action==A::Add){path+="/Items";q={{"UserId",session_.user_id},{"Ids",e.media.id}};}
            else if(e.action==A::Rename||e.action==A::Delete){
                // The general item API may affect files: verify the exact video playlist again.
                auto j=get(user_path()+"/Items/"+e.playlist.id,{},cancel);
                if(!j||text(*j,"Id")!=e.playlist.id||text(*j,"Type")!="Playlist"||text(*j,"MediaType")!="Video")return R::fail("Playlist identity could not be verified");
                path="/Items/";path+=e.playlist.id;
                if(e.action==A::Rename){j->set("Name",util::Json::string(e.name));body=j->dump();}else method="DELETE";
            }else if(pl::entry_action(e.action)){
                auto entries=browse_items(Browse::PlaylistItems,e.playlist.id,cancel);
                if(!entries||!pl::valid_index(e)||!pl::matches(*entries,e.expected))return R::fail("Playlist changed. Refresh and try again.");
                const auto& id=(*entries)[e.index].playlist_item_id;
                path+="/Items";
                if(e.action==A::Remove){method="DELETE";q={{"EntryIds",id}};}
                else {path+="/";path+=id;path+="/Move/";path+=std::to_string(e.action==A::MoveUp?e.index-1:e.index+1);}
            }else return R::fail("Unsupported playlist action");
        }
        if(cancel&&cancel())return R::fail("Cancelled");
        net::HttpRequest req;req.method=method;req.url=util::with_query(session_.endpoint+path,q);req.headers=artwork_headers();req.headers.emplace_back("Accept","application/json");if(!body.empty()){req.headers.emplace_back("Content-Type","application/json");req.body=std::move(body);}req.follow_redirects=false;req.https_only=session_.endpoint.starts_with("https://");req.timeout_ms=10000;req.max_body_bytes=1024*1024;req.cancelled=cancel;
        auto res=http_.send(req);return res.ok()?R::ok(true):R::fail("Emby playlist update not confirmed. Refresh before retrying.",res.status);
    }
    util::Result<std::vector<MediaItem>> browse_items(Browse mode,const std::string& id,net::Cancelled cancel){
        using R=util::Result<std::vector<MediaItem>>;
        const bool entries=mode==Browse::PlaylistItems, group=mode==Browse::Collections||mode==Browse::Playlists;
        if((entries||mode==Browse::CollectionItems||mode==Browse::Person||!id.empty())&&!safe_id(id))return R::fail("Invalid Emby browse identity.");
        std::string path=entries?"/Playlists/"+id+"/Items":user_path()+"/Items";
        util::Params base{{"Fields","Overview,Genres,ParentId,ProviderIds,DateCreated"}};
        if(entries)base.emplace_back("UserId",session_.user_id);
        else{
            base.emplace_back("Recursive",mode==Browse::CollectionItems?"false":"true");
            base.emplace_back("IncludeItemTypes",mode==Browse::Collections?"BoxSet":mode==Browse::Playlists?"Playlist":mode==Browse::RecentlyWatched?"Movie,Episode":"Movie,Series,Episode");
            base.emplace_back("EnableUserData","true");base.emplace_back("SortBy",mode==Browse::RecentlyWatched?"DatePlayed":"SortName");base.emplace_back("SortOrder",mode==Browse::RecentlyWatched?"Descending":"Ascending");
            if(mode==Browse::Favorites)base.emplace_back("IsFavorite","true");
            if(mode==Browse::RecentlyWatched)base.emplace_back("IsPlayed","true");
            if(mode==Browse::Person)base.emplace_back("PersonIds",id);
            if(mode==Browse::CollectionItems||(!id.empty()&&mode==Browse::Collections))base.emplace_back("ParentId",id);
            if(mode==Browse::Playlists)base.emplace_back("MediaTypes","Video");
        }
        std::vector<MediaItem> out;std::unordered_set<std::string> seen;int start=0;
        for(int p=0;p<101;++p){
            if(cancel&&cancel())return R::fail("Cancelled.");
            auto q=base;q.emplace_back("StartIndex",std::to_string(start));q.emplace_back("Limit",std::to_string(page_limit));
            auto j=get(path,q,cancel);if(!j)return R::fail(j.error,j.http_status);
            const auto& arr=j->get("Items");const int total=number(*j,"TotalRecordCount");
            if(!arr.is_array()||arr.size()>page_limit||!j->get("TotalRecordCount").is_integer()||total>child_limit||start+int(arr.size())>total||(arr.size()==0&&start<total))return R::fail("Incomplete Emby list.");
            for(const auto& row:arr.items()){
                auto m=parse_item(row,scope_);
                if(!m){if(mode==Browse::Playlists&&text(row,"Type")=="Playlist"&&text(row,"MediaType")!="Video")continue;return R::fail("Unexpected Emby list item.");}
                if(group?(m->type!=(mode==Browse::Collections?"collection":"playlist")):entries?!m->playable():(m->type!="movie"&&m->type!="show"&&m->type!="episode"))return R::fail("Unexpected Emby list type.");
                if(!entries&&!seen.insert(m->rating_key).second)return R::fail("Repeated Emby list item.");
                if(entries&&!m->playlist_item_id.empty()&&!seen.insert(m->playlist_item_id).second)return R::fail("Repeated Emby playlist entry.");
                if(mode==Browse::RecentlyWatched&&m->last_viewed_at<=0)continue;
                out.push_back(std::move(*m));
            }
            start+=int(arr.size());if(start==total)return R::ok(std::move(out));
        }
        return R::fail("Incomplete Emby list.");
    }
    std::string remote_url()const{
        auto base=session_.endpoint;if(!base.ends_with("/emby"))return {};base.resize(base.size()-5);base.replace(0,4,"ws");
        return util::with_query(base+"/embywebsocket",{{"api_key",session_.token},{"deviceId",identity_.client_id}});
    }
    bool register_remote(){
        auto sessions=get("/Sessions",{{"DeviceId",identity_.client_id}}, {},true);if(!sessions||sessions->size()>128)return false;
        std::string id;for(const auto& row:sessions->items()){
            if(text(row,"DeviceId")!=identity_.client_id||text(row,"UserId")!=session_.user_id||(!text(row,"ServerId").empty()&&text(row,"ServerId")!=session_.server_id))continue;
            auto candidate=text(row,"Id");if(!safe_id(candidate)||!id.empty())return false;id=std::move(candidate);
        }
        if(id.empty())return false;
        return bool(mutate("POST",util::with_query("/Sessions/Capabilities/Full",{{"Id",id}}),R"({"PlayableMediaTypes":["Video"],"SupportedCommands":["DisplayMessage","SetAudioStreamIndex","SetSubtitleStreamIndex"],"SupportsMediaControl":true})"));
    }
    std::vector<Ref> cinema(const Ref& ref,bool resume,int trailers,bool prerolls,net::Cancelled cancel){
        std::vector<Ref> out;
        auto m=item(ref,cancel);
        if(!m||m->type!="movie"||(resume&&m->view_offset_ms>0))return out;
        auto j=get(user_path()+"/Items/"+ref.id+"/Intros",{},cancel);
        if(!j||!j->get("Items").is_array()||j->get("Items").size()>100)return out;
        std::unordered_set<std::string> seen;
        for(const auto& row:j->get("Items").items()){
            auto clip=parse_item(row,scope_);
            if(!clip||clip->type!="clip"||clip->rating_key==ref.id||!seen.insert(clip->rating_key).second)continue;
            const bool trailer=text(row,"Type")=="Trailer"||text(row,"ExtraType")=="Trailer";
            if(trailer){if(trailers<=0)continue;--trailers;}else if(!prerolls)continue;
            out.push_back(clip->ref());if(out.size()>=10)break;
        }
        return out;
    }
    util::Result<std::vector<MediaItem>> related(const Ref& ref){
        using R=util::Result<std::vector<MediaItem>>;
        if(!owns(ref,Resource::Item)||!safe_id(ref.id))return R::fail("Invalid Emby item identity.");
        auto j=get("/Items/"+ref.id+"/Similar",{{"UserId",session_.user_id},{"Limit","20"},{"Fields","Overview,Genres,ProviderIds"}});if(!j)return R::fail(j.error,j.http_status);
        const auto& arr=j->get("Items");if(!arr.is_array()||arr.size()>20)return R::fail("Invalid Emby related items.");
        std::vector<MediaItem> out;std::unordered_set<std::string> seen;
        for(const auto& row:arr.items())if(auto m=parse_item(row,scope_);m&&(m->type=="movie"||m->type=="show")&&m->rating_key!=ref.id&&seen.insert(m->rating_key).second)out.push_back(std::move(*m));
        return R::ok(std::move(out));
    }
    util::Result<std::vector<std::pair<std::string,std::string>>> choices(const Ref& ref,const std::string& field){
        using R=util::Result<std::vector<std::pair<std::string,std::string>>>;
        if(!owns(ref,Resource::Library)||!safe_id(ref.id)||(field!="genre"&&field!="contentRating"))return R::fail("Invalid Emby filter.");
        auto j=get("/Items/Filters",{{"UserId",session_.user_id},{"ParentId",ref.id},{"Recursive","true"},{"IncludeItemTypes","Movie,Series"}});if(!j)return R::fail(j.error,j.http_status);
        const auto& arr=j->get(field=="genre"?"Genres":"OfficialRatings");if(!arr.is_array()||arr.size()>500)return R::fail("Invalid Emby filter choices.");
        std::vector<std::pair<std::string,std::string>> out;std::unordered_set<std::string> seen;
        for(const auto& row:arr.items()){auto name=row.is_string()?row.as_string():text(row,"Name");if(!name.empty()&&name.size()<=256&&name.find('|')==name.npos&&seen.insert(name).second)out.emplace_back(name,name);}
        return R::ok(std::move(out));
    }
    util::Result<bool> resume_state(const MediaItem& expected,int64_t position){
        const auto ref=expected.ref();if(!owns(ref,Resource::Item)||!safe_id(ref.id)||position<=0||position>=expected.duration_ms||position>std::numeric_limits<int64_t>::max()/10000)return util::Result<bool>::fail("Invalid resume position.");
        auto j=get(user_path()+"/Items/"+ref.id,{{"EnableUserData","true"}});if(!j)return util::Result<bool>::fail(j.error,j.http_status);
        auto current=parse_item(*j,scope_);auto u=j->get("UserData");
        if(!current||current->ref()!=ref||!u.is_object()||!u.get("Played").is_bool()||u.get("Played").as_bool()||!u.get("PlaybackPositionTicks").is_integer()||current->view_offset_ms!=expected.view_offset_ms||current->last_viewed_at!=expected.last_viewed_at)return util::Result<bool>::fail("Playback status changed.");
        u.set("PlaybackPositionTicks",util::Json::integer(position*10000));return mutate("POST",user_path()+"/Items/"+ref.id+"/UserData",u.dump());
    }
    util::Result<bool> user_state(const Ref& ref,bool value){
        if(!owns(ref,Resource::Item)||!safe_id(ref.id))return util::Result<bool>::fail("Invalid Emby item identity.");
        return mutate(value?"POST":"DELETE",user_path()+"/PlayedItems/"+ref.id);
    }
    util::Result<std::vector<MediaItem>> queue(const Ref& series,net::Cancelled cancel){
        using R=util::Result<std::vector<MediaItem>>;
        if(!owns(series,Resource::Item)||!safe_id(series.id))return R::fail("Invalid series.");
        std::vector<MediaItem> out;std::unordered_set<std::string> seen;
        for(int page_no=0;page_no<101;++page_no){
            if(cancel&&cancel())return R::fail("Cancelled.");
            auto j=get(user_path()+"/Items",{{"ParentId",series.id},{"Recursive","true"},{"IncludeItemTypes","Episode"},{"StartIndex",std::to_string(out.size())},{"Limit",std::to_string(page_limit)},{"Fields","Overview,ParentId,ProviderIds"},{"EnableUserData","true"}},cancel);
            if(!j)return R::fail(j.error,j.http_status);
            const auto& arr=j->get("Items");int total=number(*j,"TotalRecordCount");
            if(!arr.is_array()||arr.size()>page_limit||!j->get("TotalRecordCount").is_integer()||total>child_limit||out.size()+arr.size()>size_t(total)||(arr.size()==0&&out.size()<size_t(total)))return R::fail("Incomplete Emby episode queue.");
            for(const auto& row:arr.items()){auto m=parse_item(row,scope_);if(!m||m->type!="episode"||m->grandparent_rating_key!=series.id||!seen.insert(m->rating_key).second)return R::fail("Unexpected Emby episode.");out.push_back(std::move(*m));}
            if(out.size()==size_t(total)){
                // Only known episode numbers can establish ordered neighbors.
                std::erase_if(out,[](const auto& m){return !m.episode_numbers_known;});
                std::stable_sort(out.begin(),out.end(),[](const auto& a,const auto& b){return std::tie(a.parent_index,a.index)<std::tie(b.parent_index,b.index);});
                for(size_t i=1;i<out.size();++i)if(out[i-1].parent_index==out[i].parent_index&&out[i-1].index==out[i].index)return R::fail("Ambiguous Emby episode order.");
                return R::ok(std::move(out));
            }
        }return R::fail("Emby episode queue exceeds limit.");
    }
    void enqueue(std::shared_ptr<provider::Catalog> self,util::Executor& exec,CheckIn kind,PlaybackReport r,bool retire,std::function<void()> done,std::function<void(bool)> after_report){
        {
            std::lock_guard lock(report_mutex_);
            if(kind==CheckIn::Progress&&!reports_.empty()&&reports_.back().kind==CheckIn::Progress&&reports_.back().report.play_session_id==r.play_session_id){reports_.back().report=std::move(r);return;}
            reports_.push_back({kind,std::move(r),retire,std::move(done),std::move(after_report)});
            if(report_running_)return;
            report_running_=true;
        }
        exec.submit([this,self=std::move(self)]{
            for(;;){Job job;{std::lock_guard lock(report_mutex_);if(reports_.empty()){report_running_=false;return;}job=std::move(reports_.front());reports_.pop_front();}
                auto result=report(job.kind,job.report);if(job.retire)stop_encoding(job.report.play_session_id);if(job.after_report)job.after_report(bool(result));if(job.done)job.done();
            }
        });
    }
    std::optional<plex::BifIndex> preview(const Ref& ref,const std::string& source,net::Cancelled cancelled){
        if(!owns(ref,Resource::Item)||!safe_id(ref.id)||!safe_id(source))return {};
        net::HttpRequest req;req.url=util::with_query(session_.endpoint+"/Videos/"+ref.id+"/index.bif",{{"Width","320"},{"MediaSourceId",source}});req.headers=artwork_headers();req.follow_redirects=false;req.https_only=session_.endpoint.starts_with("https://");req.timeout_ms=10000;req.max_body_bytes=plex::BifIndex::max_bytes;req.cancelled=std::move(cancelled);
        auto response=http_.send(req);return response.ok()?plex::BifIndex::parse(std::move(response.body)):std::nullopt;
    }
    void stop_encoding(const std::string& sid){
        if(!safe_id(sid))return;
        net::HttpRequest req;req.method="DELETE";req.url=util::with_query(session_.endpoint+"/Videos/ActiveEncodings",{{"DeviceId",identity_.client_id},{"PlaySessionId",sid}});req.headers=artwork_headers();req.follow_redirects=false;req.https_only=session_.endpoint.starts_with("https://");req.timeout_ms=5000;req.max_body_bytes=64*1024;http_.send(req);
    }
    util::Result<std::vector<MediaItem>> child_items(const Ref& ref,net::Cancelled cancel)override{
        std::vector<MediaItem> out;std::unordered_set<std::string> seen;
        for(int i=0;i<101;++i){if(cancel&&cancel())return util::Result<std::vector<MediaItem>>::fail("Cancelled.");auto p=page(ref,int(out.size()),page_limit,true,{},cancel);if(!p)return util::Result<std::vector<MediaItem>>::fail(p.error,p.http_status);if(p->total>child_limit)return util::Result<std::vector<MediaItem>>::fail("Emby season or series exceeds browsing limit.");for(auto& m:p->items){if(!seen.insert(m.rating_key).second)return util::Result<std::vector<MediaItem>>::fail("Emby returned repeated items.");out.push_back(std::move(m));}if(int(out.size())>=p->total){
            // Sort known season/episode numbers after collecting all pages. Keep the
            // server order for unnumbered entries and preserve specials (season 0).
            std::stable_sort(out.begin(),out.end(),[](const auto& a,const auto& b){
                if(a.type!=b.type)return a.type=="season";
                if(a.parent_index_known!=b.parent_index_known)return a.parent_index_known;
                if(a.parent_index_known&&a.parent_index!=b.parent_index)return a.parent_index<b.parent_index;
                if(a.index_known!=b.index_known)return a.index_known;
                return a.index_known&&a.index<b.index;
            });return util::Result<std::vector<MediaItem>>::ok(std::move(out));}}return util::Result<std::vector<MediaItem>>::fail("Incomplete Emby children.");
    }
    util::Result<std::vector<MediaItem>> upcoming_episodes(net::Cancelled cancel){
        using R=util::Result<std::vector<MediaItem>>;
        std::vector<MediaItem> out;std::unordered_set<std::string> seen;
        for(int page=0;page<20;++page){
            if(cancel&&cancel())return R::fail("Cancelled");
            auto j=get("/Shows/Upcoming",{{"UserId",session_.user_id},{"StartIndex",std::to_string(out.size())},{"Limit","100"},{"Fields","Overview,ProviderIds"},{"EnableUserData","false"},{"EnableTotalRecordCount","true"}},cancel);
            if(!j)return R::fail(j.error,j.http_status);
            const auto& rows=j->get("Items");if(!rows.is_array()||rows.size()>100)return R::fail("Invalid upcoming episodes");
            for(const auto& row:rows.items()){auto ep=parse_item(row,scope_);if(!ep||ep->type!="episode"||!seen.insert(ep->rating_key).second)return R::fail("Invalid upcoming episode identity");out.push_back(std::move(*ep));}
            const auto& total=j->get("TotalRecordCount");
            if(total.is_integer()&&total.as_int()>=0){if(int64_t(out.size())>total.as_int())return R::fail("Invalid upcoming count");if(int64_t(out.size())==total.as_int())return R::ok(std::move(out));if(rows.size()<100)return R::fail("Incomplete upcoming episodes");}
            else if(rows.size()<100)return R::ok(std::move(out));
        }
        return R::fail("Upcoming episodes exceed limit");
    }
    util::Result<std::vector<Hub>> home_hubs(int count)override{
        using R=util::Result<std::vector<Hub>>;
        std::vector<Hub> out;std::string error;
        for(const auto& type:{std::string("Movie"),std::string("Series")}){
            const bool movie=type=="Movie";
            const int limit=std::clamp(count,1,page_limit);
            auto latest=get(user_path()+"/Items/Latest",{{"IncludeItemTypes",movie?"Movie":"Episode"},{"Limit",std::to_string(limit)},{"GroupItems",movie?"false":"true"},{"Fields","Overview,Genres,ParentId,ProviderIds,DateCreated"},{"EnableUserData","true"},{"EnableImages","true"},{"ImageTypeLimit","1"}}, {},true);
            util::Result<std::vector<MediaItem>> items=util::Result<std::vector<MediaItem>>::fail(latest.error,latest.http_status);
            if(latest&&latest->size()<=size_t(limit)){
                std::vector<MediaItem> list;std::unordered_set<std::string> seen;bool valid=true;
                for(const auto& entry:latest->items()){
                    auto i=parse_item(entry,scope_);
                    if(!i||(movie?i->type!="movie":i->type=="movie")||!seen.insert(i->rating_key).second){valid=false;break;}
                    list.push_back(std::move(*i));
                }
                if(valid)items=util::Result<std::vector<MediaItem>>::ok(std::move(list));
                else items=util::Result<std::vector<MediaItem>>::fail("Invalid Emby latest items.");
            }else if(!latest&&(latest.http_status==404||latest.http_status==400))items=video_items(type,count,{{"SortBy","DateCreated"},{"SortOrder","Descending"}});
            if(!items){error=items.error.empty()?"Invalid Emby latest items.":items.error;continue;}
            Hub h;h.source=scope_;h.identifier=type=="Movie"?"movie.recentlyadded":"tv.recentlyadded";h.title=type=="Movie"?"Recently Added Movies":"Recently Added TV Shows";h.items=std::move(*items);out.push_back(std::move(h));
        }
        auto next=get("/Shows/NextUp",{{"UserId",session_.user_id},{"Limit",std::to_string(std::clamp(count,1,page_limit))},{"Fields","Overview,Genres,ProviderIds"}});
        if(next&&next->get("Items").is_array()&&next->get("Items").size()<=size_t(std::clamp(count,1,page_limit))){
            Hub h;h.source=scope_;h.title="Next Up";h.identifier="emby.nextup";std::unordered_set<std::string> seen;
            for(const auto& row:next->get("Items").items())if(auto m=parse_item(row,scope_);m&&m->type=="episode"&&seen.insert(m->rating_key).second)h.items.push_back(std::move(*m));
            if(!h.items.empty())out.push_back(std::move(h));
        }
        // Use the server's similar-title results for a recently watched title, not a random list.
        auto recent=video_items("Movie,Episode",1,{{"IsPlayed","true"},{"SortBy","DatePlayed"},{"SortOrder","Descending"}});
        if(recent&&!recent->empty()){
            auto seed=recent->front().ref();const auto& played=recent->front();
            if(played.type=="episode"&&safe_id(played.grandparent_rating_key))seed.id=played.grandparent_rating_key;
            auto suggested=related(seed);
            if(suggested){Hub h;h.source=scope_;h.title="Recommended for you";h.identifier="shared.recommendations";
                for(auto& m:*suggested){if(m.watched())continue;h.items.push_back(std::move(m));if(h.items.size()>=size_t(std::clamp(count,1,page_limit)))break;}
                if(!h.items.empty())out.push_back(std::move(h));}
        }
        return out.empty()&&!error.empty()?R::fail(error):R::ok(std::move(out));
    }
    util::Result<std::vector<MediaItem>> continue_watching(int count)override{
        auto items=video_items("Movie,Episode",count,{{"Filters","IsResumable"},{"SortBy","DatePlayed"},{"SortOrder","Descending"}});
        if(items){std::unordered_set<std::string> shows;std::erase_if(*items,[&](const auto& i){return i.view_offset_ms<=0||(i.type=="episode"&&!i.grandparent_rating_key.empty()&&!shows.insert(i.grandparent_rating_key).second);});}
        return items;
    }
    util::Result<std::vector<Hub>> search(const std::string& query,int limit,net::Cancelled cancel)override{
        using R=util::Result<std::vector<Hub>>;
        if(query.empty())return R::ok({});
        auto items=video_items("Movie,Series,Episode",limit,{{"SearchTerm",query}},cancel);
        if(!items)return R::fail(items.error,items.http_status);
        Hub h;h.title="Library";h.identifier="emby.search";h.source=scope_;h.items=std::move(*items);return R::ok({std::move(h)});
    }
    std::string artwork_url(const Ref& ref,const std::string& path,int width,int height)const override{
        if(!owns(ref,Resource::Item)||!safe_id(ref.id)||!path.starts_with("/Items/"))return {};
        auto end=path.find('/',7);if(end==path.npos||!safe_id(path.substr(7,end-7)))return {};auto suffix=path.substr(end);if(suffix!="/Images/Primary"&&suffix!="/Images/Backdrop/0"){
            constexpr std::string_view prefix="/Images/Chapter/";
            if(!suffix.starts_with(prefix)||path.substr(7,end-7)!=ref.id||!plex::numeric_path_component(std::string_view(suffix).substr(prefix.size())))return {};
        }
        return util::with_query(session_.endpoint+path,{{"MaxWidth",std::to_string(std::clamp(width,1,1920))},{"MaxHeight",std::to_string(std::clamp(height,1,1080))}});
    }
};
}
util::Result<DirectPlayback> prepare_direct(provider::Catalog& catalog,const provider::Ref& ref,bool resume,net::Cancelled cancelled){
    auto* emby=dynamic_cast<EmbyCatalog*>(&catalog);
    if(!emby||!catalog.owns(ref,provider::Resource::Item))return util::Result<DirectPlayback>::fail("Invalid Emby playback connection.");
    PlaybackOptions opt;opt.transcode=false;return emby->prepare_playback(ref,resume,opt,std::move(cancelled));
}
util::Result<RoomFiles> room_files(provider::Catalog& catalog,const provider::Ref& ref,net::Cancelled cancelled){
    auto* emby=dynamic_cast<EmbyCatalog*>(&catalog);
    if(!emby||!catalog.owns(ref,provider::Resource::Item))return util::Result<RoomFiles>::fail("Invalid Emby room item.");
    return emby->room_files(ref,std::move(cancelled));
}
util::Result<DirectPlayback> prepare_playback(provider::Catalog& catalog,const provider::Ref& ref,bool resume,const PlaybackOptions& opt,net::Cancelled cancelled){
    auto* emby=dynamic_cast<EmbyCatalog*>(&catalog);
    if(!emby||!catalog.owns(ref,provider::Resource::Item))return util::Result<DirectPlayback>::fail("Invalid Emby playback connection.");
    return emby->prepare_playback(ref,resume,opt,std::move(cancelled));
}
util::Result<std::vector<RemoteSubtitle>> search_subtitles(provider::Catalog& c,const provider::Ref& ref,const std::string& source,const std::string& lang,net::Cancelled cancel){if(auto* e=dynamic_cast<EmbyCatalog*>(&c))return e->remote_subtitles(ref,source,lang,std::move(cancel));return util::Result<std::vector<RemoteSubtitle>>::fail("Not an Emby connection.");}
util::Result<int> download_subtitle(provider::Catalog& c,const provider::Ref& ref,const std::string& source,const std::string& id,net::Cancelled cancel){if(auto* e=dynamic_cast<EmbyCatalog*>(&c))return e->remote_download(ref,source,id,std::move(cancel));return util::Result<int>::fail("Not an Emby connection.");}
void stop_encoding(provider::Catalog& catalog,const std::string& sid){if(auto* e=dynamic_cast<EmbyCatalog*>(&catalog))e->stop_encoding(sid);}
void queue_checkin(std::shared_ptr<provider::Catalog> c,util::Executor& exec,CheckIn k,PlaybackReport r,bool retire,std::function<void()> done,std::function<void(bool)> after_report){if(auto* e=dynamic_cast<EmbyCatalog*>(c.get()))e->enqueue(std::move(c),exec,k,std::move(r),retire,std::move(done),std::move(after_report));else if(done)done();}
std::optional<plex::BifIndex> preview_index(provider::Catalog& c,const provider::Ref& ref,const std::string& source,net::Cancelled cancel){if(auto* e=dynamic_cast<EmbyCatalog*>(&c))return e->preview(ref,source,std::move(cancel));return {};}
util::Result<bool> report_playback(provider::Catalog& c,CheckIn k,const PlaybackReport& r){if(auto* e=dynamic_cast<EmbyCatalog*>(&c))return e->report(k,r);return util::Result<bool>::fail("Not an Emby connection.");}
util::Result<bool> edit_playlist(provider::Catalog& c,const provider::playlist::Edit& e,net::Cancelled cancel){if(auto* p=dynamic_cast<EmbyCatalog*>(&c))return p->edit_playlist(e,std::move(cancel));return util::Result<bool>::fail("Not an Emby connection.");}
util::Result<std::vector<provider::MediaItem>> browse(provider::Catalog& c,Browse mode,const std::string& id,net::Cancelled cancel){if(auto* e=dynamic_cast<EmbyCatalog*>(&c))return e->browse_items(mode,id,std::move(cancel));return util::Result<std::vector<provider::MediaItem>>::fail("Not an Emby connection.");}
util::Result<std::vector<provider::MediaItem>> upcoming(provider::Catalog& c,net::Cancelled cancel){if(auto* e=dynamic_cast<EmbyCatalog*>(&c))return e->upcoming_episodes(std::move(cancel));return util::Result<std::vector<provider::MediaItem>>::fail("Not an Emby connection.");}
std::string remote_socket_url(provider::Catalog& c){if(auto* e=dynamic_cast<EmbyCatalog*>(&c))return e->remote_url();return {};}
bool register_remote(provider::Catalog& c){if(auto* e=dynamic_cast<EmbyCatalog*>(&c))return e->register_remote();return false;}
std::optional<int64_t> command_integer(const util::Json& v){
    if(v.is_integer())return v.as_int();
    if(!v.is_string()||v.as_string().empty()||v.as_string().size()>20)return {};
    int64_t n=0;const auto& s=v.as_string();auto [end,ec]=std::from_chars(s.data(),s.data()+s.size(),n);
    if(ec!=std::errc{}||end!=s.data()+s.size())return {};
    return n;
}
std::vector<provider::Ref> cinema_prefix(provider::Catalog& c,const provider::Ref& ref,bool resume,int trailers,bool prerolls,net::Cancelled cancel){if(auto* e=dynamic_cast<EmbyCatalog*>(&c))return e->cinema(ref,resume,trailers,prerolls,std::move(cancel));return {};}
util::Result<std::vector<provider::MediaItem>> similar(provider::Catalog& c,const provider::Ref& ref){if(auto* e=dynamic_cast<EmbyCatalog*>(&c))return e->related(ref);return util::Result<std::vector<provider::MediaItem>>::fail("Not an Emby connection.");}
util::Result<std::vector<std::pair<std::string,std::string>>> filter_choices(provider::Catalog& c,const provider::Ref& ref,const std::string& field){if(auto* e=dynamic_cast<EmbyCatalog*>(&c))return e->choices(ref,field);return util::Result<std::vector<std::pair<std::string,std::string>>>::fail("Not an Emby connection.");}
util::Result<bool> favorite(provider::Catalog& c,const provider::Ref& ref,bool value){if(auto* e=dynamic_cast<EmbyCatalog*>(&c))return e->preference(ref,"favorite",value);return util::Result<bool>::fail("Not an Emby connection.");}
util::Result<bool> hide_resume(provider::Catalog& c,const provider::Ref& ref){if(auto* e=dynamic_cast<EmbyCatalog*>(&c))return e->preference(ref,"hide",1);return util::Result<bool>::fail("Not an Emby connection.");}
util::Result<bool> rate(provider::Catalog& c,const provider::Ref& ref,int value){if(auto* e=dynamic_cast<EmbyCatalog*>(&c))return e->preference(ref,"rate",value);return util::Result<bool>::fail("Not an Emby connection.");}
util::Result<bool> set_resume(provider::Catalog& c,const provider::MediaItem& i,int64_t p){if(auto* e=dynamic_cast<EmbyCatalog*>(&c))return e->resume_state(i,p);return util::Result<bool>::fail("Not an Emby connection.");}
util::Result<bool> set_watched(provider::Catalog& c,const provider::Ref& ref,bool b){if(auto* e=dynamic_cast<EmbyCatalog*>(&c))return e->user_state(ref,b);return util::Result<bool>::fail("Not an Emby connection.");}
util::Result<std::vector<provider::MediaItem>> episode_queue(provider::Catalog& c,const provider::Ref& ref,net::Cancelled cancel){if(auto* e=dynamic_cast<EmbyCatalog*>(&c))return e->queue(ref,std::move(cancel));return util::Result<std::vector<provider::MediaItem>>::fail("Not an Emby connection.");}

util::Result<std::vector<plex::Channel>> live_channels(provider::Catalog& c){if(auto* e=dynamic_cast<EmbyCatalog*>(&c))return e->tv_channels();return util::Result<std::vector<plex::Channel>>::fail("Not an Emby connection.");}
util::Result<std::vector<plex::Program>> live_programs(provider::Catalog& c,int64_t from,int64_t to){if(auto* e=dynamic_cast<EmbyCatalog*>(&c))return e->tv_programs(from,to);return util::Result<std::vector<plex::Program>>::fail("Not an Emby connection.");}
util::Result<plex::TuneResult> live_tune(provider::Catalog& c,const std::string& channel){if(auto* e=dynamic_cast<EmbyCatalog*>(&c))return e->tv_tune(channel);return util::Result<plex::TuneResult>::fail("Not an Emby connection.");}
util::Result<plex::PlexServer::PlaybackDecision> live_stream(provider::Catalog& c,const plex::TuneResult& t,int kbps,const std::string& resolution,bool native,std::optional<int> offset){if(auto* e=dynamic_cast<EmbyCatalog*>(&c))return e->tv_stream(t,kbps,resolution,native,offset);return util::Result<plex::PlexServer::PlaybackDecision>::fail("Not an Emby connection.");}
util::Result<plex::PlexServer::TimelineReply> live_checkin(provider::Catalog& c,const plex::TuneResult& t,const std::string& state,int64_t pos){if(auto* e=dynamic_cast<EmbyCatalog*>(&c))return e->tv_checkin(t,state,pos);return util::Result<plex::PlexServer::TimelineReply>::fail("Not an Emby connection.");}
util::Result<std::vector<plex::Grab>> live_timers(provider::Catalog& c){if(auto* e=dynamic_cast<EmbyCatalog*>(&c))return e->tv_timers();return util::Result<std::vector<plex::Grab>>::fail("Not an Emby connection.");}
util::Result<std::vector<plex::RecordingRule>> live_series_timers(provider::Catalog& c){if(auto* e=dynamic_cast<EmbyCatalog*>(&c))return e->tv_series_timers();return util::Result<std::vector<plex::RecordingRule>>::fail("Not an Emby connection.");}
util::Result<std::vector<plex::MediaItem>> live_recordings(provider::Catalog& c){if(auto* e=dynamic_cast<EmbyCatalog*>(&c))return e->tv_recordings();return util::Result<std::vector<plex::MediaItem>>::fail("Not an Emby connection.");}
util::Result<std::vector<plex::RuleTemplate>> live_recording_templates(provider::Catalog& c,const std::string& program){if(auto* e=dynamic_cast<EmbyCatalog*>(&c))return e->tv_templates(program);return util::Result<std::vector<plex::RuleTemplate>>::fail("Not an Emby connection.");}
util::Result<bool> live_create_timer(provider::Catalog& c,const plex::RuleTemplate& t){if(auto* e=dynamic_cast<EmbyCatalog*>(&c))return e->tv_create(t);return util::Result<bool>::fail("Not an Emby connection.");}
util::Result<plex::RecordingRule> live_series_timer(provider::Catalog& c,const std::string& id){if(auto* e=dynamic_cast<EmbyCatalog*>(&c))return e->tv_series(id);return util::Result<plex::RecordingRule>::fail("Not an Emby connection.");}
util::Result<bool> live_edit_series(provider::Catalog& c,const std::string& id,const std::vector<std::pair<std::string,std::string>>& prefs){if(auto* e=dynamic_cast<EmbyCatalog*>(&c))return e->tv_edit(id,prefs);return util::Result<bool>::fail("Not an Emby connection.");}
util::Result<bool> live_delete_timer(provider::Catalog& c,const std::string& id,bool series){if(auto* e=dynamic_cast<EmbyCatalog*>(&c))return e->tv_delete(id,series);return util::Result<bool>::fail("Not an Emby connection.");}

std::shared_ptr<provider::Catalog> connection(net::IHttpClient& http,const plex::ClientIdentity& id,const Session& s){return s.valid()?std::make_shared<EmbyCatalog>(http,id,s):nullptr;}
}
