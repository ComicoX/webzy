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
