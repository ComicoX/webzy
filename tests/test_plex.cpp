#include "preview_fixture.h"
#include "check.h"
#include "fake_http.h"
#include "fixtures.h"
#include "plex/parse.h"
#include "plex/media_versions.h"
#include "plex/resume_selection.h"
#include "media/pcm_gain.h"
#include "ui/plex_link_qr.h"
#include "app/settings.h"
#include "app/quality_display.h"
#include "app/update.h"
#include "app/storage.h"
#include "plex/plex_server.h"
#include "plex/plex_tv.h"
#include "plex/connectivity.h"
#include "app/auth_state.h"
#include "net/plex_direct_resolve.h"

void run_plex_tests() {
    plex::ClientIdentity id;
    id.client_id = "test-client";
    CHECK(plex::flex_int(util::Json::string("9223372036854775808"),-1)==-1&&plex::flex_int(util::Json::string("-9223372036854775809"),-1)==-1,"overflowing Plex integer strings use fallback");
    CHECK(plex::flex_int(util::Json::string(std::string("42\0junk",7)),-1)==-1&&plex::flex_int(util::Json::string("9223372036854775807"),-1)==INT64_MAX,"Plex integer strings require full valid range");
    const auto invalid_rating=plex::parse_item(*util::parse_json(R"({"rating":"nan","audienceRating":"1e300","userRating":"inf"})"));
    CHECK(invalid_rating.rating<0&&invalid_rating.audience_rating<0&&invalid_rating.user_rating<0,"invalid ratings cannot reach UI numeric conversions");
    const auto valid_rating=plex::parse_item(*util::parse_json(R"({"rating":"8.5","audienceRating":0,"userRating":10})"));
    CHECK(valid_rating.rating==8.5&&valid_rating.audience_rating==0&&valid_rating.user_rating==10,"valid rating bounds and decimal scores retained");
    {
        FakeHttp http;plex::PlexServer srv(http,id,"https://server","profile-token");
        auto item=plex::parse_item(*util::parse_json(R"({"type":"movie","ratingKey":"9","duration":100000,"Chapter":[{"startTimeOffset":30000,"tag":"Arrival"},{"startTimeOffset":0},{"startTimeOffset":30000},{"startTimeOffset":-1},{"startTimeOffset":100000}],"Media":[{"Part":[{"id":11,"key":"/part/11","indexes":"sd"}]}]})"));
        CHECK(item.chapters.size()==2&&item.chapters[0].start_ms==0&&item.chapters[0].title=="Chapter 1"&&item.chapters[1].title=="Arrival","chapters sorted, validated and deduplicated");
        CHECK(srv.seek_thumbnail_url(item,34567)=="https://server/library/parts/11/indexes/sd/34000?X-Plex-Token=profile-token","seek thumbnail uses actual selected part and bounded time bucket");
        auto multi=plex::parse_item(*util::parse_json(R"({"type":"movie","ratingKey":"9","duration":100000,"Chapter":[{"startTimeOffset":0}],"Media":[{"Part":[{"id":11,"key":"/part/11","indexes":"sd"}]},{"duration":90000,"Part":[{"id":22,"key":"/part/22","indexes":"sd","Chapter":[{"startTimeOffset":4000,"tag":"Second version"}]}]}]})"));
        auto v=plex::select_media_version(multi,1);
        CHECK(multi.chapters.empty()&&v&&v->chapters.size()==1&&v->chapters.front().title=="Second version","ambiguous item chapters not reused across versions");
        CHECK(v&&srv.seek_thumbnail_url(*v,90000).find("/22/indexes/sd/88000?")!=std::string::npos,"version thumbnail exact part and end clamping");
        item.parts.front().indexes.clear();CHECK(srv.seek_thumbnail_url(item,1000).empty(),"unindexed part has no thumbnail request");
        CHECK(srv.preview_index_url(item).empty(),"unindexed part has no BIF request");
        item.parts.front().indexes="hd";
        CHECK(srv.seek_thumbnail_url(item,1000).find("/11/indexes/hd/0?")!=std::string::npos&&srv.preview_index_url(item).find("/11/indexes/hd?")!=std::string::npos,"HD index uses advertised path");
        item.parts.front().indexes="../sd";
        CHECK(srv.preview_index_url(item).empty()&&srv.seek_thumbnail_url(item,1000).empty(),"unknown index name cannot supply a path");
        item.parts.front().indexes="sd";item.parts.front().id=0;item.parts.front().key="/library/parts/77/123/file.mkv";
        CHECK(srv.preview_index_url(item).find("/77/indexes/sd?")!=std::string::npos,"preview identity recovered from exact canonical file key");
        CHECK(srv.chapter_thumbnail_url("/library/media/123/chapterImages/2")=="https://server/library/media/123/chapterImages/2?X-Plex-Token=profile-token","real PMS chapter image path requested directly");
        CHECK(srv.chapter_thumbnail_url("/library/media/123/chapterImages/2?X-Plex-Token=bad").empty()&&srv.chapter_thumbnail_url("/library/metadata/1/../secret").empty()&&srv.chapter_thumbnail_url("https://other.invalid/image.jpg").empty(),"chapter image paths cannot redirect tokens or traverse");
        auto nested=plex::parse_item(*util::parse_json(R"({"type":"movie","ratingKey":"9","duration":100000,"Media":{"id":123,"Chapter":[{"startTimeOffset":0,"thumb":"/library/media/123/chapterImages/1"},{"startTimeOffset":20000},{"startTimeOffset":40000}],"Part":{"id":77,"key":"/part/77","indexes":"sd"}}})"));
        CHECK(nested.chapters.size()==3&&nested.chapters.front().thumb=="/library/media/123/chapterImages/1","media-level chapters and singleton media/part responses retain artwork");
        auto tagged=plex::parse_item(*util::parse_json(R"({"type":"movie","ratingKey":"9","duration":100000,"Chapter":[{"startTimeOffset":0,"thumb":"/library/media/22/chapterImages/1"},{"startTimeOffset":10000,"thumb":"/library/media/22/chapterImages/2"},{"startTimeOffset":20000,"thumb":"/library/media/22/chapterImages/3"}],"Media":[{"id":11,"Part":[{"id":1,"key":"/part/1"}]},{"id":22,"Part":[{"id":2,"key":"/part/2"}]}]})"));
        auto exact=plex::select_media_version(tagged,1);
        CHECK(tagged.chapters.empty()&&exact&&exact->chapters.size()==3&&exact->chapters.front().thumb=="/library/media/22/chapterImages/1","root chapters with exact media identity attach only to that version");
        auto raw=test_bif();auto bif=plex::BifIndex::parse(raw);
        CHECK(bif&&bif->frame(39999)&&bif->frame(39999)->time_ms==20000&&bif->jpeg(*bif->frame(40000))[3]=='c',"BIF selects bounded preceding JPEG with timestamp multiplier");
        auto broken=raw;broken[68]=0;CHECK(!plex::BifIndex::parse(broken),"BIF rejects offsets inside index header");
        broken=raw;broken.pop_back();CHECK(!plex::BifIndex::parse(broken),"BIF rejects truncated final frame");
        CHECK(!plex::BifIndex::parse(test_bif({0,20,20}))&&!plex::BifIndex::parse("not an index"),"BIF rejects repeated timestamps and non-BIF data");
        http.on("GET","/library/parts/77/indexes/sd?",200,raw);
        auto fetched=srv.fetch_preview_index(item);
        CHECK(fetched&&fetched->frame(40000)&&http.log.back().max_body_bytes==plex::BifIndex::max_bytes&&!http.log.back().follow_redirects,"BIF fallback size bounded and cannot follow redirects");
        CHECK(http.log.back().url.find("interval=10000")!=std::string::npos&&FakeHttp::header(http.log.back(),"Accept").find("application/octet-stream")!=std::string::npos&&FakeHttp::header(http.log.back(),"X-Plex-Token")=="profile-token","sampled BIF uses binary accept and exact profile authentication");
        http.on("GET","interval=10000",404,"unsupported interval");
        auto raw_fallback=srv.fetch_preview_index(item);
        CHECK(raw_fallback&&http.log.back().url==srv.preview_index_url(item),"servers without interval support fall back to bounded raw index");
        http.on("GET","interval=10000",403,"forbidden");const auto requests=http.log.size();
        CHECK(!srv.fetch_preview_index(item)&&http.log.size()==requests+1,"preview index authorization failures do not retry raw index");
    }
    {
        FakeHttp http;plex::PlexServer srv(http,id,"https://server","profile-token");
        http.on("PUT","/:/rate",200,"");http.on("PUT","/actions/removeFromContinueWatching",200,"");
        CHECK(srv.rate_item("101",8)&&http.log.back().url.find("rating=8")!=std::string::npos,"rating writes exact Plex score");
        CHECK(srv.rate_item("101",-1)&&http.log.back().url.find("rating=-1")!=std::string::npos,"rating removal uses clear value");
        CHECK(!srv.rate_item("101",11)&&!srv.rate_item("",5),"invalid rating rejected");
        CHECK(srv.remove_continue_watching("101")&&http.log.back().url.find("ratingKey=101")!=std::string::npos&&http.count("scrobble")==0,"remove Continue Watching uses separate endpoint");
        http.on("GET","/status/sessions/history/all",200,R"({"MediaContainer":{"totalSize":5,"Metadata":[{"ratingKey":"101","type":"movie","title":"Own movie","viewedAt":1700000000,"accountID":1},{"ratingKey":"102","type":"episode","title":"Other profile","viewedAt":1699999999,"accountID":2},{"ratingKey":"103","type":"movie","title":"Unknown profile","viewedAt":1699999998}]}})");
        auto h=srv.watch_history(1,0,3);
        CHECK(h&&h->items.size()==1&&h->items[0].rating_key=="101"&&h->next==3&&h->more,"history excludes foreign or unknown account and pages by raw count");
        CHECK(http.log.back().url.find("accountID=1")!=std::string::npos&&FakeHttp::header(http.log.back(),"X-Plex-Token")=="profile-token","history scoped to active Plex token and account");
        CHECK(FakeHttp::header(http.log.back(),"X-Plex-Container-Start")=="0"&&FakeHttp::header(http.log.back(),"X-Plex-Container-Size")=="3","history uses Plex paging headers");
        http.on("GET","/status/sessions/history/all",200,R"({"MediaContainer":{"offset":0,"totalSize":5,"Metadata":[]}})");
        CHECK(!srv.watch_history(1,3,3),"history rejects incorrect page offset");
        CHECK(!srv.watch_history(0,0,40),"unscoped history forbidden");
        http.on("GET","/resources",200,kResources);plex::PlexTv tv(http,id);
        auto owner=tv.history_account("profile-token","srv-1","");CHECK(owner&&*owner==1,"owned server history uses local owner ID");
        CHECK(!tv.history_account("profile-token","missing",""),"unverified server history rejected");
        http.on("GET","/resources",200,R"([{"name":"Shared","provides":"server","clientIdentifier":"shared","owned":false,"connections":[{"uri":"https://server"}]}])");
        http.on("GET","/api/v2/user",200,R"({"uuid":"child","id":123})");
        auto child=tv.history_account("profile-token","shared","child");CHECK(child&&*child==123,"shared profile history uses verified account identity");
        CHECK(!tv.history_account("profile-token","shared","different"),"profile identity mismatch fails closed");
    }

    {
        auto item=plex::parse_item(*util::parse_json(R"({"ratingKey":"901","type":"movie","title":"Example","editionTitle":"Director's Cut","duration":90000,"viewOffset":12000,"Media":[{"id":"a","videoResolution":"1080","videoCodec":"h264","Part":[{"id":11,"key":"/part/11"}]},{"id":"b","duration":100000,"videoResolution":"4k","videoCodec":"hevc","audioCodec":"eac3","bitrate":24000,"Part":[{"id":22,"key":"/part/22","Stream":[{"id":23,"streamType":1,"displayTitle":"Dolby Vision","frameRate":"23.976"},{"id":24,"streamType":2}]}]},{"id":"c","Part":[{"key":"/part/31"},{"key":"/part/32"}]}]})"));
        CHECK(item.edition_title=="Director's Cut"&&item.hdr.empty()&&item.versions[1].hdr=="Dolby Vision","edition and per-version HDR parsed independently");
        auto v=plex::select_media_version(item,1);
        CHECK(v&&v->parts.size()==1&&v->parts.front().id==22&&v->media_index==1&&v->duration_ms==100000&&v->view_offset_ms==12000&&v->hdr=="Dolby Vision"&&v->frame_rate==23.976&&v->audio_streams().size()==1,"movie selection preserves exact media part, duration, resume and tracks");
        CHECK(!plex::select_media_version(item,2)&&!plex::select_media_version(item,3),"multipart and unavailable versions cannot be selected");
        CHECK(plex::version_label(item.versions[1],1).find("24 Mbps")!=std::string::npos&&plex::version_label(item.versions[1],1).find("23.98 fps")!=std::string::npos,"version label includes bitrate and frame rate");
        if(v){
            FakeHttp http;plex::PlexServer srv(http,id,"http://server","token");
            CHECK(srv.direct_play_url(*v).find("/part/22?")!=std::string::npos,"direct play selects exact movie part");
            auto reordered=item;std::swap(reordered.versions[0],reordered.versions[1]);
            CHECK(plex::find_media_version(reordered,*v)==0,"fresh metadata remaps selected media index");
            reordered.versions[0].parts[0].id=99;CHECK(!plex::find_media_version(reordered,*v),"removed part never falls back to another version");
        }
        auto episode=item;episode.type="episode";episode.rating_key="903";
        auto ev=plex::select_media_version(episode,1);
        CHECK(ev&&ev->type=="episode"&&ev->rating_key=="903"&&ev->media_index==1&&ev->parts.front().id==22&&ev->view_offset_ms==12000,"episode version uses the same exact-source selection and resume rules");
        if(ev){auto reordered=episode;std::swap(reordered.versions[0],reordered.versions[1]);
            CHECK(plex::find_media_version(reordered,*ev)==0,"episode version remaps reordered Media entries");
            reordered.rating_key="904";CHECK(!plex::find_media_version(reordered,*ev),"episode version cannot leak to a different episode");}
        auto season=episode;season.type="season";CHECK(!plex::select_media_version(season,1),"season itself has no playable version");
        auto other=item;other.rating_key="902";other.edition_title="Theatrical";
        CHECK(plex::distinct_movie_editions(item,other)&&!plex::distinct_movie_editions(item,item),"different local edition records remain distinct");
    }


    {
        auto j=util::parse_json(R"({"type":"episode","duration":120000,"Marker":[{"type":"intro","startTimeOffset":"1000","endTimeOffset":10000},{"type":"credits","startTimeOffset":90000,"endTimeOffset":100000},{"type":"credits","startTimeOffset":110000,"endTimeOffset":120000,"final":1},{"type":"commercial","startTimeOffset":1,"endTimeOffset":2},{"type":"intro","startTimeOffset":-1,"endTimeOffset":3},{"type":"intro","startTimeOffset":4,"endTimeOffset":3},{"type":"credits","startTimeOffset":4,"endTimeOffset":120001},{"type":"intro","endTimeOffset":2},{"type":"intro","startTimeOffset":1e100,"endTimeOffset":2}]})");
        auto item=plex::parse_item(*j);
        CHECK(item.markers.size()==4,"only valid intro, credits and commercial markers retained");
        if(item.markers.size()==4){
            CHECK(item.markers[0].kind==plex::PlaybackMarker::Kind::Intro&&item.markers[0].start_ms==1000&&item.markers[0].end_ms==10000,"Plex intro milliseconds parsed");
            CHECK(!item.markers[1].final&&item.markers[2].final,"mid-credit and final credit markers distinguished");
            CHECK(item.markers[3].kind==plex::PlaybackMarker::Kind::Commercial&&!item.markers[3].final,"commercial markers never finish playback");
        }
        auto single=util::parse_json(R"({"Marker":{"type":"credits","startTimeOffset":10,"endTimeOffset":20,"final":true}})");
        CHECK(plex::parse_item(*single).markers.size()==1&&plex::parse_item(*single).markers[0].final,"singleton marker and boolean final supported");
        app::MemoryStorage storage;
        auto st=app::load_settings(storage);CHECK(st.skip_intro&&st.skip_credits,"skip prompts enabled for existing installations");
        st.skip_intro=false;app::save_settings(storage,st);st=app::load_settings(storage);
        CHECK(!st.skip_intro&&st.skip_credits,"intro preference independent and persistent");
        st.skip_commercials=2;app::save_settings(storage,st);CHECK(app::load_settings(storage).skip_commercials==2,"commercial preference persists independently");
        st.skip_credits=2;app::save_settings(storage,st);CHECK(app::load_settings(storage).skip_credits==2,"automatic credits preference persists");
    }
    { auto qr=ui::plex_link_qr("AB12"); uint32_t h=2166136261u; for(const auto& row:qr)for(char c:row)h=(h^uint32_t(c))*16777619u; CHECK(h==254310685u,"QR matches independent version-2-L encoder for pairing URL"); CHECK(qr!=ui::plex_link_qr("CD34"),"QR updates with PIN"); }
    // GitHub updater contract: empty context disabled, strict stable versions, trusted repo,
    // explicit manifest identity and HTTPS-only downloads. No real network or installation.
    {
        FakeHttp http;
        CHECK(app::kUpdateRepository=="ComicoX/webzy"&&!app::check_update(http,"","0.0.36")&&http.log.empty(),"unconfigured updater makes no network request");
        CHECK(!app::check_update(http,"https://evil.test/repo","0.0.36")&&http.log.empty(),"invalid update repository rejected before network");
        CHECK(!app::valid_update_repository("owner/../repo")&&!app::valid_update_repository("owner/repo?x"),"repository traversal and query rejected");
        http.on("GET","/releases/latest",200,R"({"tag_name":"v0.0.40","draft":false,"prerelease":false,"body":"Release notes"})");
        auto newer=app::check_update(http,"owner/webzy","0.0.36");
        CHECK(newer&&newer->available&&newer->version=="0.0.40"&&newer->notes=="Release notes","new stable release parsed");
        CHECK(http.log.back().https_only&&!http.log.back().follow_redirects&&http.log.back().max_body_bytes>0,"release check uses bounded HTTPS with no redirects");
        auto same=app::check_update(http,"owner/webzy","0.0.40");auto older=app::check_update(http,"owner/webzy","0.1.0");
        CHECK(same&&!same->available&&older&&!older->available,"no same-version update or downgrade");
        for(auto installed:{"0.0.40-local","0.0.40-g123456789abc","0.0.40-g123456789abc-dirty","0.0.39-g123456789abc-dirty"}){
            auto local=app::check_update(http,"owner/webzy",installed);
            CHECK(local&&local->available&&local->version=="0.0.40","official release supersedes matching or older local build");
        }
        auto newer_local=app::check_update(http,"owner/webzy","0.0.41-g123456789abc-dirty");
        CHECK(newer_local&&!newer_local->available,"newer local base never downgraded");
        CHECK(!app::check_update(http,"owner/webzy","0.0.40-unknown"),"invalid local suffix rejected");
        const std::string full_notes=std::string(2500,'a')+"\n- Last change";
        auto release=util::Json::object();release.set("tag_name",util::Json::string("v0.0.40"));release.set("body",util::Json::string(full_notes));
        http.on("GET","/releases/latest",200,release.dump());
        auto full=app::check_update(http,"owner/webzy","0.0.36");
        CHECK(full&&full->notes==full_notes,"release body retained in full within bounded HTTPS response");
        http.on("GET","/releases/latest",200,R"({"tag_name":"v0.0.42-beta","prerelease":true})");
        CHECK(!app::check_update(http,"owner/webzy","0.0.36"),"prerelease rejected");
        http.on("GET","/releases/latest",200,R"({"tag_name":"v0.0.42/path"})");
        CHECK(!app::check_update(http,"owner/webzy","0.0.36"),"invalid release version rejected");
        const std::string sha(64,'a');
        auto manifest=[&](std::string id,std::string version,std::string file,std::string hash){http.on("GET",".manifest.json",200,"{\"id\":\""+id+"\",\"version\":\""+version+"\",\"ipkUrl\":\""+file+"\",\"ipkHash\":{\"sha256\":\""+hash+"\"}}");};
        manifest("io.github.comicox.webzy","0.0.40","webzy.ipk",sha);
        auto pkg=app::update_package(http,"owner/webzy","0.0.40");
        CHECK(pkg&&pkg->url=="https://github.com/owner/webzy/releases/download/v0.0.40/webzy.ipk"&&pkg->sha256==sha,"manifest constructs only configured repository package URL");
        CHECK(http.log.back().https_only&&http.log.back().follow_redirects,"manifest allows HTTPS release asset redirects only");
        manifest("io.github.comicox.webzy","0.0.40","webzy-0.0.40-webos-arm.ipk",sha);
        CHECK(app::update_package(http,"owner/webzy","0.0.40"),"versioned TV IPK accepted");
        http.on("GET","io.github.comicox.webzy-0.0.40.manifest.json",404,"");
        CHECK(app::update_package(http,"owner/webzy","0.0.40"),"older stable TV manifest fallback works");
        manifest("other.app","0.0.40","webzy.ipk",sha);CHECK(!app::update_package(http,"owner/webzy","0.0.40"),"wrong package identity refused");
        manifest("io.github.comicox.webzy","0.0.39","webzy.ipk",sha);CHECK(!app::update_package(http,"owner/webzy","0.0.40"),"wrong package version refused");
        manifest("io.github.comicox.webzy","0.0.40","../webzy.ipk",sha);CHECK(!app::update_package(http,"owner/webzy","0.0.40"),"package path traversal refused");
        manifest("io.github.comicox.webzy","0.0.40","webzy.ipk","invalid");CHECK(!app::update_package(http,"owner/webzy","0.0.40"),"package without valid SHA-256 refused");
        auto dm=[&](std::string platform,std::string file){auto j=util::Json::object();j.set("id",util::Json::string("io.github.comicox.webzy"));j.set("version",util::Json::string("1.0.1"));j.set("platform",util::Json::string(platform));j.set("file",util::Json::string(file));j.set("sha256",util::Json::string(sha));http.on("GET",".linux-x86_64.manifest.json",200,j.dump());};
        dm("linux-x86_64","webzy-linux-x86_64");auto dp=app::update_package(http,"ComicoX/webzy","1.0.1","linux-x86_64");CHECK(dp&&dp->url=="https://github.com/ComicoX/webzy/releases/download/v1.0.1/webzy-linux-x86_64"&&dp->sha256==sha,"desktop manifest selects correct asset");
        dm("linux-x86_64","webzy-1.0.1-linux-x86_64");CHECK(app::update_package(http,"ComicoX/webzy","1.0.1","linux-x86_64"),"versioned desktop asset accepted");
        dm("linux-x86_64","webzy-1.0.0-linux-x86_64");CHECK(!app::update_package(http,"ComicoX/webzy","1.0.1","linux-x86_64"),"wrong versioned desktop asset rejected");
        dm("webos","webzy-linux-x86_64");CHECK(!app::update_package(http,"ComicoX/webzy","1.0.1","linux-x86_64"),"wrong desktop platform rejected");
        dm("linux-x86_64","../webzy-linux-x86_64");CHECK(!app::update_package(http,"ComicoX/webzy","1.0.1","linux-x86_64"),"desktop traversal rejected");
        http.on("GET","/releases/latest",200,R"({"tag_name":"v1.0.2","assets":[]})");
        CHECK(!app::check_update(http,"ComicoX/webzy","1.0.1","windows-x86_64"),"Windows does not offer a release without a Windows package");
        http.on("GET","/releases/latest",200,R"({"tag_name":"v1.0.2","assets":[{"name":"webzy-1.0.2-windows-x86_64.zip"},{"name":"io.github.comicox.webzy-1.0.2.windows-x86_64.manifest.json"}]})");
        auto win=app::check_update(http,"ComicoX/webzy","1.0.1","windows-x86_64");CHECK(win&&win->available,"Windows release with matching assets offered");
        auto wm=[&](std::string platform,std::string file){auto j=util::Json::object();j.set("id",util::Json::string("io.github.comicox.webzy"));j.set("version",util::Json::string("1.0.2"));j.set("platform",util::Json::string(platform));j.set("file",util::Json::string(file));j.set("sha256",util::Json::string(sha));http.on("GET",".windows-x86_64.manifest.json",200,j.dump());};
        wm("windows-x86_64","webzy-1.0.2-windows-x86_64.zip");auto wp=app::update_package(http,"ComicoX/webzy","1.0.2","windows-x86_64");CHECK(wp&&wp->url.ends_with("/webzy-1.0.2-windows-x86_64.zip"),"Windows versioned manifest accepted");
        wm("linux-x86_64","webzy-1.0.2-windows-x86_64.zip");CHECK(!app::update_package(http,"ComicoX/webzy","1.0.2","windows-x86_64"),"Windows wrong platform rejected");
        wm("windows-x86_64","webzy-1.0.1-windows-x86_64.zip");CHECK(!app::update_package(http,"ComicoX/webzy","1.0.2","windows-x86_64"),"Windows wrong versioned ZIP rejected");

    }
    {
        auto j=util::parse_json(R"({"ratingKey":"7","type":"movie","Media":[{"Part":[{"id":"55","key":"/library/parts/55/file.mkv","Stream":[{"id":20,"streamType":2,"index":"1","selected":1},{"id":21,"streamType":2,"index":2},{"id":30,"streamType":3,"key":"/library/streams/30","selected":"true"}]}]}]})");
        auto item=plex::parse_item(*j);
        CHECK(item.parts.size()==1&&item.parts[0].id==55,"Plex part id retained");
        CHECK(item.audio_streams().size()==2&&item.audio_streams()[0]->selected&&item.audio_streams()[0]->index==1,"Plex numeric selection and stream index parsed");
        CHECK(item.subtitle_streams().size()==1&&item.subtitle_streams()[0]->selected&&item.subtitle_streams()[0]->index==-1,"external selected subtitle does not invent a container index");
        FakeHttp http;plex::PlexServer srv(http,id,"https://server","profile-token");
        http.on("PUT","/library/parts/55?",200,"");
        CHECK(!srv.select_stream(0,true,20)&&!srv.select_stream(55,true,0)&&http.log.empty(),"invalid Plex stream writes rejected");
        CHECK(srv.queue_stream_selection(55,true,20)&&srv.queue_stream_selection(55,true,21)&&srv.queue_stream_selection(55,false,0),"queue coalesces selections per part and kind");
        srv.flush_stream_selections();
        CHECK(http.count("audioStreamID=20")==0&&http.count("audioStreamID=21")==1&&http.count("subtitleStreamID=0")==1,"latest audio choice and subtitles off persisted");
        CHECK(http.log.size()==2&&FakeHttp::header(http.log[0],"X-Plex-Token")=="profile-token"&&http.log[0].url.find("allParts=1")!=std::string::npos&&!http.log[0].follow_redirects,"selection writes use current Plex profile and part endpoint");
        CHECK(srv.queue_stream_selection(55,false,30,"old-session")&&srv.queue_stream_selection(55,false,31,"active-session"),"subtitle session context coalesces with latest selected stream");
        srv.flush_stream_selections();
        CHECK(http.log.back().url.find("subtitleStreamID=31")!=std::string::npos&&FakeHttp::header(http.log.back(),"X-Plex-Session-Identifier")=="active-session","subtitle selection targets active playback session context");
    }
    // Native PCM gain is exercised as a pure helper, without claiming FFmpeg/TV playback.
    {
        std::vector<unsigned char> pcm={0x10,0x27,0xf0,0xd8,0xff,0x7f,0x00,0x80,0x00,0x00};
        CHECK(media::native_audio_gain(100)==200&&media::native_audio_gain(250)==500&&media::native_audio_gain(400)==800,"TV PCM gain doubles the selected boost");
        auto original=pcm;media::apply_pcm_gain(pcm,100);CHECK(pcm==original,"unity PCM gain preserves samples exactly");
        media::apply_pcm_gain(pcm,150);
        auto sample=[&](int i){int n=int(pcm[2*i])|(int(pcm[2*i+1])<<8);return n>=32768?n-65536:n;};
        CHECK(sample(0)==15000&&sample(1)==-15000,"PCM boost raises quiet positive and negative samples");
        CHECK(sample(2)>24576&&sample(2)<32767&&sample(3)<-24576&&sample(3)>-32768,"soft knee retains peak headroom without hard clipping");
        CHECK(sample(4)==0,"PCM boost preserves silence");
        pcm={0xe8,0x03};media::apply_pcm_gain(pcm,400);CHECK(sample(0)==4000,"400% boosts quiet PCM fourfold");
        pcm={0xe8,0x03};media::apply_pcm_gain(pcm,media::native_audio_gain(400));CHECK(sample(0)==8000,"maximum native setting boosts quiet samples eightfold");
        pcm={0xe8,0x03};media::apply_pcm_gain(pcm,media::native_audio_gain(100));CHECK(sample(0)==2000,"default TV setting doubles quiet samples");
        CHECK(media::native_audio_gain(-1)==200&&media::native_audio_gain(999)==800,"native gain clamps out-of-range settings");
    }
    {
        auto metadata=util::parse_json(R"({"ratingKey":"7","type":"movie","lastViewedAt":44,"Role":[{"id":12,"tag":"A Person","role":"Lead","thumb":"/photo/12"}],"Director":{"id":"13","tag":"A Director"},"Extras":{"Metadata":{"ratingKey":"8","type":"clip","title":"Trailer"}}})");
        auto movie=plex::parse_item(*metadata);
        CHECK(movie.people.size()==2&&movie.people[0].id=="12"&&movie.people[0].role=="Lead"&&movie.people[1].filter=="Director","cast and crew metadata supports arrays and singleton objects");
        CHECK(movie.extras.size()==1&&movie.extras[0].playable()&&movie.last_viewed_at==44,"extra clip and last-viewed timestamp parsed");
        FakeHttp http;plex::PlexServer srv(http,id,"http://server","token");
        http.on("GET","/library/sections",200,kSections);
        http.on("GET","/library/sections/1/all?actor=12",200,R"({"MediaContainer":{"Metadata":[{"ratingKey":"7","type":"movie"},{"ratingKey":"7","type":"movie"}]}})");
        http.on("GET","/library/sections/2/all?actor=12",200,R"({"MediaContainer":{"Metadata":[{"ratingKey":"9","type":"show"}]}})");
        auto results=srv.person_items(movie.people[0]);CHECK(results&&results->size()==2&&results->at(1).type=="show","person filter queries movie and TV sections and deduplicates rating keys");
        http.on("GET","/library/metadata/7/related",404,"");
        http.on("GET","/hubs/metadata/7/related",200,R"({"MediaContainer":{"Hub":[{"Metadata":[{"ratingKey":"7","type":"movie"},{"ratingKey":"9","type":"show"},{"ratingKey":"9","type":"show"},{"ratingKey":"cloud-a","type":"movie"}]}]}})");
        auto related=srv.related("7");CHECK(related&&related->size()==1&&related->front().rating_key=="9","related fallback filters self, duplicates and cloud-only IDs");
        http.on("GET","/library/metadata/7/extras",200,R"({"MediaContainer":{"Metadata":[{"ratingKey":"7","type":"movie"},{"ratingKey":"8","type":"clip","title":"Trailer"}]}})");
        auto extras=srv.extras("7");CHECK(extras&&extras->size()==1&&extras->front().rating_key=="8","local extra endpoint excludes original title");
    }
    {
        auto data=util::parse_json(R"({"MediaContainer":{"Metadata":[{"ratingKey":"31","type":"episode","parentIndex":3,"index":1,"viewOffset":100,"lastViewedAt":10},{"ratingKey":"21","type":"episode","parentIndex":2,"index":1,"viewOffset":100,"lastViewedAt":20},{"ratingKey":"12","type":"episode","parentIndex":1,"index":2},{"ratingKey":"1","type":"episode","parentIndex":0,"index":1},{"ratingKey":"11","type":"episode","parentIndex":1,"index":1,"viewCount":1}]}})");
        auto episodes=plex::parse_page(*data).items;
        CHECK(plex::preferred_episode_index(episodes)==1,"most recently started episode wins across seasons");
        episodes[0].view_count=episodes[1].view_count=1;episodes[0].view_offset_ms=episodes[1].view_offset_ms=0;
        CHECK(plex::preferred_episode_index(episodes)==2,"first regular unwatched episode wins over specials and watched episodes");
        episodes[2].view_count=1;CHECK(plex::preferred_episode_index(episodes)==3,"specials fallback when regular episodes are all watched");
    }


    { FakeHttp http; plex::PlexServer srv(http,id,"http://server","token");
      http.on("GET","/status/sessions",200,R"({"MediaContainer":{"Metadata":[{"ratingKey":"7","Player":{"machineIdentifier":"other"},"TranscodeSession":{"videoDecision":"copy","audioDecision":"copy"}},{"ratingKey":"7","Player":{"machineIdentifier":"test-client"},"Session":{"id":"ours"},"TranscodeSession":{"videoDecision":"copy","audioDecision":"transcode","videoCodec":"h264","audioCodec":"aac","width":1920,"height":1080}}]}})");
      auto d=srv.active_playback("7","ours");CHECK(d&&d->mode=="Transcoding"&&d->audio=="transcode"&&d->output.find("1920x1080")!=std::string::npos,"active session matches client and item");
      CHECK(!srv.active_playback("8","ours"),"unrelated session rejected");
      http.on("GET","/status/sessions",403,"");CHECK(srv.active_playback("7","ours").unauthorized(),"session permissions surfaced");
    }
    { auto item=plex::parse_item(*util::parse_json(R"({"type":"movie","title":"Movie.2026.mkv","displayTitle":"Movie Night"})"));
      CHECK(item.pretty_title()=="Movie Night"&&item.title=="Movie.2026.mkv","pretty display name does not change canonical metadata identity");
      auto ep=plex::parse_item(*util::parse_json(R"({"type":"episode","title":"/media/episode.mkv","index":3})"));
      CHECK(ep.pretty_title()=="Episode 3","missing pretty episode name uses safe episode number, not file path");
    }
    { auto item=plex::parse_item(*util::parse_json(R"({"Media":[{"Part":[{"key":"/file","Stream":[{"id":1,"streamType":2,"displayTitle":"English AC3","title":"Director Commentary","commentary":1},{"id":2,"streamType":3,"displayTitle":"English SRT","title":"English SDH","forced":"1","hearingImpaired":true},{"id":3,"streamType":3,"displayTitle":"English SRT","title":"Movie.2026.srt"}]}]}]})"));
      CHECK(item.audio_streams().front()->label()=="English AC3 · Director Commentary","server audio label retains commentary without duplication");
      CHECK(item.subtitle_streams()[0]->label()=="English SRT · English SDH · Forced","server subtitle label retains SDH and numeric forced flag");
      CHECK(item.subtitle_streams()[1]->label()=="English SRT","ordinary subtitle labels still hide filenames");
    }
    { FakeHttp http; plex::PlexServer srv(http,id,"http://server","token");
      http.on("GET","/library/metadata/101/subtitles",200,R"({"MediaContainer":{"Stream":[{"key":"provider/a?b","codec":"srt","languageCode":"eng","providerTitle":"OpenSubtitles","displayTitle":"English subtitle","fileName":"Movie.2026.en.srt","forced":1},{"codec":"srt"}]}})");
      auto subs=srv.search_subtitles("101","en");CHECK(subs&&subs->size()==1&&subs->front().forced&&subs->front().label=="English subtitle","subtitle search prefers pretty title over filename, filters invalid result and parses flags");
      CHECK(http.log.back().url.find("language=en")!=std::string::npos,"subtitle search sends two-letter language");
      http.on("PUT","/library/metadata/101/subtitles",204,"");
      CHECK(subs&&srv.download_subtitle("101",subs->front()),"Plex downloads subtitle");
      CHECK(http.log.back().url.find("key=provider%2Fa%3Fb")!=std::string::npos&&!http.log.back().follow_redirects,"subtitle provider key encoded and redirect disabled");
      http.on("GET","/library/metadata/101?",200,kMetadata);
      plex::Grab g;g.rating_key="101";g.status="completed";plex::Grab pending=g;pending.status="recording";plex::RecordingRule rule;rule.upcoming={g};
      auto done=srv.completed_recordings({rule},{pending,g});CHECK(done&&done->size()==1&&done->front().rating_key=="101","completed recordings resolve playable library item and deduplicate");
      auto no=srv.completed_recordings({},{pending});CHECK(no&&no->empty(),"in-progress recordings excluded");
    }
    // ---- Plex cloud catalog (cloud identifiers must never be used as local rating keys)
    {
        FakeHttp http;plex::PlexTv tv(http,id);
        http.on("GET","/library/sections/watchlist/all",200,R"({"MediaContainer":{"totalSize":30,"Metadata":[{"ratingKey":"cloud-1","title":"Cloud movie","type":"movie","Guid":[{"id":"imdb://tt123"}]}]}})");
        auto p=tv.watchlist("profile-token",25);
        CHECK(p&&p->items.size()==1&&p->total==30&&p->items[0].rating_key=="cloud-1","cloud watchlist page parses");
        CHECK(http.log.back().url.starts_with("https://discover.provider.plex.tv/")&&http.log.back().url.find("X-Plex-Container-Start=25")!=std::string::npos&&!http.log.back().follow_redirects,"watchlist uses fixed provider and page offset");
        CHECK(FakeHttp::header(http.log.back(),"X-Plex-Token")=="profile-token","cloud uses active profile token");
        http.on("GET","/hubs/sections/home",200,R"({"MediaContainer":{"Hub":[{"title":"Trending","key":"/hubs/trending","type":"movie"},{"title":"Unsafe","key":"https://other.example/steal","type":"movie"}]}})");
        http.on("GET","/hubs/trending",200,R"({"MediaContainer":{"Metadata":[{"ratingKey":"cloud-1","title":"Cloud movie","type":"movie"}]}})");
        auto h=tv.discover("profile-token");CHECK(h&&h->size()==1&&h->front().title=="Trending","discover hydrates placeholder hub");
        CHECK(http.count("other.example")==0,"absolute cloud hub URLs rejected");
        http.on("GET","/hubs/sections/home",200,R"({"MediaContainer":{"Hub":{"title":"Filtered hub","key":"/hubs/trending?type=1&genre=Science%20Fiction&X-Plex-Token=bogus&X-Plex-Container-Start=999"}}})");
        auto one=tv.discover("profile-token",false);
        CHECK(one&&one->size()==1&&one->front().page_path=="/hubs/trending","singleton cloud hub retains its relative page path");
        if(one&&!one->empty()){
            auto paged=tv.discover_page("profile-token",one->front().page_path,25,one->front().page_params);
            auto url=http.log.back().url;
            CHECK(paged&&url.find("type=1")!=std::string::npos&&url.find("genre=Science%20Fiction")!=std::string::npos,"cloud pagination preserves provider-advertised filter parameters");
            CHECK(url.find("bogus")==std::string::npos&&url.find("Start=999")==std::string::npos&&url.find("Start=25")!=std::string::npos&&FakeHttp::header(http.log.back(),"X-Plex-Token")=="profile-token","hub key cannot override credentials or paging offsets");
        }

        http.on("GET","/library/metadata/matches",200,R"({"MediaContainer":{"Metadata":[{"ratingKey":"cloud-1","type":"movie","Guid":[{"id":"imdb://tt123"}]}]}})");
        plex::MediaItem local;local.rating_key="101";local.type="movie";local.guids={"imdb://tt123"};
        auto match=tv.discover_match("profile-token",local);CHECK(match&&match->rating_key=="cloud-1","local title resolved by external id");
        http.on("GET","/library/sections/watchlist/all",200,R"({"MediaContainer":{"totalSize":1,"Metadata":[{"ratingKey":"cloud-1","type":"movie"}]}})");
        const auto membership_before=http.count("/library/sections/watchlist/all");
        auto member=tv.watchlist_contains("profile-token","cloud-1");auto copy=tv;auto missing=copy.watchlist_contains("profile-token","other");
        CHECK(member&&*member&&missing&&!*missing&&http.count("/library/sections/watchlist/all")==membership_before+1,"membership queries reuse scoped pages across worker copies");
        http.on("PUT","/actions/addToWatchlist",200,"");http.on("PUT","/actions/removeFromWatchlist",204,"");
        CHECK(tv.set_watchlist("profile-token","cloud-1",true)&&tv.set_watchlist("profile-token","cloud-1",false),"watchlist add/remove empty success bodies");
        CHECK(http.log.back().url.find("ratingKey=cloud-1")!=std::string::npos,"mutation uses cloud key");
        http.on("GET","/library/sections/watchlist/all",200,R"({"MediaContainer":{"size":0}})");
        auto removed=tv.watchlist_contains("profile-token","cloud-1");
        CHECK(removed&&!*removed&&http.count("/library/sections/watchlist/all")==membership_before+2,"mutation invalidates membership pages");

        http.on("GET","/library/metadata/matches",200,R"({"MediaContainer":{"Metadata":[{"ratingKey":"wrong","type":"movie","Guid":[{"id":"imdb://tt999"}]}]}})");
        CHECK(!tv.discover_match("profile-token",local),"wrong external id rejected");
        app::MemoryStorage storage;app::PlaybackSettings st;st.relay_configured=true;st.relay_url="wss://relay.example/v1/ws";st.desktop_hwdec=false;st.hidden_home_hubs={"movie.recentlyadded"};st.allow_direct_play=false;st.subtitle_size=150;
        auto fresh=app::load_settings(storage);
        CHECK(!fresh.show_collections&&!fresh.show_playlists,"new settings default to hidden collection and playlist navigation");
        app::save_settings(storage,st);auto saved=app::load_settings(storage);
        CHECK(saved.relay_configured&&saved.relay_url==st.relay_url&&!saved.desktop_hwdec&&saved.hidden_home_hubs==st.hidden_home_hubs&&!saved.allow_direct_play&&saved.subtitle_size==150,"new preferences roundtrip");
        storage.write("settings.json", "{\"quality\":0}");
        auto legacy=app::load_settings(storage);
        CHECK(!legacy.show_collections&&!legacy.show_playlists,"missing visibility keys use the same defaults as a fresh profile");
        storage.write("settings.json", "{\"showCollections\":true}");
        auto partial=app::load_settings(storage);
        CHECK(partial.show_collections&&!partial.show_playlists,"explicit collection visibility survives missing playlist key");
        storage.write("settings.json", "{\"showPlaylists\":true}");
        partial=app::load_settings(storage);
        CHECK(!partial.show_collections&&partial.show_playlists,"explicit playlist visibility survives missing collection key");
        storage.write("settings.json", "{invalid");
        auto invalid=app::load_settings(storage);
        CHECK(!invalid.show_collections&&!invalid.show_playlists,"malformed settings use safe visibility defaults");
        for(bool collections:{false,true})for(bool playlists:{false,true}){
            legacy.show_collections=collections;legacy.show_playlists=playlists;app::save_settings(storage,legacy);
            auto visibility=app::load_settings(storage);
            CHECK(visibility.show_collections==collections&&visibility.show_playlists==playlists,"independent visibility preferences roundtrip");
        }
        saved.relay_url.clear();app::save_settings(storage,saved);CHECK(app::load_settings(storage).relay_configured&&app::load_settings(storage).relay_url.empty(),"explicit disabled relay persists");
    }

    // ---- plex.tv: PIN flow
    {
        FakeHttp http;
        http.on("POST", "/api/v2/pins", 201, R"({"id":4242,"code":"AB12"})");
        plex::PlexTv tv(http, id);
        auto pin = tv.create_pin();
        CHECK(pin && pin->id == 4242 && pin->code == "AB12", "create_pin parses id+code");
        CHECK(FakeHttp::header(http.log[0], "X-Plex-Client-Identifier") == "test-client", "client id header sent");
        CHECK(FakeHttp::header(http.log[0], "Accept") == "application/json", "json accept header");
        CHECK(http.log[0].url.find("strong") == std::string::npos, "short (non-strong) PIN requested");

        http.on("GET", "/pins/4242", 200, R"({"id":4242,"code":"AB12","authToken":null})");
        auto st = tv.check_pin(4242);
        CHECK(st && st->state == plex::PinState::Pending, "unclaimed pin is pending");
        http.on("GET", "/pins/4242", 200, R"({"id":4242,"authToken":"tok-xyz"})");
        st = tv.check_pin(4242);
        CHECK(st && st->state == plex::PinState::Claimed && st->token == "tok-xyz", "claimed pin yields token");
        http.on("GET", "/pins/4242", 404, "");
        st = tv.check_pin(4242);
        CHECK(st && st->state == plex::PinState::Expired, "404 pin is expired");
        http.fail("/pins/4242");
        st = tv.check_pin(4242);
        CHECK(!st && st.error.find("network") == 0, "transport failure is an error, not expiry");
    }

    // ---- plex.tv: servers
    {
        FakeHttp http;
        http.on("GET", "/resources", 200, kResources);
        plex::PlexTv tv(http, id);
        auto s = tv.servers("acct-token");
        CHECK(s && s->size() == 1, "only server resources returned");
        CHECK(s && (*s)[0].name == "Home Server" && (*s)[0].access_token == "srvtok" && (*s)[0].connections.size() == 3, "server fields");
        CHECK(FakeHttp::header(http.log[0], "X-Plex-Token") == "acct-token", "account token sent");
        http.on("GET", "/resources", 401, "");
        auto bad = tv.servers("old");
        CHECK(!bad && bad.unauthorized(), "401 flagged unauthorized");
    }

    // ---- connection selection order and fallback
    {
        FakeHttp http;
        http.fail("192-168-1-9");                        // local down
        http.on("GET", "1-2-3-4.abc.plex.direct", 200, "{}");  // remote ok
        plex::PlexTv tv(http, id);
        http.on("GET", "/resources", 200, kResources);
        auto servers = tv.servers("t");
        auto uri = plex::pick_connection(http, id, (*servers)[0]);
        CHECK(uri && *uri == "https://1-2-3-4.abc.plex.direct:32400", "falls back to remote when local fails");
        CHECK(http.log[1].url.find("192-168-1-9") == 0 || http.log[1].url.find("192-168-1-9") != std::string::npos, "local tried first");
        FakeHttp http2;
        http2.fail("plex.direct");
        auto none = plex::pick_connection(http2, id, (*servers)[0]);
        CHECK(!none && none.error.find("could not reach") == 0, "all connections down -> error");
        CHECK(http2.log.size() == 3 && http2.log[2].url.find("relay") != std::string::npos, "relay tried last");
    }

    {
        CHECK(net::plex_direct_lan_resolve("https://192-168-1-9.abc.plex.direct:32400/library/sections")=="192-168-1-9.abc.plex.direct:32400:192.168.1.9","encoded LAN Plex HTTPS origin resolves without public DNS while preserving hostname");
        CHECK(net::plex_direct_lan_resolve("https://172-16-2-3.abc.plex.direct/library/parts/1")=="172-16-2-3.abc.plex.direct:443:172.16.2.3","default HTTPS port and private subnet");
        CHECK(!net::plex_direct_lan_resolve("https://1-2-3-4.abc.plex.direct:32400")&&!net::plex_direct_lan_resolve("https://192-168-1-9.abc.plex.direct.evil:32400")&&!net::plex_direct_lan_resolve("https://relay.plex.direct:8443")&&!net::plex_direct_lan_resolve("http://192-168-1-9.abc.plex.direct:32400")&&!net::plex_direct_lan_resolve("https://user@192-168-1-9.abc.plex.direct:32400"),"DNS hint is restricted to secure encoded private IPv4 Plex hostnames");
    }
    // Local-first boot uses previously authorized PMS credentials without plex.tv.
    {
        FakeHttp http;auto resources=plex::parse_resources(*util::parse_json(kResources));auto known=resources.front();
        const auto local=known.connections[1].uri, remote=known.connections[0].uri, relay=known.connections[2].uri;
        const std::string identity=R"({"MediaContainer":{"machineIdentifier":"srv-1"}})";
        http.on("GET",local+"/identity",200,identity);http.on("GET",local+"/library/sections",200,kSections);http.fail("plex.tv");
        auto connected=plex::connect_pms(http,id,"profile-token","srv-1",known,"",false);
        CHECK(connected&&connected->route.uri==local&&http.count("/resources")==0,"cached local PMS startup does not depend on WAN");
        CHECK(http.log.size()==2&&FakeHttp::header(http.log[0],"X-Plex-Token").empty()&&FakeHttp::header(http.log[1],"X-Plex-Token")=="srvtok"&&!http.log[1].follow_redirects,"identity before scoped token; no authenticated redirect");
        app::MemoryStorage storage;app::AuthState auth;auth.client_id="client";auth.token="profile-token";auth.server_id="srv-1";auth.profile_uuid="profile-a";auth.known_server=known;auth.manual_endpoint="http://192.168.1.9:32400";auth.history_account=7;app::save_auth(storage,auth);
        auto loaded=app::load_auth(storage);CHECK(loaded.known_server&&loaded.known_server->access_token=="srvtok"&&loaded.manual_endpoint==auth.manual_endpoint&&loaded.history_account==7,"scoped connection cache round trip");
        auto state=util::parse_json(*storage.read("auth.json"));state->set("profileUuid",util::Json::string("profile-b"));storage.write("auth.json",state->dump());CHECK(!app::load_auth(storage).known_server,"other profile cannot restore cached server credentials");
        auth.forget_server();app::save_auth(storage,auth);CHECK(!app::load_auth(storage).known_server&&storage.read("auth.json")->find("srvtok")==std::string::npos,"forget clears scoped credentials");
        http.on("GET",local+"/identity",200,R"({"MediaContainer":{"machineIdentifier":"wrong"}})");http.on("GET",remote+"/identity",200,identity);http.on("GET",remote+"/library/sections",200,kSections);http.log.clear();
        auto fallback=plex::connect_pms(http,id,"profile-token","srv-1",known,"",false);CHECK(fallback&&fallback->route.uri==remote&&http.count(local+"/library/sections")==0,"wrong machine never receives token; remote direct is next fallback");
        http.log.clear();CHECK(!plex::connect_pms(http,id,"profile-token","srv-1",known,"",true)&&http.count(remote)==0&&http.count(relay)==0,"local-only excludes remote direct and relay");
        http.fail(remote);http.on("GET",relay+"/identity",200,identity);http.on("GET",relay+"/library/sections",200,kSections);auto relayed=plex::connect_pms(http,id,"profile-token","srv-1",known,"",false);CHECK(relayed&&relayed->route.relay,"relay last when direct unavailable");
        http.on("GET","/resources",401,"");CHECK(plex::connect_pms(http,id,"profile-token","srv-1",known,"",false).unauthorized(),"explicit cloud rejection prevents cached remote fallback");
        http.on("GET","http://192.168.1.9:32400/identity",200,"<MediaContainer size=\"0\" machineIdentifier=\"srv-1\"/>");http.on("GET","http://192.168.1.9:32400/library/sections",200,kSections);
        auto manual=plex::connect_pms(http,id,"profile-token","srv-1",known,"192.168.1.9",true);CHECK(manual&&manual->route.uri=="http://192.168.1.9:32400"&&manual->server.connections.size()==3,"manual verified local route is not added to cloud endpoint cache");
        CHECK(!plex::normalize_pms_origin("http://example.com",true)&&!plex::normalize_pms_origin("https://host@other:32400",true)&&!plex::normalize_pms_origin("https://host/path",true)&&!plex::normalize_pms_origin("https://host:99999",true),"manual origins reject public plaintext, credentials, paths and bad ports");
        auto hint=plex::parse_lan_reply("HTTP/1.0 200 OK\r\nContent-Type: plex/media-server\r\nResource-Identifier: srv-1\r\nPort: 32400\r\n", "192.168.1.22");CHECK(hint&&hint->id=="srv-1"&&!plex::parse_lan_reply("HTTP/1.0 200 OK\r\nResource-Identifier: srv-1\r\nPort: 32400\r\n","192.168.1.22"),"bounded GDM reply requires server content type");
        http.on("GET","https://192-168-1-22.abc.plex.direct:32400/identity",200,identity);http.on("GET","https://192-168-1-22.abc.plex.direct:32400/library/sections",200,kSections);
        if(hint){auto rediscovered=plex::connect_pms(http,id,"profile-token","srv-1",known,"",true,[&]{return std::vector<plex::LanHint>{*hint,{"other","192.168.1.23",32400}};});CHECK(rediscovered&&rediscovered->route.uri=="https://192-168-1-22.abc.plex.direct:32400"&&http.count("192-168-1-23")==0,"LAN hint can refresh secure address only for known PMS identity");}
    }

    // ---- server client
    {
        FakeHttp http;
        plex::PlexServer srv(http, id, "http://pms:32400", "srvtok", "Home");
        http.on("GET", "/library/sections", 200, kSections);          // general rule first,
        http.on("GET", "/library/sections/1/all", 200, kMovies);      // specific rule later wins
        auto libs = srv.libraries();
        CHECK(libs && libs->size() == 2 && (*libs)[1].title == "TV Shows" && (*libs)[1].id == "2", "libraries");
        CHECK(FakeHttp::header(http.log[0], "X-Plex-Token") == "srvtok", "server token header");
        CHECK(srv.browse_libraries()&&http.count("/library/sections")==1,"browse reuses successful scoped library snapshot");

        auto page = srv.library_items("1", 0, 50);
        CHECK(page && page->total == 57 && page->items.size() == 2, "page total from totalSize");
        CHECK(page && page->items.size() == 2 && page->items[0].rating_key == "101" && page->items[1].rating_key == "102", "numeric ratingKey tolerated");
        CHECK(page && page->items.size() == 2 && page->items[1].view_offset_ms == 30000 && page->items[1].duration_ms == 7200000, "string numbers tolerated");
        CHECK(http.log.back().url.find("X-Plex-Container-Start=0") != std::string::npos &&
              http.log.back().url.find("X-Plex-Container-Size=50") != std::string::npos, "paging params");

        http.on("GET","/library/sections/1/genre",200,R"({"MediaContainer":{"Directory":[{"key":42,"title":"Drama"},{"key":"57","title":"Comedy"}]}})");
        auto genres=srv.library_genres("1");CHECK(genres&&genres->size()==2&&genres->front().first=="42","server genre categories accept numeric and string identifiers");
        http.on("GET","/library/sections/1/resolution",200,R"({"MediaContainer":{"Directory":[{"key":"4k","title":"4K"},{"key":"1080","title":"1080p"},{"key":"4k","title":"Duplicate"}]}})");
        auto resolutions=srv.library_filter_choices("1","resolution");
        CHECK(resolutions&&resolutions->size()==2&&resolutions->front().first=="4k","filter choices preserve server keys and remove duplicates");
        auto requests=http.log.size();
        CHECK(!srv.library_filter_choices("1","../identity")&&http.log.size()==requests,"filter endpoint is allowlisted");
        CHECK(!srv.library_filter_choices("1","studio",[]{return true;})&&http.log.size()==requests,"cancelled filter lookup never requests data");
        http.on("GET","/library/sections/1/editionTitle",200,R"({"MediaContainer":{"Directory":{"key":"Director's Cut","title":"Director's Cut"}}})");
        auto editions=srv.library_filter_choices("1","editionTitle");
        CHECK(editions&&editions->size()==1&&editions->front().first=="Director's Cut","singleton string filter choice accepted");
        auto cached=srv.cached_library_page("1",50);CHECK(cached&&cached->items.size()==2,"first-page metadata snapshot available");
        CHECK(!srv.cached_library_page("1",50,{{"genre","42"}}),"metadata cache isolated by filters");
        auto filtered=srv.library_items("1",60,60,{{"genre","42"},{"sort","year:desc"},{"unwatched","1"}});
        CHECK(filtered && http.log.back().url.find("genre=42")!=std::string::npos && http.log.back().url.find("unwatched=1")!=std::string::npos && http.log.back().url.find("X-Plex-Container-Start=60")!=std::string::npos,"filters carried into next page");
        http.on("GET", "/hubs?", 200, kHubs);
        auto cw = srv.continue_watching();
        CHECK(cw && cw->size() == 3, "continue watching dedupes episodes per show");
        if (cw && cw->size() == 3) {
            CHECK((*cw)[0].rating_key == "202", "in-progress episode preferred over unstarted one");
            CHECK((*cw)[1].rating_key == "101" && (*cw)[2].rating_key == "301", "other items kept in order");
        }

        http.on("GET", "/library/metadata/101", 200, kMetadata);
        auto md = srv.metadata("101");
        CHECK(http.log.back().url.find("includeMarkers=1")!=std::string::npos,"metadata requests Plex markers explicitly");
        CHECK(http.log.back().url.find("includeChapters=1")!=std::string::npos&&http.log.back().url.find("includeIndexes=1")!=std::string::npos,"metadata requests chapters and indexes explicitly");
        CHECK(md && md->summary == "A film." && md->year == 1999 && md->content_rating == "PG", "metadata fields");
        CHECK(md && srv.direct_play_url(*md) == "http://pms:32400/library/parts/55/1/file.mkv?X-Plex-Token=srvtok", "direct play url");
        http.on("GET", "/library/metadata/404", 200, R"({"MediaContainer":{"size":0}})");
        CHECK(!srv.metadata("404"), "missing item is an error");

        const std::string img = srv.image_url("/library/metadata/101/thumb/1", 240, 360);
        CHECK(img.find("http://pms:32400/photo/:/transcode?") == 0 && img.find("width=240") != std::string::npos &&
              img.find("url=%2Flibrary%2Fmetadata%2F101%2Fthumb%2F1") != std::string::npos &&
              img.find("X-Plex-Token=srvtok") != std::string::npos, "image url encodes path and token");
        CHECK(srv.image_url("", 1, 1).empty(), "no image path -> empty url");
        CHECK(srv.image_url("https://metadata-static.plex.tv/a/people/p.jpg",320,416)=="https://metadata-static.plex.tv/a/people/p.jpg","public portrait bypasses failing server proxy without token");
        CHECK(srv.image_url("https://metadata-static.plex.tv.evil.test/p.jpg",320,416).starts_with("http://pms:32400/"),"untrusted artwork host does not become a direct request");

        http.on("GET", "/children", 200, kShowChildren);
        auto kids = srv.children("90");
        CHECK(kids && kids->size() == 2 && (*kids)[0].has_children() && (*kids)[0].leaf_count == 10, "children");

        http.on("GET", "/hubs/search", 200, kSearch);
        auto hits = srv.search("alp & beta");
        CHECK(hits && hits->size() == 1 && (*hits)[0].items[0].title == "Alpha", "search hubs");
        CHECK(http.log.back().url.find("query=alp%20%26%20beta") != std::string::npos, "search query encoded");

        http.on("POST", "/:/timeline", 200, "");
        auto tl = srv.report_timeline("101", 65000, "playing", 6000000, "sess-1", 21, 0);
        CHECK(tl, "timeline ok");
        CHECK(http.log.back().url.find("audioStreamID=21")!=std::string::npos&&http.log.back().url.find("subtitleStreamID=0")!=std::string::npos,"timeline includes Plex audio and explicit subtitle Off IDs");
        const auto& rq = http.log.back();
        CHECK(rq.method == "POST" && rq.url.find("state=playing") != std::string::npos &&
              rq.url.find("time=65000") != std::string::npos && rq.url.find("ratingKey=101") != std::string::npos &&
              rq.url.find("duration=6000000") != std::string::npos, "timeline request shape");
        CHECK(FakeHttp::header(rq, "X-Plex-Session-Identifier") == "sess-1", "session header");
        CHECK(tl&&!tl->terminated,"empty timeline response is not a stop");
        CHECK(rq.url.find("X-Plex-Session-Identifier=sess-1")!=std::string::npos,"timeline includes session query identity");
        auto xml=plex::PlexServer::parse_timeline_reply(R"(<?xml version="1.0"?><MediaContainer terminationCode="2001" terminationText="A &amp; B &#x263A;"/>)");
        CHECK(xml.terminated&&xml.reason=="A & B \xe2\x98\xba","XML administrator reason decodes entities and Unicode");
        const std::string unicode_reason="Întreținere: șțăâî — 100% & <OK> 😀";
        auto unicode_json=plex::PlexServer::parse_timeline_reply(R"({"MediaContainer":{"terminationCode":2001,"terminationText":"\u00centre\u021binere: \u0219\u021b\u0103\u00e2\u00ee \u2014 100% & <OK> \ud83d\ude00"}})");
        CHECK(unicode_json.terminated&&unicode_json.reason==unicode_reason,"JSON escapes preserve Romanian diacritics, punctuation and supplementary Unicode");
        auto unicode_xml=plex::PlexServer::parse_timeline_reply(R"(<MediaContainer terminationCode="2001" terminationText="Întreținere: &#x219;&#539;&#259;âî — 100% &amp; &lt;OK&gt; &#x1f600;"/>)");
        CHECK(unicode_xml.terminated&&unicode_xml.reason==unicode_reason,"XML and JSON yield identical UTF-8 notice text");
        auto literal=plex::PlexServer::parse_timeline_reply(R"({"MediaContainer":{"terminationCode":2001,"terminationText":"literal %20 + &amp; & \"quoted\""}})");
        CHECK(literal.terminated&&literal.reason=="literal %20 + &amp; & \"quoted\"","JSON notice is not URL or HTML decoded a second time");
        auto multiline=plex::PlexServer::parse_timeline_reply(R"({"MediaContainer":{"terminationCode":2001,"terminationText":"Line 1\r\nLinia 2\tOK\u2028Line 3"}})");
        CHECK(multiline.terminated&&multiline.reason=="Line 1\nLinia 2 OK\nLine 3","normalize line separators and tabs for notice layout");
        auto controls=plex::PlexServer::parse_timeline_reply(R"({"MediaContainer":{"terminationCode":2001,"terminationText":"A\u0000B\u0007C\ud800D"}})");
        CHECK(controls.terminated&&controls.reason=="A�B�C�D","NUL, controls and unpaired surrogate cannot truncate or prevent a stop");
        auto malformed=plex::PlexServer::parse_timeline_reply(std::string(R"({"MediaContainer":{"terminationCode":2001,"terminationText":"A)")+"\xc3"+R"(B"}})");
        CHECK(malformed.terminated&&malformed.reason=="A�B","invalid UTF-8 byte is replaced without losing surrounding notice text");
        auto bom=plex::PlexServer::parse_timeline_reply("\xef\xbb\xbf" R"({"MediaContainer":{"terminationCode":2001,"terminationText":"BOM"}})");
        CHECK(bom.terminated&&bom.reason=="BOM","UTF-8 BOM does not discard JSON termination");
        auto safe=plex::PlexServer::parse_timeline_reply(R"({"MediaContainer":{"terminationCode":2001,"terminationText":"X-Plex-Token=secret & maintenance"}})");
        CHECK(safe.terminated&&safe.reason=="X-Plex-Token=*** & maintenance","notice keeps credential redaction");

        CHECK(!plex::PlexServer::parse_timeline_reply(R"(<Other terminationCode="2001"/>)").terminated,"unrelated XML root cannot terminate");
        CHECK(!plex::PlexServer::parse_timeline_reply(R"(<MediaContainer terminationCode="0"/>)").terminated,"XML zero code is not termination");
        CHECK(!plex::PlexServer::parse_timeline_reply(R"(<MediaContainer terminationCode="2001" terminationCode="0"/>)").terminated,"ambiguous XML code rejected");
        http.on("POST", "/:/timeline", 503, R"(<MediaContainer terminationCode="2001" terminationText="Stopped"/>)");
        auto rejected=srv.report_timeline("101",65000,"playing",6000000,"sess-1");
        CHECK(rejected&&rejected->terminated&&rejected->reason=="Stopped","explicit termination body survives non-success HTTP status");
        http.on("POST", "/:/timeline", 200, R"({"MediaContainer":{"terminationCode":2001,"terminationText":"Maintenance & upgrades"}})");
        auto stopped=srv.report_timeline("101",65000,"paused",6000000,"sess-1");
        CHECK(stopped&&stopped->terminated&&stopped->reason=="Maintenance & upgrades","timeline returns administrator reason");
        auto fallback=plex::PlexServer::parse_timeline_reply(R"({"MediaContainer":{"terminationCode":"2001"}})");
        CHECK(fallback.terminated&&!fallback.reason.empty(),"termination without reason has fallback");
        CHECK(!plex::PlexServer::parse_timeline_reply(R"({"MediaContainer":{"terminationText":"not a command"}})").terminated,"reason alone does not stop");
        CHECK(!plex::PlexServer::parse_timeline_reply(R"({"MediaContainer":{"terminationCode":0}})").terminated,"zero code does not stop");
        CHECK(!plex::PlexServer::parse_timeline_reply("not JSON").terminated,"malformed response does not stop");
        http.on("POST", "/:/timeline", 503, "");
        CHECK(!srv.report_timeline("101",65000,"playing",6000000,"sess-1"),"HTTP failure is not a termination command");


        http.on("GET", "/:/scrobble", 200, "");
        CHECK(srv.mark_watched("101"), "scrobble with empty body succeeds");
        http.on("GET", "/library/sections", 401, "");
        auto unauth = srv.libraries();
        CHECK(!unauth && unauth.unauthorized(), "expired token surfaces as unauthorized");
    }
    // ---- watched state
    {
        FakeHttp http;
        plex::PlexServer srv(http, id, "http://pms:32400", "t");
        http.on("GET", "/library/sections/1/all", 200, kWatchedMix);
        auto p = srv.library_items("1", 0, 10);
        CHECK(p && p->items.size() == 3, "mixed library parsed");
        if (p && p->items.size() == 3) {
            CHECK(p->items[0].watched() && p->items[0].unwatched_count() == 0, "played movie is watched");
            CHECK(!p->items[1].watched(), "partly watched movie is not watched");
            CHECK(!p->items[2].watched() && p->items[2].unwatched_count() == 6, "show shows unwatched count");
        }
        http.on("GET", "/:/unscrobble", 200, "");
        CHECK(srv.mark_unwatched("501"), "unscrobble ok");
        CHECK(http.log.back().url.find("/:/unscrobble") != std::string::npos && http.log.back().url.find("key=501") != std::string::npos, "unscrobble request");
    }
    // ---- streams, transcoding and settings
    {
        FakeHttp http;
        plex::PlexServer srv(http, id, "http://pms:32400", "tok");
        http.on("GET", "/library/metadata/101", 200, kMetaStreams);
        auto md = srv.metadata("101");
        CHECK(md && md->audio_streams().size() == 2 && md->subtitle_streams().size() == 2, "audio and subtitle streams parsed");
        CHECK(md && md->audio_streams()[0]->label() == "English (EAC3 5.1)" && md->audio_streams()[0]->selected, "stream label and selected flag");
        CHECK(md && md->audio_streams()[1]->language_code == "rum" && md->subtitle_streams()[1]->id == 5, "stream ids and language codes");
        CHECK(md && md->video_resolution == "1080" && md->video_codec == "hevc" && md->bitrate_kbps == 12000 && md->container == "mkv", "media info");

        {
            auto item=*md;
            auto& streams=item.parts.front().streams;
            plex::MediaStream alternate;alternate.id=99;alternate.type=3;alternate.index=9;alternate.codec="ass";streams.push_back(alternate);
            alternate.id=100;alternate.index=-1;alternate.codec="srt";alternate.key="/library/streams/100";streams.push_back(alternate);
            auto response=[](int id){return std::string(R"({"MediaContainer":{"Metadata":[{"Media":[{"Part":[{"decision":"directplay","Stream":[)")+(id?std::string(R"({"streamType":3,"selected":true,"decision":"copy","id":)")+std::to_string(id)+"}":"")+R"(]}]}]}]}})";};
            http.on("GET", "/transcode/universal/decision", 200, response(4));
            CHECK(srv.direct_play_decision(item,"subtitle-session",3,4,0),"initial subtitle decision");
            auto first=http.log.back().url;
            http.on("GET", "subtitleStreamID=99", 200, response(99));
            CHECK(srv.direct_play_decision(item,"subtitle-session",3,99,1000),"alternate embedded subtitle decision");
            auto second=http.log.back().url;
            CHECK(first.find("subtitles=sidecar")!=std::string::npos&&second.find("subtitles=sidecar")!=std::string::npos&&second.find("subtitleStreamID=99")!=std::string::npos&&second.find("add-transcode-target")!=std::string::npos&&second.find("subtitleCodec%3Dass")!=std::string::npos,"embedded text uses selected soft-subtitle metadata target");
            http.on("GET", "subtitleStreamID=100", 200, response(100));
            CHECK(srv.direct_play_decision(item,"subtitle-session",3,100,2000)&&http.log.back().url.find("subtitles=sidecar")!=std::string::npos&&http.log.back().url.find("subtitleProfile")!=std::string::npos,"external subtitle decision advertises sidecar profile");
            http.on("GET", "subtitleStreamID=0", 200, response(0));
            CHECK(srv.direct_play_decision(item,"subtitle-session",3,0,3000)&&http.log.back().url.find("subtitles=none")!=std::string::npos,"subtitle off uses explicit none");
            http.on("GET", "subtitleStreamID=99", 200, response(4));
            CHECK(!srv.direct_play_decision(item,"subtitle-session",3,99,4000),"stale initial subtitle is not confirmation");
            const auto decisions=http.count("/transcode/universal/decision");
            CHECK(!srv.direct_play_decision(item,"subtitle-session",3,99,5000,"fresh-decision")&&http.count("/transcode/universal/decision")==decisions+1&&http.log.back().url.find("session=fresh-decision&")!=std::string::npos&&http.log.back().url.find("X-Plex-Session-Identifier=subtitle-session")!=std::string::npos,"one fresh metadata decision retains stable playback identity even when PMS disagrees");
            CHECK(http.count("/transcode/universal/start")==0,"subtitle metadata decisions never start media streams");
            http.log.clear();
        }
        http.on("GET", "/transcode/universal/decision", 200, "<MediaContainer/>");
        plex::PlexServer::TranscodeOptions o;
        o.max_kbps = 4000; o.resolution = "1280x720"; o.start_ms = 121500; o.audio_stream_id = 3; o.subtitle_stream_id = 4; o.session = "sess9";
        auto url = srv.transcode_url(*md, o);
        CHECK(url && url->find("http://pms:32400/video/:/transcode/universal/start.m3u8?") == 0, "transcode HLS URL");
        const std::string u = url ? *url : "";
        CHECK(u.find("path=%2Flibrary%2Fmetadata%2F101") != std::string::npos && u.find("maxVideoBitrate=4000") != std::string::npos &&
              u.find("videoResolution=1280x720") != std::string::npos, "item path, bitrate and resolution caps");
        CHECK(u.find("audioStreamID=3") != std::string::npos && u.find("subtitleStreamID=4") != std::string::npos && u.find("subtitles=burn") != std::string::npos, "server-side audio and subtitle choice");
        CHECK(u.find("offset=121") != std::string::npos && u.find("X-Plex-Session-Identifier=sess9") != std::string::npos && u.find("X-Plex-Token=tok") != std::string::npos, "start offset, session id, token");
        CHECK(u.find("hevc") != std::string::npos, "hevc allowed by default");
        CHECK(http.count("/transcode/universal/decision") == 1, "decision requested first");
        auto decision=plex::PlexServer::parse_playback_decision(R"({"MediaContainer":{"directPlayDecisionText":"Bitrate exceeds limit","Metadata":[{"Media":[{"videoCodec":"h264","audioCodec":"aac","width":1280,"height":720,"Part":[{"decision":"transcode","Stream":[{"streamType":1,"decision":"transcode"},{"streamType":2,"selected":true,"decision":"copy"}]}]}]}]}})");
        CHECK(decision.mode=="Transcoding" && decision.video=="transcode" && decision.audio=="copy", "server stream decisions parsed");
        CHECK(decision.reason=="Bitrate exceeds limit" && decision.output.find("1280x720")!=std::string::npos,"server reason and output retained");
        auto copy=plex::PlexServer::parse_playback_decision(R"({"MediaContainer":{"Metadata":[{"Media":[{"Part":[{"decision":"copy"}]}]}]}})");
        CHECK(copy.mode=="Direct Stream","server remux not labeled transcode");
        CHECK(plex::PlexServer::parse_playback_decision("<MediaContainer/>").mode=="Server decision unavailable","missing decision not invented");
        plex::PlexServer::TranscodeOptions o2;
        o2.allow_hevc = false;
        auto url2 = srv.transcode_url(*md, o2);
        CHECK(url2 && url2->find("hevc") == std::string::npos && url2->find("maxVideoBitrate") == std::string::npos && url2->find("subtitles=none") != std::string::npos,
              "no cap and no subtitles by default; hevc can be excluded");
        plex::PlexServer::TranscodeOptions hardware;hardware.prefer_hevc_fmp4=true;hardware.allow_direct_stream=false;
        http.on("GET","/transcode/universal/decision",200,R"({"MediaContainer":{"Metadata":[{"Media":[{"container":"mp4","videoCodec":"hevc","Part":[{"decision":"transcode","videoDecision":"transcode"}]}]}]}})");
        auto preferred=srv.transcode_decision(*md,hardware);
        CHECK(preferred&&preferred->container=="mp4"&&preferred->url.find("container%3Dmp4")!=std::string::npos&&preferred->url.find("videoCodec%3Dhevc")!=std::string::npos,"desktop conversion requests HEVC-first fMP4");
        http.on("GET","/transcode/universal/decision",200,R"({"MediaContainer":{"Metadata":[{"Media":[{"container":"mpegts","videoCodec":"h264","Part":[{"decision":"transcode","videoDecision":"transcode"}]}]}]}})");
        auto fallback=srv.transcode_decision(*md,hardware);
        CHECK(fallback&&fallback->url.find("container%3Dmpegts")!=std::string::npos&&fallback->url.find("hevc")==std::string::npos,"desktop fallback retries H264 when fMP4 is not confirmed");
        http.on("GET", "/transcode/universal/decision", 503, "");
        CHECK(!srv.transcode_url(*md, o2), "failed decision is an error");

        app::MemoryStorage st;
        auto d = app::load_settings(st);
        CHECK(d.quality == 0 && d.audio_lang.empty() && !d.subtitles_on && d.allow_hevc && d.subtitle_lang == "eng", "default settings: original quality");
        d.quality = 4; d.audio_lang = "rum"; d.subtitles_on = true; d.subtitle_lang = "eng"; d.allow_hevc = false;
        app::save_settings(st, d);
        auto e = app::load_settings(st);
        CHECK(e.quality == 4 && e.audio_lang == "rum" && e.subtitles_on && !e.allow_hevc, "settings round trip");
        st.write("settings.json", R"({"quality":99})");
        CHECK(app::load_settings(st).quality == 0, "out-of-range quality falls back to original");
        const auto& qualities=app::quality_options();
        const auto& order=app::quality_display_order();
        const std::vector<int> previous{0,20000,12000,8000,4000,3000,2000,1500,40000,80000};
        CHECK(qualities.size()==14&&order.size()==qualities.size()&&order.front()==0&&order[1]==9&&qualities[order[1]].max_kbps==80000,"extended quality table, Original first and high bitrate immediately visible");
        for(size_t i=0;i<previous.size();++i)CHECK(qualities[i].max_kbps==previous[i],"existing persisted quality IDs unchanged");
        for(size_t i=1;i<order.size();++i){
            CHECK(app::quality_display_position(order[i])==int(i),"display order maps back to persisted ID");
            if(i>1)CHECK(qualities[order[i-1]].max_kbps>qualities[order[i]].max_kbps,"display bitrate order strictly descending");
            if(qualities[order[i]].max_kbps>20000)CHECK(std::string(qualities[order[i]].resolution)=="3840x2160","higher quality requests 4K resolution");
            d.quality=order[i];d.live_quality=order[i];app::save_settings(st,d);e=app::load_settings(st);
            CHECK(e.quality==order[i]&&e.live_quality==order[i],"every extended quality round trips for VOD and Live TV");
        }
    }
    std::printf("plex tests done\n");
}
