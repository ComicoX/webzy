# Supported features and limitations

Webzy targets Plex Media Server, including tuner-based Live TV. Jellyfin and Emby are outside the current scope.

| Feature | Status |
|---|---|
| Account sign-in, managed profiles, libraries, search, VOD progress | Implemented |
| Plex administrator playback termination | Stop on a termination response to the two-second timeline heartbeat (JSON/XML; actual network latency may vary); display the supplied reason until acknowledged, with UTF-8 validation and bounded multiline wrapping. Direct Play, transcoded VOD and Live TV; real PMS acceptance pending. |
| Desktop playback and track controls | libmpv, optional hardware decoding (copy-back); optional server conversion after sustained software video decoding, outside Watch Together |
| Discover and Watchlist | Cloud catalog browsing, unified search, metadata hydration, automatic local match and state-aware Watchlist action; live account verification pending |
| Home recommendations | Promoted server and Discover shelves, deduplicated Recently Added; visibility settings under Interface; Watchlist stays in its own tab and Followers’ Favorites is excluded |
| LG native video | Starfish buffer-feed; H.264, HEVC, VP9 and AV1 exercised on webOS 25 |
| Native audio | AC3, E-AC3, AAC and PCM exercised; unsupported formats and boost above 100% may use stereo PCM conversion |
| Live TV | Navigation entry appears only when the connected server reports an accessible DVR; Plex HLS, guide, pause/resume, time-shift, favorites and adjacent channel switching (Red/Blue or F1/F4) |
| DVR | Partial; recording library selection, upcoming recordings and rules implemented; completed recordings reported in subscription/grab metadata can be played; historical recordings absent from those responses are not listed |
| Watch Together | Host/join, library matching, room controls and synchronized playback; hardware edge cases need further validation |
| Local details | Cast & Crew, playable Extras and local Related titles where supplied by Plex; selected-person credit filtering across accessible libraries; series overview with Seasons shelf; dedicated episode browser shared by season selection and Continue Watching, top season tabs and episode row reserved from initial draw, focus-driven episode synopsis, direct playback, and green episode watched badges; no whole-series watched action; season-wide watched action only on the series overview, episode-only watched action in the browser, and content-specific watched confirmations |
| Movie and episode versions, movie editions | Select a supported single-part movie or episode version from local details; show available resolution, HDR, codecs and bitrate. Preserve exact Plex media/part identity for playback, resume and transcoding. Edition names appear in local cards and details; separate Plex edition items keep their own metadata and progress. Episode selections remain independent within the same episode browser; autoplay and queue navigation use the normal default for the destination item. Selection is scoped to the details screen; no persistent preferred version, multipart concatenation or automatic edition discovery. |
| Episode switching | Previous/Next during standalone episode playback, including season boundaries, when the server returns ordered episode neighbors; fresh playback from zero, no room changes |
| Play queue and autoplay | Same-show ordered episode queue, or ordered video playlist snapshot with movies and episodes; Up Next on natural completion or final credit skip, optional autoplay with Instant, 5, 10, 15 or 30-second countdown (default 10); no wrap at end or room media changes. Queues are local to the player, not Plex-managed play queues. |
| Collections and video playlists | Browse existing Plex collections in each movie/TV library and open their titles in standard details. Playlists in the drawer lists existing video playlists for the active profile; Play all or select an entry to start from zero in server order, preserving repeated entries. Settings → Interface offers independent Show Collections and Show Playlists toggles (both On by default, stored on the device). Hiding either removes its navigation entry without modifying Plex data. Both regular and smart lists are browsed as returned by the server; list creation, editing, reordering and audio/photo playlists are not supported. |
| Intro and credits skipping | Valid Plex metadata markers for movies/episodes; independent Off, Manual and Automatic compact translucent five-second prompts with integrated countdown, plus an intro season-premiere exception; non-final credit scenes preserved, final credits complete playback; standalone only, requires available server markers |
| Playback information | Source metadata and server preparation response when available; active VOD session polling when information panel is open; XML-only responses and live-TV session polling remain limitations |
| Library browsing | Server-side genre, watched status and sort filters; page and artwork prefetch, persistent artwork cache. Discover offers Type, Genre and Sort immediately; active filters open a continuous poster grid, attempt provider-advertised movie/show catalog sections with genre IDs and sorting, and prefetch additional pages alongside recommendation results. If section browsing is unavailable, recommendation pages remain the fallback; full global coverage is not guaranteed. Genres reported by the provider supplement the built-in common choices. |
| Native advanced playback | Plex subtitle search/download, native local SRT/WebVTT/MOV_TEXT and styled ASS/SSA, Plex server rendering for PGS/VobSub/DVB/XSUB bitmap tracks; native multichannel output remains incomplete |

The native engine uses private firmware interfaces and cannot guarantee compatibility with other webOS versions or models. Successfully retired native sessions release their player resources and do not have a fixed session-count limit. An unconfirmed firmware teardown blocks new sessions until the application is restarted. Native HLS support is limited to the implemented MPEG-TS playlist path. Desktop supports additional media formats through libmpv.

## Compatibility and outstanding acceptance

Validate DVR completion history and channel switching on real servers, native track/subtitle controls, HDR and audio output, resource lifecycle and long-session testing. Validate playback and room interoperability on supported hardware, then complete release compliance and packaging checks.

### Subtitle limitations

Local text subtitles are composited independently of video; ASS/SSA uses libass when available, with bounded embedded fonts. Bitmap subtitles (PGS/SUP, VobSub, DVB and recognized XSUB) use Plex server burn-in on TV; desktop libmpv renders embedded bitmap subtitles locally. External bitmap files still require server burn-in. Allow server side transcoding defaults On; when Off, only subtitles requiring server burn-in are unavailable. Direct-only Watch Together supports desktop embedded bitmap subtitles but cannot use server burn-in. Server-rendered subtitles cannot be shifted locally. Video transcoding can increase server load and affect HDR/quality.

### Audio routing and gain

Audio boost offers 100–400% in Settings. When native PCM fallback or explicit boost is used with downmix allowed, effective digital gain can range from 400–800% with peak limiting. Supported compressed audio at 100% is preferred instead of forced PCM. This is not a measured loudness guarantee and does not change system volume or desktop gain. Local PCM and server gain are mutually exclusive.
Settings > Audio > Allow app audio downmix (On by default) allows TV stereo fallback for unsupported multichannel codecs; Off refuses that fallback and disables local TV gain. At 100%, supported AC3, E-AC3, AAC and DTS inputs are attempted natively regardless of downmix permission. On permits a single stereo PCM retry on native load refusal, startup timeout/error or audio feed refusal, after proven teardown; unsupported codecs use PCM directly. Above 100%, On requests software boost using PCM. Off refuses multichannel PCM fallback and disables local gain. Silent native output without a signalled failure cannot be detected by this API. Desktop uses decoded PCM without automatic compressed passthrough. Off prefers the original layout but libmpv and the OS/device can still negotiate fewer channels. Info distinguishes compressed native input from decoded PCM, channel counts where known, and effective gain. Actual hardware support, including TrueHD/DTS and E-AC3 multichannel, must be verified; no multichannel PCM Starfish ABI is established.

DTS Restore Plus compatibility: the webOS 25 modification provides DTS/TrueHD decoding in LG’s GStreamer stack (including discrete multichannel output), but Webzy uses the Starfish elementary-stream API. Its historical native DTS probe failed; there is no verified TrueHD input contract. Webzy attempts DTS/DTS-HD through the existing DTS input name with guarded PCM recovery. TrueHD still requires PCM when allowed. Native DTS-HD lossless output is not established. The modification is neither installed nor changed by Webzy. Native compatibility needs a separate on-device probe.

Readable media labels: prefer Plex metadata titles and matched stream display titles to raw filenames. Subtitle search prioritizes Plex display titles; missing readable labels fall back to episode numbers, language/codec or neutral track/title labels. Canonical matching identities and playback sources are unchanged.

Plex track selections: explicit audio and subtitle choices (including Off and external subtitles) are written to the selected part using the active profile. On reopening, current server flags are refreshed for the same part. A track without a reliable container index cannot be matched to a player track automatically.

Subtitle timing: choose Subtitle timing in the playback subtitle menu to open the live overlay and adjust client-rendered subtitles by 250 ms, up to ±10 seconds; Reset restores original timing. Positive values display subtitles later. Offsets are per playback session. Server-burned subtitles are not adjustable locally.

### Software updates

Both platforms check the official [ComicoX/webzy releases](https://github.com/ComicoX/webzy/releases). Startup checks default On and can be disabled. Manual checks remain available. Confirmed updates download and verify the matching platform binary and request installation and relaunch. Installation failures are reported in the update screen. Source-only releases cannot be installed. Real installation and relaunch remain subject to platform acceptance. See [releases](releases.md).

### Playback session reporting

VOD and Live TV report playing, paused and buffering transitions without waiting for the periodic heartbeat. Normal VOD exit and stream replacement explicitly retire the transcoder. Live TV retains stopped-timeline tuner release. Real PMS Dashboard accuracy and cleanup under network loss remain to be verified.

VOD reports selected audio and subtitle tracks, including locally rendered external subtitles and subtitle Off, to the active Plex timeline without a reporting-only stream restart. Actual Dashboard display requires real PMS acceptance.

Direct Play additionally refreshes the Plex media decision when known audio/subtitle selections change, without requesting a new media source. Real Dashboard acceptance remains pending.

Direct Play registers the initial known track selection before opening the file. Subtitle selection writes carry the active session identity. Each subtitle change sends one fresh metadata decision with a separate decision identifier and an explicit soft-subtitle target for text. Normal playback does not read back Dashboard sessions or retry decisions. This is metadata-only; it does not change rendering or reload media. Dashboard correctness still requires real-server verification.
