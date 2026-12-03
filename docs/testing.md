# Testing

## Regression suite

```sh
./scripts/dev-desktop.sh conformance
```

Runs core/app-flow tests, Open Watch Party protocol vectors and fake Starfish tests. The internal container cases check stable fixture ordering, empty inputs, median cache eviction with ties, and exact transfer of retired opaque texture handles. No graphical dependencies or TV are required.

For sanitizer builds, set `WEBZY_SANITIZER=address` (ASan/UBSan) or `WEBZY_SANITIZER=thread` (TSan).

## Optional diagnostics

| Command | Purpose |
|---|---|
| `./scripts/dev-desktop.sh rangecheck` | Local HTTP range requests |
| `./scripts/dev-desktop.sh hlscheck` | Local HLS requests |
| `./scripts/dev-desktop.sh demuxcheck [FILE]` | FFmpeg demux and seek |
| `./scripts/dev-desktop.sh wscheck` | Relay diagnostic build |
| `./scripts/dev-desktop.sh resolvecheck [descriptor.json]` | Read-only Plex media matching |
| `./scripts/deploy-tv.sh matrix` | Native codec fixtures |
| `./scripts/deploy-tv.sh native-suite` | Audio fallback and native playback diagnostics |

Demux tests require `libavformat-dev libavcodec-dev libswresample-dev libavutil-dev ffmpeg`. Live TV diagnostics may launch playback; use the default deploy command for standby-safe installation.

### Desktop Unicode coverage

With `fontconfig`, `fonts-noto-core` and `fonts-noto-cjk` installed:

```sh
cmake --build build/desktop --target webzy_fontcheck webzy_unicode_rendercheck
build/desktop/webzy_fontcheck
build/desktop/webzy_unicode_rendercheck
```

## Standby-safe installation diagnostics

The default `./scripts/deploy-tv.sh` command checks the installed version, dependencies and FFmpeg audio decoding/routing without opening the graphical app. Repeat with `./scripts/deploy-tv.sh test` or `install-tests`. The TV must be reachable over SSH.

## Hardware acceptance

Before publishing, check actual video and audio on supported devices, remote and pointer navigation, sign-in and profile changes, seeking, track changes, episode switching, progress, Live TV tuning and cleanup, remote Plex stop, and Watch Together with compatible clients. Include long playback sessions and verify that leaving playback releases resources.

Check initial Profile management with Plex only, Emby only and both providers; hiding/restoring profiles, administrator transfer, restart during setup, separate Live TV and VOD quality defaults, regular profile restrictions, preference isolation, startup profile selection and offline startup with the picker disabled. For mixed and Emby-only profiles, verify playback, progress, track changes and session cleanup on the selected server.

Check App information and reset on a disposable installation, including cancellation, administrator access, cache removal and a fresh sign-in after restart.

Headless and fake-firmware tests do not verify on-screen rendering, audible output or physical-device compatibility.

## Update acceptance checklist

Use disposable installations and controlled release assets. Check automatic and manual updates, cancellation, checksum rejection, permission failures, successful installation and relaunch, and preservation of settings. A failed installation must not be reported as a successful update.
