#include "app_rig.h"
#include "check.h"
#include "plex/parse.h"
#include "ui/widgets.h"
#include <algorithm>

namespace {
using app_test::Rig;
using ui::Key;

void test_collection_playlist_visibility(){
    Rig t;t.sign_in();auto& c=t.app->context();
    CHECK(!c.settings.show_collections&&!c.settings.show_playlists,"both navigation entries hidden by default");
    t.key(Key::Ok);CHECK(!t.shows("Playlists"),"playlist drawer entry hidden on first launch");
    for(int i=0;i<20;++i)t.key(Key::Down);
    t.key(Key::Ok);CHECK(t.shows("Settings"),"settings accessible with both navigation entries hidden");
    t.key(Key::Left);for(int i=0;i<3;++i)t.key(Key::Down);t.key(Key::Right);
    for(int i=0;i<3;++i)t.key(Key::Down);
    t.key(Key::Ok);
    CHECK(c.settings.show_collections&&!c.settings.show_playlists,"remote enables collections independently");
    t.frame();const int enable_y=t.r.text_y("Show Playlists");
    if(enable_y>=0)t.app->on_pointer_click(700,enable_y+10);
    const auto enabled=t.app->context().stored_settings();
    CHECK(enabled.show_collections&&enabled.show_playlists,"pointer enables playlists and both settings persist");
    t.key(Key::Back);t.key(Key::Ok);CHECK(t.shows("Playlists"),"playlist drawer entry visible after enabling");
    for(int i=0;i<20;++i)t.key(Key::Down);
    t.key(Key::Ok);CHECK(t.shows("Settings"),"settings opens from drawer");
    t.key(Key::Left);for(int i=0;i<3;++i)t.key(Key::Down);t.key(Key::Right);
    for(int i=0;i<3;++i)t.key(Key::Down);
    CHECK(t.shows("Show Collections")&&t.shows("Show Playlists"),"independent controls in Interface");
    t.key(Key::Ok);
    CHECK(!c.settings.show_collections&&c.settings.show_playlists,"remote hides collections only");
    t.frame();const int y=t.r.text_y("Show Playlists");
    if(y>=0)t.app->on_pointer_click(700,y+10);
    auto saved=t.app->context().stored_settings();
    CHECK(!saved.show_collections&&!saved.show_playlists,"pointer hides playlists and both settings persist");
    t.key(Key::Back);t.key(Key::Ok);
    CHECK(t.shows("Settings")&&!t.shows("Playlists"),"hidden playlist absent from drawer");
    t.key(Key::Ok);CHECK(t.shows("Video quality"),"drawer keeps Settings focused after visibility changes");
    t.key(Key::Back);t.key(Key::Ok);for(int i=0;i<20;++i)t.key(Key::Up);
    for(int i=0;i<3;++i)t.key(Key::Down);
    t.key(Key::Ok);t.tick();
    CHECK(t.shows("Filters / sort")&&!t.shows("Collections"),"hidden collections leaves normal library filters");
    t.frame();t.app->on_pointer_click(1100,125);t.tick();
    CHECK(t.shows("Filters / sort")&&!t.shows("Collections"),"hidden collection control has no pointer hit");
    t.key(Key::Up);t.key(Key::Left);t.key(Key::Ok);
    CHECK(t.shows("Sort")&&t.http.count("/library/sections/1/collections")==0,"remote cannot focus hidden collections; filters still open");
    t.key(Key::Back);t.key(Key::Back);t.key(Key::Ok);for(int i=0;i<20;++i)t.key(Key::Down);t.key(Key::Ok);
    t.key(Key::Left);for(int i=0;i<3;++i)t.key(Key::Down);t.key(Key::Right);
    for(int i=0;i<4;++i)t.key(Key::Down);
    t.key(Key::Ok);
    CHECK(!c.settings.show_collections&&c.settings.show_playlists,"restore playlists independently");
    t.key(Key::Up);t.key(Key::Ok);
    saved=t.app->context().stored_settings();
    CHECK(saved.show_collections&&saved.show_playlists,"restore both visibility settings");
    t.key(Key::Back);t.key(Key::Ok);CHECK(t.shows("Playlists"),"playlist entry returns without restart");
    for(int i=0;i<20;++i)t.key(Key::Up);
    for(int i=0;i<3;++i)t.key(Key::Down);
    t.key(Key::Ok);t.tick();
    CHECK(t.shows("Collections"),"collection button returns without restart");
}

void test_collections_and_playlists(){
    using Group=plex::PlexServer::Group;
    auto page=[](const std::string& entries,int total,int offset){
        return R"({"MediaContainer":{"totalSize":)"+std::to_string(total)+",\"offset\":"+std::to_string(offset)+",\"Metadata\":["+entries+"]}}";
    };
    const std::string movie=R"({"ratingKey":"801","type":"movie","title":"Playlist Movie","year":2024,"duration":120000,"playlistItemID":100,"Media":[{"Part":[{"key":"/library/parts/801/file.mkv"}]}]})";
    const std::string episode=R"({"ratingKey":"802","type":"episode","title":"Playlist Episode","grandparentTitle":"Playlist Show","grandparentRatingKey":"800","parentIndex":2,"index":3,"duration":120000,"viewOffset":42000,"playlistItemID":101,"Media":[{"Part":[{"key":"/library/parts/802/file.mkv"}]}]})";
    std::string repeated=movie;repeated.replace(repeated.find("100,"),4,"102,");
    {
        Rig t;t.app->context().settings.show_collections=true;t.app->context().save_settings();t.sign_in();
        t.http.on("GET","/library/sections/1/collections",200,page(R"({"ratingKey":601,"type":"collection","title":"Movie Night","thumb":"/library/collections/601/composite/1","leafCount":2})",1,0));
        t.http.on("GET","/library/collections/601/items?X-Plex-Container-Start=0",200,page(R"({"ratingKey":"101","type":"movie","title":"Alpha"})",2,0));
        t.http.on("GET","/library/collections/601/items?X-Plex-Container-Start=1",200,page(R"({"ratingKey":"90","type":"show","title":"Show A"})",2,1));
        t.key(Key::Ok);for(int i=0;i<3;++i)t.key(Key::Down);t.key(Key::Ok);t.tick();
        CHECK(t.shows("Collections")&&t.shows("Filters / sort"),"library retains filters alongside Collections");
        t.key(Key::Up);t.key(Key::Left);t.key(Key::Ok);t.tick();
        CHECK(t.shows("Movie Night")&&t.shows("Movies · Collections"),"remote opens library-scoped collections");
        t.frame();t.app->on_pointer_click(180,280);t.tick();
        CHECK(t.shows("Movie Night")&&t.shows("Alpha")&&t.shows("Show A")&&t.http.count("/library/collections/601/items?")==2,"collection contents follow server order and paging");
        t.key(Key::Ok);t.tick();CHECK(t.shows("A film."),"collection member opens normal movie details");
        t.key(Key::Back);t.tick();CHECK(t.shows("Movie Night")&&t.shows("Alpha"),"Back restores collection contents");
        t.key(Key::Back);t.tick();CHECK(t.shows("Movies · Collections"),"Back restores library collection list");
    }
    auto open_playlist=[&](Rig& t,int seconds){
        auto& c=t.app->context();c.settings.show_playlists=true;c.save_settings();t.sign_in();c.settings.autoplay_next=true;c.settings.autoplay_countdown=seconds;
        t.http.on("GET","/playlists?playlistType=video",200,page(R"({"ratingKey":"701","type":"playlist","title":"Weekend Mix","playlistType":"video","composite":"/playlists/701/composite/1","leafCount":3},{"ratingKey":"702","type":"playlist","title":"Music only","playlistType":"audio"})",2,0));
        t.http.on("GET","/playlists/701/items?X-Plex-Container-Start=0",200,page(movie+","+episode,3,0));
        t.http.on("GET","/playlists/701/items?X-Plex-Container-Start=2",200,page(repeated,3,2));
        t.http.on("GET","/library/metadata/801",200,page(movie,1,0));
        t.http.on("GET","/library/metadata/802",200,page(episode,1,0));
        t.key(Key::Ok);for(int i=0;i<5;++i)t.key(Key::Down);t.key(Key::Ok);t.tick();
        CHECK(t.shows("Playlists")&&t.shows("Weekend Mix")&&!t.shows("Music only"),"drawer opens only video playlists");
        t.key(Key::Ok);t.tick();
        CHECK(t.shows("Play all")&&t.shows("Playlist Movie")&&t.shows("Playlist Show")&&t.shows("3 items"),"playlist contents preserve server order including repeated titles");
        CHECK(t.http.count("/playlists/701/items?")==2,"playlist snapshot loads all reported pages");
    };
    auto settle=[](Rig& t){for(int i=0;i<6;++i)t.tick();};
    auto eof=[&](Rig& t){t.player.seek_ms(t.player.duration_ms()-1);t.tick(1);settle(t);};
    {
        Rig t;open_playlist(t,5);const int leaf_requests=t.http.count("/allLeaves");
        t.key(Key::Up);t.key(Key::Ok);settle(t);
        CHECK(t.player.last_url.find("/801/")!=std::string::npos&&t.player.state()==webzy::PlaybackState::Playing,"Play all starts first playlist entry");
        eof(t);CHECK(t.shows("UP NEXT")&&t.shows("Playlist Episode")&&t.shows("Weekend Mix")&&t.shows("Playing in 5 seconds"),"movie completion offers playlist episode rather than same-show sequence");
        t.key(Key::Ok);settle(t);
        CHECK(t.player.last_url.find("/802/")!=std::string::npos&&t.player.position_ms()==0&&t.http.count("/allLeaves")==leaf_requests,"playlist uses exact server order and overrides episode neighbors");
        t.key(Key::Down);for(int i=0;i<7;++i)t.key(Key::Right);t.key(Key::Ok);
        CHECK(t.shows("Play queue")&&t.shows("Weekend Mix")&&t.shows("Playlist Episode")&&t.shows_part("Now playing"),"mixed playlist queue shows active entry");
        t.key(Key::Down);t.key(Key::Ok);settle(t);
        CHECK(t.player.last_url.find("/801/")!=std::string::npos,"queue selection plays repeated movie at its later position");
        t.key(Key::Down);for(int i=0;i<5;++i)t.key(Key::Right);
        CHECK(t.shows("Previous item"),"playlist uses generic neighbor controls");
        t.key(Key::Ok);settle(t);CHECK(t.player.last_url.find("/802/")!=std::string::npos,"Previous item selects exact earlier occurrence");
        eof(t);t.tick(5000);settle(t);CHECK(t.player.last_url.find("/801/")!=std::string::npos,"countdown advances from episode to repeated movie");
        eof(t);CHECK(t.player.state()==webzy::PlaybackState::Idle&&!t.shows("UP NEXT")&&t.shows("Weekend Mix"),"last repeated movie does not wrap playlist to first occurrence");
    }
    {
        Rig t;open_playlist(t,0);t.key(Key::Ok);settle(t);
        t.http.on("POST","/:/timeline",200,R"({"MediaContainer":{"terminationCode":2001,"terminationText":"Playlist stop"}})");eof(t);
        CHECK(t.shows("Playlist stop")&&t.player.last_url.find("/801/")!=std::string::npos&&!t.shows("UP NEXT"),"administrator termination prevents playlist autoplay");
    }
    {
        Rig t;open_playlist(t,0);t.frame();t.app->on_pointer_click(650,280);settle(t);
        CHECK(t.player.last_url.find("/801/")!=std::string::npos,"pointer starts selected repeated playlist entry");
        eof(t);CHECK(t.player.state()==webzy::PlaybackState::Idle&&!t.shows("UP NEXT"),"selected last entry has no successor");
    }
    {
        FakeHttp http;plex::PlexServer srv(http,plex::ClientIdentity{},"https://pms.example","server-token");
        http.on("GET","/library/sections/1/collections",200,page(movie,1,0));
        http.on("GET","/library/sections/1/all",200,page(R"({"ratingKey":"601","type":"collection","title":"Typed collection"})",1,0));
        auto groups=srv.group_items(Group::Collections,"1");
        CHECK(groups&&groups->size()==1&&groups->front().rating_key=="601"&&http.count("type=18")==1,"collection listing falls back to typed library metadata instead of treating movies as collections");
        http.on("GET","/library/collections/601/items",404,"");http.on("GET","/library/metadata/601/children",200,page(movie,1,0));
        auto collection=srv.group_items(Group::CollectionItems,"601");CHECK(collection&&collection->size()==1,"collection legacy children fallback");
        http.on("GET","/playlists/701/items",200,R"({"MediaContainer":{"totalSize":2,"Metadata":[{"ratingKey":"801","type":"movie","playlistItemID":"100"}]}})");
        auto repeated_page=srv.group_items(Group::PlaylistItems,"701");CHECK(!repeated_page,"repeated playlist page fails rather than inventing entries");
        auto count=http.log.size();auto cancelled=srv.group_items(Group::Playlists,"",[]{return true;});CHECK(!cancelled&&http.log.size()==count,"cancelled group fetch does not start network request");
        auto parsed=plex::parse_item(*util::parse_json(R"({"type":"playlist","ratingKey":701,"playlistType":"video","composite":"/playlists/701/composite/1"})"));
        CHECK(parsed.rating_key=="701"&&parsed.thumb=="/playlists/701/composite/1"&&parsed.playlist_type=="video","playlist composite and identity parsed");
    }
}

void test_playlist_management(){
    namespace pl=provider::playlist;using A=pl::Action;using Group=plex::PlexServer::Group;
    auto page=[](const std::string& items,int n){return std::string(R"({"MediaContainer":{"offset":0,"totalSize":)")+std::to_string(n)+",\"Metadata\":["+items+"]}}";};
    const std::string list=R"({"type":"playlist","ratingKey":"701","title":"Weekend","playlistType":"video","smart":0})";
    const std::string item=R"({"type":"movie","ratingKey":"801","title":"Movie","playlistItemID":"100"})";
    const std::string repeated=R"({"type":"movie","ratingKey":"801","title":"Movie","playlistItemID":"101"})";
    const provider::Scope scope{provider::Kind::Plex,"pms","viewer"};
    FakeHttp http;plex::PlexServer server(http,plex::ClientIdentity{},"https://pms.example","server-token","Plex",scope);
    http.on("GET","/playlists?",200,page(list,1));http.on("GET","/playlists/701/items?",200,page(item+","+repeated,2));
    http.on("GET","/library/metadata/801",200,page(item,1));
    http.on("POST","/playlists?",200,"{}");http.on("PUT","/playlists/701",200,"{}");http.on("DELETE","/playlists/701",200,"{}");
    pl::Edit e;e.media={scope,provider::Resource::Item,"801"};e.playlist={scope,provider::Resource::Item,"701"};e.name="Movie night & friends";
    e.action=A::Create;CHECK(server.edit_playlist(e)&&http.log.back().method=="POST"&&http.log.back().url.find("smart=0")!=std::string::npos&&http.log.back().url.find("%26")!=std::string::npos&&http.log.back().url.find("metadata%2F801")!=std::string::npos,"Plex creates a regular video playlist with the exact source item and escaped title");
    e.action=A::Add;CHECK(server.edit_playlist(e)&&http.log.back().url.find("/playlists/701/items?uri=")!=std::string::npos,"Plex append uses playlist items endpoint");
    e.action=A::Rename;CHECK(server.edit_playlist(e)&&http.log.back().url.find("/playlists/701?title.value=")!=std::string::npos&&http.log.back().url.find("title.locked=1")!=std::string::npos,"Plex renames exact playlist");
    auto entries=server.group_items(Group::PlaylistItems,"701");CHECK(entries&&entries->size()==2,"Plex edit snapshot contains repeated media");if(!entries)return;
    e.expected=*entries;e.index=1;e.action=A::MoveUp;CHECK(server.edit_playlist(e)&&http.log.back().url.ends_with("/items/101/move"),"Plex moves exact second entry to beginning");
    e.index=0;e.action=A::MoveDown;CHECK(server.edit_playlist(e)&&http.log.back().url.ends_with("/items/100/move?after=101"),"Plex moves entry after its successor");
    e.index=1;e.action=A::Remove;CHECK(server.edit_playlist(e)&&http.log.back().method=="DELETE"&&http.log.back().url.ends_with("/items/101"),"Plex removal uses entry identity rather than media key");
    http.on("GET","/playlists/701/items?",200,page(repeated+","+item,2));CHECK(!server.edit_playlist(e)&&http.log.back().method=="GET","changed playlist snapshot prevents stale mutation");
    http.on("GET","/playlists?",200,page(R"({"type":"playlist","ratingKey":"701","title":"Smart","playlistType":"video","smart":true})",1));e.action=A::Delete;CHECK(!server.edit_playlist(e)&&http.log.back().method=="GET","smart playlist is read-only");
    http.on("GET","/playlists?",200,page(R"({"type":"playlist","ratingKey":"701","playlistType":"video"})",1));CHECK(!server.edit_playlist(e)&&http.log.back().method=="GET","unknown smart status refuses mutation");
    http.on("GET","/playlists?",200,page(list,1));CHECK(server.edit_playlist(e)&&http.log.back().method=="DELETE"&&http.log.back().url.ends_with("/playlists/701"),"Plex deletes playlist without deleting media");
    e.playlist.scope.user="other";auto n=http.log.size();CHECK(!server.edit_playlist(e)&&http.log.size()==n,"foreign playlist scope refused before network");
    e.action=A::Create;e.name=" ";CHECK(!server.edit_playlist(e)&&http.log.size()==n,"blank playlist name refused");
    // Emby uses the separate playlist entry identity and zero-based destination index.
    FakeHttp eh;emby::Session session{"https://emby.example/emby","emby-srv","Emby","viewer","Viewer","token",true};auto cat=emby::connection(eh,plex::ClientIdentity{},session);
    CHECK(cat,"Emby playlist test connection");if(!cat)return;
    eh.on("GET","IncludeItemTypes=Playlist",200,R"({"Items":[{"Id":"list","Type":"Playlist","MediaType":"Video","Name":"Weekend"}],"TotalRecordCount":1})");
    eh.on("GET","/Users/viewer/Items/801",200,R"({"Id":"801","Type":"Movie","Name":"Movie"})");
    eh.on("GET","/Users/viewer/Items/list",200,R"({"Id":"list","Type":"Playlist","MediaType":"Video","Name":"Weekend","Overview":"Preserve"})");
    eh.on("GET","/Playlists/list/Items",200,R"({"Items":[{"Id":"801","Type":"Movie","PlaylistItemId":"entry-a"},{"Id":"801","Type":"Movie","PlaylistItemId":"entry-b"}],"TotalRecordCount":2})");
    eh.on("POST","/Playlists",200,"{}");eh.on("DELETE","/Playlists",204,"");eh.on("POST","/Items/list",204,"");eh.on("DELETE","/Items/list",204,"");
    e={};e.media={session.scope(),provider::Resource::Item,"801"};e.playlist={session.scope(),provider::Resource::Item,"list"};e.name="New name";e.action=A::Create;
    CHECK(emby::edit_playlist(*cat,e)&&eh.log.back().url.find("MediaType=Video")!=std::string::npos,"Emby creates video playlist with seed item");
    e.action=A::Add;CHECK(emby::edit_playlist(*cat,e)&&eh.log.back().url.find("/Playlists/list/Items?")!=std::string::npos,"Emby append uses scoped playlist");
    auto emby_entries=emby::browse(*cat,emby::Browse::PlaylistItems,"list");CHECK(emby_entries&&emby_entries->size()==2,"Emby edit snapshot preserves duplicates");if(!emby_entries)return;
    e.expected=*emby_entries;e.index=1;e.action=A::MoveUp;CHECK(emby::edit_playlist(*cat,e)&&eh.log.back().url.ends_with("/Items/entry-b/Move/0"),"Emby move uses entry ID and index");
    e.action=A::Remove;CHECK(emby::edit_playlist(*cat,e)&&eh.log.back().method=="DELETE"&&eh.log.back().url.ends_with("EntryIds=entry-b"),"Emby removes only selected duplicate occurrence");
    e.action=A::Rename;CHECK(emby::edit_playlist(*cat,e)&&eh.log.back().body.find("Preserve")!=std::string::npos&&eh.log.back().body.find("New name")!=std::string::npos,"Emby rename preserves existing metadata");
    eh.on("GET","/Users/viewer/Items/list",200,R"({"Id":"list","Type":"Movie","Name":"Wrong type"})");e.action=A::Delete;CHECK(!emby::edit_playlist(*cat,e)&&eh.log.back().method=="GET","Emby refuses generic deletion if fresh type is not a video playlist");
    eh.on("GET","/Users/viewer/Items/list",200,R"({"Id":"list","Type":"Playlist","MediaType":"Video"})");CHECK(emby::edit_playlist(*cat,e)&&eh.log.back().method=="DELETE"&&eh.log.back().url.ends_with("/Items/list"),"Emby deletes verified playlist only");
    // Real screen flow: choose a seed, enter a name, cancel a removal, then confirm.
    Rig rig;rig.sign_in();auto& c=rig.app->context();
    rig.http.on("GET","/playlists?",200,page(list,1));rig.http.on("GET","/playlists/701/items?",200,page(item+","+repeated,2));rig.http.on("GET","/library/metadata/801",200,page(item,1));rig.http.on("POST","/playlists?",200,"{}");rig.http.on("DELETE","/playlists/701/items/101",200,"{}");
    auto seed=plex::parse_item(*util::parse_json(item));seed.source=c.server->scope();c.nav.push(screens::playlist_editor(c,seed,true));rig.tick();rig.tick();
    rig.http.on("POST","/playlists?",503,"");
    rig.key(Key::Ok);rig.app->on_text("Unconfirmed");rig.key(Key::Green);
    for(int i=0;i<4;++i)rig.tick();
    auto creates=[&]{return std::count_if(rig.http.log.begin(),rig.http.log.end(),[](const auto& req){
        return req.method=="POST"&&req.url.find("/playlists?")!=std::string::npos;
    });};
    CHECK(rig.shows_part("Playlist update not confirmed")&&creates()==1,"Uncertain playlist creation refreshes without automatic resubmission");
    rig.key(Key::Green);rig.tick();
    CHECK(creates()==1,"Refreshing the playlist list does not repeat the mutation");
    rig.http.on("POST","/playlists?",200,"{}");
    CHECK(rig.shows("Create new playlist")||rig.shows("+  Create new playlist"),"playlist chooser offers creation");rig.key(Key::Ok);rig.app->top()->on_text("Weekend favorites");rig.key(Key::Green);for(int i=0;i<4;++i)rig.tick();CHECK(rig.shows("Playlist created"),"playlist name editor submits and refreshes");rig.key(Key::Back);
    auto target=plex::parse_item(*util::parse_json(list));target.source=c.server->scope();c.nav.push(screens::playlist_editor(c,target,false));rig.tick();rig.tick();
    rig.key(Key::Down);rig.key(Key::Down);rig.key(Key::Down);rig.key(Key::Ok);rig.key(Key::Down);rig.key(Key::Ok);CHECK(rig.shows("Remove this entry from the playlist?"),"entry removal opens confirmation");
    auto deletes=[&]{return std::count_if(rig.http.log.begin(),rig.http.log.end(),[](const auto& req){return req.method=="DELETE"&&req.url.find("/playlists/701/items/101")!=std::string::npos;});};
    rig.key(Key::Ok);CHECK(deletes()==0,"Cancel is focused by default and sends no mutation");rig.key(Key::Ok);rig.key(Key::Down);rig.key(Key::Ok);rig.key(Key::Right);rig.key(Key::Ok);for(int i=0;i<4;++i)rig.tick();CHECK(deletes()==1,"confirmed removal sends exactly one entry DELETE");
}

void test_repeated_plex_page(){
    Rig t;t.sign_in();auto& ctx=t.app->context();
    const std::string path="/library/sections/42/all";
    t.http.on("GET",path,200,R"({"MediaContainer":{"totalSize":500,"Metadata":[{"ratingKey":"101","type":"movie","title":"First film"}]}})");
    ctx.nav.push(std::make_unique<screens::LibraryScreen>(ctx,plex::Library{"42","Movies","movie"}));
    for(int i=0;i<8;++i)t.tick();
    CHECK(t.http.count(path)==2&&t.shows_part("Plex returned repeated items")&&t.shows("First film"),
          "A repeated Plex page stops prefetch and leaves the original library usable");
}

void test_library_page_retry(){
    Rig t;t.sign_in();auto& ctx=t.app->context();
    const std::string path="/library/sections/42/all";
    t.http.on("GET",path,200,R"({"MediaContainer":{"totalSize":3,"Metadata":[{"ratingKey":"101","type":"movie","title":"First"},{"ratingKey":"102","type":"movie","title":"Keep"}]}})");
    t.http.fail("X-Plex-Container-Start=2&");
    ctx.nav.push(std::make_unique<screens::LibraryScreen>(ctx,plex::Library{"42","Movies","movie"}));
    for(int i=0;i<6;++i)t.tick();
    CHECK(t.http.count(path)==2&&t.shows("Retry · Green")&&t.shows("Keep"),"Partial library waits for Retry");
    t.http.on("GET","X-Plex-Container-Start=2&",200,R"({"MediaContainer":{"totalSize":3,"Metadata":[{"ratingKey":"103","type":"movie","title":"Last"}]}})");
    t.key(Key::Right);t.key(Key::Green);t.key(Key::Ok);
    for(int i=0;i<5;++i)t.tick();
    CHECK(t.http.count(path)==3&&t.shows("Keep")&&t.shows("Last")&&!t.shows("Retry · Green"),"Retry resumes the failed offset and stops at the end");
    t.key(Key::Back);
    t.http.fail("/library/sections/43/all");
    ctx.nav.push(std::make_unique<screens::LibraryScreen>(ctx,plex::Library{"43","Other","movie"}));
    t.tick();t.tick();
    CHECK(t.shows("Retry · Green"),"Empty failed page offers Retry");
    t.app->on_key(Key::Ok); // Leave before the retry callback runs.
    net::Cancelled stopped;
    for(const auto& req:t.http.log)if(req.url.find("/library/sections/43/all")!=std::string::npos)stopped=req.cancelled;
    CHECK(t.http.count("/library/sections/43/all")==2&&stopped&&!stopped(),"Library request has a live cancellation token");
    t.key(Key::Back);
    CHECK(stopped&&stopped(),"Back cancels library work");
}

void test_library_paging() {
    Rig t;
    t.sign_in();
    t.key(Key::Ok); for(int i=0;i<3;++i)t.key(Key::Down);   // Movies in drawer
    t.key(Key::Ok);
    t.tick(); t.tick();
    CHECK(t.shows("Movies") && t.shows("57 items"), "library header with total");
    CHECK(t.shows("Alpha") && t.shows("Beta"), "library items drawn");
    CHECK(t.http.count("X-Plex-Container-Start=2") >= 1, "next page requested when focus is near the end");
    t.key(Key::Up);t.key(Key::Ok);CHECK(t.shows("Sort")&&t.shows("Watch status"),"library filter button reachable with navigation keys");
    t.key(Key::Down);t.key(Key::Right);t.key(Key::Down);t.key(Key::Ok);t.key(Key::Green);t.tick();
    CHECK(t.http.count("unwatched=1")>=1,"keyboard filter selection changes server request");
    t.key(Key::Back);
    CHECK(t.shows("Continue Watching"), "Back returns to home");
}

void test_advanced_library_filters() {
    Rig t;t.sign_in();auto& c=t.app->context();
    auto select_profile=[&](const std::string& profile){c.auth.profile_uuid=profile;auto old=c.server;c.bind_plex(std::make_shared<plex::PlexServer>(t.http,c.identity,old->base_url(),"srvtok",old->name(),c.auth.scope()));};
    select_profile("profile-a");
    t.http.on("GET","/library/sections/1/genre",200,R"({"MediaContainer":{"Directory":[{"key":"57","title":"Comedy"}]}})");
    t.http.on("GET","/library/sections/1/year",200,R"({"MediaContainer":{"Directory":[{"key":2024,"title":"2024"}]}})");
    t.http.on("GET","/library/sections/1/all?",200,R"({"MediaContainer":{"size":1,"totalSize":1,"Metadata":[{"ratingKey":"101","type":"movie","title":"Alpha"}]}})");
    auto enter=[&](const std::string& id="1"){c.nav.push(std::make_unique<screens::LibraryScreen>(c,plex::Library{id,"Movies","movie"}));t.tick();t.tick();};
    enter();t.key(Key::Yellow);
    CHECK(t.shows("Filters & Sort")&&t.shows("0 active filters")&&t.shows("Apply filters")&&t.shows("Reset filters"),"advanced filter panel is visible");
    c.identity.platform="Linux";
    CHECK(!t.shows_part("Red: reset"),"desktop filter footer hides TV remote hints");
    c.identity.platform="webOS";
    CHECK(t.shows("Back: cancel   Red: reset   Green: apply"),"TV filter footer retains remote hints");
    c.identity.platform="Linux";
    t.key(Key::Down);t.key(Key::Right);t.key(Key::Down);t.key(Key::Ok);
    t.key(Key::Left);t.key(Key::Down);t.key(Key::Right);t.key(Key::Down);t.key(Key::Ok);
    CHECK(t.shows("2 active filters")&&t.http.count("unwatched=1")==0&&t.http.count("genre=57")==0,"draft combines categories without changing library requests");
    t.frame();const int year_y=t.r.text_y("Release year");CHECK(year_y>=0,"release year category visible");
    if(year_y>=0)t.app->on_pointer_click(350,year_y+8);
    t.tick();
    CHECK(t.shows("2024"),"server year choice loaded");
    t.frame();const int value_y=t.r.text_y("2024");if(value_y>=0)t.app->on_pointer_click(1100,value_y+8);t.tick();
    CHECK(t.shows("3 active filters"),"pointer adds third filter");
    t.frame();t.app->on_pointer_click(1490,906);t.tick();t.tick();
    CHECK(t.http.count("unwatched=1&genre=57&year=2024")>=1&&t.shows("Filters / sort (3)"),"Apply sends all filters and displays count");
    auto saved=t.storage.read("library-preferences.json");
    CHECK(saved&&saved->find("profile-a")!=std::string::npos&&saved->find("tok-xyz")==std::string::npos,"library preferences are scoped and credential-free");
    t.key(Key::Yellow);t.key(Key::Red);CHECK(t.shows("0 active filters"),"reset clears draft");t.key(Key::Back);
    CHECK(t.shows("Filters / sort (3)")&&t.storage.read("library-preferences.json")==saved,"Back discards reset without persisting");
    t.key(Key::Yellow);for(int i=0;i<14;++i)t.key(Key::Down);
    CHECK(t.shows("View")&&t.shows("List"),"scroll reaches list view category");
    t.key(Key::Right);t.key(Key::Down);t.key(Key::Ok);t.key(Key::Green);t.tick();
    t.frame();CHECK(t.r.text_y("Alpha")==192,"list view draws a compact first row");
    t.key(Key::Back);enter();t.frame();CHECK(t.r.text_y("Alpha")==192&&t.shows("Filters / sort (3)"),"library re-entry restores filters and list view");
    t.key(Key::Back);select_profile("profile-b");enter();CHECK(t.shows("Filters / sort")&&!t.shows("Filters / sort (3)"),"other profile has independent defaults");
    t.key(Key::Back);select_profile("profile-a");enter("2");CHECK(t.shows("Filters / sort")&&!t.shows("Filters / sort (3)"),"another library has independent defaults");
    t.key(Key::Back);enter();t.key(Key::Yellow);t.key(Key::Red);t.key(Key::Green);t.tick();CHECK(t.shows("Filters / sort"),"applying reset clears persisted filters");
}

void test_search() {
    Rig t;
    t.sign_in();
    t.key(Key::Ok); t.key(Key::Ok);     // Open drawer, select Search
    CHECK(t.shows("Search") && t.shows("Type to search"), "search screen opens");
    t.key(Key::Ok);                    // 'a'
    t.key(Key::Down); t.key(Key::Right); t.key(Key::Ok);   // row 1, col 1 = 'l'
    for (int i = 0; i < 4; ++i) t.key(Key::Right);
    t.key(Key::Ok);                    // 'p'
    CHECK(t.shows("alp"), "typed query shown");
    t.tick(300);
    CHECK(t.http.count("/hubs/search") == 0, "search waits for typing to pause");
    t.tick(400); t.tick();
    CHECK(t.http.count("/hubs/search?query=alp") == 1 && t.http.count("discover.provider.plex.tv/library/search?")==1, "one debounced search per source");
    CHECK(t.shows("Alpha"), "result drawn");
    t.key(Key::Back);
    CHECK(t.shows("Continue Watching"), "Back returns to home");
}

void test_search_input_boundaries(){
    Rig t;t.sign_in();auto& ctx=t.app->context();
    ctx.set_desktop_fullscreen=[](bool){return true;};ctx.settings.desktop_onscreen_keyboard=false;
    ctx.nav.push(std::make_unique<screens::SearchScreen>(ctx));t.tick();
    auto* search=t.app->top();
    const std::string prefix(159,'a');
    ctx.quit=true;
    t.key(Key::Up);
    CHECK(t.shows("Exit Webzy?"),"Exit prompt can cover a text field");
    t.app->on_text("hidden");
    t.app->on_text_enter(false);
    CHECK(!t.shows("Exit Webzy?")&&t.shows("Type to search"),"Exit prompt consumes typing and Enter selects Cancel");
    t.key(Key::Digit0);t.key(Key::Digit7);
    CHECK(t.shows("07"),"Remote digits enter search text including leading zero");
    search->on_text("\b\b");
    search->on_text(prefix+"🎬");
    CHECK(t.shows(prefix),"Search drops a partial UTF-8 character at the byte limit");
    search->on_text("\bȘ");
    CHECK(t.shows(std::string(158,'a')+"Ș"),"Search accepts a complete character at the limit");
    search->on_text(std::string(159,'\b'));
    CHECK(t.shows("Type to search"),"Backspace removes whole characters");
}

void test_unified_keyboard_search(){
    Rig t;t.sign_in();auto& ctx=t.app->context();
    ctx.set_desktop_fullscreen=[](bool){return true;};ctx.settings.desktop_onscreen_keyboard=false;
    t.http.on("GET","discover.provider.plex.tv/library/search",200,R"({"MediaContainer":{"SearchResults":[{"SearchResult":[{"Metadata":{"ratingKey":"cloud-only","type":"movie","title":"Unowned film","Guid":[{"id":"imdb://tt4321"}],"watchlisted":false}}]}]}})");
    t.http.on("GET","discover.provider.plex.tv/library/metadata/cloud-only",200,R"({"MediaContainer":{"Metadata":{"ratingKey":"cloud-only","type":"movie","title":"Unowned film","summary":"Full cloud synopsis","contentRating":"R","watchlisted":false,"Guid":[{"id":"imdb://tt4321"}]}}})");
    ctx.nav.push(std::make_unique<screens::SearchScreen>(ctx));t.tick();
    CHECK(t.app->top()->wants_text_input()&&!t.shows("SPC"),"physical keyboard enabled with virtual keyboard hidden");
    t.app->top()->on_text("alpx");t.app->top()->on_text("\b");t.tick(700);t.tick();
    CHECK(t.shows("alp")&&t.shows("Alpha")&&t.shows("Unowned film"),"typed and pasted search combines local and cloud");
    t.key(Key::Green); // focus results
    // Select unowned result by pointer on its row, rather than assuming fixture local count.
    t.frame();
    for(int i=0;i<6&&!t.shows("Full cloud synopsis");++i){
        if(t.shows("Title details"))break;
        t.key(Key::Down);
    }
    t.key(Key::Ok);t.tick();CHECK(t.shows("Full cloud synopsis")&&t.shows_part("R")&&t.shows("Add to Watchlist"),"unowned search result opens cloud details");
}
}  // namespace

void run_library_app_tests() {
    test_collection_playlist_visibility();
    test_collections_and_playlists();
    test_playlist_management();
    test_repeated_plex_page();
    test_library_page_retry();
    test_library_paging();
    test_advanced_library_filters();
    test_search();
    test_search_input_boundaries();
    test_unified_keyboard_search();
}
