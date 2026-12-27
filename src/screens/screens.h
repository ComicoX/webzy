// The app's screens. Work that touches the network runs through ctx.exec; callbacks capture
// only `this` in the *done* lambda (guarded by the screen's Lifetime), never in the work lambda.
#pragma once
#include "arr/status.h"
#include "provider/watchlist.h"
#include "media/srt.h"
#include "emby/auth.h"
#include "provider/live_tv.h"
#include "media/ass_overlay.h"
#include "ui/seek_preview.h"
#include "ui/player_controls.h"
#include "ui/bookmark_panel.h"
#include "app/channel_favorites.h"
#ifdef WEBZY_TV_LAUNCHER
#include "app/launcher_management.h"
#endif
#include <memory>
#include <map>
#include <atomic>
#include <mutex>
#include <unordered_set>
#include <string>
#include <vector>

#include "plex/part_timeline.h"
#include "plex/livetv.h"
#include "plex/models.h"
#include "ui/focus.h"
#include "ui/options_menu.h"
#include "ui/sleep_timer.h"
#include "ui/subtitle_appearance.h"
#include "ui/screen.h"
#include "watch_together/player_adapter.h"

namespace app { struct SyncPlan; }
namespace screens {

using ui::AppContext;
using ui::Key;

// Cloud items can lack a local scope. Bind them to the session that requested
// them, including reconnects to the same server under a different profile.
struct PlexSession {
    explicit PlexSession(const AppContext& ctx)
        : catalog(ctx.catalog()), token(ctx.auth.token), scope(ctx.auth.scope()) {}
    bool current(const AppContext& ctx) const {
        return catalog == ctx.catalog() && token == ctx.auth.token && scope == ctx.auth.scope();
    }
    std::shared_ptr<provider::Catalog> catalog;
    std::string token;
    provider::Scope scope;
};

// Emby original-file playback uses the same native/desktop engine and controls.
std::unique_ptr<ui::Screen> emby_player(AppContext&,provider::Ref,bool resume,std::string room_ref={},int64_t room_start_ms=0,std::string media_source_id={},int audio_index=-1,int subtitle_index=-1,std::vector<provider::MediaItem> playlist={},int playlist_index=-1,std::string playlist_title={},int64_t start_ms=-1);
struct RoomAction { std::string label; std::function<void()> run; };
inline constexpr int room_action_hit=2000;
std::vector<RoomAction> room_actions(AppContext&,std::function<void()> close,std::function<void()> leave);
void draw_network_advice(ui::IRenderer&,const app::NetworkAdvisor&);
void draw_room_panel(AppContext&,ui::IRenderer&,int& focus,const std::vector<RoomAction>&,const std::function<void(ui::Rect,int)>& hit);


std::unique_ptr<ui::Screen> upcoming_screen(AppContext&);
std::unique_ptr<ui::Screen> playlist_editor(AppContext&,provider::MediaItem,bool adding,bool from_contents=false);
bool seerr_enabled(AppContext&);
std::unique_ptr<ui::Screen> seerr_request_screen(AppContext&,provider::MediaItem);

// Shared text helpers for cards and lists.
std::string item_title(const plex::MediaItem& it);
std::string item_subtitle(const plex::MediaItem& it);
std::string item_ratings(const plex::MediaItem& it,bool include_personal=true);
double item_progress(const plex::MediaItem& it);  // 0..1, or -1 when not started

class EmbyAccountScreen : public ui::Screen {
public:
    EmbyAccountScreen(AppContext& c,bool root=false,bool setup=false,bool add=false,bool force_keyboard=false,bool return_to_library=false,bool manage_after_add=false):Screen(c),root_(root),setup_(setup),add_(add),force_keyboard_(force_keyboard),return_to_library_(return_to_library),manage_after_add_(manage_after_add){}
    void on_enter() override;
    void on_key(Key k) override;
    void draw(ui::IRenderer& r) override;
    void focus_hit(int id) override;
    bool wants_text_input() const override {return editing_>=0&&!ctx_.emby_busy;}
    Key text_enter_key() const override {return keyboard()?Key::Ok:Key::Green;}
    void on_text(const std::string&) override;
protected:
    void submit();void retry();void signout();void leave();void open_edit(int index);
    void finish_login(util::Result<emby::Session>);void select_connect_server();void toggle_connect_mode();
    void discover(bool select);
    void draw_account(ui::IRenderer&,ui::Rect);
    void draw_overlays(ui::IRenderer&);
    bool modal()const{return editing_>=0||confirm_||selecting_server_||selecting_connect_;}
    bool has_session() const {return !add_&&ctx_.emby_auth.valid();}
    int last_option()const{return has_session()?(setup_?2:root_&&ctx_.auth.token.empty()?4:3):(setup_?6:7);}
    bool keyboard() const {return root_||setup_||force_keyboard_||!ctx_.set_desktop_fullscreen||ctx_.settings.desktop_onscreen_keyboard;}
    std::vector<std::string> fields_{"","",""};std::string draft_,error_,discovered_id_;
    std::vector<emby::LanServer> servers_;
    std::vector<emby::ConnectServer> connect_servers_;
    bool connect_mode_=false,selecting_connect_=false;
    int connect_first_=0;
    int focus_=0,editing_=-1,key_=0,server_focus_=0;
    bool root_,setup_,add_,force_keyboard_,return_to_library_,manage_after_add_,added_during_setup_=false,replace_=false,shift_=false,symbols_=false,confirm_=false,scanning_=false,selecting_server_=false;
};

// One setup page: Plex pairing and Emby sign-in proceed independently.
class LoginScreen final : public EmbyAccountScreen {
public:
    explicit LoginScreen(AppContext& c):EmbyAccountScreen(c,true,true){}
    void on_enter() override;
    void on_key(Key k) override;
    void update(int dt_ms) override;
    void draw(ui::IRenderer& r) override;
    void focus_hit(int id) override;
private:
    void create_pin();void proceed();
    plex::Pin pin_;
    bool have_pin_ = false, creating_ = false, polling_ = false;
    int poll_ms_ = 0, retry_ms_ = 0;
    std::string plex_error_,plex_token_;
};

class ProfileScreen final : public ui::Screen {
public:
    // automatic: shown right after sign-in; skipped when the account has no other profiles.
    ProfileScreen(AppContext& c, bool automatic, bool force_choice=false) : Screen(c), automatic_(automatic), force_choice_(force_choice), grid_(5, 0), pad_(3, 12) {}
    void on_enter() override;
    void on_key(Key k) override;
    void draw(ui::IRenderer& r) override;
    void focus_hit(int id) override;
private:
    void select(int index);
    void submit_switch(const std::string& pin);
    void proceed();
    bool select_plex_mode();
    bool finish_choice();
    bool automatic_, force_choice_, loaded_ = false, busy_ = false, pin_mode_ = false;
    std::vector<plex::HomeUser> users_;
    std::vector<std::string> standalone_;
    std::string error_, pin_;
    int target_ = -1, first_row_=0;
    void reveal_focus(){first_row_=std::clamp(first_row_,std::max(0,grid_.row()-1),grid_.row());}
    ui::FocusGrid grid_, pad_;
};

// Explicit device-local matching, never a name-based account merge.
class ProfileMatchScreen final : public ui::Screen {
public:
    ProfileMatchScreen(AppContext& c,bool initial,bool initial_emby=true):Screen(c),initial_(initial),show_emby_(initial?initial_emby:!c.emby_profiles.entries.empty()){}
    void on_enter() override;
    void on_resume() override;
    void on_key(Key k) override;
    void draw(ui::IRenderer& r) override;
    void focus_hit(int id) override;
private:
    void change(int dir);
    void finish();
    void sync_entries();
    void suggest_matches(bool reconsider_unlinked=false);
    bool mixed() const { return show_emby_&&!ctx_.auth.token.empty(); }
    int last_action() const { return static_cast<int>(users_.size()+entries_.size())+(show_emby_?(mixed()?3:2):0); }
    std::string row_profile(int row) const;
    int linked_plex_row(const std::string& emby_key) const;
    int max_column() const;
    void toggle_visibility();
    void choose_admin();
    void ensure_admin();
    void reveal_focus();
    bool initial_,show_emby_,loaded_=false,allowed_=false;
    int focus_=0,column_=0,first_plex_=0,first_emby_=0;
    std::string administrator_;
    std::map<std::string,bool> hidden_;
    std::vector<plex::HomeUser> users_;
    std::map<std::string,std::string> links_;
    std::map<std::string,std::string> suggestions_;
    std::map<std::string,bool> standalone_;
    std::vector<std::string> entries_;
    ui::OptionsMenu account_choices_;
    std::vector<std::string> choice_keys_;
    std::string error_;
};

class BootScreen final : public ui::Screen {
public:
    using Screen::Screen;
    ~BootScreen() override;
    void on_enter() override;
    void on_key(Key k) override;
    void draw(ui::IRenderer& r) override;
    void focus_hit(int id) override {if(id>=0&&id<=2)focus_=id;}
private:
    void connect();
    bool busy_ = false;
    int focus_=0, startup_logo_=0;
    std::string error_;
};

class HomeScreen final : public ui::Screen {
public:
    bool allows_screensaver() const override {return true;}
    ~HomeScreen() override;
#ifdef WEBZY_TV_LAUNCHER
    std::optional<plex::MediaItem> launcher_item(const std::string& id) const;
    bool launcher_dvr_checked() const { return launcher_dvr_checked_; }
    bool launcher_has_dvr() const { return launcher_dvr_checked_&&has_dvr_; }
    bool launcher_loaded() const {return (!plex_home_catalog_||(launcher_cw_ready_&&launcher_recent_ready_))&&(!emby_home_catalog_||(launcher_emby_cw_ready_&&launcher_emby_recent_ready_));}
#endif
    void refresh_home_media(){load_continue();load_discovery();}
    size_t continue_watching_count() const {return cw_.size();}
    void update(int) override;
#ifdef WEBZY_TV_LAUNCHER
    void publish_launcher();
#else
    void publish_launcher() {}
#endif
    using Screen::Screen;
    void on_enter() override;
    void on_resume() override;
    void on_key(Key k) override;
    void draw(ui::IRenderer& r) override;
    void focus_hit(int id) override;
private:
    struct Tile { std::string label; int kind; /*0 search, 1 library, 2 sign out, 3 switch profile, 4 live tv, 5 settings*/ plex::Library lib; };
    bool on_pointer_click(int x,int y) override;
    void load_libraries();
    void load_dvr_availability();
    void load_continue();
    void load_discovery();
    void load_plex_recent_fallback();
    void apply_plex_hubs(std::vector<plex::Hub> hubs,bool complete);
    void load_cloud_shelves();
    void load_custom_shelves();
    std::string shelf_key(const plex::Hub&) const;
    std::map<int,std::vector<std::pair<std::string,std::string>>> shelf_inventory_;
    unsigned custom_generation_=0;
    void refresh_continue();
    void refresh_local_shelves();
    std::optional<provider::Ref> alternative(const plex::MediaItem& item,bool continuing) const;
    void replace_shelf_group(std::vector<plex::Hub> hubs, int group);
    std::optional<Tile> drawer_selection_;
    void reconcile_drawer(const std::vector<Tile>& entries);
    bool drawer_open_=false;
    bool returning_from_settings_=false;
    int drawer_return_row_=1;
    int drawer_logo_=0;
    std::vector<plex::Hub> discovery_;
    std::vector<int> discovery_cols_;
    std::vector<Tile> tiles() const;
    void handle_error(const std::string& err, bool unauthorized);
    std::vector<plex::Library> libs_;
    std::shared_ptr<provider::Catalog> plex_home_catalog_,emby_home_catalog_;
    std::vector<plex::MediaItem> cw_,plex_cw_,emby_cw_;
    std::vector<plex::Hub> plex_home_,emby_home_;
    std::map<std::string,provider::Ref> cw_alternatives_,home_alternatives_;
    bool libs_loaded_ = false, libs_loading_=false, cw_loaded_ = false, has_dvr_ = false, has_emby_dvr_ = false;
    std::chrono::steady_clock::time_point libs_fetched_{};
    std::optional<std::chrono::steady_clock::time_point> cloud_refresh_at_;
    std::vector<plex::Hub> cloud_home_;
    std::string cloud_token_;
    bool cloud_loading_=false;
    unsigned cloud_generation_=0;
    std::optional<util::Result<std::vector<plex::Hub>>> pending_plex_hubs_;
    unsigned dvr_generation_ = 0, cw_generation_ = 0, home_generation_ = 0;
    void reconcile_continue_focus();
#ifdef WEBZY_TV_LAUNCHER
    bool launcher_dvr_checked_=false;
    bool launcher_cw_ready_=false,launcher_recent_ready_=false,launcher_emby_cw_ready_=false,launcher_emby_recent_ready_=false;
    std::vector<plex::MediaItem> launcher_recent_;
#endif
    std::string error_;
    int row_ = 1, cw_col_ = 0, tile_col_ = 0, shelf_first_=0;
};

// A single selected title's scoped status. Only the worker fetches remote data.
class ArrDetailState {
public:
    ~ArrDetailState(){cancel_->store(true);}
    void update(ui::AppContext&,const plex::MediaItem&,int,const util::Lifetime&,std::function<void()> changed={});
    const arr::Entry* entry(const ui::AppContext&,const plex::MediaItem&)const;
    void refresh(){remaining_=0;}
private:
    std::shared_ptr<std::atomic_bool> cancel_=std::make_shared<std::atomic_bool>(false);
    arr::Connection connection_;
    arr::Snapshot snapshot_;
    std::string scope_,target_,token_;
    int remaining_=0;
    bool pending_=false;
};

// Cloud titles must never be passed to a local server as rating keys.
class CatalogScreen final : public ui::Screen {
public:
    bool allows_screensaver() const override {return true;}
    ~CatalogScreen() override { page_cancel_->store(true); initial_cancel_->store(true); }
    CatalogScreen(AppContext& c,bool watchlist):Screen(c),watchlist_(watchlist){}
    CatalogScreen(AppContext& c,plex::MediaItem item):Screen(c),single_(true){hubs_.push_back({"Search","search",{std::move(item)}});}
    void on_enter() override { if(single_)open_title();else load(); }
    void on_resume() override;
    void update(int dt_ms) override;
    void on_key(Key k) override;
    void draw(ui::IRenderer& r) override;
    void focus_hit(int id) override;
private:
    const PlexSession session_{ctx_};
    void load(int offset=0);
    void action(int id);
    void open_title();
    bool on_pointer_click(int x,int y) override;
    void open_catalog_filters();
    void choose_catalog_filter(int column,int value);
    void apply_catalog_filters();
    void more_catalog();
    bool catalog_page_busy_=false,catalog_dirty_=false;
    bool catalog_sources_requested_=false, catalog_limited_=false, catalog_page_failed_=false;
    int catalog_first_row_=0;
    unsigned catalog_generation_=0;
    size_t catalog_next_source_=0;
    std::unordered_set<size_t> failed_recommendations_;
    std::vector<plex::Hub> catalog_sources_;
    std::shared_ptr<std::atomic_bool> page_cancel_=std::make_shared<std::atomic_bool>(false);
    std::shared_ptr<std::atomic_bool> initial_cancel_=std::make_shared<std::atomic_bool>(false);
    std::unordered_set<size_t> failed_catalog_pages_;
    std::unordered_set<std::string> result_ids_;
    std::unordered_map<size_t,std::unordered_set<std::string>> source_ids_;
    std::vector<size_t> projected_counts_;
    bool retry_focus_=false, initial_failed_=false;
    bool can_retry() const;
    void retry_catalog();
    void append_results(std::vector<plex::MediaItem> items);
    void refresh_catalog_results();
    ui::OptionsMenu catalog_filters_;
    std::vector<plex::Hub> all_hubs_;
    std::vector<std::string> catalog_genres_{"Action","Adventure","Animation","Biography","Comedy","Crime","Documentary","Drama","Family","Fantasy","History","Horror","Music","Musical","Mystery","Reality TV","Romance","Science Fiction","Sport","Thriller","War","Western"};
    bool catalog_filtered() const { return catalog_type_||catalog_genre_||catalog_sort_; }
    void collect_catalog_genres();
    int catalog_type_=0, catalog_genre_=0, catalog_sort_=0;
    bool catalog_filter_focus_=false, catalog_focus_results_=true;
    std::unordered_set<std::string> hydrated_;
    std::string preview_key_;
    int preview_delay_=0;
    bool preview_busy_=false,resolving_=false;
    bool watchlist_=false,busy_=false,details_=false,more_=false,single_=false;
    int row_=0,col_=0,offset_=0,action_=0;
    std::vector<plex::Hub> hubs_;
    std::string status_;
    ArrDetailState arr_detail_;
};

class LibraryScreen final : public ui::Screen {
public:
    bool allows_screensaver() const override {return true;}
    LibraryScreen(AppContext& c, plex::Library lib) : Screen(c), lib_(std::move(lib)), grid_(kCols, 0) {}
    LibraryScreen(AppContext& c,plex::Library lib,bool merged):Screen(c),lib_(std::move(lib)),grid_(kCols,0),merged_(merged),merged_plex_(c.catalog()),merged_emby_(c.catalog(provider::Kind::Emby)){}
    LibraryScreen(AppContext& c,plex::Library lib,plex::PlexServer::Group group):Screen(c),lib_(std::move(lib)),grid_(kCols,0),group_(group){}
    enum class SharedGroup { Watchlist, Collections, Playlists };
    LibraryScreen(AppContext& c,plex::Library lib,SharedGroup group):Screen(c),lib_(std::move(lib)),grid_(kCols,0),group_(plex::PlexServer::Group::Collections),shared_group_(group),merged_plex_(c.catalog()),merged_emby_(c.catalog(provider::Kind::Emby)),shared_token_(c.auth.token){}
    LibraryScreen(AppContext& c,plex::Library lib,emby::Browse group):Screen(c),lib_(std::move(lib)),grid_(kCols,0),group_(group==emby::Browse::PlaylistItems?plex::PlexServer::Group::PlaylistItems:plex::PlexServer::Group::Collections),emby_group_(group){}
    ~LibraryScreen() override { *group_cancel_=true;watchlist_local_cancel_->store(true);if(merged_cancel_)merged_cancel_->store(true); }
    void on_enter() override;
    void on_resume() override { refresh(); }  // watched state may have changed
    void on_key(Key k) override;
    void update(int dt_ms) override;
    void draw(ui::IRenderer& r) override;
    void focus_hit(int id) override;
private:
    static constexpr int kCols = 7, kPage = 60, kVisibleRows = 2;
    using Choices=std::vector<std::pair<std::string,std::string>>;
    struct FilterField { std::string key,label; Choices choices; int state=0; }; // 0 unknown, 1 loading, 2 ready, 3 unavailable
    std::vector<FilterField> filter_fields_;
    std::map<std::string,std::string> selected_filters_,draft_filters_;
    bool preferences_loaded_=false,list_mode_=false,draft_list_=false;
    bool filter_focus_=false,collections_focus_=false,filters_open_=false;
    int filter_category_=0,filter_value_=0,filter_pane_=0,category_first_=0,value_first_=0;
    int columns() const {return list_mode_?1:kCols;}
    int visible_rows() const {return list_mode_?8:kVisibleRows;}
    util::Params filters() const;
    void init_filters();
    void load_filter_choices(int category);
    void select_filter_category(int category);
    void open_filters();
    void apply_filters();
    void filter_key(Key k);
    void draw_filters(ui::IRenderer& r);
    void filter_hit(int id,bool activate);
    bool save_filter_preferences();
    std::string filter_scope() const;
    int active_filters() const;
    bool on_pointer_click(int x,int y) override;
    enum class Retry { None, Page, Refresh, Merged, Watchlist };
    Retry retry_ = Retry::None;
    bool retry_focus_ = false;
    void retry_library();
    void load_more();
    void refresh();
    void ensure_visible();
    plex::Library lib_;
    std::vector<plex::MediaItem> items_;
    int total_ = -1;
    bool loading_ = false;
    unsigned request_generation_=0;
    std::string error_;
    ui::FocusGrid grid_;
    int first_row_ = 0;
    std::optional<plex::PlexServer::Group> group_;
    std::optional<emby::Browse> emby_group_;
    std::optional<SharedGroup> shared_group_;
    bool group_play_pending_=false;
    std::shared_ptr<std::atomic_bool> group_cancel_=std::make_shared<std::atomic_bool>(false);
    void activate_item();
    bool playlist_edit_available() const;
    void open_playlist_editor();
    bool playlist_edit_focus_=false;
    bool merged_=false;
    std::shared_ptr<std::atomic_bool> merged_cancel_;
    std::shared_ptr<provider::Catalog> merged_plex_,merged_emby_;
    std::map<std::string,provider::Ref> alternatives_;
    std::string shared_token_;
    void load_shared_group();
    bool is_watchlist() const {return shared_group_==SharedGroup::Watchlist;}
    std::vector<plex::MediaItem> watchlist_items_;
    provider::watchlist::Inventory watchlist_local_;
    std::map<std::string,provider::watchlist::State> watchlist_states_;
    arr::Connection watchlist_seerr_;
    seerr::MediaSnapshot watchlist_requests_;
    std::shared_ptr<std::atomic_bool> watchlist_local_cancel_=std::make_shared<std::atomic_bool>(false);
    bool watchlist_local_pending_=false,watchlist_seerr_pending_=false;
    unsigned watchlist_generation_=0,watchlist_seerr_generation_=0;
    int watchlist_local_ms_=0,watchlist_seerr_ms_=0;
    void rebuild_watchlist();
    void refresh_watchlist(int dt_ms);
    std::string watchlist_label(const plex::MediaItem&) const;
    arr::Connection arr_connections_[2];
    arr::Snapshot arr_snapshots_[2];
    bool arr_pending_[2]={false,false};
    unsigned arr_generation_[2]={0,0};
    int arr_refresh_ms_[2]={0,0};
    std::string arr_scope_;
    void configure_arr();
    void refresh_arr(int dt_ms);
    const arr::Status* arr_status(const plex::MediaItem&) const;
    void load_merged();
    bool collections_available() const {return !group_&&!merged_&&ctx_.settings.show_collections&&ctx_.supports(provider::Capability::Collections,lib_.source.kind);}
    bool accepts_library() const { if(shared_group_)return (merged_plex_||merged_emby_)&&ctx_.catalog()==merged_plex_&&ctx_.catalog(provider::Kind::Emby)==merged_emby_&&ctx_.auth.token==shared_token_;if(merged_)return merged_emby_&&ctx_.catalog(provider::Kind::Emby)==merged_emby_&&ctx_.catalog()==merged_plex_;return lib_.source.kind==provider::Kind::Emby?bool(ctx_.providers.find(lib_.source)):ctx_.accepts_plex(lib_.source); }
};

class DetailScreen final : public ui::Screen {
public:
    bool allows_screensaver() const override {return true;}
    DetailScreen(AppContext& c, plex::MediaItem preview,std::optional<plex::MediaItem> cloud={},std::string preferred_episode={},bool from_continue=false,std::optional<provider::Ref> alternate={}) : Screen(c), item_(std::move(preview)), kids_(1000, 0),preferred_episode_(std::move(preferred_episode)) {
        if(item_.type=="episode"&&alternate){episode_alternate_=std::move(alternate);episode_alternate_key_=item_.rating_key;}else alternate_=std::move(alternate);from_continue_=from_continue;if(from_continue_){continue_key_=item_.rating_key;continue_series_key_=item_.grandparent_rating_key;}
        if(cloud){cloud_key_=cloud->rating_key;watchlist_known_=cloud->watchlist_known;watchlisted_=cloud->watchlisted;}
    }
    DetailScreen(AppContext& c, plex::Person person):Screen(c),kids_(1000,0),person_(std::move(person)){}
    void on_enter() override { load(); }
    void cancel_input() override { ++trailer_generation_;trailer_loading_=false; }
    void on_resume() override { arr_detail_.refresh();if(tv_view_){select_episode(shelf_indices_[0]);refresh_seasons();} else load(); }
    void update(int dt_ms) override;
    void on_key(Key k) override;
    void draw(ui::IRenderer& r) override;
    void focus_hit(int id) override;
    void on_pointer_move(int x,int y) override;
private:
    bool on_pointer_click(int x,int y) override;
    struct Button { std::string label; int64_t start_ms; bool toggle_watched; bool season_watched=false; bool version=false; bool more=false; };
    std::vector<Button> buttons() const;
    ui::OptionsMenu version_menu_; // also hosts pre-play track selection and search
    enum class DetailOption { Version, Audio, Subtitles, SubtitleLanguage, SubtitleResults, Provider, PreferredProvider, WatchedSync };
    DetailOption detail_option_=DetailOption::Version;
    bool track_busy_=false,track_cancelable_=false;
    unsigned track_generation_=0;
    std::vector<plex::PlexServer::SubtitleResult> preplay_subtitle_results_;
    void open_tracks(bool audio);
    void choose_track(bool audio,int id);
    std::string track_problem(const plex::MediaStream&) const;
    std::string track_summary(bool audio) const;
    void open_subtitle_languages();
    void search_preplay_subtitles(int language);
    void download_preplay_subtitle(int result);
    void draw_track_busy(ui::IRenderer&);
    bool more_menu_=false,trailer_loading_=false;
    unsigned trailer_generation_=0;
    int rating_focus_=1,rating_value_=1,more_focus_=0;
    std::vector<std::pair<std::string,int>> more_actions() const;
    void open_more();
    void activate_more();
    void draw_more(ui::IRenderer&);
    void draw_rating(ui::IRenderer&);
    bool rating_menu_=false,rating_busy_=false,from_continue_=false,continue_busy_=false;
    std::string continue_key_,continue_series_key_;
    std::optional<plex::MediaItem> rating_target_;
    void open_rating(bool season);
    void choose_detail_option(int value);
    void remove_continue();
    void open_versions();
    void choose_version(int index);
    const plex::MediaItem* selected_overview_season() const;
    void load();
    bool emby_detail() const {return !person_&&item_.source.kind==provider::Kind::Emby;}
    const PlexSession session_{ctx_};
    bool accepts_detail() const {return emby_detail()?bool(ctx_.providers.find(item_.source))&&(!emby_detail_catalog_||ctx_.providers.current(emby_detail_catalog_)):session_.current(ctx_)&&ctx_.accepts_plex(person_?person_->source:item_.source);}
    void load_emby();
    void load_emby_season(int,const std::string&);
    void load_emby_episode();
    std::shared_ptr<provider::Catalog> emby_detail_catalog_;
    bool emby_loading_=false;
    struct EmbyChoice { std::string source; int audio=-1,subtitle=-1; };
    std::map<std::string,EmbyChoice> emby_choices_;
    const provider::MediaVersion* emby_version() const;
    void restore_emby_choice();
    void save_emby_choice();
    void toggle_watched(bool season=false);
    void apply_watched(plex::MediaItem target);
    void play_selected(int64_t start,bool primary=false);
    void play_plex(int64_t start);
    void offer_sources(int64_t start,const provider::Ref& alternate);
    void choose_source(int value);
    std::optional<std::pair<provider::Ref,provider::Ref>> provider_pair() const;
    int preferred_provider() const;
    void open_provider_preference();
    void save_provider_preference(int value);
    void open_watched_sync();
    void prepare_watched_sync(int direction);
    void apply_watched_sync();
    struct WatchedSync {provider::MediaItem plex,emby;bool to_emby=false;};
    std::optional<WatchedSync> watched_sync_;
    bool sync_busy_=false;
    std::optional<provider::Ref> alternate_,play_alternate_,episode_alternate_;
    std::string episode_alternate_key_;
    std::shared_ptr<provider::Catalog> play_catalog_;
    int64_t source_start_=0;
    bool source_resume_=true;
    bool source_checking_=false;
    unsigned source_generation_=0;
    void refresh_seasons();
    std::optional<plex::MediaItem> confirm_watched_;
    bool confirm_yes_=false, watched_busy_=false;
    std::optional<int64_t> pending_play_;
    bool pending_primary_=false;
    unsigned season_generation_=0;
    void update_watchlist(bool add);
    bool watchlist_busy_=false,watchlist_known_=false;
    bool watchlisted_=false;
    std::string cloud_key_;
    plex::MediaItem item_;
    std::vector<plex::MediaItem> children_, seasons_, episodes_;
    ArrDetailState arr_detail_;
    const arr::Entry* arr_entry()const;
    std::optional<arr::Status> acquisition(const plex::MediaItem&)const;
    void reconcile_arr();
    void merge_arr_season_children();
    bool arr_opened_from_overview_=false;
    plex::MediaItem series_;
    bool tv_view_=false, tv_pending_=false, season_focus_=false;
    int season_index_=0;
    unsigned episode_generation_=0;
    void load_tv(const std::string&);
    void select_season(int,const std::string& preferred={});
    void select_episode(int);
    bool loaded_ = false, kids_loaded_ = false, in_children_ = false;
    std::string error_, hint_;
    int button_ = 0;
    ui::FocusGrid kids_;  // single row; wide column count so Left/Right just move the index
    std::optional<plex::Person> person_;
    std::string preferred_episode_, preferred_season_;
    std::vector<plex::MediaItem> related_;
    int shelf_=0; bool related_loaded_=false,extras_loaded_=false,kids_pending_=false;
    int shelf_indices_[4]={0,0,0,0};
    int shelf_first_[4]={0,0,0,0};
    bool shelf_interacted_=false;
    void draw_shelf(ui::IRenderer&,int section,int y);
    std::vector<int> shelves() const;
    const std::vector<plex::Person>& shelf_people() const;
    const std::vector<plex::MediaItem>& shelf_extras() const;
    int shelf_count() const;
    void select_shelf(int);
    void open_selected();
};

// Live TV: What's On, the Guide, and Recordings, plus the program sheet (watch / record).
class LiveTvScreen final : public ui::Screen {
public:
    explicit LiveTvScreen(AppContext& c, bool auto_live=false, bool guide=false, bool service=false, std::shared_ptr<provider::LiveTv> live={}, bool other_available=false) : Screen(c), live_(live?std::move(live):std::make_shared<provider::LiveTv>(c.server)), other_available_(other_available), auto_live_(auto_live), service_mode_(service), whats_on_(kWoCols, 0) {if(guide){tab_=Tab::Guide;tab_cursor_=1;}}
    ~LiveTvScreen() override { release_tune(); }
#ifdef WEBZY_TV_LAUNCHER
    bool launcher_live();
#endif
    bool service_mode() const {return service_mode_;}
    static constexpr ui::Rect preview_rect{1392,24,448,252};
    void set_preview(std::string channel,std::string title,std::function<void(const plex::Channel&,const plex::Program&)> select) { preview_channel_=std::move(channel);preview_title_=std::move(title);preview_select_=std::move(select);tab_=Tab::Guide;tab_cursor_=1; }
    void record_current_on_load(){record_current_=true;}
    bool has_sheet() const {return sheet_!=Sheet::None;}
    void set_preview_visible(bool visible,bool native){preview_visible_=visible;preview_native_=native;}
    void on_enter() override { load(); if(!preview_select_)load_recordings(); }
    void on_resume() override { load_favorites();load_groups();rebuild_guide();load_recordings(); }
    std::vector<std::pair<plex::Channel,plex::Program>> current_channels() const;
    std::vector<plex::Program> channel_schedule() const;
    void use_dvr(std::string key){dvr_key_=std::move(key);}
    void on_key(Key k) override;
    void update(int dt_ms) override;
    void draw(ui::IRenderer& r) override;
    void focus_hit(int id) override;
    bool on_pointer_click(int x, int y) override;
private:
    std::shared_ptr<provider::LiveTv> live_;
    bool other_available_=false;
    void switch_source(bool emby);
    void load_favorites();
    int live_artwork(const std::string&,int,int,int=1600);
    void play_recording(const plex::MediaItem&);
    enum class Tab { WhatsOn, Guide, Recordings };
    enum class Sheet { None, Details, Busy, StartChoice, Record, Destination, Options, RuleActions, Conflict, Confirm, GuideFilters, FavoriteList, FavoriteMove, GroupList, DvrList, SourceList };
    struct Row { plex::Channel ch; std::vector<plex::Program> progs; };
    static constexpr int kWoCols = 4;

    void load();
    void load_recordings();
    const plex::Program* current_program(const Row& r) const;
    const plex::Program* guide_selection() const;
    void guide_move(int dx, int dy);
    void guide_scroll_into_view();
    enum class GuideFilter { All, Favorites, HD, Movies, Series, Sports, News, Kids, Live, Scheduled, Group1, Group2, Group3, Group4 };
    GuideFilter guide_filter_=GuideFilter::All;
    bool guide_filter_focus_=false;
    std::vector<Row> guide_rows_;
    std::string favorite_edit_;
    void rebuild_guide();
    void open_guide_filters();
    std::vector<std::string> available_favorites() const;
    static const char* guide_filter_label(GuideFilter filter);
    int guide_row_count() const { return preview_select_?4:6; }
    std::string preview_channel_,preview_title_;
    std::function<void(const plex::Channel&,const plex::Program&)> preview_select_;
    bool record_current_=false, recording_mutation_=false;
    unsigned record_generation_=0;
    bool preview_visible_=false,preview_native_=false;
    unsigned tune_generation_=0,guide_generation_=0;
    void open_sheet(const plex::Program& p, const plex::Channel& c, bool details=false);
    void sheet_key(Key k);
    void draw_sheet(ui::IRenderer& r);
    void draw_whats_on(ui::IRenderer& r);
    void draw_guide(ui::IRenderer& r);
    void draw_recordings(ui::IRenderer& r);
    std::string channel_label(const std::string& id,const std::string& name) const;
    std::string rule_channels(const plex::RecordingRule& rule) const;
    void recordings_key(Key k);
    void ask_cancel_grab(const plex::Grab& g);
    void ask_delete_rule(const plex::RecordingRule& u);
    void tune_and_watch();
    void open_player(std::optional<int> offset);
    void release_tune();
    void begin_record();
    void do_record(int template_index);
    void submit_record(plex::RuleTemplate t);
    void recording_options(plex::RuleTemplate t,std::string key={});
    void change_rule_priority(int dir);
    plex::RuleTemplate draft_record_;
    std::string edit_rule_key_;
    plex::RecordingRule action_rule_;
    plex::Grab action_grab_;
    std::vector<plex::Library> record_libraries_;
    std::vector<std::pair<int,std::string>> record_targets_;
    int record_template_=0;
    void remove_recording();
    std::vector<std::pair<std::string, int>> sheet_buttons() const;

    app::ChannelFavorites favorites_;
    app::ChannelFavorites groups_[4];
    std::vector<plex::Dvr> dvrs_;
    void load_groups();
    bool reminder_set() const;
    void toggle_reminder();
    std::string dvr_key_, error_, status_;
    std::vector<plex::EpgProvider> providers_;
    std::vector<Row> rows_;
    std::vector<int> wo_rows_;  // rows with something airing now
    int status_ms_ = 0;
    std::vector<plex::Grab> grabs_;
    std::vector<plex::RecordingRule> rules_;
    bool loaded_ = false, tab_focus_ = false;
    bool auto_live_=false,service_mode_=false;
    Tab tab_ = Tab::WhatsOn;
    int tab_cursor_ = 0;                     // highlighted tab chip (hover/keys); the tab changes on click or Left/Right
    enum class RecTab { Upcoming, Rules, Completed, History, Calendar };
    std::vector<plex::Grab> history_, calendar_;
    const std::vector<plex::Grab>& recording_rows() const {return rec_tab_==RecTab::History?history_:rec_tab_==RecTab::Calendar?calendar_:grabs_;}
    int recording_count() const {return int(rec_tab_==RecTab::Completed?completed_.size():rec_tab_==RecTab::Rules?rules_.size():recording_rows().size());}
    std::vector<plex::MediaItem> completed_;
    enum class RecArea { Chips, List, Panel };
    RecTab rec_tab_ = RecTab::Upcoming;
    RecArea rec_area_ = RecArea::List;
    int panel_btn_ = 0;
    ui::FocusGrid whats_on_;
    int g_row_ = 0, g_first_row_ = 0, rec_idx_ = 0, wo_first_row_ = 0;
    int64_t g_focus_time_ = 0, view_start_ = 0;

    Sheet sheet_ = Sheet::None;
    plex::Program sheet_prog_;
    plex::Channel sheet_chan_;
    int sheet_btn_ = 0;
    std::optional<plex::TuneResult> tune_;
    plex::StartChoice start_;
    std::vector<plex::RuleTemplate> templates_;
    std::string confirm_text_;
    std::function<void()> confirm_yes_;
};

// Live playback of a tuned channel. Keeps the tuner session alive and releases it on exit.
class LivePlayerScreen final : public ui::Screen {
public:
    LivePlayerScreen(AppContext& c, plex::TuneResult tune, plex::Program program, plex::Channel channel, std::optional<int> offset_seconds, std::string dvr = {}, std::vector<std::pair<plex::Channel,plex::Program>> channels = {}, bool service=false, std::vector<plex::Program> schedule = {}, std::shared_ptr<provider::LiveTv> live={})
        : Screen(c), live_(live?std::move(live):std::make_shared<provider::LiveTv>(c.server)), tune_(std::move(tune)), prog_(std::move(program)), chan_(std::move(channel)), offset_(offset_seconds), dvr_(std::move(dvr)), channels_(std::move(channels)), schedule_(std::move(schedule)), service_mode_(service) {}
    ~LivePlayerScreen() override;
    bool service_mode() const {return service_mode_;}
    bool launcher_active() const {return started_&&!finished_&&!switching_&&error_.empty()&&ctx_.player.first_frame_shown();}
    std::string launcher_channel_id() const {return launcher_active()?chan_.key:std::string{};}
    bool launcher_channel(int direction){if(!launcher_active()||channels_.size()<2)return false;if(guide_)close_guide();menu_.close();switch_channel(direction);return switching_;}
    void on_enter() override;
    void on_key(Key k) override;
    void on_key_down(Key k, bool repeat) override;
    void on_key_up(Key k) override;
    void cancel_input() override { preview_.cancel();channel_digits_.clear();channel_digits_ms_=0; }
    bool accepts_repeat(Key k) const override { return (menu_.is_open() || controls_.focus>=0) && Screen::accepts_repeat(k); }
    void update(int dt_ms) override;
    void draw(ui::IRenderer& r) override;
    void focus_hit(int id) override;
    void on_pointer_move(int x,int y) override { if(guide_)guide_->on_pointer_move(x,y);else Screen::on_pointer_move(x,y); }
    bool on_pointer_click(int x, int y) override;
private:
    std::shared_ptr<provider::LiveTv> live_;
    app::NetworkAdvisor network_advisor_;
    ui::SleepStop sleep_stop_;
    bool sleep_menu_=false;
    ui::SubtitleAppearance subtitle_appearance_;
    void expire_sleep_timer();

    ui::SeekPreview preview_;
    std::optional<int64_t> committed_seek_;
    int committed_seek_ms_=0;
    void seek_relative(int64_t delta_ms);
    void seek_to_epoch(int64_t target);
    void release_tuner(bool sleep=false);
    void request_stream(std::optional<int> offset, bool paused=false, bool seek_reload=false);
    void update_live_clock();
    void open_menu(int column = -1);
    void activate_control();
    ui::PlayerControls controls_;
    ui::PlaybackInfoSample diagnostics_;
    void menu_select(int col, int value);
    void heartbeat(const char* state, bool terminal=false);
    void server_stop(std::string reason);
    bool server_stopped_=false, terminal_pending_=false;
    void finish();
    int64_t watching_epoch() const;
    plex::PlexServer::PlaybackDecision server_decision_;
    plex::TuneResult tune_;
    plex::Program prog_;
    plex::Channel chan_;
    std::optional<int> offset_;
    double stream_start_epoch_ = 0;
    std::optional<int64_t> stream_clock_base_ms_;
    int64_t last_watching_epoch_=0;
    uint64_t stream_generation_=0;
    bool pause_intent_=false, stream_origin_confirmed_=false, seek_request_pending_=false;
    int seek_heartbeat_grace_ms_=0,emby_cache_ms_=0;
    std::string error_;
    bool started_ = false, finished_ = false, tuner_released_ = false;
    bool remembered_channel_=false;
    std::string dvr_;
    std::vector<std::pair<plex::Channel,plex::Program>> channels_;
    std::vector<plex::Program> schedule_;
    std::optional<std::pair<plex::Channel,plex::Program>> previous_channel_;
    std::string channel_digits_,channel_notice_;
    int channel_digits_ms_=0,channel_notice_ms_=0;
    void submit_channel_number();
    void last_channel();
    void channel_notice(std::string text);
    const plex::Program* scheduled_program(const plex::Channel& channel,int64_t time,bool next=false) const;
    void refresh_channel_programs();
    bool service_mode_=false;
    struct TunerGate { std::mutex mutex; bool stopped=false, terminated=false; bool pending=false; };
    std::shared_ptr<TunerGate> tuner_gate_=std::make_shared<TunerGate>();
    bool switching_=false;
    std::string switching_title_;
    void switch_channel(int direction);
    void switch_to(std::pair<plex::Channel,plex::Program> target);
    void open_guide(bool record=false);
    void close_guide();
    void apply_guide_selection();
    std::unique_ptr<LiveTvScreen> guide_;
    std::optional<std::pair<plex::Channel,plex::Program>> guide_selection_;
    bool guide_plane_=false,guide_plane_attempted_=false;
    std::string last_timeline_state_;
    int64_t last_live_pos_=0;
    int timeline_buffer_ms_=0;
    int beat_ms_ = 0, overlay_ms_ = 5000, quality_ = 0;
    ui::OptionsMenu menu_;
};

class PlayerScreen final : public ui::Screen {
public:
    PlayerScreen(AppContext& c, plex::MediaItem item, int64_t start_ms,
                 std::shared_ptr<plex::PlexServer> server = {}, std::string ref = {},
                 std::vector<plex::MediaItem> queue={}, int queue_position=-1, std::string queue_title={},std::vector<plex::MediaItem> cinema_remaining={},bool cinema_checked=false)
        : Screen(c), item_(std::move(item)), start_ms_(start_ms), server_(server?std::move(server):c.server), party_ref_(std::move(ref)), adapter_(c.player) {episode_queue_=std::move(queue);playlist_position_=queue_position;playlist_title_=std::move(queue_title);cinema_remaining_=std::move(cinema_remaining);cinema_checked_=cinema_checked;}
    ~PlayerScreen() override;
    void on_enter() override;
    void on_key(Key k) override;
    bool wants_text_input() const override {return bookmarks_.editing();}
    Key text_enter_key() const override {return bookmarks_.enter_key();}
    void on_text(const std::string& text) override {bookmarks_.text(text);}
    void on_key_down(Key k, bool repeat) override;
    void on_key_up(Key k) override;
    void cancel_input() override { preview_.cancel(); hover_preview_.reset(); released_preview_.reset(); last_seek_preview_key_.clear(); }
    bool accepts_repeat(Key k) const override { return (bookmarks_.is_open() || menu_.is_open() || party_panel_ || controls_.focus>=0) && Screen::accepts_repeat(k); }
    void update(int dt_ms) override;
    void draw(ui::IRenderer& r) override;
    void focus_hit(int id) override;
    void on_pointer_move(int x,int y) override;
    bool on_pointer_click(int x, int y) override;
    void on_scroll(int dy) override;
private:
    app::NetworkAdvisor network_advisor_;
    ui::SleepStop sleep_stop_;
    bool sleep_menu_=false;
    ui::SubtitleAppearance subtitle_appearance_;
    void expire_sleep_timer(bool credits=false);

    ui::SeekPreview preview_;
    std::optional<int64_t> hover_preview_,released_preview_;
    int released_preview_ms_=0,hover_preview_ms_=0;
    bool chapters_open_=false;
    int chapter_focus_=0;
    bool has_chapters() const { return !party_playback_&&item_.chapters.size()>2; }
    int chapter_lift() const { return chapters_open_?260:has_chapters()?44:0; }
    void open_chapters();
    void draw_chapters(ui::IRenderer& r);
    int preview_texture(int64_t ms, std::string* ready_key=nullptr);
    std::string last_seek_preview_key_;
    int chapter_texture(const plex::Chapter& chapter);
    void request_preview_index();
    bool preview_index_requested_=false;
    unsigned preview_index_generation_=0;
    struct PartPreviewProbe { bool direct_unavailable=false, index_unavailable=false; std::string url; };
    std::map<size_t,PartPreviewProbe> preview_probes_;
    size_t last_seek_preview_part_=0;
    std::optional<plex::BifIndex> preview_index_;
    std::optional<int64_t> committed_seek_;
    int committed_seek_ms_=0;
    enum class Mode { Direct, Transcode };
    void start(int64_t start_ms);                       // (re)start the stream with the current choices
    void begin_stream(const std::string& url, int64_t engine_start_ms);
    std::shared_ptr<app::SyncPlan> progress_sync_;
    std::optional<plex::PartTimeline> part_timeline_;
    std::vector<plex::MediaPart> movie_parts_;
    size_t active_part_=0;
    int64_t part_base() const {return part_timeline_?part_timeline_->starts[active_part_]:0;}
    void use_part(size_t index);
    void change_part(int64_t at);
    bool resume_paused_=false, network_recovery_attempted_=false;
    bool convert_audio_=false;
    bool can_recover_audio() const;
    int64_t pos() const;                                // position in the whole item, whatever the mode
    int64_t duration() const;
    void seek_to(int64_t abs_ms);
    std::optional<size_t> active_skip_marker() const;
    void skip_marker();
    std::optional<size_t> shown_marker_;
    std::vector<size_t> auto_skipped_markers_;
    int skip_remaining_ms_=0;
    bool automatic_marker(size_t) const;
    bool skip_prompt_visible() const;
    void accept_skip_prompt();
    bool skip_focus_=false;
    void apply_initial_choices();
    void apply_server_track_preferences();
    bool apply_preplay_track_preferences();
    bool server_bitmap(const std::string& codec, bool external = false) const;
    bool select_server_bitmap(int id, int64_t at);
    bool server_bitmap_selected() const;
    std::string playback_error(std::string reason) const;
    void start_initial_playback();
    std::vector<plex::MediaItem> cinema_remaining_, recommendations_;
    bool preferred_version_checked_=false;
    bool cinema_checked_=false, cinema_skip_focus_=false, cinema_transition_=false, cinema_skip_all_=false;
    bool post_play_=false, post_play_loading_=false, episode_catalog_complete_=false;
    bool series_finale() const;
    int recommendation_focus_=0;
    bool recommendation_done_focus_=false;
    bool cinema_skip_visible() const;
    void skip_cinema();
    void begin_post_play(bool credits,const std::string& key);
    void draw_post_play(ui::IRenderer& r);
    void open_recommendation();
    void open_menu(int column = -1);
    void activate_control();
    ui::PlayerControls controls_;
    ui::BookmarkPanel bookmarks_;
    std::string bookmark_key() const;
    std::optional<int64_t> bookmark_position() const;
    void bookmark_keypress(Key k);
    ui::PlaybackInfoSample diagnostics_;
    void menu_select(int col, int value);
    std::pair<int,int> timeline_streams();
    void report(const char* state, bool terminal=false);
    void server_stop(std::string reason);
    bool server_stopped_=false, terminal_pending_=false;
    void finish(std::optional<plex::MediaItem> next = {}, bool completed_credits=false, bool retain=false);
    void load_adjacent_episodes();
    void switch_episode(const std::optional<plex::MediaItem>& target,int position=-1);
    std::optional<plex::MediaItem> previous_episode_, next_episode_;
    std::vector<plex::MediaItem> episode_queue_;
    int queue_index_=0, playlist_position_=-1, playlist_destination_=-1;
    std::string playlist_title_;
    bool queue_open_=false, queue_loading_=false, up_next_=false, up_next_cleanup_pending_=false;
    bool completion_pending_=false, completion_waiting_for_queue_=false, credits_completion_=false;
    int up_next_ms_=0, up_next_total_=0, up_next_focus_=0;
    void complete_episode(bool credits=false);
    void begin_up_next(bool credits);
    void draw_episode_queue(ui::IRenderer& r);
    void draw_up_next(ui::IRenderer& r);
    bool episode_switch_pending_=false;
    unsigned episode_switch_generation_=0;
    std::string episode_notice_;
    plex::MediaItem item_;
    int64_t start_ms_;
    std::string session_, error_;
    struct TimelineGate {
        std::mutex mutex; bool stopped=false, terminated=false; bool pending=false;
        std::pair<int,int> decision_tracks{-1,-1};
        std::string decision_id; // distinct from stable playback session after subtitle changes
    };
    std::shared_ptr<TimelineGate> timeline_gate_=std::make_shared<TimelineGate>();
    std::shared_ptr<plex::PlexServer> server_;
    std::string party_ref_;
    watch_together::PlayerAdapter adapter_;
    bool party_playback_=false, attached_=false, publishing_=false;
    int64_t party_epoch_=-1;
    int publish_wait_ms_=0;
    int party_diag_ms_=0;
    bool stream_started_=false;
    bool software_fallback_=false; int software_probe_ms_=0;
    std::shared_ptr<std::atomic<bool>> publish_cancel_=std::make_shared<std::atomic<bool>>(false);
    void detach_party();
    void start_party();
    using PartyAction=RoomAction;
    std::vector<PartyAction> party_actions();
    void draw_party_panel(ui::IRenderer&);
    bool party_panel_=false;
    int party_focus_=0;
    std::string last_timeline_state_;
    int report_ms_ = 0, overlay_ms_ = 4000;
    std::optional<int64_t> last_report_pos_;
    bool finished_ = false, starting_ = false;
    Mode mode_ = Mode::Direct;
    plex::PlexServer::PlaybackDecision server_decision_;
    std::string playback_request_;
    int session_poll_ms_=0;
    bool session_poll_pending_=false;
    int quality_ = 0, audio_id_ = 0, sub_id_ = 0;      // quality index; Plex stream ids (0 = default / off)
    int64_t offset_ms_ = 0;                             // transcoded streams start at this point of the item
    ui::OptionsMenu menu_;
    int subtitle_search_stage_=0;
    bool subtitle_busy_=false;
    std::string subtitle_notice_;
    std::vector<media::SrtCue> external_cues_;
    media::AssOverlay external_ass_;
    bool external_styled_=false;
    int initial_external_sub_=0;
    int external_sub_id_=0,external_sub_pending_id_=0;
    int subtitle_delay_ms_=0;
    int preferred_audio_index_=-1,preferred_subtitle_index_=-1;
    void persist_stream(bool audio,int id);
    void persist_engine_stream(bool audio,int id);
    void timing_menu(int focus=0);
    int subtitle_timing_focus_=0;
    void activate_external_subtitle(int id,bool persist=true);
    bool subtitle_timing_open_=false,server_track_override_=false;
    std::vector<plex::PlexServer::SubtitleResult> subtitle_results_;
    void subtitle_search_menu();
    void subtitle_search_select(int value);
    bool engine_tracks_[3] = {false, false, false};     // column lists the engine's own tracks (Direct Play)
    void new_session();                                  // a restarted stream gets its own server session
};

class UpdateScreen final : public ui::Screen {
public:
    explicit UpdateScreen(ui::AppContext& ctx, bool startup=false):Screen(ctx),startup_(startup){}
    void on_enter() override;
    void on_key(Key k) override;
    void draw(ui::IRenderer& r) override;
    void focus_hit(int id) override { if(id==0||id==1)focus_=id; }
private:
    void check();
    void install();
    bool busy_=false,confirm_=false,submitted_=false,startup_=false;
    int focus_=0;
    std::string status_;
    std::optional<app::UpdateRelease> release_;
};

#ifdef WEBZY_TV_LAUNCHER
class LauncherSettingsScreen final : public ui::Screen {
public:
    using Screen::Screen;
    void on_enter() override {status_=app::launcher_management_status(ctx_.storage,ctx_.now_epoch());}
    void on_key(Key k) override;
    void draw(ui::IRenderer& r) override;
    void focus_hit(int id) override {if(id>=0&&id<3)focus_=id;}
    void update(int dt) override;
private:
    int focus_=0, elapsed_=0;
    bool confirm_=false, checking_live_=false;
    void submit_action();
    bool live_on() const;
    std::string action_,pending_,message_;
    int64_t deadline_=0;
    app::LauncherManagementStatus status_;
};

#endif
class WatchHistoryScreen final : public ui::Screen {
public:
    bool allows_screensaver() const override {return true;}
    using Screen::Screen;
    void on_enter() override;
    void on_key(Key k) override;
    void draw(ui::IRenderer& r) override;
    void focus_hit(int id) override;
private:
    void load(int start);
    void fetch(int start,int64_t account);
    int64_t account_=0;
    std::shared_ptr<provider::Catalog> history_plex_,history_emby_;
    bool emby_history_loaded_=false;
    std::string emby_history_error_;
    bool history_current() const {return ctx_.catalog()==history_plex_&&ctx_.catalog(provider::Kind::Emby)==history_emby_;}
    int next_=0,filter_=0,focus_=0,scroll_=0,content_height_=0;
    void update(int) override;
    std::vector<std::pair<std::string,int64_t>> last_page_;
    bool more_=false,busy_=false;
    std::vector<plex::MediaItem> items_;
    std::string error_;
    struct Row { int item, top; bool heading; std::string date, clock; };
    std::vector<Row> rows_;
    void rebuild_rows();
    void reveal_focus();
};

class NetworkTestScreen final : public ui::Screen {
public:
    using Screen::Screen;
    ~NetworkTestScreen() override {if(cancel_)cancel_->store(true);}
    void on_enter() override;
    void on_key(Key k) override;
    void draw(ui::IRenderer& r) override;
    void focus_hit(int id) override;
private:
    std::vector<std::shared_ptr<provider::Catalog>> servers_;
    std::vector<net::ConnectionSpeed> results_;
    std::vector<bool> tested_;
    std::shared_ptr<std::atomic_bool> cancel_;
    int focus_=0, running_=-1;
    void start_test();
};

class ServerManagementScreen final : public ui::Screen {
public:
    using Screen::Screen;
    void on_enter() override;
    void on_resume() override {on_enter();}
    void on_key(Key k) override;
    void draw(ui::IRenderer& r) override;
    void focus_hit(int id) override;
private:
    std::vector<plex::ServerInfo> plex_servers_;
    bool loading_=false,switching_=false;
    int focus_=0,first_=0;
    std::string error_;
    int count() const {return int(plex_servers_.size())+1+int(bool(ctx_.server))+int(bool(ctx_.catalog(provider::Kind::Emby)));}
    std::shared_ptr<provider::Catalog> quality_catalog(int row) const;
    std::shared_ptr<provider::Catalog> quality_target_;
    int quality_focus_=0;
    void switch_plex();
};

class SettingsScreen final : public ui::Screen {
public:
    bool allows_screensaver() const override {return !connection_only_&&!editing_relay_&&reset_choice_<0&&signout_choice_<0;}
    explicit SettingsScreen(AppContext& c,bool connection_only=false):Screen(c),connection_only_(connection_only){if(connection_only_){group_=5;row_=marker_row()+14;}}
    void on_enter() override;
    void on_resume() override;
    void on_key(Key k) override;
    void draw(ui::IRenderer& r) override;
    bool wants_text_input() const override { return editing_relay_; }
    void on_text(const std::string& text) override;
    void focus_hit(int id) override;
    bool on_pointer_click(int x,int y) override {if(subtitle_appearance_.is_open()){if(subtitle_appearance_.click(hit_at(x,y),ctx_.settings)){ctx_.save_settings();ctx_.player.set_subtitle_style(ctx_.settings.subtitle_style,ctx_.settings.subtitle_size);}return true;}if(reset_choice_>=0){int id=hit_at(x,y);if(id!=700&&id!=701)return true;}if(signout_choice_>=0&&hit_at(x,y)<400)return true;if(language_choice_>=0&&hit_at(x,y)<300)return true;if(editing_relay_&&hit_at(x,y)<100)return true;return Screen::on_pointer_click(x,y);}
private:
    ui::SubtitleAppearance subtitle_appearance_;
    int row_count() const { return 11 + bool(ctx_.set_desktop_fullscreen) + bool(ctx_.set_desktop_hwdec) + bool(ctx_.set_desktop_fullscreen); }
    std::vector<int> group_rows(int group) const;
    std::vector<int> group_rows() const { return group_rows(group_); }
    std::vector<int> available_groups() const;
    bool personal_row(int row) const;
    void move_group(int dir);
    int choice_count() const;
    int live_quality_row() const { return marker_row()+20; }
    int ask_profile_row() const { return marker_row()+21; }
    void select_group(int group);
    int group_=0,language_choice_=-1,setting_first_=0;
    int signout_choice_=-1,reset_choice_=-1;
    int reset_row() const {return marker_row()+22;}
    int launcher_row() const {return marker_row()+23;}
    int network_row() const {return marker_row()+24;}
    int picture_mode_row() const {return marker_row()+25;}
    int audio_delay_row() const {return marker_row()+26;}
    int night_mode_row() const {return marker_row()+27;}
    int forced_subtitles_row() const {return marker_row()+28;}
    int emby_preferences_row() const {return marker_row()+29;}
    int media_servers_row() const {return marker_row()+30;}
    int arr_first_row() const {return marker_row()+31;}
    int arr_hide_completed_row() const {return arr_first_row()+4;}
    int seerr_first_row() const {return arr_first_row()+5;}
    int screensaver_row() const {return seerr_first_row()+2;}
    int clock_format_row() const {return screensaver_row()+1;}
    int playback_bookmarks_row() const {return clock_format_row()+1;}
    int advanced_statistics_row() const {return playback_bookmarks_row()+1;}
    arr::Connection arr_connections_[3];
    int arr_edit_=-1;
    bool group_focus_=false;
    bool editing_relay_=false,editing_pms_=false;
    bool connection_only_=false;
    void reconnect();
    std::string relay_edit_, relay_error_;
    int relay_key_=0;
    bool relay_shift_=false,relay_replace_=false,relay_input_rejected_=false;
    size_t relay_cursor_=0;
    bool relay_keyboard_visible() const { return !ctx_.set_desktop_fullscreen || ctx_.settings.desktop_onscreen_keyboard; }
    int marker_row() const { return relay_row()+14+bool(ctx_.set_desktop_fullscreen)+2*bool(ctx_.has_updater()); }
    bool marker_setting() const { return row_==marker_row()||row_==marker_row()+1||row_==marker_row()+6; }
    int relay_row() const { return 5 + bool(ctx_.set_desktop_fullscreen) + bool(ctx_.set_desktop_hwdec); }
    void change(int dir);
    int row_ = 0;
};

class SearchScreen final : public ui::Screen {
public:
    bool allows_screensaver() const override {return true;}
    explicit SearchScreen(AppContext& c) : Screen(c), keys_(kCols, kKeyCount) {}
    ~SearchScreen() override { if(search_cancel_)search_cancel_->store(true); }
    bool wants_text_input() const override { return true; }
    void on_text(const std::string& text) override;
    void on_key(Key k) override;
    void update(int dt_ms) override;
    void draw(ui::IRenderer& r) override;
    void focus_hit(int id) override;
private:
    static constexpr int kCols = 10, kKeyCount = 39;
    static std::string key_label(int i);
    void run_search();
    void changed();
    void merge_results();
    bool keyboard_visible() const {return !ctx_.set_desktop_fullscreen || ctx_.settings.desktop_onscreen_keyboard;}
    std::shared_ptr<std::atomic_bool> search_cancel_;
    std::vector<plex::MediaItem> local_,emby_,cloud_;
    std::map<std::string,provider::Ref> alternatives_;
    PlexSession search_session_{ctx_};
    std::shared_ptr<provider::Catalog> emby_search_;
    bool sources_changed() const {
        return !search_session_.current(ctx_) || emby_search_ != ctx_.catalog(provider::Kind::Emby);
    }
    std::vector<bool> remote_;
    bool local_pending_=false,emby_pending_=false,cloud_pending_=false;
    std::string query_;
    std::vector<plex::MediaItem> results_;
    bool in_results_ = false, searching_ = false;
    int pending_ms_ = -1, result_idx_ = 0;
    unsigned seq_ = 0;
    std::string error_;
    ui::FocusGrid keys_;
};

}  // namespace screens
