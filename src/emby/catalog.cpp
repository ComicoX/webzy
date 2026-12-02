#include "emby/auth.h"
#include "util/strutil.h"
#include <algorithm>
#include <unordered_set>
#include <limits>
#include <ctime>
#include <random>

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
    if(value.size()<20||value.back()!='Z')return 0;
    std::tm tm{};char* end=strptime(value.c_str(),"%Y-%m-%dT%H:%M:%S",&tm);
    if(!end||(*end!='Z'&&*end!='.'))return 0;
    if(*end=='.'){++end;while(*end>='0'&&*end<='9')++end;if(*end!='Z')return 0;}
    if(end[1])return 0;
    return std::max<int64_t>(0,timegm(&tm));
}
std::optional<MediaItem> parse_item(const util::Json& j,const Scope& scope){
    MediaItem m;m.source=scope;m.rating_key=text(j,"Id");if(!safe_id(m.rating_key))return {};
    auto type=text(j,"Type");if(type=="Movie")m.type="movie";else if(type=="Series")m.type="show";else if(type=="Season")m.type="season";else if(type=="Episode")m.type="episode";else return {};
    auto server=text(j,"ServerId");if(!server.empty()&&server!=scope.server)return {};
    for(const auto& [key,prefix]:std::vector<std::pair<std::string,std::string>>{{"Imdb","imdb://"},{"Tmdb","tmdb://"},{"Tvdb","tvdb://"}}){
        auto id=util::lowercase_trimmed(j.get("ProviderIds").get(key).as_string());if(id.empty())for(const auto& field:j.get("ProviderIds").keys())if(util::lowercase_trimmed(field)==util::lowercase_trimmed(key)){id=util::lowercase_trimmed(j.get("ProviderIds").get(field).as_string());break;}
        if(!id.empty()&&id.size()<=64&&id.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789")==std::string::npos)m.guids.push_back(prefix+id);
    }
    m.added_at=created_at(text(j,"DateCreated"));m.title=text(j,"Name");m.summary=text(j,"Overview");m.content_rating=text(j,"OfficialRating");m.year=number(j,"ProductionYear");m.index=number(j,"IndexNumber");m.parent_index=number(j,"ParentIndexNumber");m.index_known=j.get("IndexNumber").is_integer();m.parent_index_known=j.get("ParentIndexNumber").is_integer();m.episode_numbers_known=m.index_known&&m.parent_index_known;
    m.parent_rating_key=text(j,"SeasonId");if(m.parent_rating_key.empty())m.parent_rating_key=text(j,"ParentId");m.parent_title=text(j,"SeasonName");m.grandparent_rating_key=text(j,"SeriesId");m.grandparent_title=text(j,"SeriesName");m.duration_ms=ticks(j,"RunTimeTicks");
    const auto& u=j.get("UserData");m.last_viewed_at=created_at(text(u,"LastPlayedDate"));m.view_offset_ms=ticks(u,"PlaybackPositionTicks");if(m.duration_ms)m.view_offset_ms=std::min(m.view_offset_ms,m.duration_ms);m.view_count=u.get("Played").as_bool()?std::max(1,number(u,"PlayCount")):0;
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
        if(m.people.size()>=64)break;auto id=text(p,"Id"),name=text(p,"Name");if(name.empty())continue;
        auto role=text(p,"Role");if(role.empty())role=text(p,"Type");m.people.push_back({id,name,role,text(p,"PrimaryImageTag").empty()?std::string{}:image(id,"Primary"),{},scope});
    }
    return m;
}
class EmbyCatalog final: public Catalog {
    net::IHttpClient& http_; plex::ClientIdentity identity_;Session session_;Scope scope_;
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
        if(int64_t(start)+int(out.items.size())>out.total||(out.items.empty()&&start<out.total))return util::Result<Page>::fail("Incomplete Emby page.");return util::Result<Page>::ok(std::move(out));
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
    const Scope& scope()const override{return scope_;} Capabilities capabilities()const override{return 0;} const std::string& name()const override{return session_.server_name;}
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
        if(!owns(ref,Resource::Item)||!safe_id(ref.id))return util::Result<MediaItem>::fail("Invalid Emby item request.");auto j=get(user_path()+"/Items/"+ref.id,{},cancel);if(!j)return util::Result<MediaItem>::fail(j.error,j.http_status);auto m=parse_item(*j,scope_);if(!m||m->rating_key!=ref.id)return util::Result<MediaItem>::fail("Emby item identity mismatch.");return util::Result<MediaItem>::ok(std::move(*m));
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
        std::optional<DirectPlayback> fallback;
        for(const auto& media:sources.items()){
            auto id=text(media,"Id");auto protocol=text(media,"Protocol");auto container=util::lowercase_trimmed(text(media,"Container"));
            if(!safe_id(id)||(!opt.media_source_id.empty()&&id!=opt.media_source_id)||(!protocol.empty()&&protocol!="File")||media.get("IsRemote").as_bool()||media.get("RequiresOpening").as_bool()||media.get("RequiresClosing").as_bool()||media.get("IsInfiniteStream").as_bool()||media.get("RequiredHttpHeaders").size())continue;
            const auto source_item=text(media,"ItemId"),source_server=text(media,"ServerId");
            if((!source_item.empty()&&source_item!=ref.id)||(!source_server.empty()&&source_server!=scope_.server))continue;
            DirectPlayback out;out.item=*metadata;out.media_source_id=id;out.play_session_id=sid;
            auto duration=ticks(media,"RunTimeTicks");if(!duration)duration=out.item.duration_ms;
            auto start=opt.position_ms>=0?opt.position_ms:resume?out.item.view_offset_ms:0;
            if(duration>0&&start>=duration)start=opt.position_ms>=0?std::max<int64_t>(0,duration-1):0;
            if(start>604800000)continue;
            out.duration_ms=duration;
            std::unordered_set<int> indexes;bool invalid=false;
            for(const auto& stream:media.get("MediaStreams").items()){
                auto type=text(stream,"Type");if(type!="Audio"&&type!="Subtitle")continue;
                const auto& idx=stream.get("Index");if(!idx.is_integer()||idx.as_int()<0||idx.as_int()>=65536||!indexes.insert(int(idx.as_int())).second){invalid=true;break;}
                if(out.tracks.size()>=98){invalid=true;break;}
                PlaybackTrack t;t.index=int(idx.as_int());t.type=type=="Audio"?"audio":"sub";t.codec=util::lowercase_trimmed(text(stream,"Codec"));t.language=util::lowercase_trimmed(text(stream,"Language"));t.external=stream.get("IsExternal").as_bool();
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
            const auto* audio=find_track(out.audio_index,"audio");const auto* sub=find_track(out.subtitle_index,"sub");
            if((opt.audio_index>=0&&!audio)||(opt.subtitle_index>=0&&!sub))continue;
            if(out.subtitle_index<0)out.subtitle_index=-2;
            const bool burn=sub&&(sub->external||(opt.native&&!webzy::native_text_codec(sub->codec)));
            const bool file_container=container=="mkv"||container=="mp4"||container=="mov"||container=="m4v"||container=="webm"||container=="ts"||container=="mpegts"||container=="m2ts"||container=="avi"||container=="asf"||container=="wmv"||container=="mpeg"||container=="mpg";
            util::Params q{{"MediaSourceId",id},{"PlaySessionId",sid},{"DeviceId",identity_.client_id},{"api_key",session_.token}};
            const bool copy_allowed=media.get("SupportsDirectStream").as_bool();
            // Legacy servers may omit DirectPlay but advertise a file stream.
            // An explicit false, however, requires a different delivery route.
            const bool original_allowed=media.get("SupportsDirectPlay").as_bool(copy_allowed);
            const bool direct=opt.direct_play&&!opt.force_hls&&!opt.force_encode&&!opt.quality_kbps&&!burn&&(!audio||!audio->external)&&file_container&&original_allowed;
            if(direct){
                q.emplace_back("Static","true");out.source={util::with_query(session_.endpoint+"/Videos/"+ref.id+"/stream",q),start,duration};
                out.source.preferred_audio_index=out.audio_index;out.source.preferred_subtitle_index=out.subtitle_index;
                return R::ok(std::move(out));
            }
            const bool encode_allowed=media.get("SupportsTranscoding").as_bool();
            const bool can_copy=opt.direct_stream&&copy_allowed&&!opt.quality_kbps&&!sub&&!opt.force_encode;
            if(!opt.transcode||!opt.hls||(!encode_allowed&&!can_copy))continue;
            // HLS uses a conservative MPEG-TS H.264/AAC target. At Original allow
            // compatible stream copy if Direct Stream is permitted; a bitrate cap
            // or explicit burn-in requires encoding. The server decides actual copy.
            out.remux_requested=can_copy;
            const int audio_bitrate=opt.downmix?192000:384000;
            const int video_bitrate=opt.quality_kbps?std::max(100000,opt.quality_kbps*1000-audio_bitrate):40000000;
            q.insert(q.end(),{{"Static","false"},{"Container","ts"},{"VideoCodec","h264"},{"AudioCodec","aac"},{"AudioBitRate",std::to_string(audio_bitrate)},{"VideoBitRate",std::to_string(video_bitrate)},{"MaxAudioChannels",opt.downmix?"2":"8"},{"EnableAutoStreamCopy",out.remux_requested?"true":"false"},{"StartTimeTicks",std::to_string(start*10000)},{"CopyTimestamps","false"},{"SegmentContainer","ts"}});
            if(opt.max_width>0)q.emplace_back("MaxWidth",std::to_string(opt.max_width));
            if(opt.max_height>0)q.emplace_back("MaxHeight",std::to_string(opt.max_height));
            if(audio)q.emplace_back("AudioStreamIndex",std::to_string(audio->index));
            if(sub){q.emplace_back("SubtitleStreamIndex",std::to_string(sub->index));q.emplace_back("SubtitleMethod","Encode");}
            else q.emplace_back("SubtitleStreamIndex","-1");
            out.offset_ms=start;out.source={util::with_query(session_.endpoint+"/Videos/"+ref.id+"/master.m3u8",q),0,std::max<int64_t>(0,duration-start),true};out.source.preferred_subtitle_index=-2;
            if(!fallback)fallback=std::move(out);
        }
        if(fallback)return R::ok(std::move(*fallback));
        return R::fail(opt.transcode?"No compatible Emby stream for the selected quality or tracks.":"No compatible original Emby file. Server transcoding is disabled.");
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
        if(!owns(ref,Resource::Item)||!safe_id(ref.id)||!path.starts_with("/Items/"))return {};auto end=path.find('/',7);if(end==path.npos||!safe_id(path.substr(7,end-7)))return {};auto suffix=path.substr(end);if(suffix!="/Images/Primary"&&suffix!="/Images/Backdrop/0")return {};
        return util::with_query(session_.endpoint+path,{{"MaxWidth",std::to_string(std::clamp(width,1,1920))},{"MaxHeight",std::to_string(std::clamp(height,1,1080))}});
    }
};
}
util::Result<DirectPlayback> prepare_direct(provider::Catalog& catalog,const provider::Ref& ref,bool resume,net::Cancelled cancelled){
    auto* emby=dynamic_cast<EmbyCatalog*>(&catalog);
    if(!emby||!catalog.owns(ref,provider::Resource::Item))return util::Result<DirectPlayback>::fail("Invalid Emby playback connection.");
    PlaybackOptions opt;opt.transcode=false;return emby->prepare_playback(ref,resume,opt,std::move(cancelled));
}
util::Result<DirectPlayback> prepare_playback(provider::Catalog& catalog,const provider::Ref& ref,bool resume,const PlaybackOptions& opt,net::Cancelled cancelled){
    auto* emby=dynamic_cast<EmbyCatalog*>(&catalog);
    if(!emby||!catalog.owns(ref,provider::Resource::Item))return util::Result<DirectPlayback>::fail("Invalid Emby playback connection.");
    return emby->prepare_playback(ref,resume,opt,std::move(cancelled));
}
void stop_encoding(provider::Catalog& catalog,const std::string& sid){if(auto* e=dynamic_cast<EmbyCatalog*>(&catalog))e->stop_encoding(sid);}
std::shared_ptr<provider::Catalog> connection(net::IHttpClient& http,const plex::ClientIdentity& id,const Session& s){return s.valid()?std::make_shared<EmbyCatalog>(http,id,s):nullptr;}
}
