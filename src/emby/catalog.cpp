#include "emby/auth.h"
#include "util/strutil.h"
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
    auto type=text(j,"Type");if(type=="Movie")m.type="movie";else if(type=="Series")m.type="show";else if(type=="Season")m.type="season";else if(type=="Episode")m.type="episode";else return {};
    auto server=text(j,"ServerId");if(!server.empty()&&server!=scope.server)return {};
    for(const auto& [key,prefix]:std::vector<std::pair<std::string,std::string>>{{"Imdb","imdb://"},{"Tmdb","tmdb://"},{"Tvdb","tvdb://"}}){
        auto id=util::lowercase_trimmed(j.get("ProviderIds").get(key).as_string());if(id.empty())for(const auto& field:j.get("ProviderIds").keys())if(util::lowercase_trimmed(field)==util::lowercase_trimmed(key)){id=util::lowercase_trimmed(j.get("ProviderIds").get(field).as_string());break;}
        if(!id.empty()&&id.size()<=64&&id.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789")==std::string::npos)m.guids.push_back(prefix+id);
    }
    m.added_at=created_at(text(j,"DateCreated"));m.title=text(j,"Name");m.summary=text(j,"Overview");m.content_rating=text(j,"OfficialRating");m.year=number(j,"ProductionYear");m.index=number(j,"IndexNumber");m.parent_index=number(j,"ParentIndexNumber");m.index_known=j.get("IndexNumber").is_integer();m.parent_index_known=j.get("ParentIndexNumber").is_integer();m.episode_numbers_known=m.index_known&&m.parent_index_known;
    m.parent_rating_key=text(j,"SeasonId");if(m.parent_rating_key.empty())m.parent_rating_key=text(j,"ParentId");m.parent_title=text(j,"SeasonName");m.grandparent_rating_key=text(j,"SeriesId");m.grandparent_title=text(j,"SeriesName");m.duration_ms=ticks(j,"RunTimeTicks");
    const auto& u=j.get("UserData");m.last_viewed_at=created_at(text(u,"LastPlayedDate"));m.view_offset_ms=ticks(u,"PlaybackPositionTicks");if(m.duration_ms)m.view_offset_ms=std::min(m.view_offset_ms,m.duration_ms);m.view_count=u.get("Played").as_bool()?std::max(1,number(u,"PlayCount")):0;m.watchlist_known=u.get("IsFavorite").is_bool();m.watchlisted=u.get("IsFavorite").as_bool();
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
            const auto range=util::lowercase_trimmed(text(stream,"VideoRangeType"));
            if(range.starts_with("dovi")||range=="dolby vision"||stream.get("DvProfile").as_int()>0)item.hdr="Dolby Vision";
            else if(range=="hdr10plus"||range=="hdr10+")item.hdr="HDR10+";
            else if(range=="hdr10")item.hdr="HDR10";
            else if(range=="hlg")item.hdr="HLG";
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
        std::optional<int64_t> pending;
        for(const auto& [type,at]:points){
            if(type==start)pending=at;
            else if(type==end&&pending){if(at>*pending)out.push_back({kind,*pending,at,kind==Kind::Credits&&at==duration});pending.reset();}
        }
        if(kind==Kind::Credits&&pending&&*pending<duration)out.push_back({kind,*pending,duration,true});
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
    struct Job {CheckIn kind;PlaybackReport report;bool retire;std::function<void()> done;};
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
        std::string sort="SortName",order="Ascending";
        for(const auto& [key,v]:filters){if(key=="sort"&&v=="titleSort:desc")order="Descending";else if(key=="sort"&&v=="addedAt:desc"){sort="DateCreated";order="Descending";}else if(key=="sort"&&v=="year:desc"){sort="ProductionYear,SortName";order="Descending";}else if(key=="unwatched"&&(v=="1"||v=="0"))q.emplace_back("IsPlayed",v=="1"?"false":"true");else if(key=="inProgress"&&v=="1")q.emplace_back("Filters","IsResumable");else return util::Result<Page>::fail("Unsupported Emby filter.");}
        q.emplace_back("SortBy",sort);q.emplace_back("SortOrder",order);
        auto j=get(user_path()+"/Items",q,cancel);if(!j)return util::Result<Page>::fail(j.error,j.http_status);
        const auto& arr=j->get("Items");if(!arr.is_array()||arr.size()>size_t(size)||!j->get("TotalRecordCount").is_integer())return util::Result<Page>::fail("Invalid Emby page.");
        Page out;out.total=number(*j,"TotalRecordCount");std::unordered_set<std::string> seen;
        for(const auto& entry:arr.items()){auto m=parse_item(entry,scope_);if(!m||!(children?(m->type=="season"||m->type=="episode"):(m->type=="movie"||m->type=="show"))||!seen.insert(m->rating_key).second)return util::Result<Page>::fail("Unexpected Emby library item.");out.items.push_back(std::move(*m));}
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
    EmbyCatalog(net::IHttpClient& http,const plex::ClientIdentity& id,const Session& s):http_(http),identity_(id),session_(s),scope_(s.scope()){}
    const Scope& scope()const override{return scope_;} Capabilities capabilities()const override{return flag(Capability::WatchTogether);} const std::string& name()const override{return session_.server_name;}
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
        for(const auto& l:arr.items()){auto type=text(l,"CollectionType"),id=text(l,"Id"),name=text(l,"Name"),server=text(l,"ServerId");if(!server.empty()&&server!=scope_.server)continue;if(!safe_id(id)||name.empty()||!seen.insert(id).second)continue;if(type=="movies"||type=="tvshows"||type=="mixed"||type.empty())out.push_back({id,name,type=="movies"?"movie":type=="tvshows"?"show":"mixed",scope_});}return util::Result<std::vector<Library>>::ok(std::move(out));
    }
    util::Result<Page> library_page(const Ref& ref,int start,int size,const util::Params& filters)override{return page(ref,start,size,false,filters);}
    std::optional<Page> cached_page(const Ref&,int,const util::Params&)const override{return {};}
    util::Result<MediaItem> item(const Ref& ref,net::Cancelled cancel)override{
        if(!owns(ref,Resource::Item)||!safe_id(ref.id))return util::Result<MediaItem>::fail("Invalid Emby item request.");
        auto j=get(user_path()+"/Items/"+ref.id,{{"Fields","Chapters,MediaSources,MediaStreams,ProviderIds"}},cancel);if(!j)return util::Result<MediaItem>::fail(j.error,j.http_status);auto m=parse_item(*j,scope_);if(!m||m->rating_key!=ref.id)return util::Result<MediaItem>::fail("Emby item identity mismatch.");m->chapters=chapters(j->get("Chapters"),m->duration_ms,m->rating_key,true);if(m->playable()){describe_source(*m,*j);describe_versions(*m,*j);}m->markers=playback_markers(j->get("Chapters"),m->duration_ms);return util::Result<MediaItem>::ok(std::move(*m));
    }
    util::Result<RoomFiles> room_files(const Ref& ref,net::Cancelled cancel){
        using R=util::Result<RoomFiles>;
        auto metadata=item(ref,cancel);
        if(!metadata)return R::fail(metadata.error,metadata.http_status);
        if(metadata->type!="movie"&&metadata->type!="episode")return R::fail("Not an Emby movie or episode.");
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
        if(metadata->type!="movie"&&metadata->type!="episode")return R::fail("This Emby item is not a video.");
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
        if(opt.room||!opt.media_source_id.empty()){std::unordered_set<std::string> ids;for(const auto& media:sources.items())if(local_source(media,ref)&&!ids.insert(text(media,"Id")).second)return R::fail("Ambiguous Emby source identity.");}
        for(const auto& media:sources.items()){
            auto id=text(media,"Id");
            if(!local_source(media,ref)||(!opt.media_source_id.empty()&&id!=opt.media_source_id))continue;
            DirectPlayback out;out.additional_parts=*parts;out.item=*metadata;out.media_source_id=id;out.play_session_id=sid;out.size_bytes=file_size(media);
            describe_media(out.item,&media,media.get("MediaStreams"));
            auto duration=ticks(media,"RunTimeTicks");if(!duration&&(!opt.room||sources.size()==1))duration=out.item.duration_ms;
            if(opt.room&&(duration<=0||duration>604800000))continue;
            auto start=opt.position_ms>=0?opt.position_ms:resume?out.item.view_offset_ms:0;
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
                if(!lang.empty())for(const auto& t:out.tracks)if(t.type==type&&t.language==lang)return t.index;
                const auto& def=media.get(key);if(def.is_integer()&&def.as_int()>=0&&def.as_int()<65536&&find_track(int(def.as_int()),type))return int(def.as_int());
                for(const auto& t:out.tracks)if(t.type==type)return t.index;
                return -1;
            };
            out.audio_index=opt.audio_index>=0?opt.audio_index:automatic("audio",opt.audio_lang,"DefaultAudioStreamIndex");
            out.subtitle_index=opt.subtitle_index>=0?opt.subtitle_index:(opt.subtitle_index==-2||!opt.subtitles_on)?-2:automatic("sub",opt.subtitle_lang,"DefaultSubtitleStreamIndex");
            if(opt.subtitle_index==-1&&!opt.subtitles_on&&opt.forced_subtitles&&!opt.room&&!opt.subtitle_lang.empty()){
                for(const auto& t:out.tracks)if(t.type=="sub"&&t.forced&&!t.external&&t.language==opt.subtitle_lang&&webzy::native_text_codec(t.codec)){out.subtitle_index=t.index;break;}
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
    void enqueue(std::shared_ptr<provider::Catalog> self,util::Executor& exec,CheckIn kind,PlaybackReport r,bool retire,std::function<void()> done){
        {
            std::lock_guard lock(report_mutex_);
            if(kind==CheckIn::Progress&&!reports_.empty()&&reports_.back().kind==CheckIn::Progress&&reports_.back().report.play_session_id==r.play_session_id){reports_.back().report=std::move(r);return;}
            reports_.push_back({kind,std::move(r),retire,std::move(done)});
            if(report_running_)return;
            report_running_=true;
        }
        exec.submit([this,self=std::move(self)]{
            for(;;){Job job;{std::lock_guard lock(report_mutex_);if(reports_.empty()){report_running_=false;return;}job=std::move(reports_.front());reports_.pop_front();}
                report(job.kind,job.report);if(job.retire)stop_encoding(job.report.play_session_id);if(job.done)job.done();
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
void queue_checkin(std::shared_ptr<provider::Catalog> c,util::Executor& exec,CheckIn k,PlaybackReport r,bool retire,std::function<void()> done){if(auto* e=dynamic_cast<EmbyCatalog*>(c.get()))e->enqueue(std::move(c),exec,k,std::move(r),retire,std::move(done));else if(done)done();}
std::optional<plex::BifIndex> preview_index(provider::Catalog& c,const provider::Ref& ref,const std::string& source,net::Cancelled cancel){if(auto* e=dynamic_cast<EmbyCatalog*>(&c))return e->preview(ref,source,std::move(cancel));return {};}
util::Result<bool> report_playback(provider::Catalog& c,CheckIn k,const PlaybackReport& r){if(auto* e=dynamic_cast<EmbyCatalog*>(&c))return e->report(k,r);return util::Result<bool>::fail("Not an Emby connection.");}
util::Result<bool> set_watched(provider::Catalog& c,const provider::Ref& ref,bool b){if(auto* e=dynamic_cast<EmbyCatalog*>(&c))return e->user_state(ref,b);return util::Result<bool>::fail("Not an Emby connection.");}
util::Result<std::vector<provider::MediaItem>> episode_queue(provider::Catalog& c,const provider::Ref& ref,net::Cancelled cancel){if(auto* e=dynamic_cast<EmbyCatalog*>(&c))return e->queue(ref,std::move(cancel));return util::Result<std::vector<provider::MediaItem>>::fail("Not an Emby connection.");}

std::shared_ptr<provider::Catalog> connection(net::IHttpClient& http,const plex::ClientIdentity& id,const Session& s){return s.valid()?std::make_shared<EmbyCatalog>(http,id,s):nullptr;}
}
