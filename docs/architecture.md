# Architecture

Webzy is a C++20 application with a platform-independent application core and platform-specific rendering, transport and playback adapters.

| Directory | Responsibility |
|---|---|
| `src/app`, `src/screens`, `src/ui` | Application state, navigation, rendering abstractions and UI |
| `src/plex` | Account and media-server APIs, parsing, Live TV and VOD |
| `src/owp`, `src/watch_together` | Open Watch Party protocol, synchronization and media matching |
| `src/net` | HTTP, WebSocket and TLS transports |
| `src/playback`, `src/platform` | Playback interface, desktop libmpv, SDL2 and webOS Starfish |
| `src/media` | Native demuxing, audio conversion, bounded HTTP ranges and HLS |
| `tests` | Unit, integration, fake-firmware and protocol conformance tests |
| `scripts`, `tools`, `pkg` | Build, package and deployment tooling and application assets |

The application thread owns UI state; worker tasks perform blocking network and media operations and deliver completion back to the owner. The platform-neutral playback interface keeps Plex and room logic independent of the decoder. Test vectors are vendored separately from the application binary.

## Update architecture

`src/app/update.*` validates release versions and platform manifests from the official GitHub repository. `src/screens/update.cpp` handles confirmation and status. The desktop and webOS platform adapters own package download, SHA-256 verification, installation and relaunch handoff. Preserve this separation; do not install silently or treat a submitted installer request as completed installation. The tag workflow in `.github/workflows/release.yml` generates manifests from actual binary artifacts using `tools/make-release-assets.py`. See [release process](releases.md).

## Episode navigation

`DetailScreen` separates series overview from the episode browser. The show overview holds its series identity and Seasons shelf, keeps the shelf reserved until the child response arrives, and retains cast/extras/related shelves. Opening a season carries the parent show key and preferred episode into the browser; opening a Continue Watching episode carries its exact key. The episode layout is selected from incoming media type before metadata hydration; season tabs and the episode shelf reserve fixed coordinates, and cast/extras/related shelves are never exposed in the episode browser. The browser loads show, seasons and episode list asynchronously by Plex rating key, changes seasons via top tabs, and updates the focused episode preview immediately. Detailed metadata is fenced by selection generation. OK on an episode activates playback directly; a pending activation waits for matching metadata and the fresh resume offset, and changing selection cancels it. If the combined episode list is unavailable, the browser attempts season children; unavailable metadata is not fabricated. The overview offers only the highlighted-season watched action, not whole-series marking; the episode browser exposes only the episode watched action. Explicit mark-watched captures the item or selected overview season identity in a No-default modal; only Yes sends a request, and the watched state is refreshed after success. The shared wide-card renderer draws watched badges. Presentation-only title selection retains canonical Plex metadata and media identities; direct-play labels use known stream indexes rather than guessed IDs. Standalone `PlayerScreen` loads the show’s `allLeaves` from the same server, deduplicates episode keys and orders known season/episode numbers. An explicit switch hydrates the selected episode by rating key before reporting and stopping the current session, then replaces the player using the existing playback engine. Failed hydration does not interrupt the active stream. Async completions retain screen-lifetime guards; room media selection remains separate.

## Intro and credits markers

`PlexServer::metadata` requests `includeMarkers=1`. `parse_item` accepts bounded, valid intro/credits ranges in item-relative milliseconds, including the final-credit flag. `PlayerScreen` evaluates markers using the actual item clock (including transcode offset), excluding pending seeks, loading, buffering, and room playback. Persist independent Off/Manual/Automatic settings and the intro-only season-premiere exception. Compact translucent slate five-second focused prompts integrate an icon, numeric countdown and shrinking progress strip; they allow manual skipping or cancellation of automatic skipping; each marker is offered once per player screen to avoid repeated prompts after a rewind. Non-final markers reuse the existing seek path, final credits use the existing completion/reporting path.

### Plex timeline termination

VOD and Live TV timeline APIs return a typed reply. A positive `MediaContainer.terminationCode` ends the associated session and `terminationText` supplies the display reason. JSON and root MediaContainer XML are accepted, including explicit termination replies on non-success HTTP statuses. Empty, malformed, normal and ordinary HTTP/network failures do not constitute a stop command. The existing JSON Accept header is retained. Active timeline reports use a two-second cadence, a five-second request timeout, and one outstanding request per session. VOD Direct Play URLs and timeline requests carry the playback session identity. An EOF or engine error triggers a final asynchronous active timeline check before normal completion or error handling. The worker-side session gate stops additional active timeline reports after termination; main-thread completion is fenced by screen lifetime and current session. VOD and live transcoder cleanup uses the actual transcoder `session` value, not the timeline session header.

Termination reasons are normalized once after JSON/XML parsing and credential redaction; preserve valid UTF-8, replace invalid sequences and non-displayable controls, and normalize line breaks. The dedicated notice wrapper keeps UTF-8 boundaries and bounds lines/width; both playback screens use it. No speculative URL decoding, HTML decoding of JSON, or Watch Together parser changes.

Protocol references: https://developer.plex.tv/pms/ and https://catalogs-docs.plex.tv/avod-direct-playback-partner-guide/ (termination response fields); administrator termination example is also present in the Plex PMS OpenAPI snapshot.
