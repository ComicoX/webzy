# Changelog

## 1.0.15

- Keep the selected Plex audio track and pause state through quality changes. On LG TVs, restore audio after startup and retry once with AAC if a stream unexpectedly has no audio track.
- Refresh Home and Discover with larger artwork, clearer focus rings, drawer icons and a remaining-time indicator on the single-row Home layout.
- Improve text contrast and eliminate gaps in gradients at scaled desktop resolutions.
- Keep Home selection when Recently Added arrives late, a custom shelf is hidden or the drawer changes.
- Retry failed library and Discover pages without losing the current cards or filters. Press Green to focus Retry, then OK to try again.
- Reduce desktop playback stalls at startup and after seeking by delaying subtitle clock reads until libmpv starts presenting frames.
- Restore Home shelf focus after drawer refreshes and delay retries when Discover is unavailable.
- Retry failed Discover recommendation pages when filters are reapplied. Stop Plex library prefetch when pages repeat.

## 1.0.14

- Polish ui and settings
- Add Advanced playback statistics
- Add bookmarks
- Create, rename, delete and manage Playlists
- Improve home customization
- Add a lock to screensaver and playback overlay.
- Add screensaver animations

## 1.0.13

- Stabilize movie and TV Details artwork, including poster and Extras metadata during refresh and same-image texture size changes.
- Synchronize local external subtitle overlays with the presented playback clock and retain newly read native subtitle cues after backward seeks.
- Add optional Sonarr v5 and Radarr v7 download and availability bars in Watchlist, libraries and Details, with aired missing episodes in their correct season/episode positions and bounded refreshes.
- Accept bare Sonarr/Radarr server addresses, hide completed acquisition progress by default, and distinguish missing episodes with greyed-out cards.
- Add optional Seerr movie and season requests from Discover, Watchlist and title Details, with availability checks and explicit confirmation.
- Add Watchlist availability and acquisition filters, status-based sorting and poster/list views for Plex and Emby.
- Add an Upcoming release and episode calendar using Plex and Emby.
- Add an optional library-artwork screensaver with adjustable inactivity timeout, enabled after five minutes by default.

## 1.0.12

- Improve metadata parsing, subtitle text handling and Watch Together WebSocket validation.
- Recover artwork requests after temporary failures and invalidate missing-image entries consistently across sizes.
- Isolate Webzy’s private runtime from LG native playback libraries to prevent unintended symbol interposition during decoder startup. Audit the packaged executable and log the exact build identity.

## 1.0.11

- Preserve Plex resume positions and subtitle selection during playback initialization; suppress brief Live TV timeline-state chatter.
- Reuse scoped library, DVR, Watchlist and Home Discover results; improve public artwork loading and avoid repeatedly fetching missing images.
- Fix Live TV replacement verification handoff for configured Plex DVRs and distinguish launcher storage failures from Plex failures.
- Fix LG startup when webOS resets permissions on the existing app-owned settings directory; restore private access automatically without resetting accounts.
- Defer LG firmware player initialization until a playback request, restore the previous native control-return convention, and prefer the firmware readiness query when available.
- Add startup and native initialization diagnostics for launch and playback failures; preserve the current app ID and private settings.

## 1.0.10

- Harden LG native playback startup and firmware callback handling, including compatibility with both observed Starfish string ABIs.
- Remove completed app-ID migration handling; retain the current app identity, existing settings and normal updates.

## 1.0.9

- Fix new-ID LG webOS startup with independent private settings storage and safe migration from the old installation.
- Keep the legacy Webzy app usable if migration fails; verify package identities and align the native player and launcher with the installed app.
- Fix Windows Release compilation of Emby playback markers.
- Give notice about the updated app id
- Finish up Emby integration
- Add a Provider filter to shared Movies and TV Shows, preserving the selected Plex or Emby source.
- Integrate Emby LiveTV
- Add shared movie resolution, dynamic-range and audio/subtitle language filters; include Emby recommendations, playable local extras, cinema sequences and post-play suggestions.
- Complete Emby playback improvements with subtitle search/download, remembered in-player track choices, sequential multipart playback, commercial marker support and Direct Stream fallback.
- Confirm removal of a scheduled recording before deleting its rule.
- Fix Live TV time-shifting in active recordings

## 1.0.8

- Show a branded loading screen on all platforms and disable the LG system launch spinner.
- Add Live TV Now/Next, last-channel switching, numeric channel entry, saved channel groups, program reminders and DVR source selection; streamline guide loading.
- Show consistent resolution, codec, dynamic range, frame rate, bitrate and audio information in Plex and Emby details and playback Info, with clear source and conversion labels.
- Add firmware-gated HDR and Dolby Vision metadata.
- Increase on-demand video buffering, continue downloading while paused, and retry temporary network interruptions.
- Add Plex and Emby server speed tests with longer timed downloads and non-intrusive lower-quality suggestions during playback.
- Expand 4K quality presets up to 80 Mbps.
- Simplify release downloads: one binary per platform, automatic GitHub source archives, and a separate linked page for dependency build materials.

## 1.0.7

- Accept MSYS2 tilde-versioned dependency sources, validate the full inventory before downloads, and clarify release collection progress.
- Fix MSYS2 verification-directory creation on Windows and add local VS Code CI tasks.
- Fix Windows release source signature verification on non-root MSYS2 runners without relaxing signing trust.
- Improve native webOS playback compatibility with runtime Starfish ABI selection, post-load video-plane placement and targeted crash diagnostics.
- Fix missing MSYS2 comparison utility in Windows CI and release tooling; distinguish comparison errors from DLL mismatches.
- Keep Live TV replacement controls visible, validate setup on enable and allow disabling without DVR discovery.
- Make Webzy Bar independent of optional Live TV replacement, restrict replacement to configured Plex DVRs, and document a local media provider for third-party launchers.
- Add optional Webzy Launcher management in App information, verified launcher release assets and automatic updates for enabled launchers.
- Correct legacy launcher artwork cache validation and improve automatic Live TV return across webOS application transitions.
- Add optional Webzy Launcher with one-command installation, virtual input, native-like television, persistent Home routing and conditional automatic return after closing other apps.
- Improve scoped launcher artwork delivery, retry/cache handling and diagnostics; remove obsolete Glasshouse custom-launcher bridge commands.
- Dedicated Live TV restores the last authorized profile and channel, protects Back, and supports channel/guide keys; the Bar opens full Webzy explicitly.
- Move updates to app info
- Add Windows build and Windows cros compile build
- Fixed Enter activation on the Emby sign-in virtual keyboard.
- Isolated Windows packaging tests in Windows CI and fixed the missing test certificate on clean Git checkouts.

## 1.0.6

- Added Watch Together for Emby and mixed Plex/Emby rooms.
- Unified profile management with hidden profiles and a selectable local administrator.
- Improved profile focus and source selection with resolution and audio details.
- Added app information and factory reset for administrators.
- Added separate Live TV quality.
- Added per-profile settings, admin controls and an optional startup profile picker.
- Added Emby playback progress, watched status, episode queues, autoplay, chapters and seek previews.
- Added Emby Direct Play, transcoding and track selection.
- Consistent TV audio across playback qualities
- Unified Plex and Emby Home and search.
- Added Emby library browsing, merged Plex/Emby video libraries and playback source preference.
- Added shared Plex and Emby setup, case-insensitive profile matching, Emby-only profiles and LAN discovery.
- Prepared shared provider architecture for Emby.
- Prefer local Plex connections and support offline startup, LAN discovery and manual server addresses.
- Added connection status, reconnect and local-only mode.
- Simplified documentation.
- Improved Watch History layout and scrolling.
- Episode detail shelves and improved card layouts.
- Redesigned Settings and the Watch Together URL editor.
- Fixed Discover filtering and pagination.
- Improved personal ratings and Continue Watching removal.
- Fixed various navigation and focus issues.
- Bound artwork cache records as well as textures, remove evicted entries and avoid allocating records for deferred requests. Track resident texture count and bytes, release textures when the cache is destroyed, and retain bounded failure backoff.
- Avoid unnecessary unfocused card text measurements and obsolete seek-preview fetches after artwork eviction.

## 1.0.5

- Remember explicitly selected movie and episode versions locally, with independent server/profile preferences, stable multipart identity matching and restoration for queue playback.
- Added multipart movie and episode playback with a unified timeline, cross-file seeking and resume, automatic part transitions, and part-specific Plex sessions and tracks.
- Added pre-play audio and subtitle selection and online subtitle search in the More menu for movies and episodes.
- Added persistent subtitle appearance controls with live preview and in-player editing for local text subtitles, accessible directly below Subtitle timing.
- Added an optional dedicated sleep timer control with timed or end-of-title expiration and a webOS TV standby action.
- Added optional cinema mode with grouped trailer/pre-roll settings, manual Watch Trailer, and post-play recommendations after movies and confirmed series finales, with a compact skip prompt and stable recommendation navigation.
- Added Plex-generated seek previews with BIF prefetch and improved quick-seek visibility, chapter artwork, timeline markers and a horizontal chapter shelf below playback controls. Seek previews sit directly above the timeline without flashing between layouts while loading; unavailable previews do not trigger repeated requests. Previews disappear one second after seeking or pointer inactivity.
- Added personal star ratings, continuously scrolling account watch history and a compact More menu for ratings, Watchlist and Continue Watching actions.
- Redesigned library filters with combined server-side criteria, expanded sorting, A–Z title browsing, persistent library preferences and a compact list view.

## 1.0.4

- Added support for stopping playback remotely from the Plex Dashboard, including displaying the administrator's message.
- Improved playback status, audio/subtitle reporting and session cleanup in the Plex Dashboard.
- Added an episode play queue, Up Next and configurable autoplay countdowns (Instant, 5, 10, 15 or 30 seconds).
- Added library Collections and video Playlists, with ordered playlist playback, Play all, play queue and Up Next, plus independent visibility settings.
- Added movie and TV episode version selection and Plex movie edition labels, preserving the selected file and resume position.
- Expanded DVR recording options, rule editing and priorities, conflict actions, recording history and calendar agenda; added in-player recording, commercial skipping, guide filters and favorite-channel ordering.
- Accelerated webOS builds with native ARM64 CI, parallel compilation and reusable build caches; fixed regressions with Collections and Playlists hidden by default.

## 1.0.3

- Reworked TV show and episode navigation.
- Added Previous/Next episode controls.
- Added manual and automatic Skip Intro/Credits, with an option to exclude season premieres.
- Added watched confirmation prompts and episode checkmarks.
- Removed series-wide watched actions.
- Improved media and track display names.
- Fixed missing build scripts.

## 1.0.2

- Derive official application, Plex client, IPK and release asset versions from the pushed Git tag; use a single numeric baseline for local and archive builds.
- Keep local Git build identities and same-version official upgrade behavior.
- Offer update confirmation on Linux and webOS, report installation errors directly, and retain automatic installation/relaunch and versioned release assets.
- Remove the custom binary approval gate and unnecessary updater path restrictions.
- Refresh Live TV navigation availability on Home entry and resume; hide it when the connected server has no accessible DVR.

## 1.0.1
- Added Git-derived local build identities, the installed version in Settings, and same-version upgrades from local builds to official releases.

- Persist the startup update-check preference (default on); prompt once for a newer stable release with No focused by default. Manual checks remain available.
- Confirmed updates download and verify the matching platform asset. Linux installs check loader/version compatibility, atomically replace the executable and relaunch. TV uses a detached installer helper, checks terminal success and installed version before requesting relaunch.
- Tag-triggered GitHub release workflow builds both platforms, generates manifests and checksums, and publishes only complete releases after successful builds and artifact verification.
- Conformance: 1,603 core checks, 145 party traces and fake native controller passed (3/3). GitHub runner builds and real installation/relaunch remain unverified.
- Reconcile public documentation with current behavior, release assets, installation eligibility and validation limits.

## 1.0.0

- Prepare the first public source release for LG webOS and Linux.
- Remove redundant platform prefixes from the distinct audio downmix descriptions.
- Prepare GitHub release workflow, repository documentation and version consistency checks.
- Configure official GitHub update checks on both platforms, verified atomic replacement for managed Linux x86-64 installations, and fix the equal-version updater test fixture.
- Binary distribution and hardware acceptance remain separate gates.
- Version consistency and modified C++ syntax checks passed. The reported 1.0.0 conformance run had four updater assertions fail because the test offered the installed version; fixture corrected and desktop checks added. Full conformance and actual installation remain pending.

## 0.0.55

- Make Audio downmix descriptions explicitly platform-specific: LG webOS stereo PCM fallback and boost restrictions versus Linux libmpv channel negotiation.
- Expand filtered Discover beyond recommendation shelves using provider-advertised catalog sections and genre IDs; prefetch further pages, deduplicate and discard stale filtered results. Recommendation paging remains the fallback when catalog access is unavailable.
- Conformance: 1590 core checks, 145 party traces and fake native controller passed (3/3). Live Plex catalog support, graphical and ARM builds and real hardware playback remain unverified.

## 0.0.54

- Platform-specific audio settings descriptions; remove Followers’ Favorites from Home.
- Improve DVR channel resolution from nested subscription metadata and guide rule IDs.
- Make Discover filters accessible while loading; use a paginated poster grid for active filters. Load deferred recommendation shelves separately, preserve selection during pagination and deduplicate results.
- Conformance: 1585 core checks, 145 party traces and fake native controller passed (3/3). Real Plex catalog/DVR metadata and graphical behavior remain unverified.

## 0.0.53

- Rename internal playback namespace, core library, test target and CMake option to Webzy. Preserve external protocol compatibility and attribution.
- Remove remaining legacy playback marker staging, deployment, packaging and CI logic. No playback behavior changes.
- Conformance: 1576 core checks, 145 party traces and fake native controller passed (3/3). ARM and graphical playback remain unverified.

## 0.0.52

- Require native Starfish/FFmpeg on TV and libmpv on graphical desktop builds. Remove runtime playback marker, packaging opt-ins and browsing-only mode; preserve hardware decoding defaults.
- Fail explicitly if desktop libmpv cannot initialize rather than simulate playback. Keep headless tests independent of graphical dependencies.
- Preserve standby-safe deployment and remove obsolete marker files during upgrades.
- Conformance: 1576 core checks, 145 party traces and fake native controller passed. Shell syntax and staging smoke test passed. ARM/graphical builds and hardware playback remain unverified.

## 0.0.51
- Enable native playback by default in all TV build/staging/deploy entry points; keep browsing-only diagnostics explicit.
- Check the native marker before packaging, verify its installed checksum, and verify the actual UI backend gate in headless install tests.
- Preserve audio, subtitle and navigation behavior.
- Synchronize README and build guide with common script arguments and standby-safe defaults.

- Conformance: 1576 core checks, 145 party traces, fake native controller passed. ARM deployment remains unverified.

## 0.0.50
- Force a clean ARM application rebuild on release changes; reject stale binary version markers before packaging.
- Subtitle timing overlay uses directional focus, OK activation and matching pointer highlight; Back closes without altering timing.
- Preserve audio and platform subtitle routing.

## 0.0.49
- Fix TV demux compilation by explicitly including `<optional>`.
- Restore desktop embedded PGS/VobSub/DVB through libmpv without mandatory Plex transcoding; retain TV ServerRender and external bitmap burn-in.
- Add backend-specific subtitle routing regression coverage. Audio and deployment behavior unchanged.
- Conformance: 1573 core checks, 145 Watch Together traces and fake native controller passed (3/3). Actual graphical libmpv and ARM builds and TV playback are not verified here.

## 0.0.48
- Request Plex server burn-in for bitmap subtitles on TV and desktop; remove experimental local bitmap decoding and its install tests. Direct-only Watch Together remains text-only.
- Add Allow server side transcoding (default On); report playback failure reasons with source codec context.
- Replace subtitle timing submenu with a live playback overlay, ±10 seconds in 250 ms steps.
- Align script commands; no argument means all. TV all builds, installs and checks without opening the app. Consolidate headless device diagnostics into six audio routing/decode cases and one downmix permission case.
- Conformance: 1570 core checks, 145 party traces and fake native controller passed (3/3). Real Plex rendering, ARM and graphical playback pending.

## 0.0.47
- Confirm application exit on Back/Escape with Cancel selected by default; normal screen navigation is unchanged.
- Surface native demux/decoder and desktop mpv playback errors in the player rather than directing users to logs.
- Require completed PGS display sets before publishing bitmap events; log native subtitle selection and decoded bitmap event metadata for TV diagnosis.
- Audio routing and downmix permission unchanged.
- Conformance: 1576 core checks, 145 party traces, fake native controller passed (3/3 suites). TV rendering and ARM verification pending.

## 0.0.46
- Use PGS composition timestamps and authoring canvas across continuation packets; recognize explicit empty composition clears even if the decoder suppresses an empty subtitle. Reset composition state on seek and track change.
- Split embedded PGS install diagnostics into container, enumeration, filtering, visible bitmap, canvas, display/clear timing, EOF and Off checks; print actual event and rectangle details. Audio routing unchanged.
- Reported 0.0.45 TV result: 24 passed, 1 failed (embedded PGS combined check). Re-test on device required.
- Conformance: 1573 core checks, 145 party traces, fake native controller passed (3/3 suites). ARM and on-device PGS confirmation pending.

## 0.0.45
- Remove audio volume and live server session status from Info; retain audio route diagnostics.
- Put subtitle timing immediately after Off; explain server-burned timing limitations. Validate bitmap decoder canvas dimensions together.
- Add standby-safe on-device installation checks via SSH, synthetic audio and bitmap fixtures, and a headless decoder entry point. No GUI or Starfish session is created.
- Conformance: 1567 core checks, 145 party traces, fake native controller passed (3/3 suites). Host fixture generation verified; ARM build and actual device execution pending.

## 0.0.44
- Attempt DTS/DTS-HD through the existing Starfish DTS input mapping at unity, with the same one-shot PCM recovery as AC3/E-AC3/AAC. TrueHD remains PCM pending a verified native input contract. Desktop PCM negotiation unchanged.
- Persist explicit Plex audio/subtitle selections (including Off and external tracks) by part and user; refresh selection flags before reopening, map container indexes separately from engine IDs, and coalesce queued writes.
- Add subtitle timing controls (±10 seconds, 250 ms steps) for client-rendered embedded and external subtitles. Server-burned timing is not adjustable.
- Improve Info readability and surface timing alongside audio diagnostics.

- Conformance: 1563 core checks, 145 party traces, fake native controller passed; 3/3 suites. Real server, graphical playback and TV audio remain unverified.

## 0.0.43
- TV native-first audio at 100% boost, including multichannel E-AC3; allow one PCM retry on signalled native failure when downmix is enabled, after safe teardown. Preserve explicit boost and desktop PCM negotiation.
- Test simulated native rejection, permitted retry, resume offset and disabled fallback. Real audio output remains unverified.

## 0.0.42
- Disable automatic desktop compressed passthrough; retain device-negotiated PCM and channel preference.
- Restore 0.0.40 TV compatibility routing and gain when app downmix is allowed; retain native preference when disabled. Keep audio diagnostics.

## 0.0.41
- Document DTS Restore Plus compatibility boundary: its GStreamer decoder support does not verify the Starfish elementary-stream API.
- Prefer native compressed TV audio at unity, restore E-AC3 multichannel native routing, retain permission-gated PCM fallback and explicit boost.
- Add persistent Audio > Allow app audio downmix on TV and desktop; desktop prefers original channels when disabled, requests supported compressed passthrough at unity.
- Report actual audio path, source/output channels where known and effective gain in playback Info; keep Plex server decisions separate.

- Conformance: 1546 core checks, 145 party traces, fake native controller passed; 3/3 suites. Real native FFmpeg, desktop libmpv output, and device acceptance remain pending.

## 0.0.40
- Accept bitmap continuation packets without individual timestamps, use decoder display timing, and keep PGS displays until replacement/clear or a bounded timeout. Fence stale subtitle cues across seeks and re-prime bitmap tracks on selection.
- Increase native TV PCM gain at the reference setting from 200% to 400%, with a bounded 800% maximum; preserve the soft peak limiter, desktop gain, and neutral server gain on native playback.
- Clarify unavailable subtitle tracks, normalize PGS labels, clear stale subtitle notices, and refine audio/PGS settings text.
- Conformance: 1543 core checks, 145 party traces, fake native controller passed; 3/3 suites. Real FFmpeg, SDL rendering, ARM build and television acceptance remain pending. PGS remains opt-in.

## 0.0.39
- Simplify the optional Glasshouse bridge to cached Home shelves, title opening, refresh and explicit Live TV shortcut only. Remove automatic startup and external channel/guide commands and their startup setting.
- Preserve standalone Webzy and existing build/deployment workflows.

## 0.0.37
- Add optional TV-local Glasshouse bridge: profile-scoped Home snapshot, last presented channel, startup opt-out, guide/channel commands and safe local item opening. No plugin or build/deployment changes. Glasshouse fork integration remains separate.
- Move Guide before Info in Live TV controls.
- Raise TV reference audio gain: 100% maps to 200% PCM gain (+6 dB for quiet samples), with soft limiting and 400% maximum. Native boosted playback uses stereo PCM; desktop gain unchanged.

- Conformance: 1539 core checks, 145 party traces, fake native controller passed; 3/3 suites. Graphical and hardware acceptance pending.

## 0.0.36
- Show recording-rule channel labels; include the pairing PIN in the Plex QR; size Settings to visible categories; remove the drawer Navigation heading.
- Extend audio boost to 400%, apply gain once, request audio encoding for server gain, and initialize native stream volume to unity.
- Keep the active Live TV session playing in the guide preview; restore fullscreen on Back and cancel pending/failed tunes safely.
- Add opt-in GitHub stable-release update checks, explicit install confirmation, SHA-256 verified IPK staging and a webOS installer handoff. Repository is empty by default. Glasshouse launcher integration deferred.
- Conformance: 1522 core checks, 145 party traces, fake native controller passed; 3/3 suites. Graphical, native FFmpeg and real TV installer acceptance pending.

## 0.0.35
- Prioritize Recently Added after Continue Watching and deduplicate Home shelves. Add one/two/three-row layout preferences (default one; three hides preview).
- Refine cast and extras cards, focused scrolling labels, drawer and Live TV guide/recordings presentation.
- Add Plex link QR code, device-local profile visibility and Linux single-instance activation.
- Conformance: 1482 core checks, 145 party traces and fake native controller passed; graphical and hardware acceptance pending.

## 0.0.34
- Restore deduplicated Recently Added shelves, remove the oversized Home details button, and show ratings in Home/Discover previews.
- Use paginated Discover filter results, a branded directional navigation drawer and an optional server-name overlay (off by default).
- Add local Cast & Crew, playable Extras and Related title shelves; browse library matches by selected person and credit. Choose an in-progress or first unwatched episode across seasons.
- Use compact vector watched/restart actions, focused-only player labels, subtitle search first, and consistent Live TV player styling.
- Add an audio boost dropdown (100–200%); native gain above 100% uses limited stereo PCM, including HLS, without double server gain.
- Restore the conformance gate and add regression coverage: 1470 core checks, 145 room traces and fake native controller suite passed. Graphical and TV verification remain pending.

## 0.0.33
- Add a desktop opt-in server-transcoding fallback when playback uses software video decoding; request HEVC-first fMP4 where allowed and H.264 otherwise.
- Make library and Discover filters accessible by remote, keyboard and pointer; add Discover media-type, genre and sorting filters for loaded shelves.
- Keep Watchlist out of Home and move recommendation visibility controls into Interface settings.
- Use compact bookmark actions for owned titles, wrap genres separately from technical metadata, and display provider and personal ratings.
- Hide native-only PGS experimentation settings on desktop.
- Build a private, checksum-pinned OpenSSL 3.5.9 and libcurl 8.23.0 stack for webOS and reject legacy TLS dependencies during packaging.

## 0.0.32
- Persist artwork on disk, index the cache in memory, and preload images and library pages ahead of scrolling. Reuse recent first-page metadata while refreshing in the background.
- Add library sorting, watched status and genre filters.
- Hide experimental native PGS tracks by default and allow opt-in in Settings.
- Hide playback controls when Up is pressed from the visible timeline, independently of playback information.
- Document dependency licensing and public binary distribution gates.

## 0.0.31
- Discover installed desktop fonts by actual Unicode glyph coverage, including collection face indices.
- Add glyph coverage and SDL pixel-level Unicode checks to CI.
- Add mixed native HLS/VOD lifecycle stress tests and an embedded PGS demux check.

## 0.0.30
- Retain the committed timeline position during asynchronous seeks.
- Resolve Discover library matches before displaying media actions.
- Add Noto font fallback and optional webOS font packaging for non-Latin titles.
- Improve artwork URL selection and cache retry behavior.
- Normalize PGS subtitle identifiers and refresh buffered bitmap subtitles on selection.

## 0.0.29
- Retire Starfish callback admission, drain in-flight hooks, and destroy acknowledged native sessions. Keep unique object addresses reserved and discard physical storage after destruction. Fail closed if teardown cannot be proven.
- Remove the twelve-session limit for cleanly destroyed sessions.
- Retire Watch Together command lanes before native audio reload and rebind to the current room; require presentation evidence for asynchronous seek completion.
- Test repeated native session destruction and late callback rejection with mock firmware.

## 0.0.28
- External SRT overlay without video reload, subtitle metadata and stable backend labels.
- Restore Live TV tune lifecycle without explicit transcoder stop.
- Enumerate embedded subtitle formats; PGS, VobSub, DVB and XSUB bitmap decoding and RGBA overlay.
- Local WebVTT, MOV_TEXT and ASS/SSA; styled rendering using a pinned isolated libass stack and Matroska font attachments.
- Standalone external SUP/bitmap-only Matroska decoding with bounded memory.
- Subtitle filenames in search results and rendering method in playback information; preserve selected native subtitle across audio reload.

## 0.0.27
- Commit remote seek previews only on key release.
- Stop previous Live TV transcode sessions before retuning.
- Experimental native embedded plain-text subtitles (SRT).

## 0.0.26

- Defer initial native seek until first presentation; use stereo PCM compatibility for multichannel E-AC3 VOD.
- Promote Discover and Watchlist, confirm account sign-out, and provide a video quality selection list.
- Include shared branding in the webOS package and verify installed assets.

## 0.0.25

- Display the destination channel while tuning.
- Enumerate native Direct Play audio streams, honor preferred audio language and allow track changes by reloading at the current position.

## 0.0.24

- Search and download subtitles via Plex; activate new tracks via server burn-in.
- Browse playable completed recordings reported by Plex.
- Switch Live TV channels with Red/Blue (F1/F4 on desktop).

## 0.0.23

- Collapsible home navigation drawer, Discover and Watchlist shelves.
- Verify Plex and external GUIDs when matching catalog titles to the library.
- Refined Live TV guide density, progress bars, channel preview panel and artwork.
- Consistent focus styles, search results, settings categories and adaptive button typography.
## 0.0.22

- Poll active Plex playback sessions while playback information is visible.
- Select a DVR recording destination before scheduling.

## 0.0.21

- Unified Plex library and Discover search with desktop keyboard input.
- Catalog metadata hydration, automatic library matching and single Watchlist action.
- Bounded background artwork decoding, size-aware texture caching and text measurement caching.
- Grouped settings, language selection lists and a persistent desktop virtual keyboard option.

## 0.0.20

- Configurable optional Watch Together relay and formatted room codes.
- Desktop hardware decoding preference.
- Plex Discover and Watchlist catalog access.
- Hide and restore home recommendation shelves.


## 0.0.19

- Added a persistent desktop fullscreen setting.
- Removed obsolete duplicate bring-up applications and superseded URI playback diagnostics and replaced development logs with product documentation.
- Changed TV deployment to retain SSH host keys and reject changed keys.
- Added GitHub CI, release automation and contribution/security guidance.

This is a prerelease; see [feature status](docs/features.md) for known limitations.
