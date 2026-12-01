# Building and deployment

## Installing a published Linux binary

Download `webzy-VERSION-linux-x86_64` and `webzy-VERSION-SHA256SUMS.txt` from the same stable [release](https://github.com/ComicoX/webzy/releases). In the download directory, verify the executable and install it without root privileges:

```sh
VERSION=1.0.2 # substitute the downloaded release version
grep -F "  webzy-${VERSION}-linux-x86_64" "webzy-${VERSION}-SHA256SUMS.txt" | sha256sum -c - &&
  install -D -m 755 "webzy-${VERSION}-linux-x86_64" "$HOME/.local/bin/webzy" &&
  "$HOME/.local/bin/webzy"
```

Proceed only if checksum verification succeeds. Install the required runtime libraries for the Ubuntu 24.04 build; the release asset `webzy-VERSION-linux-runtime-dependencies.txt` lists its resolved shared libraries. The running executable can self-update regardless of its filename or location when ownership and directory permissions allow safe replacement. Do not run it as root. See [update eligibility](releases.md#linux). The source-build launcher script is optional and requires a built checkout.

## Linux source build

Install the dependencies listed in the [README](../README.md). CMake 3.20+ and a C++20 compiler are required. The SDL2 UI uses SDL2_ttf and SDL2_image; libcurl and OpenSSL provide networking and libmpv provides playback. The graphical desktop application requires libmpv; headless conformance remains available without it.

```sh
./scripts/dev-desktop.sh              # all: build, test, launch
./scripts/dev-desktop.sh run          # build and launch
./scripts/dev-desktop.sh test         # build graphical app and run tests
./scripts/dev-desktop.sh conformance  # headless tests
```

Set `WEBZY_JOBS` to limit parallel builds (default: all available CPUs). When `ccache` is installed, application compilation uses it automatically; set `WEBZY_CCACHE=0` to disable it. `WEBZY_FULLSCREEN=1` or `0` overrides the saved display preference for the initial window. `WEBZY_FONT` selects a font file. Configuration and logs are stored under `$XDG_CONFIG_HOME/webzy` (default `~/.config/webzy`). `WEBZY_LOG_LEVEL=debug` enables additional logging.

## LG webOS 25 (ARMv7)

A compatible rooted TV with SSH access is required for this deployment script. It does not root a television. Install the pinned webosbrew SDK with `./scripts/setup-ndk.sh` on Linux. The SDK is an AArch64 host toolchain; ARM64 Linux hosts run it natively and x86-64 developers use QEMU user emulation. The script downloads a checksum-verified SDK into `~/.cache/webzy/sdk` (or `WEBOS_SDK_DOWNLOAD_DIR`), installs host-appropriate prerequisites and relocates it. Set `WEBOS_SDK` to use an existing SDK.

The native build automatically downloads and checksum-verifies OpenSSL 3.5.9 and libcurl 8.23.0, and cross-compiles them into `build/tls-webos/install`. The SDK and firmware are not modified. Subsequent builds reuse the private TLS libraries when the build key matches. Install `perl` and `xz-utils` if using a pre-existing SDK. To build the TLS dependencies alone, run `./scripts/build-tls-webos.sh`. The package staging step rejects legacy OpenSSL 1.x SONAMEs. The current ARM build and actual TV HTTPS/WSS must be validated before public distribution.

Set `TV` to your device's LAN address, or store the address in `~/.config/webzy/tv-host`. SSH authentication is handled by your existing SSH configuration. The deploy script accepts new host keys on first contact and rejects changed keys; verify the TV fingerprint independently before connecting.

```sh
./scripts/deploy-tv.sh                # all: build, install, headless tests; no launch
./scripts/deploy-tv.sh test           # repeat installed headless tests
./scripts/deploy-tv.sh logs           # retrieve application log
./scripts/deploy-tv.sh check          # inspect runtime dependencies
./scripts/deploy-tv.sh run            # launch already installed build
```

For packaging without connecting to a television:

```sh
./scripts/deploy-tv.sh package
```

Output: `build/ipk/dev.webzy.app_<version>_arm.ipk`. Every TV build includes the pinned FFmpeg demuxer and audio decoder and native Starfish backend. Native builds also compile the private libass font stack for styled ASS/SSA subtitles. Set `WEBZY_ASS=0` to skip it (ASS falls back to plain text). First build downloads checksum-pinned dependency archives and requires git. Only target SDK libraries are staged, never host libraries or copies of firmware graphics libraries. The package includes a local DejaVu font and public CA trust bundle; custom paths can be supplied using `WEBZY_TV_FONT`, `WEBZY_TV_FONT_LICENSE` and `WEBZY_TV_CA_BUNDLE`.

`./scripts/diag-ndk.sh` diagnoses toolchain issues. `./scripts/deploy-tv.sh native-suite` runs hardware audio fallback diagnostics before launching. See [testing](testing.md) for more diagnostics. For a published release, install `webzy-VERSION-webos-arm.ipk` through a trusted compatible TV installer after verifying its SHA-256 against `webzy-VERSION-SHA256SUMS.txt`. A source ZIP is not an IPK. Never publish a locally built package without completing the [release compliance checklist](dependency-licensing.md#release-checklist).

## Common commands

Omitting the argument is equivalent to `all`.

| Command | `dev-desktop.sh` | `deploy-tv.sh` |
|---|---|---|
| `all` / none | Build, test, launch | Build, install, headless tests (no launch) |
| `build` | Build app and tests | Cross-compile and stage |
| `test` | Build graphical app and run CTest | Repeat installed headless checks over SSH |
| `install` | Build and install launcher | Build, install and verify, including headless checks |
| `run` | Build and launch | Launch installed app |
| `conformance` | Host headless conformance | Same host headless conformance |

TV-only commands: `info`, `package`, `deploy` (install alias), `install-tests` (test alias), `check`, `logs`, `starfish`, `feed`, `av`, `demux`, `matrix`, `pcm-matrix`, `native`, `m7`, `native-suite`, `uninstall`. Live diagnostics and `native` may launch playback; use the default command for standby-safe installs. Desktop-only commands: `core`, `wscheck`, `resolvecheck`, `demuxcheck`, `rangecheck`, `hlscheck`.

Native playback is unconditional in the TV application. The headless executable verifies its compiled version and exercises the bundled FFmpeg demux and audio decoder; no runtime marker is needed.

TV release builds automatically clean application objects when the package version changes (SDK and FFmpeg dependency caches are retained). The cross-build rejects an executable without the expected compiled version marker before packaging; the on-device headless version check remains mandatory.

### Faster webOS builds

Keep the `build/` directory and the SDK between builds. TLS and FFmpeg prefixes are reused only when their pinned sources, recipes and SDK identity match; the private libass stack has its own dependency key. The SDK and source archives are checksum-verified when fetched/restored. Optional `ccache` accelerates repeated application compilation, including clean rebuilds, without caching final binaries. The build prints elapsed times for TLS, FFmpeg, libass and the application.

Both GitHub webOS package-validation and tagged-release jobs use `ubuntu-24.04-arm`, so the AArch64 SDK runs without QEMU. The ARMv7 target and existing codec, package and release checks are unchanged. GitHub caches the pinned SDK download, dependency prefixes/source archives and bounded application compiler results separately. The first run after changing the build recipes or SDK can still be slow; subsequent runs can reuse compatible caches. Keep `WEBZY_JOBS` available as an override on memory-constrained PCs. Actual build speed depends on runner and cache availability.

Local builds report a Git-derived build ID (or `-local` for extracted archives) in Settings and `webzy --version`. Local builds can update directly when filesystem permissions allow; `./scripts/dev-desktop.sh install` optionally installs a launcher. See [local build identity](releases.md#local-build-identity).
