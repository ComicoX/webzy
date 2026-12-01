# Supported features and limitations

Webzy supports Plex on compatible rooted LG webOS 25 TVs and Linux x86-64. Emby and Jellyfin are not supported in this build.

## Plex connections

Webzy tries local servers first, then remote direct connections and Relay. After online authorization, saved server details allow startup without internet while the PMS is reachable. Library browsing, local search, artwork, playback, server transcoding and progress use that connection.

Settings → Account contains the connection status, **Plex server address**, **Local connections only** and **Reconnect to Plex**. Enter a trusted private IP (for example `192.168.1.10:32400`) or HTTPS origin for your authorized server; clear the field for automatic discovery. HTTP is unencrypted and only works if PMS permits it. LAN discovery refreshes known secure Plex addresses; it does not authorize new servers. HTTPS always requires a valid certificate. Native webOS streaming and Webzy API/artwork requests can resolve private IPv4 `plex.direct` hostnames from the encoded LAN address without public DNS. Desktop libmpv streaming still needs working DNS for HTTPS hostnames.

Initial sign-in, switching profiles, Discover, Watchlist and other cloud services need internet. Watch history offline requires a verified account ID or known owner account. Reconnect from Settings or the startup error screen; Webzy does not switch routes during playback. Local-only mode limits PMS connections, not cloud features. It restricts room matching to the selected local server.

## Browsing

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
| Seek thumbnails and chapters | Requires available Plex preview images or chapter metadata. No local thumbnail generation. |
| Cinema | Optional trailers and pre-rolls for movies started from zero; manual trailers and post-play recommendations when available. |
| Sleep timer | Timed stop or end of current title. Optional TV standby on webOS; firmware support varies. |
| Remote stop | Plex administrators can stop playback; the supplied reason is displayed until dismissed. |

Most standalone playback features, including autoplay, marker skipping, cinema, sleep timer, chapter navigation and multipart playback, are unavailable in Watch Together. See [controls](controls.md) and [Watch Together](watch-together.md).

## Video and audio

Linux uses libmpv, with hardware decoding and software fallback. webOS uses Starfish; H.264, HEVC, VP9 and AV1 have been exercised on compatible webOS 25 hardware. Native HLS is limited to the supported MPEG-TS playlist path. Full HDR/Dolby Vision, codec and multichannel compatibility is not guaranteed. A failed native teardown may require restarting Webzy.

### Audio routing and gain

- At 100% boost, webOS attempts supported compressed AC3, E-AC3, AAC and DTS input. Unsupported audio, or a signalled native audio failure, can fall back to stereo PCM when permitted.
- Settings → Audio → Allow app audio downmix defaults to On. Off refuses multichannel PCM fallback and disables TV software boost. Boost above 100% (up to 400% in settings) uses PCM on TV when allowed.
- Native PCM uses peak-limited gain; it does not change TV system volume. Silent native output without a reported error cannot be detected automatically.
- TrueHD uses PCM; native DTS/DTS-HD and lossless multichannel output are not guaranteed. DTS Restore Plus modifies LG's GStreamer stack, not Webzy's Starfish backend.
- Linux uses decoded PCM without automatic compressed passthrough. Disabling downmix prefers the original layout, but the audio device may negotiate fewer channels.

Open playback Info to see the actual audio path, channels when known, and gain.

### Subtitle limitations

Text subtitles (SRT, WebVTT, MOV_TEXT and ASS/SSA) render locally. ASS/SSA uses libass where available, with plain-text fallback. Adjust font, size, colors, background, position and timing in Subtitle appearance and Subtitle timing.

On webOS, bitmap subtitles such as PGS and VobSub require Plex server burn-in. Linux renders embedded bitmap subtitles locally; external bitmap subtitles still require server rendering. Burn-in requires transcoding permission, is unavailable in direct-only rooms and cannot be restyled or shifted locally.

Pre-play audio and subtitle selection and online subtitle search are available through More for single-part movies and episodes. For multipart titles, choose tracks during playback.

## Live TV and DVR

Live TV appears when Plex reports an accessible DVR. It supports the guide, channel favorites and ordering, time-shift, watch from start where available, recording rules, priorities, conflict actions, history and calendar.

Guide filters and recording choices depend on server metadata. History only contains events reported by Plex. Direct playback of unfinished recording files and multiple-DVR source selection are not supported.

## Software updates

Startup and manual update checks use the official GitHub releases. Installation requires confirmation and a compatible platform binary. See [update behavior](releases.md#update-behavior).
