<p align="center"><img src="pkg/webzy.png" width="96" alt="Webzy icon"></p>
<h1 align="center">Webzy</h1>
<p align="center">A native Plex client for LG webOS and Linux, with Open Watch Party.</p>

Webzy brings a remote-friendly Plex experience to LG televisions without a browser-based player. The Linux desktop build uses libmpv and provides the same browsing, playback and room interface for development and everyday testing.

**Official updates:** Both platforms check [GitHub Releases](https://github.com/ComicoX/webzy/releases). Installation requires platform-specific binary assets; source-only releases require manual rebuilding.

**Version 1.0.0:** first public source release. Prebuilt packages are not provided; hardware and firmware compatibility remain subject to validation. LG webOS 25 on ARMv7 and Linux x86-64 are the current targets. Webzy is independent of and not endorsed by Plex or LG.

## Features

- Plex sign-in, managed profiles, library browsing with sort and genre/watched filters, search and playback progress.
- Cinematic home screen with Plex Discover recommendations and paginated genre browsing and deduplicated Recently Added shelves, a navigation drawer, movie and episode details with cast, extras and related titles, and remote-friendly playback controls.
- Native hardware video playback on compatible LG firmware; desktop playback via libmpv with hardware decoding enabled by default. Both graphical builds require their real playback backend.
- Direct Play and HLS playback, with server-reported playback decisions where available.
- Plex tuner Live TV, guide, favorites and time-shifting; DVR support is partial.
- Open Watch Party rooms with compatible clients, including Android Plezy.
- Local audio conversion to stereo PCM for unsupported native audio formats and optional native audio boost above 100%.

Common text subtitles render locally; desktop libmpv also renders embedded bitmap subtitles such as PGS. On webOS, bitmap subtitles use Plex server rendering, subject to the server transcoding setting. Advanced audio output and hardware stability still need validation. Firmware support and playback capabilities vary. See [supported features and limitations](docs/features.md).

## Getting started

### Linux desktop (Ubuntu / Pop!_OS)

```sh
sudo apt install build-essential cmake pkg-config libsdl2-dev libsdl2-ttf-dev \
  libsdl2-image-dev libcurl4-openssl-dev libmpv-dev libssl-dev fonts-dejavu-core fonts-noto-core fonts-noto-cjk fontconfig
./scripts/dev-desktop.sh       # same as all: build, test, launch
```

Open Settings → Interface → Desktop display to switch between windowed and fullscreen mode. The preference is saved. Optionally install a desktop launcher with `./scripts/install-desktop-launcher.sh` after building.

### LG webOS

For the supported rooted-TV development workflow, install the cross-toolchain with `./scripts/setup-ndk.sh`, then:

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
- [Development bible](WEBZY-DEVELOPMENT-BIBLE.md)
- [Release process](docs/releases.md)
- [Dependency licensing](docs/dependency-licensing.md)

## Contributing

See [CONTRIBUTING.md](CONTRIBUTING.md). Please keep Plex credentials, personal media identifiers, private relay URLs and device addresses out of public issues and patches.

## License

Webzy is GPL-3.0-or-later; see [LICENSE](LICENSE) and [third-party notices](THIRD_PARTY_NOTICES.md). Plex, LG and other marks belong to their respective owners.

### Desktop playback

Hardware decoding is enabled by default through libmpv's `auto-copy` mode, which falls back to software decoding when unavailable. Change it in Settings → Interface → Hardware decoding. The playback information panel reports the decoder actually in use. This is not a zero-copy GPU renderer.

### Account catalog

Discover and Watchlist use the active Plex profile's cloud token, independently of the selected Plex Media Server. Search combines titles in the connected library with the Plex cloud catalog. Cloud titles are matched automatically by Plex and external identifiers, with local metadata verification; matches open local playback details. Focused catalog entries load additional metadata, and the Watchlist button reflects the available account state. Discover does not stream external providers. On desktop, type or paste in Search. Settings → Interface → On-screen keyboard hides the virtual keyboard.

VOD settings include Direct Play, Direct Stream, subtitle size and audio boost. Desktop applies subtitle scale and audio gain locally for Direct Play; transcoded VOD sends these settings to the Plex server. Native gain above 100% uses a stereo PCM conversion and soft limiter for Direct Play and HLS; 100% preserves existing compressed-audio behavior when supported. Native Direct Play composites supported subtitle formats locally; Plex transcoded VOD can request server-burned subtitles. Watch Together requires Direct Play and ignores the server-transcoding preference.

Home recommendation shelves can be hidden using their `...` menu (Yellow on the remote); restore all shelves from the same menu.
