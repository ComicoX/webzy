# LG webOS installation and root requirements

Webzy's standalone native application and optional system-wide Webzy Launcher are separate components. Rooted-TV installation is the established Webzy path. Stock Developer Mode is a plausible installation path for the same standalone IPK, but Webzy has not yet been accepted on a non-rooted TV. Do not equate successful package installation with successful hardware playback.

## Install on an unrooted television (compatibility trial)

1. On a stock LG TV, follow [LG's Developer Mode instructions](https://webostv.developer.lge.com/develop/getting-started/developer-mode-app): create/sign in to an LG developer account, install the Developer Mode app from LG Apps, enable Developer Mode and reboot. Open the app again and enable Key Server.
2. Install [webOS Dev Manager](https://github.com/webosbrew/dev-manager-desktop/releases/latest) on a computer on the same local network. Add the TV using Developer Mode authentication and its displayed passphrase (default user `prisoner`, port `9922`).
3. Download the standalone ARMv7 Webzy IPK from [Webzy Releases](https://github.com/ComicoX/webzy/releases), verify the release checksum and install the local IPK using Dev Manager. Do not install the optional launcher package or root helper.
4. Open Webzy from the LG app launcher, sign in to Plex or Emby, and try playback. If an update cannot install itself, update the standalone IPK through Dev Manager.
5. Keep Developer Mode enabled and renew its session before expiry. LG may uninstall sideloaded apps when Developer Mode is disabled. Never install LG's Developer Mode app over an existing rooted/Homebrew setup; follow the appropriate rooted installation route instead.

Alternatively, after configuring an authorized device using LG's CLI, use `ares-install --device <device-name> <downloaded-ipk>` and `ares-launch --device <device-name> io.github.comicox.webzy`. See [LG CLI guide](https://webostv.developer.lge.com/develop/tools/webos-tv-cli-dev-guide). Offline source packaging (`./scripts/deploy-tv.sh package`) does not need SSH or root on a TV.

## Source audit: where root actually matters

| Component | Source evidence | Conclusion |
| --- | --- | --- |
| Standalone manifest and IPK | [`pkg/appinfo.json.in`](../pkg/appinfo.json.in), [`tools/mkipk.py`](../tools/mkipk.py) | A regular `type: native` app with `main: webzy`. No elevation declaration, set-ID executable, privileged service or install-time shell script. Tar owner `root` is archive metadata, not a request for the app to run as root. `supportGIP` alone does not establish entitlement to system-wide input routing. |
| Native startup and storage | [`src/platform/desktop_main.cpp`](../src/platform/desktop_main.cpp), [`src/util/log.cpp`](../src/util/log.cpp) | The current ID uses `/media/developer/temp/io.github.comicox.webzy-config`. Startup creates or validates its own directory, restoring mode 0700 on the existing app-owned directory if firmware reset its mode (including 0777); settings and accounts stay in place. The repair uses an owner-checked, no-follow directory descriptor and rechecks the resulting permissions before reading settings. Old-ID directories are not inspected or imported. Logs default to `/tmp/io.github.comicox.webzy/webzy.log`. A stock jail must permit creation or repair of its own private directory. Wrong ownership, symlinks, non-directories and genuinely denied mode changes remain errors; the log identifies the OS error. Do not weaken permissions or modify the jail. |
| Video and sound | [`src/platform/webos/starfish_abi.h`](../src/platform/webos/starfish_abi.h), [`src/platform/webos/starfish_engine.cpp`](../src/platform/webos/starfish_engine.cpp), [`CMakeLists.txt`](../CMakeLists.txt) | Uses in-process firmware `libplayerAPIs`, SDL exported video windows and packaged libraries. No root checks or privilege escalation; relies on available firmware symbols, media services and sandbox permissions. Root-free video is plausible, not established for Webzy. |
| HDR and Dolby formats | [`src/platform/webos/media_capabilities.h`](../src/platform/webos/media_capabilities.h) | Read-only Luna configuration query. Missing/denied/timeout responses become unknown; affirmative capabilities gate specific playback declarations. Stock Developer Mode may deny a query even when the hardware supports the format. |
| Server features | `src/plex`, `src/emby`, `src/net`, `src/owp` | Ordinary network and local app-storage operations; no explicit root requirement identified for browsing, VOD, Plex DVR, network tests or Watch Together. LAN discovery also depends on network permissions. |
| TV standby | [`src/platform/webos/tv_power.h`](../src/platform/webos/tv_power.h) | Optional TV power-off requests the firmware Luna service. Denied requests fail normally. Ordinary sleep-timer playback stop does not require this service. |
| Self-update | [`src/platform/webos/update_install.cpp`](../src/platform/webos/update_install.cpp) | Downloads and verifies the IPK, then uses a detached unprivileged installer helper and application-manager calls. Stock jail permissions or installer access may prevent install/relaunch (including access to the private staged IPK). Manual Dev Manager update is the fallback. No elevation attempt. |
| Rooted development tools | [`scripts/deploy-tv.sh`](../scripts/deploy-tv.sh), [`scripts/common.sh`](../scripts/common.sh) | Existing SSH install, headless-device diagnostics, log retrieval and related tools use root SSH. The offline package command does not. Use Dev Manager or LG CLI on stock TVs. |
| Optional system integration | [`scripts/webos-bar.sh`](../scripts/webos-bar.sh), [`scripts/webos-input.sh`](../scripts/webos-input.sh), [`docs/webzy-launcher.md`](webzy-launcher.md) | Root is required for the existing system-wide Home routing, persistent startup hooks, root-private manager and virtual input/Live TV replacement. The standalone app works independently of these features. |

## Minimal non-root acceptance

A real stock TV is needed to verify the remaining permissions. The useful first check is a fresh IPK install, launch, sign-in, ordinary Direct Play and resume after restarting Webzy. Next check a supported HEVC Dolby Vision/E-AC3 Atmos file and AV1/Opus file, a Plex HLS transcode, and remote input. If applicable, check Plex DVR, LAN discovery, the optional TV standby action and in-app updating. Report TV model, firmware, app version and installation route; keep developer details in logs and report only sanitized excerpts. No broad automated matrix is needed for this documentation change.

## External context

- [webOS Homebrew native development](https://www.webosbrew.org/develop/guides/native/) and [jailer description](https://www.webosbrew.org/develop/guides/vocabulary/) explain how native apps can run inside the regular non-root sandbox, with writable developer storage and access to the allowed system libraries and media devices.
- [Kodi's webOS installation guide](https://kodi.wiki/view/HOW-TO:Install_Kodi_for_webOS) and [PlxNative/Płyń installation guide](https://plyn.tv/install/) demonstrate Developer Mode distribution of native media clients. These are precedent, not a test result for Webzy.
- [webOS Homebrew root guidance](https://www.webosbrew.org/develop/guides/with-root/) describes the extra access needed for system-wide modifications and boot-time services.

Until stock-TV acceptance is recorded, describe rooted TV support as established and Developer Mode as a candidate. Do not tell users to root a TV just to try ordinary Webzy playback, and do not claim that all features work without root. Keep the optional launcher clearly separated.
