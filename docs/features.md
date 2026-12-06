# Supported features and limitations

Webzy supports Plex and Emby on compatible LG webOS TVs, Linux x86-64 and Windows x86-64. Rooted TVs are the established webOS installation path (webOS 25 and 26 playback confirmed); the standalone app has no explicit root gate, and stock Developer Mode compatibility remains to be confirmed. See [installation and root requirements](webos-installation.md). Emby sign-in, movie/TV browsing and movie/episode playback are available. Jellyfin is not supported.

## Plex connections

On launch, Webzy presents its own branded loading screen on Linux, Windows and LG webOS. The loading indicator animates during the asynchronous Plex connection, then gives way to Home or the required sign-in/profile/error screen without a fixed minimum delay. The webOS package disables the LG launch splash/spinner using its application manifest; the system may still display the previous screen until Webzy's SDL window opens. This does not disable system-wide loading indicators.

Home requests local Continue Watching and server shelves before optional cloud shelves, and displays available shelves while missing-library fallbacks load. Plex library lists are reused briefly within the current Home connection. Combined Plex/Emby library collection runs concurrently, then merges and sorts the complete available results. Artwork requests avoid overlapping downloads of the same scoped disk cache entry. Existing cache limits, authorization and manual refresh through Settings remain in effect. Actual startup and loading times depend on the device, network and servers.

Webzy tries local servers first, then remote direct connections and Relay. After online authorization, saved server details allow startup without internet while the PMS is reachable. Library browsing, local search, artwork, playback, server transcoding and progress use that connection.

Settings → Account contains the connection status, **Plex server address**, **Local connections only** and **Reconnect to Plex**. Enter a trusted private IP (for example `192.168.1.10:32400`) or HTTPS origin for your authorized server; clear the field for automatic discovery. HTTP is unencrypted and only works if PMS permits it. LAN discovery refreshes known secure Plex addresses; it does not authorize new servers. HTTPS always requires a valid certificate. Native webOS streaming and Webzy API/artwork requests can resolve private IPv4 `plex.direct` hostnames from the encoded LAN address without public DNS. Desktop libmpv streaming still needs working DNS for HTTPS hostnames.

Initial sign-in, switching profiles, Discover, Watchlist and other cloud services need internet. Watch history offline requires a verified account ID or known owner account. Reconnect from Settings or the startup error screen; Webzy does not switch routes during playback. Local-only mode limits PMS connections, not cloud features. It restricts room matching to the selected local server.

## Emby connections

Sign in to Plex, Emby or both, then select **Continue** to manage profiles. When both providers are connected, matching names are suggested automatically, ignoring case. **Auto-match** checks unlinked profiles again. Use **Add Emby user** to sign in to additional users. Unmatched Plex profiles cannot access Emby.

Webzy looks for Emby servers on the local IPv4 network. Select a server or enter its address, username and password. Include the port or reverse-proxy path if needed; `/emby` is added automatically. Bare addresses try HTTPS first. **Allow insecure connections** (off by default) permits HTTP, including fallback when a bare address cannot connect over HTTPS. Explicit HTTPS never falls back to HTTP. Certificates are always verified. HTTP exposes credentials on the network; use it only on a trusted LAN.

Emby user sessions and profile matches are saved on this device. Passwords are not saved. Reconnect retries the active session; signing out removes that Emby user and its matches. Existing dual-provider sessions must be matched once after updating. Emby-only profiles do not require Plex.

## Network speed and playback quality

Open **Settings → Playback → Network speed test**, then select Plex or Emby and Run test. Each connected server is measured separately using an authenticated original-file byte-range download measured for about five seconds, capped at 512 MiB, without retaining media data in RAM. No playback or transcoding is started. The displayed decimal Mbps measures the body transfer, excluding connection setup and the initial server response wait. Faster connections or shorter files may finish before five seconds. This is a server-throughput estimate, not the speed of your Internet subscription or a guarantee of streaming quality. 4K (3840×2160) presets of 30, 40, 50, 60, 70 and 80 Mbps are available in Video quality, Live TV quality and eligible Plex/Emby player menus. Original is first, followed by descending bitrates; the list scrolls. These are requested maximums, not guaranteed resolutions or actual output bitrates; server and device capabilities still determine the actual result. A suitable accessible movie or episode of at least 64 MiB and HTTP byte-range support are required; failures are reported without inventing a speed. Back cancels the test.

The suggested maximum quality reserves 30% of measured throughput for bitrate variation and other traffic. When that budget exceeds 80 Mbps, the test suggests Original (Direct Play), which has no imposed quality bitrate cap; suitability still depends on the actual source bitrate and playback capabilities. Recent successful measurements are reused only for the same authenticated server connection for up to ten minutes, in memory. During standalone Plex/Emby video and Plex Live TV, Webzy may show a non-modal lower-quality suggestion when a recent test indicates insufficient headroom for the reported bitrate, or when playback buffers for eight seconds after initial presentation. Buffering alone is not proof of network trouble; server encoding or device limitations may also cause it. No additional speed-test downloads run during playback. Advice is suppressed during pause, seeks, normal startup, Watch Together video, and when a lower permitted quality is unavailable. Use the existing Quality control to make a change; nothing is switched automatically. Tests and suggestions never change device quality defaults by themselves.

## Playback buffering and recovery

On-demand video uses a larger read-ahead cache: webOS queues up to 128 MiB of unread compressed network data (plus bounded transport staging); desktop libmpv targets up to 512 MiB and five minutes of read-ahead. Pausing an on-demand stream allows the network cache to continue filling without advancing playback. Player Info shows available buffered bytes on native webOS or cache duration on desktop when the backend reports it. Effective buffering depends on the source, bitrate, server, available memory and backend. A full buffer is not a guarantee of uninterrupted playback.

Native HTTP ranges and HLS segments retry transient transport errors at the same position, with bounded attempts and cancellation. Standalone native Plex/Emby video can reopen the same item once after a classified transient network failure, preserving the last confirmed playback position, requested quality and pause intent. Plex administrator termination takes precedence; permanent failures are not automatically reopened. Desktop requests libmpv/FFmpeg HTTP reconnect and cache-pause behavior; support depends on the installed backend and an exhausted reconnect is still an error, not an automatic new player session. Live TV and Watch Together use smaller low-latency caches and do not automatically reopen playback sessions. Recovery does not automatically downgrade quality.

## Profiles and settings

Use **Settings → Account → Profile management** to hide or restore profiles, choose the device administrator and manage provider links. The same page appears during setup, with only the connected providers shown. The first profile is the default administrator; only one profile can be administrator and it cannot be hidden. Linked Emby accounts cannot also be standalone profiles or administrators. For existing installations, the previous administrator rules apply until the new selection is saved. The administrator has full Settings access. Other profiles can change personal preferences: languages, subtitle appearance, Home layout, recommendations, collections/playlists visibility, marker skipping, autoplay and sleep timer. Personal settings are saved separately for each profile; existing preferences provide the initial defaults.

Connection settings, playback quality defaults, transcoding permissions, device audio/video settings, updates and profile management are shared device settings managed by administrators. In-player quality changes by regular profiles are temporary. Plex PINs are unchanged; these restrictions do not add a new app PIN or replace server access control. Transfer administration before removing the chosen account.

Enable **Settings → Account → Ask profile at launch** to choose a profile on every startup (off by default). Plex profile selection needs internet to check the current profile list and PINs. Leave this option off for offline startup with the last authorized Plex profile.

**Settings → App information** (administrators only) shows the version, playback engine, connected providers and artwork cache usage, alongside manual and startup update controls when supported. **Reset app** clears local accounts, profile links, settings, favorites, cached artwork and application logs, then returns to sign-in. It does not delete media or change server-side watch history.

## Browsing

Movies and TV Shows combine the connected Plex and Emby libraries. Matching IMDb, TMDb or TVDb IDs produce one entry with Plex artwork and metadata. Ambiguous matches and titles without a shared ID stay separate. Emby-only profiles use the same Home, library and detail screens.

Settings → Playback → Shared content preference defaults to Ask; choose Plex or Emby to skip the prompt for shared titles. The prompt shows source resolution and audio format when available. Emby movies and episodes support original-file playback, pause, seek and resume from a saved Emby position. For shared series, More → Browse Emby episodes opens the Emby season list. Combined libraries currently support basic sorting, watch-status filters and poster/list views; advanced filters and Collections remain available in Plex-only libraries. Home combines Continue Watching and Recently Added from both servers. Search includes both connected libraries and Plex Discover when available. Matches within returned results use Plex metadata and the shared playback preference. Titles without reliable matches remain separate. Emby Continue Watching lists in-progress movies and episodes. Emby supports original files, MPEG-TS HLS, quality and track selection, server-rendered subtitles and the same playback controls, subtitle appearance and sleep timer as Plex. Local subtitle timing is available with Direct Play. The server decides whether compatible streams can be copied without encoding. Emby playback does not require Plex. If the selected quality or delivery permissions rule out a compatible stream, playback reports an Emby error; retries stay on Emby. Emby reports playback start, progress and stop to its own server. Previous/Next, play queue and autoplay follow the Emby episode order. Watched changes stay with the selected provider.

- Plex sign-in, managed profiles, libraries, search, Discover and Watchlist.
- Home recommendations, Continue Watching and Recently Added. Customize shelves in Interface settings.
- Poster grid and list views with combined library filters and sorting. Available filters depend on the server.
- Series and episode browsing, Cast & Crew, extras and related titles where Plex supplies them.
- Personal half-star ratings, watched status and watch history for the selected account. Removing an item from Continue Watching does not mark it unwatched.
- Existing collections and video playlists. Enable either in Settings → Interface (both off by default). Creating or editing collections and playlists is not supported.

Discover filters browse available catalog pages. If Plex does not expose a browsable catalog, results are limited to available recommendations. Cloud-only titles may not have local playback or extras.

## Playback

| Feature | Notes |
|---|---|
| Direct Play and transcoding | Depends on the media, server and playback device. Server transcoding can be disabled. |
| Versions and editions | Choose a movie or episode version; the choice is remembered on this device for that server/profile until sign-out. Editions retain separate progress. |
| Multipart titles | Combined timeline and automatic file transitions. Requires known file durations; transitions may buffer. |
| Queue and autoplay | Previous/Next, play queue and Up Next for episodes and video playlists. No wrap at the end. |
| Intro, credit and commercial skipping | Uses Plex markers; Off, Manual or Automatic. Intro skipping can exclude season premieres. |
| Seek thumbnails and chapters | Uses server-provided chapters and seek previews from Plex or Emby. Emby BIF previews require a generated index for an unambiguous media source. No local thumbnail generation. |
| Cinema | Optional trailers and pre-rolls for movies started from zero; manual trailers and post-play recommendations when available. |
| Sleep timer | Timed stop or end of current title. Optional TV standby on webOS; firmware support varies. |
| Remote stop | Plex administrators can stop playback; the supplied reason is displayed until dismissed. |

Watch Together supports Plex, Emby and mixed-provider rooms using the same relay. Compatible original files are required. Most standalone playback features, including autoplay, marker skipping, cinema, sleep timer, chapter navigation and multipart playback, are unavailable in Watch Together. See [controls](controls.md) and [Watch Together](watch-together.md).

## Video and audio

Linux uses libmpv, with hardware decoding and software fallback. webOS uses Starfish; H.264, HEVC, VP9 and AV1 have been exercised on compatible webOS 25 hardware. Native HLS is limited to the supported MPEG-TS playlist path. Full HDR/Dolby Vision, codec and multichannel compatibility is not guaranteed. A failed native teardown may require restarting Webzy. The same ARMv7 build probes the Starfish Feed string ABI and required exported-window functions at runtime. Unsupported interfaces fail capability checks rather than guessing offsets. Older video-plane APIs are not implemented. Launcher compatibility is separate and depends on Glasshouse and firmware support.

### Audio routing and gain

- On webOS, audio boost uses stereo PCM for original and transcoded playback. The 100–400% setting maps to 200–800% gain with a peak limiter. At the default 100% setting, eligible E-AC3 Atmos original-file playback instead requests native compressed audio when firmware explicitly reports support.
- Allow app audio downmix defaults to On. Off prefers supported native compressed audio, refuses multichannel PCM fallback and disables software boost.
- Webzy does not change the TV system volume.
- TrueHD uses PCM; native DTS/DTS-HD and lossless multichannel output are not guaranteed. DTS Restore Plus modifies LG's GStreamer stack, not Webzy's Starfish backend.
- Linux uses decoded PCM without automatic compressed passthrough. Disabling downmix prefers the original layout, but the audio device may negotiate fewer channels.

Open playback Info to see the actual audio path, channels when known, and gain.

### Subtitle limitations

Text subtitles (SRT, WebVTT, MOV_TEXT and ASS/SSA) render locally. ASS/SSA uses libass where available, with plain-text fallback. Adjust font, size, colors, background, position and timing in Subtitle appearance and Subtitle timing.

On webOS, bitmap subtitles such as PGS and VobSub require Plex server burn-in. Linux renders embedded bitmap subtitles locally; external bitmap subtitles still require server rendering. Burn-in requires transcoding permission, is unavailable in direct-only rooms and cannot be restyled or shifted locally.

Pre-play audio and subtitle selection and online subtitle search are available through More for single-part movies and episodes. For multipart titles, choose tracks during playback.

## Live TV and DVR

Set **Settings → Playback → Live TV quality** to Use default or a separate quality limit. It does not change movie/episode quality. An administrator’s in-player Live TV quality changes update this preference.

Live TV appears when Plex reports an accessible DVR. It supports the guide, channel favorites and ordering, time-shift, watch from start where available, recording rules, priorities, conflict actions, history and calendar. The playback timeline represents the available Plex capture buffer, refreshed from the live timeline heartbeat, rather than only the current HLS playlist or scheduled program duration. Use Left/Right, rewind/fast-forward, or click the timeline to seek within the available recording history; the player prepares a replacement playback stream at the server offset without claiming a second tuner and preserves pause/play intent. The current picture stays visible while the replacement is negotiated; normal playback controls remain visible during decoder reload, with a compact buffering indicator. The right edge seeks to the latest reported available content. Plex controls how much recording history is retained; expired or future content cannot be sought. Removing a recording from program options requires Yes/No confirmation with No selected by default.

Guide filters and recording choices depend on server metadata. History only contains events reported by Plex. Direct playback of unfinished recording files is not supported.

The Live TV playback overlay shows Now/Next from the loaded guide. Return to the previous successfully tuned channel with Last channel, or enter a unique channel number. Four numbered groups support custom channel membership saved per server, profile and DVR. Future program reminders appear in the running app and are not persisted across restarts. Multiple DVR lineups can be selected in the full guide when Plex provides separate channel mappings in the DVR list; Webzy does not guess mappings from a combined response. The active playback guide remains scoped to its current DVR. Guide indexing and reuse reduce local processing; actual tuning latency depends on the tuner and Plex server. No speculative tuner allocation.

## Software updates

Startup and manual update checks use the official GitHub releases. Installation requires confirmation and a compatible platform binary. See [update behavior](releases.md#update-behavior).


### Optional webOS virtual input (experimental)

The optional Webzy Launcher provides a three-row transparent Bar with persistent Home routing, independently of Live TV. A separate opt-in Live TV replacement preference, with a visible control that validates configured Plex DVRs on enable and permits disabling without DVR discovery, registers the native application input and restores dedicated Live TV using the last authorized profile/channel. A documented local media adapter is available for trusted third-party launcher hosts. Dedicated Back stays in TV mode; full Webzy is accessible from the Bar. The persistent helper supports conditional automatic return after closing an application and observed wake, without retuning on Home alone or deliberately switching inputs. Artwork and automatic app-exit return were accepted on the user’s TV, with a brief LG Home transition possible. WebOS administrator Settings can manage the optional launcher after a one-time trusted manager bootstrap; enabled launchers follow matching official updates. Glasshouse Input Bar changes are out of scope. See [Webzy Launcher](webzy-launcher.md).

## Picture and sound (1.0.8 development)

Settings → Playback → Picture size offers Fit (default), Fill (center crop) and Stretch. The native video plane accounts for source sample aspect ratio; desktop uses libmpv aspect and panscan properties. Settings → Audio on desktop includes audio delay (−2000 to +2000 ms in 50 ms steps, positive delays audio) and optional Night mode (PCM dynamic-range compression, not loudness normalization). Preferences apply on playback load. Settings → Subtitles → Automatic forced subtitles is off by default. When ordinary subtitles are off, select a matching-language forced text track; explicit pre-play choices and selected Plex streams take precedence. Plex supports embedded or local external text, Emby embedded text. This does not automatically request bitmap burn-in or change Watch Together subtitle behavior.

On webOS the native worker queries the read-only LG configuration service for HDR, Dolby Vision and Dolby TV Atmos capability flags. Only affirmative boolean values enable the corresponding declarations; unavailable, denied, false or timed-out replies do not enable them. The query has a bounded 1.5-second deadline. For PQ/HLG streams with FFmpeg metadata, the optional Starfish `setHdrInfo` entry point receives source color and available mastering/light metadata, without fabricated fields. Known single-layer HEVC Dolby Vision profiles 5 and compatible profile 8 may request Dolby Vision when firmware reports support. Profile 8 with a compatible base may use the existing HEVC path without a DV declaration; it is not guaranteed to output HDR or SDR correctly. Other identified HEVC profiles without a compatible base are rejected with a server-conversion hint. AV1 with Dolby Vision metadata retains the established AV1 native packet feed without a HEVC DV declaration or optional HDR metadata override; actual dynamic-range output is not confirmed. Opus retains the existing audio fallback policy. No automatic video re-encode or firmware changes.

For actual E-AC3 Atmos-profile original-file audio, affirmative firmware support permits native compressed audio at the default 100% boost setting (or when app downmix is disabled). This bypasses the usual stereo PCM gain at 100%; higher explicit boost and the guarded native rejection retry retain PCM when allowed. TrueHD and other unsupported compressed formats retain existing compatibility behavior. No claim of Atmos output to a soundbar/receiver, lossless DTS-HD/TrueHD, HDR10+, dual-layer Dolby Vision, refresh-rate switching, native audio delay or native night mode. Desktop SDR renderer does not guarantee HDR output. Player Info lists the playing stream formats (including Dolby Vision and Dolby Atmos where applicable), audio path and network buffer. Firmware capabilities and HDR metadata-call results stay in developer logs. Stream information describes the media rather than measuring the physical display or speaker output. Native metadata units and actual firmware behavior require device acceptance; missing FFmpeg/SDL/libmpv development dependencies may prevent real backend builds in a headless environment.

### Technical media information

Movie and episode details, the playback-source picker and movie/episode version menus use consistent format names and readable bitrate units. Frame rate and dynamic range come from available source metadata; they are not inferred from resolution or codec. Emby playback uses the exact selected media source for its summary. Player Info uses the active backend's media properties, including actual stream dimensions, video format, audio format and output path, and reported frame rate and bitrate where available. Original file bitrate and format remain separately labelled when applicable. Plex conversion choices and reasons are shown for server streaming; Emby distinguishes direct play, transcoding and HLS where stream-copy negotiation is allowed. Desktop buffer duration and dropped frames are available when libmpv reports them; native buffer size is shown in MiB. Source and stream metadata do not establish physical display or sound output. Missing fields are omitted, and firmware checks and developer diagnostics stay in logs. The overlay and metadata changes do not alter video/audio decoding, buffering, track selection or quality policy.
