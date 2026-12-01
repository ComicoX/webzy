# Controls

| LG remote | Desktop | Action |
|---|---|---|
| Direction pad | Arrow keys | Navigate or preview seek on timeline |
| OK | Enter | Activate focused action |
| Back | Escape / Backspace | Close overlay or go back |
| Play/Pause | Space / P | Toggle playback |
| Rewind / Fast-forward | Comma / Period | Seek backward / forward |
| Red | F1 | Context action |
| Green | F2 / I | Playback information |
| Yellow | F3 / O | Playback settings |
| Blue | F4 / W | Watch Together controls |

During playback, Up reveals the timeline, moves from playback buttons back to the timeline, or hides the controls when the timeline is already focused. Playback information stays visible until explicitly dismissed. Down focuses playback controls. Left/Right on the timeline move a seek preview; release commits the selected position. In menus the same keys navigate choices. Back cancels a pending preview. A missing key release leaves the preview pending; Back cancels it. No inactivity timer initiates playback seeking. When Plex has generated video previews for the selected media part, the preview displays a cached thumbnail and timestamp. Pointer hover over the timeline previews without changing playback; clicking the timeline commits the existing pointer seek. Webzy prefetches a bounded BIF index only when the selected media part advertises SD or HD previews, and retrieves individual images as needed. If no index is advertised, no preview requests are sent. A direct-image HTTP 404 stops further direct preview requests until the next playback, while a downloaded index can still supply frames. The preview card sits immediately above the timeline, retaining the last available cached image during an active scrub until the next image is ready. Without an available image, only the compact timestamp is shown at the seek position. A pending seek preview remains visible until release or cancellation; a committed preview or inactive pointer hover expires after one second.

When the selected movie or episode has more than two usable chapters, press Down from the playback action row to raise the controls and reveal a horizontal **Chapters** shelf. The shelf initially focuses the current chapter, displays server-provided names, timestamps and artwork where available, and scrolls horizontally with Left/Right. OK seeks once to the chapter start. Up or Back returns to the action row without seeking. Click the Chapters affordance to open it; click a card to seek, or use the mouse wheel to browse. Standalone chapter starts are indicated on the timeline only when the shelf is available. Watch Together does not expose chapter navigation; ordinary room seek permissions remain unchanged.

On Linux, open Settings → Interface → Desktop display to switch between fullscreen and windowed mode without restarting. This option is intentionally hidden on television builds.

## Home navigation

Back/Escape when it would exit Webzy opens a confirmation dialog. Cancel is initially focused; choose Exit with Right and OK, or press Back to dismiss. Normal Back navigation does not prompt.

Select the hamburger button at the top left with OK or click it with the mouse. Use Up/Down to move through destinations, OK to open one, or Back/Left/Right to close the drawer. From the collapsed hamburger, Down enters the content shelves. From the first card in a shelf, Left opens the drawer. Manage hidden shelves in Settings → Interface → Home recommendations. Home previews are informational; OK on the focused card opens details. The server name is hidden by default.

TV Shows → Show opens the series overview with its Seasons shelf. OK/Enter on a season opens the episode browser; the preferred season and episode follow the most recently started unfinished episode, otherwise the first unwatched regular episode. Continue Watching opens the same episode browser directly with the exact episode preselected when Plex supplies its identity. The season bar and episode row keep their final positions while metadata loads.

In the episode browser, the top season tabs change seasons in place. From the playback actions, Up focuses the season tabs and Down focuses the landscape episode row. Left/Right moves within the focused row; focusing an episode updates its title and synopsis immediately, and OK/Enter plays or resumes it directly. A single pointer click also plays the selected episode, while pointer hover updates its preview. Up from the episode row returns to playback actions, then to the season tabs. Back returns to the preceding screen. Watched episodes use the same green checkmark as watched posters.

The series overview offers a Season checkmark action only; there is no whole-series watched action. Highlight a season in the Seasons shelf, press Up to the season checkmark (labelled with the selected season) to update that entire season. In the episode browser, the Episode checkmark updates only the selected episode; there is no season-wide action. The movie detail screen offers its own watched action. Mark as watched opens a content-specific confirmation with No focused; Right then OK confirms Yes, and Back cancels. Mark as unwatched is immediate.

Open the compact **More** (three dots) action to access Rate and, when applicable, Rate season, Remove from Continue Watching or Add to / Remove from Watchlist. Library titles have no separate Watchlist button; cloud-only titles retain their primary Watchlist action. A saved personal rating is displayed as a smaller unlabeled five-star row beneath provider ratings. The five-star rating dialog supports half stars: Left/Right changes the selection, OK saves it, Down moves to Remove rating or Cancel, and Back cancels. A pointer click on either half of a star saves that value. On the series overview Rate applies to the show and Rate season to the highlighted season; in the episode browser Rate applies to the selected episode. Continue Watching removal applies only to the original opened item. Settings → Account → Watch history opens date-grouped viewing records for the selected server and active account. Scroll with Up/Down or the mouse wheel; older records load automatically as the selection approaches the end, while earlier records remain available. All/Movies/Episodes filters narrow accumulated records and load further records as needed. Select a row to open its details; Back returns to the preceding screen.

## Pre-play audio and subtitle selection

On local movie details or the selected episode in the episode browser, open More (the three-dot button) → Audio or Subtitles. Use Up/Down and OK or a pointer click to select a track for the current media version; Back cancels without changing the selection. Subtitles also offers Off and Search subtitles online. Select a language and result to download through Plex. When the new subtitle is found on the selected file, the refreshed subtitle list opens for explicit selection. If Plex attaches it elsewhere or does not yet expose it, reopen the title; Webzy does not guess a stream ID. Explicit choices are saved to the active Plex profile and used on the next Play, Resume or Start over. Tracks that require unavailable server rendering or lack an exact Direct Play mapping are labelled accordingly. For multipart titles, select audio and subtitles in the player for the current file; the pre-play track menu remains single-part only.

## Movie and episode versions, movie editions

On local movie details or the selected episode in the episode browser (Up from the episode cards), move Right along the actions to **Version** when multiple media entries are available. Press OK to open the selection list, Up/Down to highlight a supported version, and OK to select it; Back cancels. Pointer selection is also available. The details technical line reflects the choice; use Play, Resume or Start over to start the selected version. An explicit choice is remembered on this device for the current Plex server, profile and exact movie or episode, including after closing details or restarting the app. Choosing another version replaces the saved choice; Back does not save. Previous/Next, autoplay and playlist playback restore the destination title’s own preference if it is still available, otherwise the normal default. Sign-out clears saved version preferences. Watch Together uses its existing room media selection instead. Plex edition labels distinguish separately listed movies in the library and details.

## Search and settings

On desktop, type or paste into Search, use Backspace to edit, Enter to submit/focus results, and Enter again to open a result. Escape returns to the prior screen. The virtual keyboard can be hidden in Settings → Interface → On-screen keyboard. On television, use the directional pad and OK to type with the virtual keyboard.

In Settings, Left focuses the category sidebar, Up/Down select a category, and Right or OK enters its options. Language preferences and Audio boost open a selection list. In Details, Down enters the first shelf and continues through the available Cast & Crew, Extras and Related titles; Up returns to the overview. The TV show overview keeps its Seasons shelf ahead of Cast & Crew; the dedicated episode browser uses season tabs and episode cards as described above. OK on a person opens matching local titles. Playback buttons are icon-only except when focused; Yellow still opens the combined options menu.

During standalone TV episode playback, press Down to focus the player action row, then Right to reach Previous episode or Next episode (after Info). OK or a pointer click switches to the selected neighbor from the beginning. Only available neighbors are shown; switching can cross a season boundary. The original episode’s progress is reported before the new playback session begins. These actions are not offered in Watch Together. Select **Play queue** after the available neighbor controls to browse the current show in season/episode order. Up/Down selects an episode, OK plays it from the beginning, and Back closes the queue. The current episode is labelled Now playing. Pointer selection also works.

Settings → Playback → Autoplay next episode defaults On. Autoplay countdown offers Instant (0 seconds), 5, 10 (default), 15 and 30 seconds. On completion or final-credit skip, Up Next displays the next episode artwork and information with a countdown. Left/Right selects Play now or Cancel, OK activates, and Back cancels. Instant skips the countdown. Autoplay never wraps at the end of the show or advances Watch Together playback.

Settings → Playback lists Skip intro and Skip credits immediately after Video quality. Off disables prompts; Manual (default) focuses a five-second Skip prompt, then dismisses it without seeking. Automatic focuses a five-second Watch prompt; OK cancels, otherwise playback skips at expiry. Intro also offers Auto except season premieres: episode one (or unknown episode number) uses Manual. Prompts are offered once per marker per session, and countdown pauses when playback is paused or buffering. Non-final credits seek to the marker end; final credits complete playback. Watch Together disables marker skipping. The compact translucent slate skip/watch overlay contains a countdown and progress strip; the existing five-second timing and remote/pointer activation are unchanged.

## Libraries

Open **Filters / sort** with Yellow (F3), Up from the first row and OK, or click the button. The left pane lists filter categories and their selected values; move Up/Down between categories and Right or OK to enter the available choices. OK selects a choice without applying it yet; Left returns to the categories. Select **Apply filters** (Right from the values pane or Green/F2) to reload the library with the combined criteria. **Reset filters** (Red/F1) clears the staged criteria and sort, keeping the view layout; Apply commits the reset. Back discards the draft. The header shows the number of active filters. The colored remote shortcut hint in the filter footer is shown only on webOS; desktop retains the Apply and Reset buttons and keyboard shortcuts. Choose View → Poster grid or List; preferences are stored locally by server/profile/library. Title starts with offers A–Z and 0–9 prefix browsing. Additional pages and artwork are prefetched while browsing.

Use Settings → Interface → Show Collections / Show Playlists to hide or restore either navigation entry. Both default to Off. Enable either independently.

Open **Collections** from a library using Up from its first poster row, then Left from Filters / sort and OK; the Collections button is also clickable. Select a collection to browse its contents, then select a title to open its normal details. Back returns through the collection and library screens.

Open **Playlists** from the Home drawer. Choose an existing Plex video playlist and select an item to start playback from that entry, or use Up from the first row and OK on **Play all** to begin at the first entry. The player follows the playlist’s server-defined order from the selected position, including repeated titles and mixed movies/episodes. Previous item, Next item and Play queue are available for the relevant entries. The existing autoplay toggle and countdown also apply to playlists; Back or Cancel on Up Next stops advancement. Playback starts from zero for each entry, never wraps, and does not change the stored playlist or the room’s media.

In Discover, Yellow (F3) or Filters / Sort opens Type, Genre and Sort. Active filters display a continuous poster grid. Move Down to browse further pages; available catalog sections and recommendation pages load as the selection approaches the end. The grid stops when available provider pages are exhausted.

The Live TV navigation entry is hidden until the connected server reports a configured DVR. Availability is refreshed when returning to Home.

In Guide, select **Filters** or press Green (F2). From the first guide row, Up twice reaches Filters (Up once in the in-player guide). Choose All channels, Favorites, HD channels, Movies, TV shows, Sports, News, Kids, Live programs or Scheduled recordings. Program filters use the loaded Plex guide metadata; missing metadata may produce no matches. Filters affect only the guide and reset when a new guide screen opens. Select **Reorder favorites** in the same menu, choose a channel, and use Move up / Move down. Back or Done returns to the list. Order is saved immediately for this server/profile and applies to the guide and channel navigation. Add or remove a favorite via the program options.

During Live TV playback, select Guide in the action row (desktop shortcut G) to browse with the active channel playing in the top-right preview. Back restores fullscreen; selecting another channel tunes it. Back during tuning or failed playback exits rather than leaving an unusable player. Select Record in the player action row to open the current program recording options without retuning. In the in-player Guide, Yellow opens program details; OK on a future program opens its recording options. In Recordings, choose a rule and Manage rule to edit preferences, move priority or delete it. History and Calendar show server-reported events; a reported conflict offers priority and cancellation actions when identifiable. In Recording options, Up/Down selects a row, Left/Right or OK changes its value, and Schedule recording / Save changes applies it.

Settings → Audio → Allow app audio downmix toggles the local channel policy for subsequent playback. On TV, Off refuses multichannel downmix and disables local boost. On Linux, Off prefers the original layout; the audio device may still downmix. Green / I opens Info, including engine audio path and effective gain.

During VOD playback, open Subtitles → Subtitle timing. A compact overlay leaves video visible: Left/Right move focus between Earlier, Later, Reset and Done; OK activates the focused button, Back closes; pointer controls are also available. The current offset also appears in Info. Server-burned subtitles do not offer timing adjustment.

## Software updates

The bottom-left of Settings and the Software update header display the installed version, including any local Git commit/dirty suffix.

Settings → Account → Check for updates at startup toggles the saved preference (default On). A startup update prompt defaults to No. Select Yes to download, verify, install and request relaunch. Open Software update to check manually and receive the same Yes/No installation prompt, even if startup checks are disabled. Installation failures show an error. See [release instructions](releases.md#update-behavior).

### Server-requested playback stop

When Plex returns a termination code, playback stops and Webzy displays the server reason. Press OK/Enter, Back or click OK to return to the previous screen. The stopped stream cannot be resumed from this notice.

### Cinema experience

Settings → Playback offers Cinema mode (Off). Turning it on reveals the indented Number of trailers (None or 1–5, default 2) and Cinema pre-rolls (Off) controls on a shared settings surface. Cinema mode, pre-rolls and post-play recommendations use explicit On/Off switches. Turning it off hides these controls but retains their values. Plex server Extras and library settings determine eligible trailers; Webzy does not change them. Post-play recommendations (On) is independent. Use More → Watch Trailer on movie details when an available trailer is listed. During a cinema prefix use the translucent Skip to movie button to bypass remaining clips. It is only visible and actionable with the playback controls; Up from the visible timeline focuses it, Down returns to the timeline, and Up from the button hides the controls. After a standalone movie or confirmed series finale finishes, browse related titles with Left/Right, OK or pointer to open details; Up focuses Done without scrolling the row; Down restores the previously selected recommendation. Back or Done dismisses. Recommendations do not automatically start another title. Resumed movies, explicit playlists and Watch Together do not run the cinema prefix.

### Sleep timer

Enable Allow sleep timer in Settings → Playback (Off by default), then select the dedicated clock button immediately before Info. Choose Off, 15, 30, 45, 60, 90 or 120 minutes, or End of current movie or episode (VOD only). Select the expiry action using the webOS-only footer; Stop playback is the default, Turn off TV requests standby after session cleanup. Remaining time appears with playback controls. The timer counts elapsed time even during pause or buffering, follows continuous playback transitions and resets when leaving playback. Watch Together does not offer a sleep timer. An unconfirmed standby request leaves a dismissible notice.

Open Subtitle appearance from Settings → Subtitles or the playback subtitle menu (immediately below Subtitle timing in VOD). Up/Down selects a setting, Left/Right changes it, and OK activates the focused option. Mouse controls are available. From the last setting, Down enters the footer; Left/Right moves between Reset defaults and Done, Up returns to the last setting, and OK activates the selected button. Changes are saved immediately; Back closes the editor.


## Multipart playback

A version containing multiple files with known positive durations plays in order using the existing controls and a combined timeline. Play, Resume, Start over, remote seek, pointer seek and chapter navigation use title-relative positions. Each transition loads the destination file separately and may briefly buffer. Audio and subtitle menus refer to the current file; an end-of-title sleep timer and post-play wait for the final file. Watch Together remains single-part only.
