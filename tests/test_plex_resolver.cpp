#include "check.h"
#include <atomic>
#include "fake_http.h"
#include "plex/parse.h"
#include "watch_together/plex_resolver.h"
using namespace watch_together;
namespace {
const char* movie=R"({"ratingKey":"101","type":"movie","title":"2 Fast 2 Furious","year":2003,"guid":"plex://movie/5d7768265af944001f1f6977","Guid":[{"id":"imdb://tt0322259"},{"id":"tmdb://584"},{"id":"tvdb://20800"}],"duration":6454907,"Media":[{"id":"11","duration":6500000,"Part":[{"key":"/library/parts/11/file.mkv","file":"/private/a.mkv","size":100}]},{"id":"12","Part":[{"key":"/library/parts/12/file.mkv","file":"C:\\Private\\b.mkv","duration":6454907,"size":200}]}]})";
const char* show=R"({"ratingKey":"201","type":"show","title":"The X Files","year":1993,"guid":"plex://show/abc","Guid":[{"id":"tvdb://77398"}]})";
const char* episode=R"({"ratingKey":"203","type":"episode","title":"Musings of a Cigarette Smoking Man","parentIndex":4,"index":7,"grandparentRatingKey":"201","grandparentTitle":"The X Files","Guid":[{"id":"imdb://tt0751164"}],"duration":2687616,"Media":[{"id":"21","Part":[{"key":"/library/parts/21/file.mkv","duration":2687616}]}]})";
std::string page(std::string rows){return "{\"MediaContainer\":{\"Metadata\":["+rows+"]}}";}
std::string hub(std::string rows){return "{\"MediaContainer\":{\"Hub\":[{\"Metadata\":["+rows+"]}]}}";}
plex::MediaItem item(const char* json){return plex::parse_item(*util::parse_json(json));}
struct CancelHttp : net::IHttpClient {
    std::atomic<bool> cancelled{false};
    bool observed = false;
    net::HttpResponse send(const net::HttpRequest& req) override {
        cancelled.store(true);
        observed = req.cancelled && req.cancelled();
        return {200,page(movie),{}};
    }
};
}
void run_plex_resolver_tests(){
    auto i=item(movie);Copy c{"server-a",i,1};auto m=describe(c);
    CHECK(i.versions.size()==2&&i.parts.size()==2,"resolver retains versions and legacy parts");
    CHECK(m&&m->duration_ms==6454907&&m->ids.size()==4,"movie descriptor exact version length and IDs");
    CHECK(m&&m->file&&m->file->name=="b.mkv"&&m->file->size_bytes==200,"file hints strip full path");
    CHECK(m&&m->ext->get("app.plezy").get("version").as_string()=="12","Plezy extension version");
    CHECK(m&&owp::check_media_for_send(owp::media_to_json(*m)),"descriptor valid for relay");
    CHECK((c.ref()!=Copy{"server-a",i,0}.ref()),"distinct copy references");
    auto ep=describe(Copy{"server-a",item(episode),0},item(show));
    CHECK(ep&&ep->season==4&&ep->episode==7&&ep->series&&ep->series->ids.size()==2,"episode descriptor series and episode identity");
    auto legacy=item(R"({"guid":"com.plexapp.agents.themoviedb://584?lang=en"})");
    CHECK(catalogue_ids(legacy)==owp::IdMap({{"tmdb","584"}}),"legacy GUID extraction");
    FakeHttp http;auto server=std::make_shared<plex::PlexServer>(http,plex::ClientIdentity{},"https://local.test","secret-token");
    PlexResolver resolver({{"server-a",server}});
    http.on("GET","/library/metadata/101",200,page(movie));
    http.on("GET","/library/all",200,page(movie));
    http.on("GET","/hubs/search",200,hub(movie));
    if(!m||!ep)return;
    auto copies=resolver.resolve(*m);
    CHECK(copies&&copies->size()==2&&(*copies)[0].ref()==c.ref(),"shared version first, duplicate search results removed");
    auto remote=*m;remote.ext.reset();copies=resolver.resolve(remote);
    CHECK(copies&&copies->size()==2,"cross-server lookup by catalogue identity");
    if(copies){std::vector<owp::Candidate> candidates;for(auto& copy:*copies)candidates.push_back(copy.candidate());owp::MatchWalk walk(remote,candidates);walk.next_probe();CHECK(walk.result()==owp::MatchWalk::Result::Matched&&walk.choice()&&walk.candidates()[*walk.choice()].candidate.ref==c.ref(),"upstream matcher selects correct edition");}
    CHECK(resolver.probe(c)==6454907,"probe uses exact version");
    auto selected=c.playback_item();
    CHECK(selected&&selected->media_index==1&&selected->parts.size()==1&&selected->parts[0].key=="/library/parts/12/file.mkv","selected copy uses correct part and media index");
    CHECK(selected&&server->direct_play_url(*selected).find("/library/parts/12/")!=std::string::npos,"selected direct-play source is correct");
    http.on("GET","/video/:/transcode/universal/decision",200,"{}");
    auto transcode=selected?server->transcode_url(*selected,{}):util::Result<std::string>::fail("missing selection");
    CHECK(transcode&&transcode->find("mediaIndex=1")!=std::string::npos,"transcode honors selected version index");
    auto no_duration=i;no_duration.versions[1].duration_ms=0;no_duration.versions[1].parts[0].duration_ms=0;
    CHECK((!Copy{"server-a",no_duration,1}.duration()),"multiple versions never borrow item duration");
    auto blocked=remote;blocked.ids={{"imdb","tt9999999"}};
    auto different=resolver.resolve(blocked);CHECK(different&&different->empty(),"conflicting catalogue ID rejects a title fallback");
    CHECK(owp::media_to_json(*m).dump().find("secret-token")==std::string::npos&&owp::media_to_json(*m).dump().find("Private")==std::string::npos,"relay descriptor excludes credentials and directory");
    auto count=http.log.size();CHECK(!resolver.resolve(remote,[]{return true;})&&http.log.size()==count,"cancelled search performs no HTTP");
    CancelHttp cancel_http;
    auto cancel_server=std::make_shared<plex::PlexServer>(cancel_http,plex::ClientIdentity{},"https://local.test","token");
    auto cancelled=PlexResolver({{"server-a",cancel_server}}).resolve(remote,[&]{return cancel_http.cancelled.load();});
    CHECK(!cancelled&&cancelled.error=="cancelled"&&cancel_http.observed,"cancellation reaches HTTP request and discards its reply");
    auto video=*m;video.kind="video";util::Json bad=util::Json::object(), member=util::Json::object();member.set("server",util::Json::string("server-a"));member.set("item",util::Json::string("../../evil"));bad.set("app.plezy",member);video.ext=bad;
    count=http.log.size();auto rejected=resolver.resolve(video);CHECK(rejected&&rejected->empty()&&http.log.size()==count,"untrusted extension cannot address arbitrary paths");
    http.on("GET","/library/all",200,page(show));http.on("GET","/hubs/search",200,hub(show));
    http.on("GET","/library/metadata/201",200,page(show));
    http.on("GET","/library/metadata/201/children",200,page(R"({"ratingKey":"202","type":"season","index":4})"));
    http.on("GET","/library/metadata/202/children",200,page(episode));
    http.on("GET","/library/metadata/203",200,page(episode));
    ep->ext.reset();auto episodes=resolver.resolve(*ep);
    CHECK(episodes&&episodes->size()==1&&episodes->front().item.rating_key=="203","episode resolves through series season and episode");
    auto hosted=resolver.describe_copy(Copy{"server-a",item(episode),0});
    CHECK(hosted&&hosted->series&&hosted->series->ids.size()==2,"host fetches episode series identity");
    http.on("GET","/library/metadata/201/children",200,page(episode));
    episodes=resolver.resolve(*ep);CHECK(episodes&&episodes->size()==1,"hidden seasons direct episode children");
    FakeHttp other;auto server_b=std::make_shared<plex::PlexServer>(other,plex::ClientIdentity{},"https://other.test","token-b");
    auto title_only=R"({"ratingKey":"102","type":"movie","title":"2 Fast, 2 Furious","year":2004,"Media":[{"id":"13","duration":6454907,"Part":[{"key":"/library/parts/13/file.mkv"}]}]})";
    http.on("GET","/library/all",200,page(movie));http.on("GET","/hubs/search",200,hub(movie));
    other.on("GET","/library/all",200,page(""));other.on("GET","/hubs/search",200,hub(title_only));other.on("GET","/library/metadata/102",200,page(title_only));
    auto across=PlexResolver({{"server-a",server},{"server-b",server_b}}).resolve(remote);
    CHECK(across&&across->size()==3,"per-server title fallback retains alternative accessible copy");
    http.on("GET","/library/all",200,page(""));http.on("GET","/hubs/search",200,hub(""));
    auto missing=resolver.resolve(remote);CHECK(missing&&missing->empty(),"successful empty search means unavailable");
    http.fail("/hubs/search");CHECK(!resolver.resolve(remote),"failed search is not an empty library");
}
