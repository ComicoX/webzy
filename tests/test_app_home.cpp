#include "app_rig.h"
#include "app/home_shelves.h"
#include "check.h"
#include "ui/widgets.h"
#include <algorithm>
#include "util/utf8.h"

namespace {
using app_test::Rig;
using ui::Key;

void test_home_discovery(){
    Rig t;
    t.http.on("GET","/hubs?count=12",200,R"({"MediaContainer":{"Hub":[{"title":"Recently Added Movies","hubIdentifier":"movie.recentlyadded","Metadata":[{"ratingKey":"101","type":"movie","title":"Alpha"}]},{"title":"Recently Added TV","hubIdentifier":"tv.recentlyadded","Metadata":[{"ratingKey":"90","type":"show","title":"Show A"}]}]}})");
    t.sign_in();
    CHECK(t.shows("Continue Watching")&&!t.shows("Recently Added Movies"),"default Home displays only Continue Watching shelf");
    t.key(Key::Down);t.key(Key::Down);
    CHECK(t.shows("Recently Added Movies"),"down navigates to discovery");
    t.key(Key::Ok);t.tick();CHECK(t.shows("A film."),"discovery card opens movie detail");
    t.key(Key::Back);t.key(Key::Down);
    CHECK(t.shows("Recently Added TV"),"next hub scrolls into view");
    t.key(Key::Yellow);CHECK(!t.shows("Hide this shelf"),"home no longer opens shelf management");
    auto& ctx=t.app->context();ctx.nav.push(std::make_unique<screens::SettingsScreen>(ctx));t.tick();
    t.key(Key::Left);for(int i=0;i<3;++i)t.key(Key::Down);t.key(Key::Right);
    CHECK(t.shows("Home shelves"),"home recommendations managed in interface settings");
}

void test_dynamic_home_shelves(){
    using namespace app::home;
    app::MemoryStorage storage;
    app::PlaybackSettings prefs;
    const provider::Scope scope{provider::Kind::Plex,"server","profile"},other{provider::Kind::Plex,"other","profile"};
    const auto christmas=hub_key(scope.key(),"season.christmas"),autumn=hub_key(scope.key(),"season.autumn"),regular=hub_key(scope.key(),"regular");
    prefs.hidden_home_hubs={"season.christmas"};
    CHECK(!visible(prefs,christmas)&&visible(prefs,autumn),"legacy hidden seasonal row migrates without hiding new rows");
    set_visible(prefs,christmas,false);prefs.home_shelf_order={regular,christmas,autumn};
    prefs.home_shelf_order=merge_order(prefs.home_shelf_order,{autumn,regular});
    CHECK(prefs.home_shelf_order==std::vector<std::string>({autumn,christmas,regular}),"absent seasonal row retains ordering slot");
    const auto library=custom_key({scope,provider::Resource::Library,"1"},false),collection=custom_key({scope,provider::Resource::Item,"7"},true);
    CHECK(!visible(prefs,library)&&custom_ref(library,scope).valid()&&!custom_ref(library,other).valid()&&custom_ref(collection,scope).resource==provider::Resource::Item,"custom shelves opt in and use scoped identities");
    set_visible(prefs,library,true);app::save_profile_settings(storage,"a",prefs,false);
    auto saved=app::load_profile_settings(storage,"a");CHECK(visible(saved,library)&&!visible(saved,christmas)&&visible(app::load_profile_settings(storage,"b"),christmas),"shelf preferences persist per profile");
    Rig t;
    t.http.on("GET","/hubs/promoted",200,R"({"MediaContainer":{"Hub":[{"title":"Christmas movies","hubIdentifier":"season.christmas","Metadata":[{"ratingKey":"901","type":"movie","title":"Holiday film"}]},{"title":"Popular films","hubIdentifier":"regular","Metadata":[{"ratingKey":"902","type":"movie","title":"Popular film"}]}]}})");
    t.http.on("GET","/library/sections/1/collections",200,R"({"MediaContainer":{"totalSize":1,"Metadata":[{"ratingKey":"601","type":"collection","title":"Movie Night"}]}})");
    t.http.on("GET","/library/sections/2/collections",200,R"({"MediaContainer":{"totalSize":0,"Metadata":[]}})");
    t.sign_in();auto& ctx=t.app->context();auto* home=dynamic_cast<screens::HomeScreen*>(t.app->top());
    CHECK(home!=nullptr,"Home loads before shelf editor");if(!home)return;
    auto find=[&](const std::string& title){return std::find_if(ctx.home_shelves.begin(),ctx.home_shelves.end(),[&](const auto& entry){return entry.second==title;});};
    auto seasonal=find("Christmas movies");CHECK(seasonal!=ctx.home_shelves.end(),"Home inventory discovers provider seasonal shelf");if(seasonal==ctx.home_shelves.end())return;
    const auto key=seasonal->first;auto open_editor=[&]{ctx.nav.push(std::make_unique<screens::SettingsScreen>(ctx));t.tick();t.key(Key::Left);for(int i=0;i<3;++i)t.key(Key::Down);t.key(Key::Right);t.key(Key::Ok);for(int i=0;i<3;++i)t.tick();};
    open_editor();CHECK(t.shows("Home shelves")&&t.shows("Christmas movies")&&t.shows("Movie Night"),"editor lists actual recommendations and collection choices");
    auto toggle=[&](const std::string& title){t.frame();const int y=t.r.text_y(title);CHECK(y>=0,"visible editor row: "+title);if(y>=0){t.app->on_pointer_click(1250,y+20);t.tick();}};
    toggle("Christmas movies");t.key(Key::Back);CHECK(visible(ctx.settings,key),"Back discards draft hide");t.key(Key::Back);
    open_editor();toggle("Christmas movies");t.key(Key::Green);CHECK(!visible(ctx.settings,key),"Apply saves exact seasonal shelf visibility");t.key(Key::Back);
    t.http.on("GET","/hubs/promoted",200,R"({"MediaContainer":{"Hub":[{"title":"Autumn movies","hubIdentifier":"season.autumn","Metadata":[{"ratingKey":"903","type":"movie","title":"Autumn film"}]}]}})");
    home->refresh_home_media();for(int i=0;i<4;++i)t.tick();CHECK(find("Christmas movies")==ctx.home_shelves.end()&&find("Autumn movies")!=ctx.home_shelves.end(),"current shelf inventory drops departed seasonal rows and discovers new ones");
    CHECK(!visible(ctx.settings,key),"seasonal hide preference survives disappearance");
    t.http.on("GET","/hubs/promoted",200,R"({"MediaContainer":{"Hub":[{"title":"Christmas favourites","hubIdentifier":"season.christmas","Metadata":[{"ratingKey":"901","type":"movie","title":"Holiday film"}]}]}})");
    home->refresh_home_media();for(int i=0;i<4;++i)t.tick();auto returned=find("Christmas favourites");CHECK(returned!=ctx.home_shelves.end()&&returned->first==key&&!visible(ctx.settings,key),"renamed returning shelf retains stable hidden preference");
}

void test_home_recent_dedup_and_drawer(){
    Rig t;
    t.http.on("GET","/hubs?count=12",200,R"({"MediaContainer":{"Hub":[{"title":"Recently Added Movies","hubIdentifier":"movie.recentlyadded","Metadata":[{"ratingKey":"101","type":"movie","title":"Alpha"},{"ratingKey":"101","type":"movie","title":"Duplicate movie"}]},{"title":"Recently Added TV","hubIdentifier":"tv.recentlyadded","Metadata":[{"ratingKey":"90","type":"show","title":"Show A"},{"ratingKey":"204","type":"episode","grandparentRatingKey":"90","title":"Duplicate episode"}]}]}})");
    t.sign_in();t.key(Key::Down);t.key(Key::Down);
    CHECK(!t.shows("Duplicate movie")&&!t.shows("View details  >"),"Home removes duplicate recent movies and big details button");
    t.key(Key::Down);CHECK(!t.shows("Duplicate episode"),"Home deduplicates recent episodes against their show");
    t.key(Key::Left);CHECK(t.shows("Settings")&&t.shows("Search"),"Left from first card opens drawer");
    t.key(Key::Right);CHECK(!t.shows("Settings"),"Right closes drawer and returns to card navigation");
}

void test_home_layout_and_profiles(){
    Rig t;
    t.http.on("GET","/hubs?count=12",200,R"({"MediaContainer":{"Hub":[{"title":"Recommended","hubIdentifier":"recommend","Metadata":[{"ratingKey":"999","type":"movie","title":"Recommended title"}]},{"title":"Recently Added Movies","hubIdentifier":"movie.recentlyadded","Metadata":[{"ratingKey":"101","type":"movie","title":"Recent A"}]},{"title":"Recently Added Movies","hubIdentifier":"other.recent","Metadata":[{"ratingKey":"102","type":"movie","title":"Recent B"}]}]}})");
    t.sign_in();auto& ctx=t.app->context();
    CHECK(ctx.settings.home_rows==1&&t.shows("Continue Watching")&&!t.shows("Recently Added Movies"),"default one Home shelf");
    ctx.settings.home_rows=2;ctx.save_settings();t.frame();
    CHECK(t.r.has("Continue Watching")&&t.r.has("Recently Added Movies")&&!t.r.has("Recommended"),"recent shelf immediately follows continue watching");
    ctx.settings.home_rows=3;ctx.save_settings();t.frame();
    CHECK(t.r.has("Continue Watching")&&t.r.has("Recently Added Movies")&&t.r.has("Recommended")&&std::count(t.r.texts.begin(),t.r.texts.end(),"Recently Added Movies")==1,"three rows deduplicate shelves and preserve priority");
    CHECK(!t.r.has("CONTINUE WATCHING")&&t.app->context().stored_settings().home_rows==3,"three rows hide preview and persist");
    t.http.on("GET","/home/users",200,kHomeUsers);ctx.auth.profile_uuid="u-admin";ctx.settings.admin_profile=ctx.plex_settings_profile("u-admin");ctx.save_settings();
    ctx.nav.push(std::make_unique<screens::SettingsScreen>(ctx));t.tick();t.key(Key::Left);for(int i=0;i<5;++i)t.key(Key::Down);t.key(Key::Right);t.key(Key::Ok);t.tick();
    CHECK(t.shows("Profile management")&&t.shows("Kids")&&t.shows("Visible"),"settings loads profile visibility choices");
    t.key(Key::Down);t.key(Key::Ok);t.key(Key::Green);CHECK(t.app->context().stored_settings().hidden_profiles==std::vector<std::string>{ctx.plex_settings_profile("u-kid")},"profile hide persists by scoped identity");
    t.key(Key::Back);ctx.nav.push(std::make_unique<screens::ProfileScreen>(ctx,false));t.tick();t.tick();
    CHECK(t.shows("Cosmin")&&!t.shows("Kids"),"hidden profile excluded from picker");
    t.key(Key::Back);
    ctx.nav.push(std::make_unique<screens::SettingsScreen>(ctx));t.tick();t.key(Key::Left);for(int i=0;i<5;++i)t.key(Key::Down);t.key(Key::Right);t.key(Key::Ok);t.tick();t.key(Key::Down);t.key(Key::Ok);t.key(Key::Green);
    CHECK(t.app->context().stored_settings().hidden_profiles.empty(),"restore hidden profile persists");
}
void test_cloud_home_shelves(){
    std::chrono::steady_clock::time_point now{};
    Rig t;
    t.app->context().steady_now = [&]{ return now; };
    t.http.on("GET","discover.provider.plex.tv/hubs/sections/home",200,R"({"MediaContainer":{"Hub":[{"title":"Trending movies","hubIdentifier":"trending","Metadata":[{"ratingKey":"cloud-a","type":"movie","title":"Cloud movie"}]},{"title":"Followers’ Favorites","hubIdentifier":"followersFavorites","Metadata":[{"ratingKey":"social-a","type":"movie","title":"Social movie"}]}]}})");
    t.http.on("GET","discover.provider.plex.tv/library/sections/watchlist/all",200,R"({"MediaContainer":{"Metadata":[{"ratingKey":"cloud-b","type":"show","title":"Cloud show"}]}})");
    t.http.on("GET","discover.provider.plex.tv/library/metadata/cloud-a",200,R"({"MediaContainer":{"Metadata":[{"ratingKey":"cloud-a","type":"movie","title":"Cloud movie","summary":"Unowned movie synopsis","watchlisted":false}]}})");
    t.sign_in();t.tick();
    t.key(Key::Down);t.key(Key::Down);t.key(Key::Down);
    CHECK(t.shows("Trending movies")&&t.shows("Cloud movie"),"Discover shelf visible after local recently added");
    CHECK(std::none_of(t.app->context().home_shelves.begin(),t.app->context().home_shelves.end(),[](const auto& h){return h.first.find("followersFavorites")!=std::string::npos;}),"Followers Favorites excluded from Home shelves and visibility options");
    t.key(Key::Ok);t.tick();
    CHECK(t.shows("Unowned movie synopsis")&&t.shows("Add to Watchlist"),"home cloud title opens hydrated cloud detail");
    CHECK(t.http.count("discover.provider.plex.tv/library/metadata/cloud-a")==1,"cloud home item uses provider metadata");
    t.key(Key::Back);t.key(Key::Down);
    CHECK(t.http.count("discover.provider.plex.tv/hubs/sections/home")==1,"returning Home reuses scoped Discover shelves");
    CHECK(!t.shows("Your Watchlist")&&!t.shows("Cloud show"),"Watchlist excluded from home shelves");
    const std::string endpoint="discover.provider.plex.tv/hubs/sections/home";
    t.http.fail(endpoint);
    now+=std::chrono::minutes(5);
    for(int i=0;i<8;++i)t.tick();
    CHECK(t.http.count(endpoint)==2&&t.shows("Cloud movie"),"Transient failure preserves Home shelves without a retry loop");
    now+=std::chrono::seconds(30);
    t.http.on("GET",endpoint,200,R"({"MediaContainer":{"Hub":[{"title":"Trending movies","hubIdentifier":"trending","Metadata":[{"ratingKey":"next","type":"movie","title":"New arrival"}]}]}})");
    t.tick();t.tick();
    CHECK(t.http.count(endpoint)==3&&t.shows("New arrival"),"Home automatically refreshes after retry delay");
    now+=std::chrono::minutes(5);
    t.http.on("GET",endpoint,401,"");
    t.tick();t.tick();
    CHECK(!t.shows("New arrival"),"Authorization failure removes cloud shelves");
}

void test_home_drawer_refresh(){
    Rig t;
    t.http.on("GET","/hubs/promoted",200,R"({"MediaContainer":{"Hub":[{"title":"Christmas movies","hubIdentifier":"season.christmas","Metadata":[{"ratingKey":"901","type":"movie","title":"Holiday film"}]}]}})");
    t.sign_in();
    auto* home=dynamic_cast<screens::HomeScreen*>(t.app->top());
    CHECK(home,"Home opens before drawer refresh");
    if(!home)return;
    for(int i=0;i<8&&!t.shows("Christmas movies");++i)t.key(Key::Down);
    CHECK(t.shows("Christmas movies"),"Seasonal shelf is reachable by remote");
    t.key(Key::Left);
    CHECK(t.shows("Search"),"Left opens drawer on seasonal shelf");
    home->refresh_home_media();
    for(int i=0;i<4;++i)t.tick();
    t.key(Key::Back);
    CHECK(t.shows("Christmas movies")&&t.shows("1 / 1"),"Drawer returns to focused shelf after asynchronous refresh");
}

void test_home_partial_focus(){
    for (int rows : {1,2,3}) {
        Rig t;
        t.http.on("GET","/hubs/promoted",200,R"({"MediaContainer":{"Hub":[{"title":"Films","hubIdentifier":"films","Metadata":[{"ratingKey":"901","type":"movie","title":"Other"}]}]}})");
        t.http.on("GET","/library/sections/1/all",200,R"({"MediaContainer":{"Metadata":[{"ratingKey":"801","type":"movie","title":"First"},{"ratingKey":"802","type":"movie","title":"Keep"}]}})");
        t.sign_in();
        auto& ctx=t.app->context();
        ctx.settings.home_rows=rows;
        auto* home=dynamic_cast<screens::HomeScreen*>(t.app->top());
        CHECK(home,"Home opens with a Recently Added fallback");
        if(!home)return;
        home->focus_hit(20001);
        CHECK(t.shows("2 / 2"),"Second fallback card selected");
        t.http.on("GET","/library/sections/1/all",200,R"({"MediaContainer":{"Metadata":[{"ratingKey":"802","type":"movie","title":"Keep"},{"ratingKey":"801","type":"movie","title":"First"}]}})");
        home->refresh_home_media();
        t.tick();
        CHECK(t.shows("2 / 2"),"Partial promoted response keeps the fallback and its column");
        t.tick();t.tick();
        CHECK(t.shows("1 / 2")&&!t.shows("1 / 1"),"Reordered fallback keeps exactly one focused card");
        t.key(Key::Left);
        ctx.settings.show_playlists=false;
        for(int i=0;i<18;++i)t.key(Key::Down);
        ctx.settings.show_playlists=true;
        t.key(Key::Ok);
        CHECK(dynamic_cast<screens::SettingsScreen*>(t.app->top()),"A drawer insertion preserves Settings activation");
        const auto key=app::home::custom_key({ctx.catalog()->scope(),provider::Resource::Library,"1"},false);
        ctx.settings.home_shelf_order={key};
        app::home::set_visible(ctx.settings,key,true);
        t.key(Key::Back);t.tick();t.tick();
        home->focus_hit(20001);
        CHECK(t.shows("2 / 2"),"Custom shelf is selectable");
        t.frame();t.app->on_pointer_click(100,60);t.tick();t.key(Key::Ok);
        CHECK(dynamic_cast<screens::SettingsScreen*>(t.app->top()),"Return to Settings from a custom shelf");
        app::home::set_visible(ctx.settings,key,false);
        t.key(Key::Back);t.tick();t.tick();
        CHECK(t.shows("2 / 2")&&t.shows_part("Recently Added"),"Hiding a custom shelf preserves the scoped item on another row");
    }
}
void test_home_scaled_layout() {
    for (const std::string title : {
        "Întoarcerea călătorului prin ținuturile îndepărtate și munții înzăpeziți ai copilăriei",
        "星空の彼方へ続く長い旅物語夜明けの光を追いかける人々の記録星空の彼方へ続く長い旅",
        "București 東京 서울 · Întâlnire la răsăritul soarelui — A long journey across the night sky"}) {
        NullRenderer renderer;
        ui::draw_title_block(renderer,title,{80,172,1030,76},60);
        CHECK(renderer.texts.size()==2,"Long preview titles wrap onto two lines");
        for(size_t n=0;n<renderer.texts.size();++n){
            const auto box=renderer.text_boxes[n];
            std::string_view text=renderer.texts[n];
            CHECK(renderer.text_width(text,box.h)<=box.w && box.y+box.h<=248,"Title stays above metadata");
            while(!text.empty()){
                uint32_t cp=0;
                const auto bytes=util::read_utf8(text,cp);
                CHECK(bytes>0,"Title truncation keeps complete UTF-8 characters");
                if(!bytes)break;
                text.remove_prefix(bytes);
            }
        }
    }
    for(int width:{1920,1280}) {
        Rig t;
        t.sign_in();
        auto logical=[&](int coordinate){return (coordinate*width/ui::kScreenW)*ui::kScreenW/width;};
        for(int rows:{1,2,3}){
            t.app->context().settings.home_rows=rows;
            t.frame();
            const auto y=t.r.text_y("Continue Watching")+110;
            t.app->on_pointer_move(logical(200),logical(y));
            t.frame();
            const auto rings=std::count_if(t.r.rounded.begin(),t.r.rounded.end(),[](const auto& shape){
                return shape.first.w==344 && shape.first.h==200 && shape.second.r==ui::theme::kText.r;
            });
            CHECK(rings==1,"Exactly one card has the bright focus ring");
            t.app->on_pointer_click(logical(422),logical(y));t.tick();
            CHECK(dynamic_cast<screens::HomeScreen*>(t.app->top()),"Gap between cards is not clickable");
        }
        t.app->on_pointer_click(logical(110),logical(67));t.tick();
        CHECK(t.shows("Search"),"Menu target opens the drawer at scaled pointer coordinates");
        t.app->on_pointer_click(logical(60),logical(158));t.tick();
        CHECK(dynamic_cast<screens::SearchScreen*>(t.app->top()),"Drawer icon shares its row's hit target");
    }
}
}  // namespace

void run_home_app_tests() {
    test_home_discovery();
    test_dynamic_home_shelves();
    test_home_recent_dedup_and_drawer();
    test_home_layout_and_profiles();
    test_cloud_home_shelves();
    test_home_drawer_refresh();
    test_home_partial_focus();
    test_home_scaled_layout();
}
