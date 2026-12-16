<p align="center"><img src="pkg/webzy.png" width="110" alt="Webzy icon"></p>
<h1 align="center">Webzy</h1>
<p align="center"><strong>Your media. One beautiful, native experience.</strong></p>
<p align="center">An open-source Plex and Emby client for LG webOS, Linux and Windows, built for the big screen.</p>
<p align="center">
  <a href="https://github.com/ComicoX/webzy/releases/latest"><img src="https://img.shields.io/github/v/release/ComicoX/webzy?label=release" alt="Latest release"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-GPL--3.0--or--later-blue" alt="GPL-3.0-or-later"></a>
  <img src="https://img.shields.io/badge/LG-webOS-9e2341" alt="LG webOS">
  <img src="https://img.shields.io/badge/Linux-x86__64-444" alt="Linux">
  <img src="https://img.shields.io/badge/Windows-x86__64-0078d4" alt="Windows">
</p>
<p align="center"><a href="https://github.com/ComicoX/webzy/releases/latest"><strong>Download Webzy</strong></a> · <a href="#installation">Installation</a> · <a href="#screenshots">Screenshots</a> · <a href="https://github.com/ComicoX/webzy/issues">Report an issue</a></p>

![Webzy cinematic Home screen](docs/screenshots/home.png)

Webzy brings your personal movie, TV and live television libraries together in a remote-first interface. Browse your collection, pick up where you left off, watch with friends, or settle into a movie without leaving the native application. Connect Plex, Emby or both — no browser-based player on LG webOS.

## Why Webzy?

- **Native playback.** C++20 and SDL on LG webOS, with Starfish hardware video; libmpv on desktop with hardware decoding and software fallback.
- **Plex and Emby in one place.** Independent sign-in, combined libraries, local-first connectivity and profile management.
- **Made for the couch.** Cinematic artwork, D-pad and pointer navigation, episode previews and intuitive player controls.
- **Watch together.** Synchronized rooms through Open Watch Party, including compatible Plezy clients and mixed Plex/Emby rooms.
- **Flexible playback.** Original quality, supported Direct Stream/transcoding, 4K quality presets up to 80 Mbps, network speed testing, larger buffers and connection recovery.
- **Live television.** Shared Plex/Emby programme guide, favorites, channel groups, Now/Next, recording management and time-shifting within available streams.

## Screenshots

<!-- Maintainer: replace the PNG placeholders in docs/screenshots/ with genuine 16:9 captures. Keep the filenames; see docs/screenshots/README.md for the shot list. Remove this comment and the placeholder note below before public promotion. -->

> Screenshot slots are ready for real application captures. Replace the included placeholder files to publish the gallery.

<table>
  <tr><th width="50%">Browse your library</th><th width="50%">Movie details</th></tr>
  <tr><td><img src="docs/screenshots/library.png" alt="Movies library with posters and filters" width="100%"></td><td><img src="docs/screenshots/movie-details.png" alt="Movie details with cinematic artwork" width="100%"></td></tr>
  <tr><th>TV shows and episodes</th><th>Player and media information</th></tr>
  <tr><td><img src="docs/screenshots/episodes.png" alt="Season and episode browser" width="100%"></td><td><img src="docs/screenshots/playback.png" alt="Player with playback information" width="100%"></td></tr>
  <tr><th>Live TV and DVR</th><th>Watch Together</th></tr>
  <tr><td><img src="docs/screenshots/live-tv.png" alt="Live TV programme guide" width="100%"></td><td><img src="docs/screenshots/watch-together.png" alt="Watch Together room" width="100%"></td></tr>
  <tr><th>Network and playback settings</th><th>Optional Webzy Launcher (LG webOS)</th></tr>
  <tr><td><img src="docs/screenshots/network-settings.png" alt="Server connection speed test" width="100%"></td><td><img src="docs/screenshots/launcher.png" alt="Optional Webzy Launcher overlay" width="100%"></td></tr>
</table>

## Features

### Discover and organize

- Plex Home and managed profiles, independent Emby sessions, Emby Connect and unified profile management. Select the active Plex server and manage saved Emby connections from Settings, with separate server quality preferences. One active server of each provider is supported.
- Continue Watching, Recently Added, Plex Discover and Watchlist, search and personal star ratings.
- Upcoming release and episode calendar with Plex/Emby metadata and optional Seerr, Sonarr and Radarr sources.
- Poster and list views, A–Z navigation, saved sort/filter preferences, advanced provider-specific library filters, Plex and Emby collections and video playlists, including playlist creation, renaming, deletion and entry reordering.
- Detailed movie and show pages with cast, extras, related titles, edition labels and media-version selection where supported.
- Dedicated season/episode browser, watched indicators, next/previous episode, play queues and configurable Up Next.

### Enjoy your media

- Direct Play, supported HLS streaming and server transcoding, with clear source and playback information.
- Native H.264, HEVC, VP9 and AV1 playback on compatible LG hardware; HDR10/HLG, supported Dolby Vision profiles and E-AC3 Dolby Atmos where firmware permits.
- Audio and subtitle track selection before and during Plex/Emby playback, saved media versions, forced-subtitle preference, online Plex and Emby subtitle search, local text subtitle styling and subtitle timing.
- Audio downmix, PCM fallback and boost; Fit, Fill and Stretch picture controls; desktop audio delay and night mode.
- Network speed tests to your Plex/Emby server, slow-connection suggestions, quality presets up to 4K 80 Mbps and larger VOD read-ahead buffers. Pause-to-buffer and bounded network retry behavior depend on the playback path.
- Seek previews, chapters, resume, multipart playback (where supported), Plex and Emby intro/credits and available commercial skipping, Plex cinema trailers, Emby local trailers and extras, and sleep timer.

### Watch live and together

- Plex and Emby Live TV: one conditional destination with programme guide, Now/Next, last-channel switching, numeric tuning, saved channel groups, reminders and TV source selection when both providers have accessible channels. See [Live TV controls](docs/controls.md#live-tv) for time-shifting and recording limits.
- Schedule and manage recordings, browse recording history and the calendar, and watch from the start or seek within the available server capture buffer.
- Open Watch Party rooms with Plex, Emby and compatible mixed-provider clients. Compatible original files are required.
- Optional [Webzy Launcher](docs/webzy-launcher.md) on rooted LG TVs: a transparent Home overlay and separately enabled system-wide Live TV replacement.

Availability depends on the platform, media, server and firmware. Plex and Emby do not yet have identical feature sets. See [supported features and limitations](docs/features.md) for precise format, server and platform details.

## Installation

Download the appropriate binary from [GitHub Releases](https://github.com/ComicoX/webzy/releases). Verify its SHA-256 using the release checksum list. Source archives are for development, not installation.

| Platform | Release asset | Installation |
| --- | --- | --- |
| LG webOS (ARMv7) | `webzy-VERSION-webos-arm.ipk` | Install with a compatible trusted IPK installer; see below. |
| Linux x86-64 | `webzy-linux-x86_64` | Make executable and run on a compatible system. [Runtime dependencies](docs/building.md#installing-a-published-linux-binary). |
| Windows 10/11 x86-64 | `webzy-VERSION-windows-x86_64.zip` | Extract all files into a dedicated writable folder, then run `webzy.exe`. Keep the bundled DLLs, updater and CA bundle. |

### LG webOS

Webzy uses one ARMv7 package for compatible TVs with 32-bit userspace. Playback has been confirmed on LG C2/webOS 25 and C3/webOS 26; other hardware/firmware combinations may differ.

**Rooted TVs (established installation path):** install the IPK with a trusted compatible installer. Root is required for our SSH deployment tools and the optional system-wide Webzy Launcher, not explicitly by the standalone player's source code.

**Unrooted TVs:** the same IPK is a candidate for installation with [LG Developer Mode](https://webostv.developer.lge.com/develop/getting-started/developer-mode-app) and [webOS Dev Manager](https://github.com/webosbrew/dev-manager-desktop). No root-only launcher is needed to try the standalone app. See [Developer Mode installation and compatibility](docs/webos-installation.md) for instructions, known permission boundaries and how to report compatibility. Keep Developer Mode renewed; LG may remove sideloaded apps when it expires. Do not install LG Developer Mode over an existing rooted/Homebrew setup.

Webzy is not distributed through the LG Content Store.

### Updates

Webzy can check GitHub Releases automatically at startup or manually in Settings → App information. Installation requires confirmation. Eligible installations download, verify and install the matching release, then attempt to relaunch. TV installer permissions may require a manual IPK update. See [release and update behavior](docs/releases.md#update-behavior).

## Build from source

See [building and deployment](docs/building.md) for complete prerequisites and diagnostics.

<details>
<summary><strong>Linux (Ubuntu / Pop!_OS)</strong></summary>

```sh
sudo apt install build-essential cmake pkg-config libsdl2-dev libsdl2-ttf-dev \
  libsdl2-image-dev libcurl4-openssl-dev libmpv-dev libssl-dev fonts-dejavu-core fonts-noto-core fonts-noto-cjk fontconfig
./scripts/dev-desktop.sh
```

The published Linux binary uses Ubuntu 24.04 system libraries; it is not an AppImage. Settings → Interface → Desktop display switches windowed/fullscreen mode. Optionally install a desktop launcher with `./scripts/install-desktop-launcher.sh`.

</details>
<details>
<summary><strong>Windows (MSYS2 UCRT64)</strong></summary>

Install MSYS2, open the UCRT64 shell and fully update it with `pacman -Syu`. Then run:

```sh
./scripts/dev-windows.sh deps
./scripts/dev-windows.sh
```

A PowerShell wrapper and Linux cross-build script are available; see the [Windows build guide](docs/building.md#windows-source-build-experimental).

</details>
<details>
<summary><strong>LG webOS (ARMv7 IPK)</strong></summary>

Build an IPK on Linux without connecting to a TV:

```sh
./scripts/setup-ndk.sh
./scripts/deploy-tv.sh package
```

For an already rooted development TV with trusted SSH:

```sh
TV=192.0.2.10 ./scripts/deploy-tv.sh
```

Replace the example address with the TV's LAN IP. This builds, installs and runs headless device checks; use `./scripts/deploy-tv.sh run` to launch explicitly. The scripts do not root your TV. For a stock Developer Mode TV, package offline and use Dev Manager rather than the root SSH deployment script.

</details>

## Documentation

| Getting started | Development |
| --- | --- |
| [Installation and root requirements](docs/webos-installation.md) | [Architecture](docs/architecture.md) |
| [Supported features](docs/features.md) | [Building and deployment](docs/building.md) |
| [Remote and keyboard controls](docs/controls.md) | [Testing](docs/testing.md) |
| [Watch Together](docs/watch-together.md) | [Release process](docs/releases.md) |
| [Optional Webzy Launcher](docs/webzy-launcher.md) | [Dependency licensing](docs/dependency-licensing.md) |
| [Changelog](CHANGELOG.md) | [Contributing](CONTRIBUTING.md) · [Security](SECURITY.md) |

## Contributing

Feedback, bug reports and contributions are welcome. When reporting playback issues, include the Webzy version, platform, TV model/firmware if applicable, media codecs and playback mode. Do not publish tokens, account credentials, private server addresses or private Watch Together relay details. See [CONTRIBUTING.md](CONTRIBUTING.md).

## License

Webzy is licensed under [GPL-3.0-or-later](LICENSE). See [third-party notices](THIRD_PARTY_NOTICES.md) for the open-source components and attribution that make Webzy possible.

Webzy is an independent project. It is not affiliated with or endorsed by Plex, Emby, LG or Microsoft. It connects to your own or authorized media servers; it does not supply movies, TV channels or subscriptions.
