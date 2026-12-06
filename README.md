<p align="center"><img src="pkg/webzy.png" width="96" alt="Webzy icon"></p>
<h1 align="center">Webzy</h1>
<p align="center">A native Plex and Emby client for LG webOS and desktop, with Open Watch Party.</p>

Webzy brings a remote-friendly Plex experience to LG televisions without a browser-based player. The Linux desktop build and experimental Windows desktop target use libmpv and share the browsing, playback and room interface.

**Official updates:** All three platforms can check [GitHub Releases](https://github.com/ComicoX/webzy/releases) at startup (enabled by default) or manually. Confirm an update to download, verify, install and relaunch on supported installations.

Webzy targets compatible rooted LG webOS televisions (single ARMv7 package; webOS 25 is the confirmed playback baseline), Linux x86-64 and Windows 10/11.  Webzy is an independent project and is not endorsed by Plex or LG or MS. Binary publication is conditional on the [release gates](docs/releases.md); the presence of a version number does not guarantee a published binary or compatibility with every device.

## Features

- Plex-generated seek preview thumbnails for the selected media file with bounded BIF fallback; timeline chapter markers and a remote-friendly horizontal chapter shelf below playback controls for titles with more than two usable chapters.

- Plex-synchronized personal star ratings beneath provider ratings, compact More actions for local Watchlist and Continue Watching management, and continuously scrolling profile-scoped watch history in Account settings.
- Plex sign-in, managed profiles, library browsing with combined advanced filters, A–Z title browsing, saved sort/filter preferences and poster grid/list layouts, search and playback progress.
- Pre-play audio and subtitle selection, including online subtitle search, from the local details More menu.
- Movie and TV episode version selection on local details (resolution, HDR, codecs and bitrate where available), with independent Plex edition labels, persistent local version preferences and exact-file playback.
- Multipart movie and episode playback with a unified timeline, automatic file transitions, cross-file seek and resume when all file durations are known.
- Library Collections and profile-specific Plex video Playlists, with ordered movie/episode playlist playback, Play all, queue navigation and the same configurable Up Next countdown. Both can be hidden independently in Interface settings.
- Cinematic home screen with Plex Discover recommendations and paginated genre browsing and deduplicated Recently Added shelves, a navigation drawer, movie and episode details with cast, extras and related titles, and remote-friendly playback controls.
- TV show overview with a Seasons shelf and a dedicated episode browser with top season tabs, focus-driven episode previews, direct OK/Enter playback, watched checkmarks and season-wide watched actions on the overview only and episode watched actions in the browser. Continue Watching opens the same episode browser directly, reserving its season bar and episode row from the first frame. There is no whole-series watched action. Previous/Next controls, a selectable episode play queue and Up Next with configurable autoplay countdown during standalone episode playback.
- Plex-powered Skip Intro and Skip Credits with independent Off, Manual and Automatic modes, compact translucent five-second skip/cancel prompts, and an optional season-premiere intro exception. Explicit mark-as-watched actions require confirmation; media and track names prefer Plex display metadata.
- Native hardware video playback on compatible LG firmware; desktop playback via libmpv with hardware decoding enabled by default. Both graphical builds require their real playback backend.
- Direct Play and HLS playback, with server-reported playback decisions where available.
- Plex tuner Live TV, guide filters, reorderable favorites and time-shifting when the connected server reports a configured DVR; DVR recording options, rule editing, priorities, conflict actions, history and calendar agenda are available for server-reported data.
- Open Watch Party rooms with compatible clients, including Android Plezy.
- Configurable audio downmix, stereo PCM fallback for unsupported native audio formats and audio boost, subject to platform capabilities.

Common text subtitles render locally; desktop libmpv also renders embedded bitmap subtitles such as PGS. On webOS, bitmap subtitles use Plex server rendering, subject to the server transcoding setting. Advanced audio output and hardware stability still need validation. Firmware support and playback capabilities vary. Picture size, desktop audio delay/night mode, optional forced subtitles and firmware-gated HDR/Dolby requests are available in the 1.0.8 development checkpoint. See [supported features and limitations](docs/features.md).

The 1.0.6 development build supports signing in to Plex, Emby or both, with unified profile management, optional profile matching, Emby-only profiles and Emby LAN discovery. Home, search, Movies and TV Shows combine connected libraries, using Plex metadata for matching titles. Emby-only profiles use the same browsing UI. Emby supports movie and episode Direct Play, HLS transcoding, track selection, progress reporting, episode queues, autoplay, chapters and seek previews. Watch Together supports Emby-only and mixed Plex/Emby rooms using the existing Open Watch Party relay.

## Getting started

### Install a published release

Open [GitHub Releases](https://github.com/ComicoX/webzy/releases) and select a stable release with the assets for your platform. A source ZIP alone is not installable by the updater.

- **Linux x86-64:** download `webzy-linux-x86_64` and `webzy-VERSION-SHA256SUMS.txt`, verify the checksum, and follow the [binary installation instructions](docs/building.md#installing-a-published-linux-binary). The release build uses Ubuntu 24.04 system libraries; it is not a standalone AppImage.
- **Windows x86-64:** download `webzy-VERSION-windows-x86_64.zip`, verify its SHA-256 using the release checksum list, and extract every file into a dedicated writable folder. Run `webzy.exe` from that folder; keep the adjacent DLLs, updater and certificate bundle.
- **LG webOS:** download `webzy-VERSION-webos-arm.ipk`, verify the checksum and install it using your compatible TV’s trusted IPK installer. Installation and self-update require appropriate developer installer permissions. See [building and deployment](docs/building.md#lg-webos-25-armv7).

The current build version is shown at the bottom of Settings. Local builds include a Git commit and dirty-state suffix (or `-local` for a source archive); the matching official release can replace them.

In Settings → App information, **Check for updates at startup** defaults to On. Check for updates can check manually even when it is Off. Installation always requires confirmation. Confirmed updates automatically install and attempt to relaunch; failures are reported in the update screen. See [release and update behavior](docs/releases.md#update-behavior).

### Build from source — Windows (experimental)

Install MSYS2, open its UCRT64 shell, fully update it with `pacman -Syu`, then run:

```sh
./scripts/dev-windows.sh deps
./scripts/dev-windows.sh
```

A PowerShell wrapper (`scripts/dev-windows.ps1`) is also provided. On Linux, use the separate `scripts/build-windows-cross.sh` with an installed UCRT64 cross SDK. See [Windows builds and Wine](docs/building.md#windows-source-build-experimental) for setup and local executable paths. Windows portable builds now include the native update helper and shared in-app update checks. The tagged release workflow now builds Windows alongside Linux and webOS, including the portable ZIP and updater manifest. Complete native update acceptance and dependency redistribution review before tagging.

### Build from source — Linux (Ubuntu / Pop!_OS)

```sh
sudo apt install build-essential cmake pkg-config libsdl2-dev libsdl2-ttf-dev \
  libsdl2-image-dev libcurl4-openssl-dev libmpv-dev libssl-dev fonts-dejavu-core fonts-noto-core fonts-noto-cjk fontconfig
./scripts/dev-desktop.sh       # same as all: build, test, launch
```

Open Settings → Interface → Desktop display to switch between windowed and fullscreen mode. The preference is saved. Optionally install a desktop launcher with `./scripts/install-desktop-launcher.sh` after building.

### Build from source — LG webOS

For the rooted-TV development workflow, install the cross-toolchain with `./scripts/setup-ndk.sh`, then:

```sh
TV=192.0.2.10 ./scripts/deploy-tv.sh  # same as all: build, install, test
```

Replace the example address with your TV's LAN address. This builds and installs the native player, then runs standby-safe headless tests. It does not launch the app. Use `./scripts/deploy-tv.sh run` to launch explicitly. See [building and deployment](docs/building.md) for prerequisites, offline packaging, diagnostics and known limitations. No LG Content Store distribution is provided.

## Documentation

- [Building and deployment](docs/building.md)
- [Controls](docs/controls.md)
- [Watch Together](docs/watch-together.md)
- [Features and limitations](docs/features.md)
- [Architecture](docs/architecture.md)
- [Testing](docs/testing.md)
- [Release process](docs/releases.md)
- [Dependency licensing](docs/dependency-licensing.md)
- [Optional Webzy Launcher](docs/webzy-launcher.md)
- [Changelog](CHANGELOG.md)
- [Security policy](SECURITY.md)

## Playback and catalog notes

### Desktop playback

Hardware decoding is enabled by default through libmpv's `auto-copy` mode, which falls back to software decoding when unavailable. Change it in Settings → Playback → Hardware decoding. The playback information panel reports the decoder actually in use. This is not a zero-copy GPU renderer.

### Local Plex connectivity

Webzy prefers local Plex connections and can start without internet after online authorization. Settings → Account provides the connection status, a manual server address, local-only mode and reconnect. See [Plex connections](docs/features.md#plex-connections) for requirements and offline limits.

### Account catalog

Discover and Watchlist use the active Plex profile's cloud token, independently of the selected Plex Media Server. Search combines titles in the connected library with the Plex cloud catalog. Cloud titles are matched automatically by Plex and external identifiers, with local metadata verification; matches open local playback details. Focused catalog entries load additional metadata, and the Watchlist button reflects the available account state. Discover does not stream external providers. On desktop, type or paste in Search. Settings → Interface → On-screen keyboard hides the virtual keyboard.

VOD settings include Direct Play, Direct Stream, subtitle size and audio boost. Desktop applies subtitle scale and audio gain locally for Direct Play; transcoded VOD sends these settings to the Plex server. On webOS, audio boost uses stereo PCM with a soft limiter when downmix is allowed; 100% corresponds to 200% gain for original and transcoded PCM playback; eligible E-AC3 Atmos original files may instead use native compressed audio if firmware reports support. Turning off downmix disables native boost and refuses multichannel PCM fallback. Desktop downmix Off prefers the original layout, but the audio device or libmpv can still negotiate fewer channels. Native Direct Play composites supported subtitle formats locally; Plex transcoded VOD can request server-burned subtitles. Watch Together requires Direct Play and ignores the server-transcoding preference.

Home recommendation shelves can be hidden using their `...` menu (Yellow on the remote); restore all shelves from the same menu.

## Contributing

See [CONTRIBUTING.md](CONTRIBUTING.md). Please keep Plex credentials, personal media identifiers, private relay URLs and device addresses out of public issues and patches.

## License

Webzy is GPL-3.0-or-later; see [LICENSE](LICENSE) and [third-party notices](THIRD_PARTY_NOTICES.md). Plex, LG and other marks belong to their respective owners.

Subtitle appearance is configurable in Settings → Subtitles and from the player subtitle menu, with a live preview and persistent local text styling. Original ASS/SSA styling is preserved by default. Bitmap and burned-in subtitles cannot be restyled locally.
