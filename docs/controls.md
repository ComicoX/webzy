# Controls

| LG remote | Desktop | Action |
|---|---|---|
| Direction pad | Arrow keys | Navigate / preview seek |
| OK | Enter | Select |
| Back | Escape / Backspace | Go back / close overlay |
| Play/Pause | Space / P | Toggle playback |
| Rewind / Fast-forward | Comma / Period | Seek |
| Red | F1 | Context action |
| Green | F2 / I | Playback information |
| Yellow | F3 / O | Options / filters |
| Blue | F4 / W | Watch Together |

Pointer and mouse controls are also supported.

## Home and details

- Left from the first card opens the navigation drawer. Up/Down selects a destination; OK opens it. Back or Right closes it.
- OK on a title opens details. Down browses the available shelves; Up returns to the overview.
- Select a season to open the episode browser. Continue Watching opens it at the relevant episode. Use the top season tabs to switch seasons. Moving across episodes updates the preview; OK or click plays the selected episode.
- Down from Episodes reaches Cast & Crew, Extras and Related when available. Selecting a person opens matching local titles.
- The watched checkmark applies to the selected movie, episode or highlighted season. Confirm before marking watched; Back cancels. Marking unwatched is immediate.
- **More → Add to playlist** on a local movie or episode opens the provider’s regular video playlists. Choose Create new playlist to name a playlist with this first item, or choose an existing playlist and confirm. Use the on-screen keyboard or physical keyboard; Back cancels and Green/F2 saves the name.
- In **Playlists**, select a playlist and use Yellow/F3 or the Edit playlist button (also inside playlist contents). Choose Rename playlist, Delete playlist, or select an entry for Move up, Move down and Remove from playlist. Delete/removal require confirmation with Cancel focused; Green/F2 refreshes the editor. Back returns without a mutation.
- **More** contains ratings, Watchlist and Continue Watching actions when available. Left/Right edits a draft half-star rating; select Save rating to commit, Remove rating to clear, or Back to cancel.

- With Seerr configured, choose **Request / Seerr status** on cloud Details or in local More. OK toggles an eligible season; Select all requestable seasons selects missing regular seasons. Green/F2 or Review request opens confirmation with Cancel focused. Back returns to Details; Refresh status checks Seerr without resubmitting.

Back from the main screen opens the exit confirmation.

## Libraries and search

The bright focus surface or outline identifies the active control; a separate underline or accent indicator marks a saved selection or current item. Scroll indicators are passive and reflect the visible portion of a loaded list. Existing remote, keyboard and pointer actions are unchanged.

Open Filters / sort with Yellow/F3 or the button above the grid. Choose categories on the left and values on the right. Apply filters (Green/F2) commits changes; Reset filters (Red/F1) clears the draft criteria and sort. Back discards drafts. Choose View for poster grid or list.

Discover has Type, Genre and Sort filters; filtered results load in a scrolling grid.

Enable Collections and Playlists in Settings → Interface. Collections are accessed from the relevant library. Playlists are in the drawer; select Play all or an entry to start playback in server order.

On desktop, type or paste into Search and press Enter to submit or open results. On TV, use the on-screen keyboard or enter digits directly with the remote. Search, playlist names and bookmark names accept up to 160 UTF-8 bytes. Backspace removes one Unicode code point at a time. Settings → Interface → On-screen keyboard controls the virtual keyboard on desktop, including the relay editor.

## Settings and watch history

Left focuses the Settings categories; Up/Down selects a category. Right or OK enters its settings. OK changes a switch or opens a selection list. Back cancels a pending selection.

Settings → Playback → Network speed test shows a separate test for each connected server. Use Up/Down or the pointer to select Plex or Emby, OK to run or repeat a test, and Back to cancel/return. Playback speed advice is a non-modal notice; use the existing Quality action if you want to lower quality. Quality lists put Original first, then descending bitrate (up to 80 Mbps 4K; use Original for higher bitrates). Use Up/Down or the mouse wheel to scroll to the remaining choices, and OK or a pointer click to select. Live TV settings keep Use default first.

Settings → Account → Watch history lists plays for the active account. Use All, Movies or Episodes to filter. Scroll with Up/Down or the wheel. Date headings scroll with the entries, and older records load automatically. OK opens details.

Desktop display mode and Home shelf preferences are under Interface. Configure the relay under Watch Together; see [relay setup](watch-together.md).

## Playback

- Up reveals the timeline, returns from the action row or hides the controls. Down focuses the actions.
- Left/Right on the timeline previews a seek. Releasing commits it; Back cancels. Pointer hover previews and click seeks. Plex thumbnails appear when available.
- Down from the action row opens Chapters if there are enough chapter markers. Left/Right browses; OK seeks to the chapter. Up or Back closes the shelf.
- Select Audio, Subtitles or Quality to change playback options. Green/I opens Info (source/stream details, plus live statistics if Advanced playback statistics is enabled in Settings → Interface); Green/I or Back/Escape closes Info without stopping the video. Yellow/O opens combined options.
- Previous/Next and Play queue follow the current show's episode order or the selected playlist. Selecting a queue entry starts it from zero. Back closes the queue.
- Autoplay next episode and Autoplay countdown are in Playback settings. Up Next offers Play now and Cancel; Back cancels. Available countdowns: Instant, 5, 10, 15 or 30 seconds.

### Versions and tracks

Select Version on movie or episode details to choose an available media file/version. The selection is remembered locally. Back cancels. Movie edition labels distinguish separately listed Plex titles.

For Plex single-part media, More → Audio or Subtitles selects tracks before playback, including subtitle Off and online search. For Plex multipart titles, select tracks in the player for the current file. File transitions use the combined title timeline. Emby also offers Version and More → Audio/Subtitles on movie and episode details when media-source/track metadata is available. Select Automatic to use normal language/default preferences, or Off for subtitles. Emby choices are saved locally for that exact account and media source; online subtitle search is available on both providers; Emby multipart playback uses separate part timelines.

### Skip markers and cinema

Playback settings offer Off, Manual or Automatic for intro, credits and commercials. Manual displays a five-second Skip prompt; Automatic skips unless you select Watch. Intro also offers Auto except season premieres. Final-credit skip finishes playback. Emby supports intro, credits and commercial markers when provided by the server. Skip prompts are not offered in Watch Together.

Cinema mode reveals trailer count and pre-roll options for both providers. Select Skip to movie (Plex) or Skip trailers (Emby) to bypass remaining clips. More → Watch Trailer plays an available trailer. Post-play recommendations can be disabled independently; select a card to open details or Done/Back to dismiss.

### Subtitles

Subtitles → Subtitle timing adjusts locally rendered subtitles by 250 ms, up to ±10 seconds. Left/Right selects Earlier, Later, Reset or Done; OK activates it. Positive values delay subtitles.

Subtitle appearance is in Settings → Subtitles and the playback subtitle menu. Up/Down selects a setting, Left/Right changes it, and OK activates the option. Reset defaults and Done are in the footer. Changes save immediately.

### Sleep timer

Enable Allow sleep timer in Playback settings to show the clock button before Info. Select Off, 15–120 minutes or End of current movie or episode. On webOS, choose Stop playback or Turn off TV. The timer continues during pause and buffering, and resets when leaving playback.

## Live TV

Live TV appears only for a connected provider with accessible configured television service. When both Plex and Emby qualify, Guide → Filters → TV source switches between them. The same channel and recording controls are used; favorites, groups and reminders stay scoped to the selected provider/account.

- Red/Blue switches channels (F1/F4 on desktop). Last channel in the player (L on desktop) returns to the previous successfully tuned channel.
- Enter the channel number during playback using a supported remote or keyboard. OK tunes immediately, or wait briefly; Back cancels entry. For a decimal channel number, use the period key. The channel must be in the loaded lineup and match uniquely.
- The playback overlay includes the current program and upcoming program from the loaded guide. The timeline spans the available capture buffer. For Emby, this means retained HLS segments on native webOS or the backend-reported seekable cache on desktop, not the whole elapsed programme. On the timeline use Left/Right (or rewind/fast-forward), hold to move farther, release to seek; Back cancels the preview. Click anywhere on the timeline to seek directly, including to the latest available point. Seeking works while paused and does not resume playback until requested.
- Remove recording asks for confirmation, with No selected. Back or No cancels without changing the recording.
- Guide in the player (G on desktop) opens the guide with the active channel in a preview. Back restores fullscreen; select another channel to tune it.
- Green/F2 opens guide Filters. Select Reorder favorites to change channel order; changes save immediately for the active server/profile.
- Guide Filters includes four saved channel groups. Add or remove a channel from groups using the program options. When more than one DVR is listed, use DVR source from the full guide to select a separately mapped lineup.
- Choose Remind me in a future program’s options to display an in-app notification at its start. Reminders are session-only and do not wake the device or tune automatically.
- Record opens recording options for the current program. In the guide, Yellow opens program options; OK on a future program opens recording options.
- Recordings → Manage rule edits available preferences or deletes a rule; Plex also supports priority changes. Emby scheduling and series rules use its server defaults. Completed recordings can be played; deletion of completed Emby recordings and editing individual existing Emby timers are not supported. History and Calendar show server-reported events. Select Schedule recording or Save changes to commit recording options.

## Sign-in and profiles

On the setup screen, scan the Plex code and/or fill the Emby form. Choose Continue when ready. Select an Emby field with OK. When the virtual keyboard is visible, OK/Enter activates the focused key or button; select Done or press Green (F2 on desktop) to commit the field. Physical typing and paste remain available. When the virtual keyboard is hidden, Enter commits the field directly. Select Sign in separately to authenticate. The setup keyboard is always available; Settings → Account → Emby account respects the desktop keyboard preference. Find local servers lists LAN addresses. Back cancels editing. Continue opens Profile management. Use the arrow keys to select a profile or control and OK to change visibility, administrator or a linked account. Add Emby user adds another Emby login; Auto-match is available with both providers. Continue or Green saves; Back cancels changes. The administrator can reopen the page from Settings → Account → Profile management. Reconnect and Sign out affect the selected Emby user.

## Plex connections

Settings → Account → Reconnect to Plex retries the connection. Local connections only disables remote direct and Relay fallback. Plex server address opens the address editor; Green saves and Back cancels. Clear the address and save to restore automatic discovery. Leave an active room before changing connections.

## Software updates

Settings → App information → Check for updates checks manually. Check for updates at startup toggles automatic checks. Confirm Yes to install an available update; No or Back cancels. The installed version appears in Settings. See [updates](releases.md#update-behavior).

If a Plex administrator stops playback, OK or Back dismisses the notice and returns to the previous screen.

Open Movies, TV Shows or Search from the drawer. Home includes both providers’ Continue Watching and Recently Added shelves. Use OK to open titles, seasons and episodes; Back returns to the previous view. Shared titles offer Plex or Emby when playing with the default Ask preference. Change the preference in Settings → Playback. Emby uses the same playback controls, quality, audio/subtitle menus and sleep timer as Plex. Left/Right previews and seeks on release. Press Down twice to open available chapters. Previous/Next, Play queue and Up Next use the Emby series order. Server-rendered subtitles cannot be adjusted locally.


The optional webOS dedicated Live TV mode restores the saved channel and authorized last-used profile, skipping only the optional startup profile prompt. CH+/CH− and Guide use native events; Red/Blue and the Guide action remain fallbacks. Back dismisses overlays without leaving dedicated playback or the fallback guide. Yellow opens ordinary options. Choose Webzy in the three-row Bar to enter full browsing, or a media card to open its details. Normal Live TV retains ordinary Back behavior. The manually launched Bar uses Up/Down between rows, Left/Right to browse, OK to open, Back to close, and pointer activation. With persistent Webzy Bar enabled, Home opens the overlay. Settings → App information → Webzy Launcher offers an independent Live TV replacement control: enabling checks current Plex DVR setup and reports an error if unavailable; disabling does not require the server or DVR to be reachable.

### Picture and sound preferences

In Settings → Playback, select Picture size and choose Fit, Fill or Stretch with Up/Down and OK; Back cancels. In desktop Settings → Audio, choose Audio delay (50 ms increments) or toggle Night mode. In Settings → Subtitles, toggle Automatic forced subtitles to select matching forced text when normal subtitles are off. These preferences apply on media load and explicit pre-play subtitle choices override automatic selection. On native webOS, Player Info displays the playing video and audio formats, dimensions, dynamic range, audio path and network buffer. Firmware capability checks run silently.

Green/I opens or closes the same playback information layout for Plex, Emby and Live TV. It displays the media being played, selected subtitles and available source/stream properties. For server streaming it also shows the quality limit and available conversion information.

### Emby playback additions

Use Subtitles → Search subtitles to select a language and choose a result from the connected server. A successful download with a returned track index selects the subtitle for the current source, preserving playback position. Back closes the search. Explicit audio/subtitle choices are remembered for the selected Emby item/source; version and pre-play choices remain available in details. Intro, credits and commercials use the existing skip controls when Emby provides markers. Additional video parts play in server order; the timeline shows the current part.

### Emby browsing and account actions

Use Movies and TV Shows for the combined Plex/Emby library grids and common Filters / sort. Choose Provider → All providers, Plex or Emby when both are connected. Watchlist includes Plex Watchlist items and Emby Favorites. Enable Collections and Playlists in Interface settings to show their shared destinations. Settings → Account → Watch history includes both connected providers' viewing activity. Live TV appears only when a supported server reports configured TV service. In a video playlist, use Play all or choose an item; the player offers Previous/Next item and Play queue. In details, use More for Watchlist, Like/Dislike/Clear rating, Watch Trailer when available, or Remove from Continue Watching when opened from that shelf. Select a cast member to browse their titles. Select an extra to play it. Provider-specific operations remain scoped to the selected item/account.

### Emby recommendations and remote control

The combined Movies filters include resolution, dynamic range, audio language and subtitle language, using available file metadata. New Emby movies use the shared cinema preferences when a server-provided intro list is available. Up focuses Skip trailers; OK starts the main movie. After completion select a recommendation or Done. Under Settings → Subtitles, Use Emby playback preferences enables account defaults for automatic tracks, resume rewind and episode autoplay; explicit choices take priority. Authorized Emby remote commands operate on standalone Emby playback. Play Now can start one item from Home; timed server messages dismiss automatically, and OK or Back acknowledges a modal message.

### Media servers and playback-source preferences

Open Settings → Account → Media servers to select an authorized Plex server or open the Emby profile manager. Use Up/Down, OK or the pointer. The existing active server remains connected if a switch fails. In the Emby sign-in form, choose Sign in with Emby Connect to use a Connect username/email and password, then choose the linked server; Use server address returns to ordinary sign-in. Local/remote HTTP routes still require the existing insecure connection permission.

For supported matched titles, open More → Preferred playback source and choose Plex, Emby, Ask, Best available or Use global preference. More → Copy watched status offers Plex to Emby or Emby to Plex; read the confirmation before selecting Yes. No is initially focused. This manual copy does not synchronize resume positions or enable the separate optional progress sync.

In Media servers, choose a connected server’s Video quality row to set a server/account-specific override or Use default. Settings → Playback → Shared content preference offers Best available; More → Preferred playback source can override that setting for a matched title. More → Copy watched status also offers Enable/Disable progress sync for a matched movie or episode; enable only if you want subsequent normal playback to update the matching title on the other server.

### Optional integrations and Watchlist download status

For the administrator, open Settings → Integrations and enter each optional Sonarr/Radarr server URL and API key using the existing remote keyboard or physical keyboard. Addresses without a scheme receive `http://`; explicit HTTPS is preserved. Keys are masked. Clear the key to disable; changing the URL also clears the key. Back cancels editing. Open Watchlist or a movie/TV library to see acquisition status below matching posters. Details also display progress, and a tracked series includes aired missing episode cards in the normal season browser. Missing episode cards are greyed out and marked Not available; focus one to read its synopsis and status, but OK cannot play it. Hide completed Sonarr/Radarr progress in Integrations defaults On; turn it Off to show completed bars. Enter a missing season to browse its aired entries, and Back returns to the series overview. Reopen the series after Plex or Emby imports a new episode to refresh the local playable inventory.


Configure Seerr in the same Integrations category. Its address and masked API key are grouped separately from the Sonarr/Radarr credentials. The Configured status indicates saved credentials, not a live connection test.

### Watchlist filters and sorting

From Watchlist, Up from the first poster row focuses Filters / sort; OK opens it, or use Yellow/F3. Choose Availability or Sort with Up/Down, Right to choose a value, OK to select it, then Green/F2 or Apply filters. Back cancels unapplied changes; Red/F1 resets the draft. Poster grid and List are available under View. Status filters remain active when returning from Details, including when there are temporarily no results. Arr and Seerr statuses refresh independently from the local inventory; Unknown does not mean missing.

### Upcoming calendar

Open Upcoming from the Home navigation drawer, just above Settings. Left/Right moves between the range, type and Refresh controls; OK cycles the selected range/type or refreshes. Down enters the date-grouped agenda; Up/Down browses, rewind/fast-forward jumps seven entries, and Up from the first entry returns to the controls. OK opens a verified title's Details when available; schedule-only entries display information without a playback action. Green/F2 refreshes, Yellow/F3 changes type, and Back returns. Pointer controls mirror the focused actions.


### Screensaver

Choose Off, 1, 3, 5, 10 or 15 minutes in Settings → Interface → Screensaver (default 5 minutes). While the artwork screensaver is visible, the first remote key, keyboard input, pointer motion, click or scroll dismisses it without activating the underlying focused card. The normal controls then resume. The screensaver never covers an active or paused player or Watch Together room. Settings → Interface → Clock format selects 24-hour (default), 12-hour or Off for both the moving screensaver clock and the upper-right playback clock. The artwork title remains visible with the clock disabled; both fade in and out together in a clean text-only caption and move to another corner while hidden between slides. Artwork holds at 100% through fade-in, then zooms steadily without a fixed end-scale target until it fades to black. Black screensaver frames contain no text. The player clock is smaller and unboxed.

### Home shelf editor

In Settings → Interface → Home shelves, Up/Down selects a shelf, Left/Right selects Visibility / Up / Down, and OK performs the selected action. Green applies, Back cancels; Apply, Cancel and Restore visibility are also reachable at the bottom. Pointer clicks activate the same controls. Continue Watching stays pinned. Settings → Interface → Home rows is a separate choice list: 1 row / With preview, 2 rows / With preview, or 3 rows / No preview. The saved option is marked Selected. Up/Down moves focus, OK or a pointer click saves, and Back/Escape cancels without changing the layout. Other Settings selection lists use the same interaction; binary preferences are switches and navigation actions use a right chevron.

### Playback bookmarks

With **Playback bookmarks** enabled in Settings → Playback (default Off), Down reveals the player action row; move Right to **Bookmarks**, then OK. Up/Down browses the list. OK on **Save current position** records the current confirmed time; OK on an existing bookmark opens Jump, Rename or Remove. Escape / Back closes the entire bookmark menu in one press and cancels any unfinished rename or removal without stopping playback. Rename uses the remote-compatible keyboard (or desktop text input with Green/Enter to save when the on-screen keyboard is disabled). Pointer and wheel navigation are supported. Removal defaults to Cancel. Bookmarks are only offered for eligible standalone movies and episodes.
