# Building and deployment

## Installing a published Linux binary

Download the Linux executable and SHA256SUMS file from the same [release](https://github.com/ComicoX/webzy/releases). In the download directory:

```sh
VERSION=1.0.5 # replace with the downloaded version
grep -F "  webzy-${VERSION}-linux-x86_64" "webzy-${VERSION}-SHA256SUMS.txt" | sha256sum -c - &&
  install -D -m 755 "webzy-${VERSION}-linux-x86_64" "$HOME/.local/bin/webzy" &&
  "$HOME/.local/bin/webzy"
```

Release binaries use Ubuntu 24.04 system libraries. See the release's `webzy-VERSION-linux-runtime-dependencies.txt` for dependencies. Do not run Webzy as root. The executable can [update itself](releases.md#linux) if its location and permissions allow it.

## Linux source build

Install CMake 3.20+, a C++20 compiler and the dependencies in the [README](../README.md). SDL2, SDL2_ttf, SDL2_image, libcurl, OpenSSL and libmpv are required for the graphical app.

```sh
./scripts/dev-desktop.sh
```

This builds, tests and launches Webzy. See the command table below for other modes.

## LG webOS 25 (ARMv7)

You need a compatible rooted TV with SSH access and a Linux build host. The scripts do not root the TV.

```sh
./scripts/setup-ndk.sh
TV=192.168.1.100 ./scripts/deploy-tv.sh
```

Replace the address with your TV's LAN IP. You can also save it in `~/.config/webzy/tv-host`. Verify the TV's SSH fingerprint before connecting. The SDK runs natively on ARM64 hosts and through QEMU on x86-64.

The default deploy command builds, installs and runs headless checks without launching the app. Launch with `./scripts/deploy-tv.sh run`.

To build an IPK without connecting to a TV:

```sh
./scripts/deploy-tv.sh package
```

Output: `build/ipk/dev.webzy.app_<version>_arm.ipk`. Native Starfish and FFmpeg are included in every TV build. The first build downloads pinned SDK and dependency sources; subsequent builds reuse compatible caches. Keep `build/` and the SDK to speed up rebuilds.

For a published release, verify `webzy-VERSION-webos-arm.ipk` against its SHA256SUMS file and use a trusted compatible IPK installer. A source ZIP is not an installable IPK.

## Common commands

| Command | `dev-desktop.sh` | `deploy-tv.sh` |
|---|---|---|
| `all` / no argument | Build, test, launch | Build, install, headless checks |
| `build` | Build app and tests | Cross-compile and stage |
| `test` | Build graphical app and run tests | Repeat installed headless checks |
| `install` | Build and install launcher | Build, install and verify |
| `run` | Build and launch | Launch installed app |
| `conformance` | Host regression suite | Same host regression suite |

TV commands: `package`, `check` (dependencies), `logs` (application log), `uninstall`, `info`. See [testing](testing.md) for diagnostic modes.

## Build options

| Variable | Use |
|---|---|
| `WEBZY_JOBS` | Limit parallel compilation (defaults to available CPUs) |
| `WEBZY_CCACHE=0` | Disable automatic ccache use |
| `WEBZY_FULLSCREEN=1` or `0` | Override the initial desktop display mode |
| `WEBZY_FONT` | Desktop font file |
| `WEBZY_LOG_LEVEL=debug` | Enable debug logging |
| `WEBZY_PARTY_RELAY` | Build-time Watch Together relay; see [setup](watch-together.md) |
| `WEBOS_SDK` | Use an existing webOS SDK |
| `WEBOS_SDK_DOWNLOAD_DIR` | Override the default SDK cache (`~/.cache/webzy/sdk`) |
| `WEBZY_ASS=0` | Build without native libass; plain-text ASS fallback |
| `WEBZY_TV_FONT`, `WEBZY_TV_FONT_LICENSE`, `WEBZY_TV_CA_BUNDLE` | Override packaged font, license or CA bundle |

Linux settings and logs are under `$XDG_CONFIG_HOME/webzy` (normally `~/.config/webzy`). TV configuration is normally under `/media/developer/temp/dev.webzy.app-config`.

For SDK problems, run `./scripts/diag-ndk.sh`. A custom SDK may also require `perl`, `xz-utils` and git for dependency builds. `./scripts/build-tls-webos.sh` builds the private TLS libraries separately.

## Faster webOS builds

Keep the SDK, downloaded sources and `build/` directory. CI uses ARM64 runners; local x86-64 builds use QEMU. Use `WEBZY_JOBS` to reduce memory use on smaller machines.
