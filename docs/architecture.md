# Architecture

Webzy is a C++20 media client. Linux and Windows use SDL2 and libmpv; webOS uses SDL2 and the native Starfish player with FFmpeg for demuxing and audio conversion.

## Source layout

| Directory | Purpose |
|---|---|
| `src/app`, `src/screens`, `src/ui` | App state, navigation, screens, rendering and artwork |
| `src/provider` | Shared catalog, media models and provider identities |
| `src/emby` | Emby authentication, catalog, saved sessions and profile links |
| `src/plex` | Plex authentication, libraries, metadata, playback and Live TV APIs |
| `src/net` | HTTP, TLS and WebSocket transport |
| `src/owp`, `src/watch_together` | Open Watch Party protocol, matching and synchronization |
| `src/playback`, `src/platform` | Playback interface and platform backends |
| `src/media` | Demuxing, audio conversion, HTTP ranges and HLS |
| `tests` | Unit, app-flow, protocol and fake-firmware tests |
| `scripts`, `tools`, `pkg` | Build, deployment and packaging |

## Development rules

- UI state and rendering belong to the main thread. Run blocking network and media work on workers; guard callbacks against closed screens and changed selections.
- Keep Plex requests scoped to the connected server and active profile. Use stable media, part and stream IDs, not display titles or list positions, to identify sources.
- Keep credentials and authenticated URLs out of logs. Verify TLS and restrict redirects. Bound response sizes, caches, request queues and pagination.
- Share remote, pointer and keyboard navigation. Restore focus when returning to a screen; avoid moving visible cards on hover.
- Keep the platform playback interface separate from Plex and room logic. Playback test doubles belong in tests only.
- Keep fixture packet ordering and text-cache eviction in the dependency-free internal container helper. It uses the original stable timestamp sort and median last-use cutoff; SDL texture destruction and Starfish firmware calls remain in the platform boundary code.

## Desktop platform boundary

The shared SDL application and libmpv engine compile on Linux and Windows. `net/native_socket.h` abstracts native socket types, startup, polling, error handling and closure (Winsock vs POSIX), preserving Plex and Emby LAN discovery and TLS WebSocket transport. `platform/portable.h` wraps time conversion, environment changes, process IDs and log truncation. Windows uses an exclusive per-user lock file and named activation event instead of Unix domain sockets, atomic replacement of preference files through Win32, and Windows-specific font and dynamic library loading. TLS verification remains mandatory; the local Windows bundle supplies the CA file used by curl, OpenSSL and mpv. Windows uses inherited per-user filesystem ACLs rather than POSIX mode bits. Firmware APIs and Linux installation/rename code do not compile into the Windows application. Linux and Windows share the bounded HTTPS/SHA-256 downloader and release/UI contracts. Windows ZIP extraction uses libarchive and a flat-file allowlist; a standalone native helper waits for the application process, swaps same-volume directories, checks first-frame readiness and attempts rollback.

## Providers

Each catalog is bound to a provider, server and user. The registry keeps independent connections; workers capture a connection rather than following changes to the registry. Media and library references include that scope. Artwork and library preferences use scoped keys. Plex-specific features and playback retain their typed Plex connection. Plex and Emby video catalogs share the library and detail screens. Combined grids, Home and search merge only unambiguous external-ID matches and retain the separate source references. Home and search load providers independently. Glassbar media snapshots support both active providers; dedicated Live TV replacement remains Plex-only. Emby playback uses PlaybackInfo and original-file or MPEG-TS HLS URLs on the verified server. Plex and Emby share the VOD timeline, controls, options, subtitle appearance and sleep timer; their server-specific controllers stay separate. Emby progress reporting remains separate. Its owner-only `emby-auth.json` holds verified Emby users and links keyed by Plex account namespace/profile UUID and exact Emby server/user IDs. Activate only the selected profile’s Emby connection; standalone Emby profiles have no Plex registry entry. Unique ASCII case-insensitive name matches are suggested in setup or Settings; only saving the exact user link grants access.

## Optional webOS input integration

The optional Webzy Launcher uses the existing SSH deployment path, `supportGIP` and fixed EIM registration payloads only when the independent Live TV replacement preference and scoped DVR discovery permit it. The media-only adapter can be reused by an explicitly trusted third-party local host. Its separate transparent overlay reads a private profile-scoped native bridge through a local authenticated helper. Scoped `browse`, `open`, `liveService` and internal `suspendLive` actions reuse native screen, player and tuner lifecycles. The persistent service uses the compatible Glasshouse Home filter and Homebrew startup hook; conditional return after foreground app closure or observed wake is fenced by power, chosen input and foreground state. A separate root-private manager installed explicitly over SSH accepts only fixed, expiring management requests, verifies official release assets independently, and manages the optional overlay and helper version without exposing a root command endpoint. No firmware or Glasshouse file modifications. See [Webzy Launcher](webzy-launcher.md).

## Profile preferences

`settings.json` retains device-wide administrator policy and legacy personal defaults. `profile-settings.json` stores allowlisted preferences by Plex account/profile or standalone Emby server/user identity. Switching profiles reloads preferences; profile overrides cannot change device policy. A single device-local administrator scope controls Settings visibility. Existing installations retain the previous server-role rules until a local administrator is selected. Pending initial management and profile selection are persisted to prevent bypass on restart.

## Plex connections

`src/plex/connectivity.*` selects local, remote direct or Relay endpoints. Saved server details are scoped to the current account/profile and stored in owner-only auth state. Match PMS identity and verify library access before creating a client. LAN replies are hints, not authorization. Reconnect replaces the screen stack; existing playback sources are never redirected mid-session.

## Server throughput and quality advice

`net/connection_speed.h` defines the bounded media range probe over the existing `IHttpClient` transport. Plex selects an authenticated library part; Emby selects a permitted local static media source. Requests stay on the selected connection, reject redirects, retain TLS verification and require a complete, matching HTTP 206 response. No transcode or timeline session is opened. `NetworkTestScreen` runs probes on the existing executor, with cooperative cancellation and current-provider/lifetime checks. `app/network_quality.h` keeps recent estimates scoped to the exact catalog handle and uses a conservative bitrate budget. The shared player screens issue non-modal advice from those estimates or sustained buffering; they never change a stream or saved settings automatically. No provider-specific player replacement or extra playback traffic is introduced. Quality IDs remain stable in persisted settings; `app/quality_display.h` maps them to descending bitrate display order, shared by Settings and all eligible player menus. Recommendations compare the actual bitrate, not ID order.

## Artwork and browsing

`ui::ImageCache` bounds textures (160 / 48 MiB by default), failed records (512), concurrent requests and the disk cache (128 MiB). Texture creation and destruction run on the rendering thread. Visible artwork has priority over prefetch.

Library and Discover results are paged. Changing filters invalidates pending requests. Library preferences are device-local and scoped by provider, server and user. Plex preferred versions use the existing exact media/part identity store. Emby detail choices use a separate bounded `emby-playback-choices.json` store keyed by authenticated item reference and source ID, with actual Emby stream indexes; application reset removes it. No credentials, file paths or URLs are stored there. Watch history resolves the active account before requesting records and fetches more pages when the viewport is not full; pagination advances by the raw server count, not the filtered count.

The series overview and episode browser share detail components. Season and episode positions remain stable while metadata loads. Episode selection updates the preview and OK starts playback directly. Explicit watched actions use a confirmation dialog.

## Playback

The player reports actual media position to Plex and Watch Together. Preview seeking does not change progress until committed. For multipart media, the UI and Plex use a combined timeline; the engine uses the current file's local clock.

VOD and Live TV report state changes and send a two-second timeline heartbeat. A server termination response stops playback and takes priority over autoplay. Session cleanup releases the correct transcoder or tuner; stale callbacks must not restart retired sessions.

Track selection uses verified Plex stream IDs. Direct Play metadata refreshes report track changes without starting a transcoder. Intro, credit and commercial skips use server markers, not estimated timestamps. Standalone queues and autoplay are independent of room playback.

The native Starfish backend uses asynchronous demuxing and bounded feed queues. Keep compatibility at the platform boundary: one ARMv7 IPK, no TV-model branches or guessed firmware offsets. `starfish_abi.h` selects the observed modern or legacy Feed return ABI with its matching destructor and resolves the shared playback control interface for both diagnostics and production. Load completion prefers the observed private status query when present and otherwise accepts the documented numeric callback. The playback state callbacks never require readable text. The canonical app identity is used consistently for storage, packaging and native Load. Exported-window placement follows successful pipeline Load and stays on the UI owner thread; the worker waits for the placement result. Missing required interfaces are rejected. Do not reuse firmware state until teardown is confirmed. See [features and limitations](features.md) for codec and subtitle restrictions.

## Updates

`src/app/update.*` validates versions and release manifests. `src/screens/update.cpp` handles confirmation and status. Platform adapters verify the binary checksum, install and request relaunch. The tag workflow generates release assets using `tools/make-release-assets.py`.

See [releases](releases.md), [testing](testing.md) and [dependency licensing](dependency-licensing.md).

### Platform build boundaries

Launcher integration, private media snapshot publishing, launcher Settings and firmware input decoding are compiled only for the webOS target or its explicit host-test configuration. Shared Plex/Emby browsing, Live TV playback and Watch Together remain in the common core. Linux and Windows applications use their own platform targets. TV host regression targets live in `build/webos-host-tests`, never in the desktop build.

### Playback read-ahead and recovery

Native `media/read_ahead.h` owns a bounded unread compressed-data queue and a single transport worker, independent of the decoder/feed loop. The VOD queue target is 128 MiB (4 MiB for live and room playback), plus bounded HTTP/HLS staging. Pausing stops presentation/feed, not network read-ahead. In-window forward reads consume queued bytes; out-of-window seeks invalidate queued data and fence/cancel old requests by generation. Transport ownership remains on the worker; teardown joins it before freeing the source. Keep hardware decoder queue limits unchanged. Native HTTP and HLS retry classified transient failures on the same range or segment, distinguish errors from EOF, and retain origin, range and cancellation checks. Standalone native VOD has one bounded player-level recovery after an explicitly classified transport failure; retire the outgoing session, honor Plex termination, and resume the last confirmed position with the same item, quality and pause intent. Do not infer a transport failure from a generic decoder error. No automatic new session in Live TV or rooms. Desktop uses libmpv's in-memory cache and requests bounded HTTP reconnect through FFmpeg options; actual backend support varies.

### Emby playback

Emby subtitle search/download is scoped to the current item and selected media-source ID. Generation checks discard stale results; no provider URL is accepted as a playback source. Multipart uses `/Videos/{Id}/AdditionalParts` and starts each server-provided item in order, retiring the previous session before starting the next. Source and per-part clocks remain authoritative; this is not demux concatenation. Emby alone handles its HLS stream-copy negotiation and bounded encode fallback.

### Emby browsing and user activity

Emby-specific catalog operations in `src/emby/catalog.cpp` use the authenticated server/user scope for collections, playlists, favorites, related items, cast queries, filter choices and user-state writes. Shared library and detail screens expose provider-specific actions; they do not route Emby mutations through Plex. Group results use bounded pagination; playlist entries retain their server order and distinct entry identity when supplied, with repeated media IDs allowed. The Emby player carries a playlist snapshot and index across transitions. Combined library sorting uses merged records; technical filters operate on available per-source media properties before cross-provider matching, and technical metadata is requested only when needed. The existing provider-bound catalog also resolves cinema intros and similar items. The Emby player retires each clip before starting the next, preserves the selected main source and uses the existing completion lifecycle for recommendations. Optional account playback defaults are read from the selected authenticated user rather than written across providers. Asynchronous results are fenced by current connection and screen lifetime. App owns a separate authenticated Emby WebSocket, registers its own matched device/session, and drains a bounded message inbox on the owner thread. Profile changes invalidate the old inbox and retire the socket off the owner thread. Only supported playback commands are dispatched to the standalone Emby player; server messages use the shared application overlay. Account writes remain separate unless the user explicitly enables per-title progress synchronization.

### Shared Live TV provider adapter

`provider/live_tv.h` binds the existing guide/player screens to the exact Plex server or Emby catalog. Home discovers accessible TV independently of the ordinary library list. Emby validates `/LiveTv/Info` and the selected user's channel list, obtains real program/timer IDs, uses timer defaults and scoped recording APIs, and opens an authenticated live media source through PlaybackInfo. The adapter tracks opened streams and play-session IDs, reports progress, and closes the stream and encoding when playback retires; quality changes retire the prior encoding first. The shared UI keeps channel preferences, reminders and recordings provider/server/user-scoped. The native HLS parser exposes actual segment durations and sequence numbers, preserving same-origin fetch rules; only an overlapping or contiguous retained window can advance the seek mapping. Native seeks select a retained segment in the existing live session; desktop seeks use its reported cache window. Do not copy Plex capture offsets to Emby, estimate history from EPG times, or fabricate an available recording window. The optional system-wide Live TV replacement remains Plex-only. Combined-library provider filters select the catalog before collecting and merging titles.

### Server selection and optional cross-provider actions

The active registry still has a single connection slot per provider. Settings server management lists Plex account-authorized resources, verifies the chosen server and saves a strict preferred server identity before rebuilding Home. Existing Emby profile management retains several independent authenticated server/user records but activates only the linked selection. Emby Connect uses a fixed HTTPS cloud origin for login and server enumeration, then exchanges a server-specific access key at a verified endpoint and verifies the returned local user. The private Emby profile store records only the server exchange credentials and route candidates, not cloud passwords or cloud tokens. A reconnect result may update an endpoint and local token only for the exact saved selection that initiated it.

`preferred-providers.json` is a bounded personal choice map keyed by the exact pair of scoped item references, not titles or URLs. A confirmed watched-status copy resolves both items again, checks external identifiers, edition metadata, runtime and current progress, then writes only the selected destination through its existing authenticated backend. A separate `progress-sync.json` stores explicit per-title pairs; `app/progress_sync.h` takes scoped state snapshots and conditionally propagates a confirmed normal playback exit after checking that the destination did not change. This is not continuous sync or an atomic cross-server transaction. `server-quality.json` stores bounded server/user-scoped quality overrides and `provider/best_version.h` ranks media metadata before ordinary playback negotiation. Glassbar media snapshots support both active providers; dedicated Live TV replacement remains Plex-only.

### Native player initialization boundary

The native engine resolves SDL exported-window symbols at construction without opening the firmware player library. Its availability before the first load is a candidate capability, not a verified decoder. The first valid playback request resolves the firmware library once on the SDL owner thread before creating a window or launching the demux worker. Missing symbols fail the load and remain unavailable until process restart. The shared Starfish ABI resolver retains the previously observed ARM low-byte control-result convention, prefers the private load-status query when exported, and uses the numeric load-completion event otherwise. State callbacks do not inspect firmware text. This is a conservative correction for the withdrawn 1.0.10 build, not a universal firmware guarantee. The current native plane still requires SDL exported-window support.

The webOS executable deliberately exports only the Starfish callback gate; other application and statically linked C++/FFmpeg runtime definitions stay local. Firmware resolves its own shared runtime instead of accidentally binding to Webzy’s private copy. The build audits the stripped executable before packaging. The startup log includes the resolved build identity to distinguish local and official builds. This boundary is independent of model and firmware version; it does not prove that the C4 Load failure is caused by interposition.

The current-ID configuration directory is prepared before graphics and account initialization. On firmware that resets developer-storage modes, `private_config.h` restores 0700 only on an existing directory owned by the running app, using a no-follow descriptor and verifying the directory identity and resulting permissions. No settings migration, recursive chmod, root requirement or new directory is introduced for an existing installation. A genuine ownership/access failure remains distinct from native playback.

### Playback reporting and bounded browse snapshots

Plex VOD reports the requested resume position until a valid engine clock is available outside a pending seek; intermediate startup or seek clocks do not overwrite the last confirmed reporting position. An outstanding external subtitle activation is distinct from an explicit Off selection: omit an unknown subtitle ID while activation is pending and report the resulting selection after completion. The initial metadata decision remains scoped to the requested media and track. Live TV filters continuous buffering shorter than 1.25 seconds after a playing report; this is a timeline-reporting debounce, not a decoder buffering change. Startup buffering, pause, recovery, terminal reports, the two-second heartbeat and termination handling remain intact.

Authorized library discovery seeds the active server's browse snapshot. Library and non-fresh DVR reads reuse successful results for two seconds within the same authenticated server instance; fresh DVR verification remains available and authoritative for enabling replacement. Watchlist membership checks share a bounded 15-second page cache between copies of the same authenticated Plex cloud client; mutation invalidates it. Explicit Watchlist browsing remains fresh. Home reuses successful cloud Discover shelves for five minutes for the same connection and token, coalesces overlapping loads, reapplies shelf preferences, and refreshes local shelves and Continue Watching separately. Auth failures and account changes invalidate scoped data; transient failures do not replace a successful Discover snapshot with empty content.

Known public Plex HTTPS artwork CDN URLs use the existing public-origin allowlist and do not receive a PMS token. Image loading shares a bounded five-minute negative cache for HTTP 404/410 across requested sizes and prefetch; expired entries can be retried, and transport failures retain their separate retry policy. Missing art uses the existing placeholder. No arbitrary artwork origin is newly trusted.

### Read-only acquisition status

`src/arr/status.*` owns bounded read-only Sonarr v5 and Radarr v7 API parsing, stable external-ID matching and profile-scoped connection storage (`arr-integrations.json`). Requests carry `X-Api-Key` only on the configured origin, with redirects disabled, certificate verification retained and bounded time/body limits. The library screens and selected-title Details state own polling, cancellation and scope fences; no Arr request runs on the render thread or during playback. Only selected-series Details fetches episode inventory, and maps v5 queue `episodeIds` and `seasons` to exact episode and season records. Presentation-only episodes and seasons merge by known numbers within an identifier-matched series; local provider entries take precedence. Synthetic entries have no valid provider reference or playback actions and are never submitted to provider endpoints. The acquisition bar is shared across library, Watchlist and Details layouts, independently of watch progress. The administrator-only device setting `hideCompletedArr` defaults true; only known complete non-queue statuses are hidden, and non-playable imported placeholders retain an awaiting-library label. Unavailable episode cards use muted grey surfaces and keep their normal focus ring and hit targets. Scheme-less Arr addresses are normalized to HTTP before validation; explicit HTTPS, reverse-proxy paths and origin validation remain intact. Duplicate/ambiguous identifiers and incomplete queues cannot create guessed matches or percentages. Details artwork uses display-sized texture caps for cast, episode, extra and related shelves; missing fields in a metadata refresh retain known art and secondary shelf data.


`src/seerr/client.*` owns bounded Seerr `/api/v1` lookups and one explicitly confirmed request POST. It reuses the validated origin and private profile-scoped integration storage but is not part of Arr polling. Exact catalog identity and current status are revalidated before the POST; missing or conflicting identities, unavailable season status and stale scope are refused. No redirect, raw response logging, raw error text, user impersonation or quota override. `src/screens/seerr.cpp` owns the remote/pointer season selector, confirmation and result state, cooperative cancellation and owner-thread completion. Request status is not Plex/Emby playback availability. See the [Seerr API request reference](https://docs.seerr.dev/api/create-new-request/) and [media constants](https://github.com/seerr-team/seerr/blob/develop/server/constants/media.ts).


### Watchlist status projection

The shared Watchlist screen keeps its unfiltered provider list separate from the filtered/sorted projection. `provider/watchlist.h` indexes bounded scoped Plex library scans by typed catalog IDs and preserves separate local availability, acquisition, request and release facts. Existing Arr snapshots remain the source of acquisition byte/episode counts, even when completed progress is hidden. `seerr::fetch_media` reads bounded `/api/v1/media` pages with the configured scoped key and keeps only validated identifiers and status summaries. UI callbacks are lifetime-, connection- and generation-fenced; unchanged cloud identities may retain their previous verified local match while a refresh is pending. Incomplete inventory never implies absence, and external availability never authorizes playback. No new playback engine, firmware or Watch Together behavior.

### Upcoming release calendar

`provider/upcoming.{h,cpp}` collects read-only, independently bounded source snapshots and merges dated events using typed catalog identities or exact scoped provider references, never title-only matching. `screens/upcoming.cpp` owns the agenda, range/type filters and source status; background results are fenced by screen lifetime, cancellation, active provider/account and administrator scope. Plex catalog children are requested from the fixed metadata provider origin using validated catalog keys, never local PMS IDs; Emby upcoming episodes use the active authenticated catalog. Seerr and Arr reuse the existing private optional service configurations. Preserve distinct theatrical/digital/physical dates, exclude guessed episode numbering and do not fabricate local playback references. No new credentials, persistent schedule database, or playback backend changes.


### Library screensaver

The application owner thread owns the inactivity timer and screensaver overlay, rather than pushing a new screen or starting a media session. Supported screens opt in with `allows_screensaver()`; active playback, rooms, protected prompts and account/setup screens are excluded. Navigation, local input, reset and provider/profile changes dismiss the overlay. A bounded worker samples movie/series libraries through their captured, scoped `Catalog` handles; a cancellation flag, owner lifetime and current handle/profile checks fence completion. Only lightweight references and artwork paths cross the callback. The renderer obtains textures through the existing scoped `ImageCache`, preserving its asynchronous decoding, memory/disk limits and credential handling. The overlay contains no fixed text or logos, dims artwork, rotates it, and falls back to black for missing images. OS and firmware power management remain unchanged.
