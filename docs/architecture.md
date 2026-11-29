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
