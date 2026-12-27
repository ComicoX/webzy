#include "app_rig.h"
#include "check.h"
#include <algorithm>
#include <future>
#include <thread>

namespace {
using app_test::Rig;
using ui::Key;

void test_discover_filters(){
    Rig t;t.sign_in();auto& ctx=t.app->context();
    t.http.on("GET","discover.provider.plex.tv/hubs/sections/home",200,R"({"MediaContainer":{"Hub":[{"title":"Recommended","Metadata":[{"ratingKey":"m1","type":"movie","title":"Movie Z","Genre":[{"tag":"Drama"}],"year":2020},{"ratingKey":"s1","type":"show","title":"Series A","Genre":[{"tag":"Comedy"}],"year":2024}]}]}})");
    ctx.nav.push(std::make_unique<screens::CatalogScreen>(ctx,false));t.tick();
    CHECK(t.shows("Filters / Sort"),"Discover filters available before shelf results arrive");
    t.key(Key::Yellow);CHECK(t.shows("Genre")&&t.shows_part("Comedy"),"initial genre choices independent of shelf hydration");t.key(Key::Back);t.tick();t.tick();
    CHECK(t.shows("Movie Z")&&t.shows("Series A"),"unfiltered Discover displays both types");
    t.key(Key::Up);t.key(Key::Ok);CHECK(t.shows("Type")&&t.shows_part("TV shows")&&t.shows_part("Comedy"),"Discover filters accessible from keyboard");
    t.key(Key::Down);t.key(Key::Down);t.key(Key::Ok);for(int i=0;i<4;++i)t.tick();
    CHECK(t.shows("Results")&&t.shows("Series A")&&!t.shows("Movie Z")&&!t.shows("Recommended"),"Discover type filter replaces shelves with poster results");
    t.key(Key::Yellow);t.key(Key::Up);t.key(Key::Up);t.key(Key::Ok);
    CHECK(t.shows("Movie Z")&&t.shows("Series A"),"reset restores original catalog");
    t.key(Key::Yellow);t.key(Key::Right);for(int i=0;i<5;++i)t.key(Key::Down);t.key(Key::Ok);for(int i=0;i<4;++i)t.tick();
    CHECK(t.shows("Series A")&&!t.shows("Movie Z"),"Discover genre filter applies to returned metadata");
}

void test_discover_sorted_retry(){
    Rig t;t.sign_in();auto& ctx=t.app->context();
    t.http.on("GET","discover.provider.plex.tv/hubs/sections/home",200,R"({"MediaContainer":{"Hub":[]}})");
    t.http.on("GET","discover.provider.plex.tv/library/sections",200,R"({"MediaContainer":{"Directory":[{"key":"movies","type":"movie","title":"Movies"}]}})");
    const std::string path="/library/sections/movies/all?X-Plex-Container-Start=";
    t.http.on("GET",path+"0",200,R"({"MediaContainer":{"totalSize":5,"Metadata":[{"ratingKey":"b","type":"movie","title":"Beta","editionTitle":"Extended"},{"ratingKey":"d","type":"movie","title":"Delta"}]}})");
    t.http.fail(path+"2");
    ctx.nav.push(std::make_unique<screens::CatalogScreen>(ctx,false));t.tick();t.tick();
    t.key(Key::Yellow);t.key(Key::Right);t.key(Key::Right);t.key(Key::Down);t.key(Key::Ok);
    for(int i=0;i<8;++i)t.tick();
    CHECK(t.shows("Retry · Green")&&t.shows("Delta")&&t.http.count(path)==2,"Sorted partial grid keeps its results");
    t.http.on("GET",path+"2",200,R"({"MediaContainer":{"totalSize":5,"Metadata":[{"ratingKey":"d","type":"movie","title":"Delta"},{"ratingKey":"a","type":"movie","title":"Alpha"},{"ratingKey":"c","type":"movie","title":"Beta","editionTitle":"Theatrical"}]}})");
    t.key(Key::Right);t.frame();t.app->on_pointer_click(1300,140);
    for(int i=0;i<6;++i)t.tick();
    t.frame();
    std::vector<std::string> cards;
    for(const auto& text:t.r.texts)if(text=="Alpha"||text.starts_with("Beta")||text=="Delta")cards.push_back(text.substr(0,4));
    CHECK(cards==std::vector<std::string>({"Alph","Beta","Beta","Delt"})&&t.http.count(path)==3,"Sorted retry inserts earlier titles, keeps both editions and discards repeated IDs");
    net::Cancelled stopped;
    for(const auto& req:t.http.log)if(req.url.find(path+"2")!=std::string::npos)stopped=req.cancelled;
    CHECK(stopped&&!stopped(),"Discover page has a live cancellation token");
    t.key(Key::Ok);
    CHECK(t.http.count("/library/metadata/d?")>0,"Sorted insertions preserve the selected title");
    t.key(Key::Back);t.key(Key::Back);
    CHECK(stopped&&stopped(),"Back cancels Discover work");
    const std::string initial="discover.provider.plex.tv/hubs/sections/home";
    t.http.fail(initial);
    ctx.nav.push(std::make_unique<screens::CatalogScreen>(ctx,false));t.tick();t.tick();
    CHECK(t.shows("Retry · Green"),"Discover initially unavailable offers Retry");
    t.app->on_key(Key::Ok);
    stopped=t.http.log.back().cancelled;
    CHECK(stopped&&!stopped(),"Discover retry starts before its response is delivered");
    t.key(Key::Back);
    CHECK(stopped&&stopped()&&dynamic_cast<screens::HomeScreen*>(t.app->top()),"Back retires a pending Discover retry");
}

void test_discover_retry(){
    Rig t;t.sign_in();auto& ctx=t.app->context();
    t.http.on("GET","discover.provider.plex.tv/hubs/sections/home",200,R"({"MediaContainer":{"Hub":[{"title":"Films","key":"/hubs/retry","Metadata":[{"ratingKey":"m1","type":"movie","title":"First movie"}]}]}})");
    const std::string page="/hubs/retry?X-Plex-Container-Start=1";
    t.http.fail(page);
    ctx.nav.push(std::make_unique<screens::CatalogScreen>(ctx,false));t.tick();t.tick();
    t.key(Key::Yellow);t.key(Key::Down);t.key(Key::Ok);
    for(int i=0;i<8;++i)t.tick();
    CHECK(t.http.count(page)==1&&t.shows_part("reapply filters"),"Failed fallback page waits for explicit retry");
    t.http.on("GET",page,200,R"({"MediaContainer":{"totalSize":2,"Metadata":[{"ratingKey":"m2","type":"movie","title":"Recovered film"}]}})");
    t.key(Key::Yellow);t.key(Key::Ok);
    for(int i=0;i<8;++i)t.tick();
    CHECK(t.http.count(page)==2&&t.shows("Recovered film")&&t.shows("First movie"),"Reapplying filters retries the failed offset and retains loaded results");
}

void test_discover_pagination(){
    Rig t;t.sign_in();auto& ctx=t.app->context();
    t.http.on("GET","discover.provider.plex.tv/hubs/sections/home",200,R"({"MediaContainer":{"Hub":[{"title":"First shelf","hubIdentifier":"first","key":"/hubs/first","Metadata":[{"ratingKey":"m1","type":"movie","title":"First movie"}]},{"title":"Deferred shelf","hubIdentifier":"deferred","key":"/hubs/deferred"}]}})");
    t.http.on("GET","/hubs/first?X-Plex-Container-Start=1",200,R"({"MediaContainer":{"totalSize":2,"Metadata":[{"ratingKey":"m2","type":"movie","title":"Second movie"}]}})");
    t.http.on("GET","/hubs/deferred?X-Plex-Container-Start=0",200,R"({"MediaContainer":{"totalSize":1,"Metadata":[{"ratingKey":"m2","type":"movie","title":"Second movie"}]}})");
    ctx.nav.push(std::make_unique<screens::CatalogScreen>(ctx,false));t.tick();t.tick();
    t.key(Key::Yellow);t.key(Key::Down);t.key(Key::Ok);for(int i=0;i<8;++i)t.tick();
    CHECK(t.shows("Results")&&t.shows("First movie")&&t.shows("Second movie"),"filtered Discover appends provider pages in poster grid");
    CHECK(std::count(t.r.texts.begin(),t.r.texts.end(),"Second movie")==1,"filtered Discover deduplicates repeated titles across shelves");
    CHECK(t.http.count("/hubs/first?X-Plex-Container-Start=1")==1,"filtered Discover stops requesting exhausted pages");
}

void test_discover_catalog_genre_pages(){
    Rig t;t.sign_in();auto& ctx=t.app->context();
    t.http.on("GET","discover.provider.plex.tv/hubs/sections/home",200,R"({"MediaContainer":{"Hub":[]}})");
    t.http.on("GET","discover.provider.plex.tv/library/sections",200,R"({"MediaContainer":{"Directory":[{"key":"movies","type":"movie","title":"Movies"}]}})");
    t.http.on("GET","/library/sections/movies/genre",200,R"({"MediaContainer":{"Directory":[{"key":"42","title":"Crime"}]}})");
    auto page=[](int start,int end){auto root=util::Json::object(),mc=util::Json::object(),items=util::Json::array();
        for(int i=start;i<end;++i){auto item=util::Json::object(),genres=util::Json::array(),genre=util::Json::object();genre.set("tag",util::Json::string("Crime"));genres.push(std::move(genre));if(i!=35)item.set("Genre",std::move(genres));item.set("ratingKey",util::Json::string("crime-"+std::to_string(i)));item.set("title",util::Json::string("Crime film "+std::to_string(i)));item.set("type",util::Json::string("movie"));items.push(std::move(item));}mc.set("Metadata",std::move(items));mc.set("totalSize",util::Json::integer(40));root.set("MediaContainer",std::move(mc));return root.dump();};
    t.http.on("GET","/library/sections/movies/all?X-Plex-Container-Start=0&",200,page(0,25));
    t.http.on("GET","/library/sections/movies/all?X-Plex-Container-Start=25&",200,page(25,40));
    ctx.nav.push(std::make_unique<screens::CatalogScreen>(ctx,false));t.tick();t.tick();
    t.key(Key::Yellow);t.key(Key::Right);for(int i=0;i<6;++i)t.key(Key::Down);t.key(Key::Ok);
    for(int i=0;i<6;++i)t.tick();
    CHECK(t.shows("Crime film 0"),"genre browse finds catalog titles outside recommendation shelves");
    CHECK(t.http.count("genre=42")==1,"Crime filter uses provider-advertised genre ID");
    for(int i=0;i<5;++i){t.key(Key::Down);t.tick();t.tick();}
    CHECK(t.shows("Crime film 35"),"scrolling reaches second catalog page and keeps server-filtered titles with thin genre metadata");
    CHECK(t.http.count("/library/sections/movies/all?X-Plex-Container-Start=25&")==1,"genre catalog prefetches next page once");
    for(int i=0;i<5;++i)t.tick();
    CHECK(t.http.count("/library/sections/movies/all?X-Plex-Container-Start=40&")==0,"catalog stops at advertised total");
}

void test_discover_filtered_catalog_isolation(){
    Rig t;t.sign_in();auto& ctx=t.app->context();
    t.http.on("GET","discover.provider.plex.tv/hubs/sections/home",200,R"({"MediaContainer":{"Hub":[{"title":"Recommended","Metadata":[{"ratingKey":"rec","type":"movie","title":"Recommendation only"}]}]}})");
    t.http.on("GET","discover.provider.plex.tv/library/sections",200,R"({"MediaContainer":{"Directory":{"key":"movies","type":"movie","title":"Movies"}}})");
    t.http.on("GET","/library/sections/movies/all?X-Plex-Container-Start=0&",200,R"({"MediaContainer":{"totalSize":3,"Metadata":[{"ratingKey":"a","title":"Catalog A","type":"movie"}]}})");
    t.http.on("GET","/library/sections/movies/all?X-Plex-Container-Start=1&",200,R"({"MediaContainer":{"totalSize":3,"Metadata":[{"ratingKey":"a","title":"Catalog A","type":"movie"}]}})");
    t.http.on("GET","/library/sections/movies/all?X-Plex-Container-Start=2&",200,R"({"MediaContainer":{"totalSize":3,"Metadata":[{"ratingKey":"b","title":"Catalog B","type":"movie"}]}})");
    ctx.nav.push(std::make_unique<screens::CatalogScreen>(ctx,false));t.tick();t.tick();
    CHECK(t.shows("Recommended")&&t.shows("Recommendation only"),"unfiltered Discover preserves recommendation shelves");
    t.key(Key::Yellow);t.key(Key::Down);t.key(Key::Ok);for(int i=0;i<10;++i)t.tick();
    CHECK(t.shows("Results")&&t.shows("Catalog A")&&t.shows("Catalog B")&&!t.shows("Recommended")&&!t.shows("Recommendation only"),"filtered Discover uses only authoritative paged catalog when available");
    CHECK(t.http.count("/library/sections/movies/all?X-Plex-Container-Start=2&")==1,"duplicate-only page does not end catalog pagination early");
    CHECK(std::count(t.r.texts.begin(),t.r.texts.end(),"Catalog A")==1,"duplicate-only page does not add another card");
    t.http.on("GET","/library/sections/movies/all?X-Plex-Container-Start=0&",200,R"({"MediaContainer":{"totalSize":0,"Metadata":[]}})");
    t.key(Key::Yellow);t.key(Key::Ok);for(int i=0;i<8;++i)t.tick();
    CHECK(t.shows("Results")&&t.shows("No matching titles")&&!t.shows("Recommendation only"),"empty authoritative catalog does not substitute recommendations");
    t.key(Key::Down);t.key(Key::Ok);CHECK(t.shows("Type")&&t.shows("Genre"),"empty catalog retains filter focus");
    t.key(Key::Up);t.key(Key::Ok);for(int i=0;i<4;++i)t.tick();
    CHECK(t.shows("Recommended")&&t.shows("Recommendation only")&&!t.shows("Results"),"clearing last filter restores original recommendation view");
}

void test_catalog_local_match(){
    Rig t;t.sign_in();auto& ctx=t.app->context();
    t.http.on("GET","discover.provider.plex.tv/library/metadata/cloud-match",200,R"({"MediaContainer":{"Metadata":[{"ratingKey":"cloud-match","title":"Alpha","type":"movie","Guid":[{"id":"imdb://tt999"}],"watchlisted":true}]}})");
    t.http.on("GET","/library/all?guid=",200,R"({"MediaContainer":{"Metadata":[{"ratingKey":"101","title":"Alpha","type":"movie","Guid":[{"id":"imdb://tt999"}]}]}})");
    plex::MediaItem cloud;cloud.rating_key="cloud-match";cloud.type="movie";cloud.title="Alpha";
    ctx.nav.push(std::make_unique<screens::CatalogScreen>(ctx,cloud));t.tick();t.tick();t.tick();
    CHECK(t.shows("Resume from 2:00")&&t.shows("A film."),"matching cloud title automatically opens playable library details");
    t.key(Key::Right);CHECK(t.shows("Start over"),"start over icon exposes its focused label");
    t.http.on("PUT","/actions/addToWatchlist",200,"");t.http.on("PUT","/actions/removeFromWatchlist",204,"");
    t.key(Key::Right);t.key(Key::Right);
    CHECK(t.shows("More")&&!t.shows("Remove from Watchlist"),"owned movie has More rather than a standalone Watchlist control");
    t.key(Key::Ok);CHECK(t.shows("Rate")&&t.shows("Remove from Watchlist"),"owned movie More offers the current Watchlist action");
    t.key(Key::Down);t.key(Key::Ok);t.tick();
    CHECK(t.http.count("/actions/removeFromWatchlist")==1&&t.http.count("ratingKey=cloud-match")>=1,"Watchlist removal uses the matched cloud identity");
    t.key(Key::Ok);CHECK(t.shows("Add to Watchlist"),"More updates to Add after successful removal");
    t.frame();t.app->on_pointer_click(960,590);t.tick();
    CHECK(t.http.count("/actions/addToWatchlist")==1,"pointer adds owned movie to Watchlist from More");
    t.key(Key::Back);CHECK(t.shows("Continue Watching"),"back from auto-matched search detail returns directly to prior screen");
}

void test_catalog_guid_fallback(){
    Rig t;t.sign_in();auto& ctx=t.app->context();
    t.http.on("GET","discover.provider.plex.tv/library/metadata/5d776b00ad5437001f79c901",200,R"({"MediaContainer":{"Metadata":{"ratingKey":"5d776b00ad5437001f79c901","title":"Alpha","type":"movie","Guid":{"id":"imdb://tt999"},"watchlisted":false}}})");
    t.http.on("GET","/library/all?guid=",200,R"({"MediaContainer":{"Metadata":[]}})");
    t.http.on("GET","/library/metadata/101",200,R"({"MediaContainer":{"Metadata":[{"ratingKey":"101","title":"Alpha","type":"movie","guid":"plex://movie/5d776b00ad5437001f79c901","summary":"Verified library copy","duration":6000000,"Media":[{"Part":[{"key":"/library/parts/55/file.mkv"}]}]}]}})");
    plex::MediaItem cloud;cloud.rating_key="5d776b00ad5437001f79c901";cloud.type="movie";cloud.title="Alpha";
    ctx.nav.push(std::make_unique<screens::CatalogScreen>(ctx,cloud));t.tick();t.tick();t.tick();
    CHECK(t.shows("Play")&&t.shows("Verified library copy"),"title search fetches local metadata and verifies primary Plex GUID");
    CHECK(t.http.count("/library/metadata/101")>=2,"local candidate hydrated before choosing it");
    t.key(Key::Back);
    t.http.on("GET","/library/metadata/101",200,kMetadata); // Same title but no identity match.
    ctx.nav.push(std::make_unique<screens::CatalogScreen>(ctx,cloud));t.tick();t.tick();
    CHECK(t.shows("Add to Watchlist")&&!t.shows("Play"),"title alone does not falsely match a different library movie");
}

void test_discover_shelf_targets(){
    Rig t;t.sign_in();auto& ctx=t.app->context();
    std::string items;
    for(int i=1;i<=6;++i){
        if(!items.empty())items+=",";
        items+=R"({"type":"movie","ratingKey":"m)"+std::to_string(i)+R"(","title":"Film )"+std::to_string(i)+R"("})";
    }
    t.http.on("GET","discover.provider.plex.tv/hubs/sections/home",200,
        R"({"MediaContainer":{"Hub":[{"title":"Films","Metadata":[)"+items+"]}]}}");
    ctx.nav.push(std::make_unique<screens::CatalogScreen>(ctx,false));t.tick();t.tick();
    CHECK(t.shows("Film 5")&&!t.shows("Film 6"),"Discover initially shows five wide cards");
    for(int i=0;i<5;++i)t.key(Key::Right);
    CHECK(t.shows("Film 6")&&!t.shows("Film 1"),"Moving to the sixth title scrolls one card");
    t.app->on_pointer_click(200,460);t.tick();
    CHECK(t.http.count("/library/metadata/m2?")==1,"The leftmost card opens its visible title after scrolling");
}

// Hold the movie response until the newer TV filter has already rendered.
// The mock intentionally delivers the cancelled response to test generation checks.
void test_discover_late_page() {
    using namespace std::chrono_literals;
    struct DeferredHttp final : FakeHttp {
        std::promise<net::Cancelled> started;
        std::promise<void> release;
        net::HttpResponse send(const net::HttpRequest& request) override {
            if (request.url.find("/library/sections/old/all?")!=std::string::npos) {
                started.set_value(request.cancelled);
                release.get_future().wait_for(5s);
            }
            return FakeHttp::send(request);
        }
    } http;
    http.on("GET","/resources",200,kResources);
    http.on("GET","/identity",200,R"({"MediaContainer":{"machineIdentifier":"srv-1"}})");
    http.on("GET","/library/sections",200,kSections);
    http.on("GET","/hubs?",200,kHubs);
    http.on("GET","discover.provider.plex.tv/hubs/sections/home",200,R"({"MediaContainer":{"Hub":[]}})");
    http.on("GET","discover.provider.plex.tv/library/sections",200,R"({"MediaContainer":{"Directory":[{"key":"old","title":"Movies","type":"movie"},{"key":"new","title":"Shows","type":"show"}]}})");
    http.on("GET","/library/sections/old/all?",200,R"({"MediaContainer":{"totalSize":1,"Metadata":[{"ratingKey":"m","type":"movie","title":"Late movie"}]}})");
    http.on("GET","/library/sections/new/all?",200,R"({"MediaContainer":{"totalSize":100,"Metadata":[{"ratingKey":"s","type":"show","title":"New show"}]}})");
    app::MemoryStorage storage;
    storage.write("auth.json",R"({"clientId":"c1","token":"good","serverId":"srv-1"})");
    NullRenderer renderer;
    app_test::FrameEngine player{0};
    util::Executor exec(2);
    app::App app(exec,http,renderer,storage,player,plex::ClientIdentity{});
    auto wait_for=[&](auto ready){
        const auto limit=std::chrono::steady_clock::now()+3s;
        do {
            app.tick(0);
            if (ready()) return true;
            std::this_thread::sleep_for(1ms);
        } while (std::chrono::steady_clock::now()<limit);
        return false;
    };
    app.start();
    CHECK(wait_for([&]{return dynamic_cast<screens::HomeScreen*>(app.top())&&exec.idle();}),"Home ready for concurrent paging");
    auto& ctx=app.context();
    ctx.nav.push(std::make_unique<screens::CatalogScreen>(ctx,false));
    app.tick(0);
    CHECK(wait_for([&]{return exec.idle();}),"Initial Discover request completed");
    auto started=http.started.get_future();
    for(auto key:{Key::Yellow,Key::Down,Key::Ok})app.on_key(key);
    bool pending=wait_for([&]{return started.wait_for(0ms)==std::future_status::ready;});
    CHECK(pending,"Movie page is pending");
    if (pending) {
        auto cancelled=started.get();
        for(auto key:{Key::Yellow,Key::Down,Key::Ok})app.on_key(key);
        CHECK(cancelled&&cancelled(),"Switching media type cancels the previous page");
        CHECK(wait_for([&]{app.draw();return renderer.has("New show");}),"TV page renders before the old response arrives");
    }
    http.release.set_value();
    CHECK(wait_for([&]{return exec.idle();}),"Repeated responses eventually stop paging");
    app.draw();
    CHECK(http.count("/library/sections/new/all?")==4&&renderer.has("New show")&&!renderer.has("Late movie"),
          "Late results cannot change the active grid or restart a repeating source");
    exec.stop();
}
}  // namespace

void run_discover_app_tests() {
    test_discover_filters();
    test_discover_sorted_retry();
    test_discover_retry();
    test_discover_pagination();
    test_discover_catalog_genre_pages();
    test_discover_filtered_catalog_isolation();
    test_catalog_local_match();
    test_catalog_guid_fallback();
    test_discover_shelf_targets();
    test_discover_late_page();
}
