# Building and deployment

## Installing a published Linux binary

Download the Linux executable and SHA256SUMS file from the same [release](https://github.com/ComicoX/webzy/releases). In the download directory:

```sh
VERSION=1.0.8 # replace with the downloaded version
grep -F "  webzy-linux-x86_64" "webzy-${VERSION}-SHA256SUMS.txt" | sha256sum -c - &&
  install -D -m 755 "webzy-linux-x86_64" "$HOME/.local/bin/webzy" &&
  "$HOME/.local/bin/webzy"
```

Release binaries use Ubuntu 24.04 system libraries. Use `ldd webzy-linux-x86_64` to check the installed runtime dependencies. The release CI retains its dependency report in the Linux job artifact. Do not run Webzy as root. The executable can [update itself](releases.md#linux) if its location and permissions allow it.

## Compiler warning policy

All first-party C++ targets use `-Wall -Wextra -Wpedantic -Werror` with GCC or Clang, in Debug and Release, for local builds and CI (including the webOS cross-build). Fix the underlying diagnostic rather than disabling warnings. Separately built third-party dependencies retain their upstream compiler settings. Missing optional graphical dependencies may still produce a CMake configuration message during headless conformance; this is not a compiler warning.

The ARM GCC toolchain may emit informational GCC 7.1 parameter-passing ABI notes from standard library templates. On the pinned GCC 12.2.0 ARM webOS target only, internal webzy_core compilation uses `-Wno-psabi`; native platform targets and the dynamic libass bridge retain ABI diagnostics. The internal fixture packet sort and text-cache eviction are compiled in `src/platform/internal_containers.cpp` as part of that core. SDL texture destruction and Starfish calls remain in their original audited platform files; no new warning suppression is applied. This suppresses the entire psABI category in that core, not just GCC 7.1 notes. Run `WEBZY_ARM_ABI_AUDIT=ON ./scripts/build-webos.sh` to restore it throughout first-party code. Other targets and compiler versions retain the full diagnostics. SDK identity changes invalidate application objects and private dependency caches. Firmware ABI compatibility still requires device acceptance; the Starfish string-return boundary is not proved by matching compiler versions. Do not suppress `-Wrestrict` or other compiler warnings to work around optimized string-concatenation diagnostics.

The webOS link uses `cmake/webos-exports.map.in` to expose only the Starfish callback gate and keep the static compiler runtime and other app definitions local. `scripts/build-webos.sh` audits the actual stripped ELF via `tools/check-webos-exports.py` before staging; unexpected defined dynamic symbols fail the build (imported libc copy relocations are not application definitions). Keep this gate for both official and local builds.

## Linux source build

Install CMake 3.20+, a C++20 compiler and the dependencies in the [README](../README.md). SDL2, SDL2_ttf, SDL2_image, libcurl, OpenSSL and libmpv are required for the graphical app.

```sh
./scripts/dev-desktop.sh
```

This builds, tests and launches Webzy. See the command table below for other modes.

## Windows source build (experimental)

Navigation logging resolves screen pointers before polymorphic RTTI inspection to keep Clang diagnostics enabled. Shared Emby timestamp parsing uses standard C++20 calendar arithmetic (no POSIX `strptime` dependency). Clang and GCC retain identical strict warning flags.

Windows 10/11 x86-64 shares the SDL2/libmpv desktop implementation. Both native and cross builds use the UCRT64 Windows ABI and the shared strict GCC/Clang warning policy. Do not mix MINGW64/MSVCRT, MSYS/Cygwin, Linux or webOS libraries with UCRT64. Native and cross build trees are separate. The Windows target requires libmpv, SDL2, SDL2_ttf, SDL2_image, curl and OpenSSL; missing target dependencies fail configuration rather than silently omitting the application.

Windows builds embed the original Webzy mark as a multi-resolution PE icon and native VERSIONINFO metadata in both `webzy.exe` and `webzy-updater.exe`. The file and product version follow the resolved CMake project version (`VERSION` or the explicit release tag); Windows numeric version fields use a zero fourth component. Explorer displays Webzy as the product and `ComicoX (Raileanu Cosmin)` as the copyright. The shared `pkg/webzy.ico` is reproducibly generated alongside the existing PNG artwork by `python3 tools/make_icons.py pkg`; normal builds use the checked-in icon. Both native GNU windres (installed with the UCRT64 GCC/binutils toolchain) and Linux-native LLVM windres (including version-suffixed binaries) compile these resources. Close the running portable app before rebuilding, since Windows can lock executables.

### Native Windows build

Install [MSYS2](https://www.msys2.org/). Open the **UCRT64** shell and perform a full `pacman -Syu` update (restart the shell and repeat if instructed by MSYS2). From the Webzy source root:

```sh
./scripts/dev-windows.sh deps
./scripts/dev-windows.sh         # build, shared tests, run
./scripts/dev-windows.sh build   # build only
./scripts/dev-windows.sh test    # build and shared tests
./scripts/dev-windows.sh run     # build and launch
```

Or from PowerShell (default MSYS2 location `C:\msys64`, override with `-Msys2`):

```powershell
.\scripts\dev-windows.ps1 -Mode deps
.\scripts\dev-windows.ps1 -Mode all
```

The native build script selects the actual UCRT64 installation using `cygpath -am` and validates SDK headers and DLL import libraries directly, without depending on pkg-config path rewriting. The local development executable and required DLLs are staged under `build/windows-native/portable/`. Launch `webzy.exe` there; keep the adjacent DLLs and `ca-bundle.crt`. Settings and logs reside under `%LOCALAPPDATA%\Webzy` (normally a private per-user directory). `WEBZY_JOBS` controls parallelism and `WEBZY_BUILD_TYPE=Release` selects an optimized build.

### Linux cross-compilation and Wine

Use a Linux-native Clang/LLD with a separately installed UCRT64 target SDK from [quasi-msys2](https://github.com/HolyBlackCat/quasi-msys2). This uses the MSYS2 target packages and GCC C++ runtime, not a Linux libmpv or Windows compiler executed through Wine. Install host prerequisites on Ubuntu/Pop!_OS (use a current LLVM release supported by quasi-msys2):

```sh
sudo apt install git make wget tar zstd gawk gpg gpgv clang lld llvm cmake ninja-build pkg-config python3 fonts-dejavu-core
# Wine is optional for building, required only to run the Windows app.
sudo apt install wine
# Obtain and review the external cross-SDK tools; keep a known SDK revision.
git clone https://github.com/HolyBlackCat/quasi-msys2 "$HOME/quasi-msys2"
```

The default SDK location is `$HOME/quasi-msys2`. Set `WEBZY_WINDOWS_SDK` to another checkout if needed. Keep this SDK in UCRT64 mode (its default); do not change another toolchain's CRT. From the Webzy source root:

```sh
./scripts/build-windows-cross.sh deps  # one-time target dependencies
./scripts/build-windows-cross.sh       # compile and stage Windows .exe and DLLs
wine build/windows-cross/portable/webzy.exe
# or build and launch:
./scripts/build-windows-cross.sh run
```

The cross script resolves native Linux Python, CMake and Ninja before SDK activation and uses the original host PATH for LLVM tools (including versioned executables). Both dependency validation and DLL staging use the same Linux Python interpreter; Wine is not used for these tasks. The Linux cross-build uses explicit UCRT64 SDK headers and DLL import libraries through `WEBZY_WINDOWS_CROSS_PREFIX` and `cmake/windows-cross-deps.cmake`, bypassing pkg-config entirely for this target. It validates that the required files exist inside the SDK, rejects symlinks escaping that prefix, and never falls back to host libraries or static archives. Native Windows now uses the same direct SDK module via `WEBZY_WINDOWS_NATIVE_PREFIX`; `cygpath -am` translates the MSYS2 prefix to an absolute Windows path before CMake and staging. Linux and webOS retain their existing pkg-config discovery. No `/ucrt64` symlink or SDK modification is needed. The script uses SDK-local compiler wrappers, not sudo or system-wide binfmt registration. Target package downloads are handled by the external SDK package manager. Native Windows and Linux cross build outputs are not interchangeable build caches. A standalone executable needs its DLLs and CA bundle next to it; the stage tool follows PE imports from the selected target SDK, includes dynamically loaded libass and image codecs, refuses missing non-system imports and excludes operating-system DLLs, including GDI+ (`gdiplus.dll`) imported by gdk-pixbuf. A locally installed DejaVu Sans font can be staged for Wine, or set `WEBZY_WINDOWS_FONT` to a local font file before building. `WEBZY_FONT` can override the runtime face. Windows uses installed system fonts and a bounded list of fallback faces; full Unicode coverage depends on installed fonts.

The staging parser distinguishes actual PE import entries (`DLL Name:`) from LLVM objdump export-table module names (`DLL name:`). A DLL can have an internal export name different from its installed filename (for example `libdovi.dll` and `dovi.dll`); the export name alone does not require another DLL. Genuine missing non-system imports remain fatal.

Windows development uses the coherent OpenSSL and curl versions supplied by UCRT64; do not independently downgrade or replace SDK DLLs. Webzy's TLS source supports OpenSSL 3.x and 4.x. OpenSSL 3.5 LTS is the preferred baseline for future controlled release builds across platforms, using maintained security patch versions and a matching dependent-library closure. This is not yet a Windows release pin: a controlled Windows dependency build or verified coherent package snapshot is needed before adopting it. Existing webOS pins and Linux distribution dependency selection remain unchanged.

The normal cross-build always stages the portable bundle after its incremental C++ build; there is no separate `stage` command. Windows supplies AVICap (`avicap32.dll`, imported by FFmpeg avdevice) and [XmlLite](https://learn.microsoft.com/en-us/previous-versions/windows/desktop/ee388577%28v%3Dvs.85%29) (`xmllite.dll`, imported by libarchive); neither is redistributed. The stage tool scans every reachable available SDK DLL and reports all unresolved imports and their importing modules together before refusing to publish a bundle. Unrecognized DLLs are never automatically treated as system libraries.

The stage tool validates candidate TLS CA bundles by loading them into an isolated Python/OpenSSL certificate store and requiring at least one CA certificate. MSYS2 packages may contain empty placeholders until `update-ca-trust` runs. For native Windows development, when all SDK PEM candidates are unusable, staging automatically runs the SDK-local `p11-kit.exe extract --format=pem-bundle --filter=ca-anchors --purpose server-auth` (the same extraction used by MSYS2 `update-ca-trust`) into a private temporary build directory. It validates the result and does not change installed SDK files. This is native-only: the Linux cross-build never invokes this Windows tool. If extraction fails, the diagnostic includes its error; try `/ucrt64/bin/update-ca-trust` in the UCRT64 shell or explicitly select a maintained PEM bundle. The normal Linux cross-build automatically tries the maintained host CA bundle (on Pop!_OS/Ubuntu/Debian, `/etc/ssl/certs/ca-certificates.crt`) if no SDK candidate is usable. `WEBZY_WINDOWS_CA_BUNDLE` remains an explicit, validated override. A development host trust store may contain private or corporate CAs; do not redistribute these development bundles. Release-candidate staging disables automatic host fallback and requires an explicitly audited public CA PEM file. No TLS verification is disabled. A missing/invalid CA remains fatal; bundles containing private-key PEM blocks are rejected. The adjacent file is named `ca-bundle.crt`. The test-only certificate in `tests/fixtures/windows-staging-test-ca.pem` must never be used for application trust.

MSYS2 may provide `SDL2.dll` via [sdl2-compat](https://github.com/libsdl-org/sdl2-compat), which loads `SDL3.dll` dynamically during DLL process attach. The stage tool detects the upstream Windows SDL3 loader filename in the selected SDL2 binary, adds SDL3 as a required dependency when present, and scans its imports recursively. Classic SDL2 does not need SDL3. A missing required SDL3 remains a fatal staging error, not an optional or system dependency. No SDK package replacement or application SDL3 API migration is needed. If Wine reports `SDL2.dll failed to initialize` / `c0000142`, check the staged SDL3 DLL and use the loader trace below; this error is not proof of missing SDL3 on every installation.

```bash
# From the Webzy source root, after successful staging:
env -u WINEPATH SDL2COMPAT_DEBUG_LOGGING=1 WINEDEBUG=+loaddll,+debugstr wine build/windows-cross/portable/webzy.exe > wine-webzy.log 2>&1
```

For Wine, an isolated prefix is useful: `WINEPREFIX="$HOME/.wine-webzy" wine build/windows-cross/portable/webzy.exe`. Software decoding can be selected in Settings → Playback when Wine's hardware decoding is unreliable. Do not treat Wine as proof of native Windows GPU, sound, LAN firewall or font behavior.

Local development staging includes `webzy-updater.exe` and a portable-bundle marker. The helper is independently linked and must have no third-party DLL imports. Keep Webzy in a dedicated writable folder, separate from user data and unrelated files; do not run it elevated. Settings → App information uses the shared update UI when launched from the complete bundle. Windows checks do not offer a release unless the required Windows ZIP and versioned manifest are both present. The native Windows updater requires libarchive (already used transitively by many multimedia SDKs); if CMake reports missing headers/import libraries, run the Windows build script with `deps` once. See [releases](releases.md) for controlled candidate packaging and rollback details. Public redistribution remains gated on actual native acceptance and corresponding-source/license review.

## LG webOS (ARMv7)

The existing automated deployment workflow needs a compatible rooted TV with SSH access and a Linux build host. The scripts do not root the TV. Offline IPK packaging requires no TV or root access. For stock TVs, see [Developer Mode installation and root requirements](webos-installation.md); native Webzy compatibility there still needs device acceptance. Use the same ARMv7 IPK on compatible 32-bit userspace TVs, including models with 64-bit kernels. Native playback selects supported firmware symbols at runtime; compatibility outside the confirmed webOS 25/26 playback baselines requires device acceptance.

```sh
./scripts/setup-ndk.sh
TV=192.168.1.100 ./scripts/deploy-tv.sh
```

Replace the address with your TV's LAN IP. You can also save it in `~/.config/webzy/tv-host`. Verify the TV's SSH fingerprint before connecting. The SDK runs natively on ARM64 hosts and through QEMU on x86-64.

The default deploy command builds, installs and runs headless checks without launching the app. Launch with `./scripts/deploy-tv.sh run`.

For the optional Webzy Launcher, use `TV=<tv-ip> ./scripts/deploy-tv.sh launcher` with Glasshouse Bar selected. This builds and installs native Webzy, installs the overlay and private helper, automatically enables the persistent Home service and installs the launcher manager. Fresh installs are bar-only; enable Live TV replacement separately in Settings; enabling checks Plex DVR setup and displays an error if unavailable. `launcher-bootstrap` installs only the trusted manager, allowing release-managed installation in Settings without enabling the launcher. `launcher-install` updates/enables the extension without a native rebuild; `launcher-disable`, `launcher-enable`, `launcher-live-disable` (replacement only), `launcher-service-status`, `launcher-artwork-status` and `launcher-remove` manage or diagnose it. TV Node and the Homebrew startup-hook facility are required for persistent routing. Only the webOS host conformance command (`./scripts/deploy-tv.sh conformance`) requires Node.js for the launcher tooling fixtures. See [Webzy Launcher](webzy-launcher.md).

To build an IPK without connecting to a TV:

```sh
./scripts/deploy-tv.sh package
```

Output: `build/ipk/io.github.comicox.webzy_<version>_arm.ipk`. Native Starfish and FFmpeg are included in every TV build. The first build downloads pinned SDK and dependency sources; subsequent builds reuse compatible caches. Keep `build/` and the SDK to speed up rebuilds.

For a published release, verify `webzy-VERSION-webos-arm.ipk` against its SHA256SUMS file and use a trusted compatible IPK installer. A source ZIP is not an installable IPK.

## Common commands

| Command | `dev-desktop.sh` | `deploy-tv.sh` |
|---|---|---|
| `all` / no argument | Build, test, launch | Build, install, headless checks |
| `build` | Build app and tests | Cross-compile and stage |
| `test` | Build graphical app and run tests | Repeat installed headless checks |
| `install` | Build and install launcher | Build, install and verify |
| `run` | Build and launch | Launch installed app |
| `conformance` | Linux/shared regression suite | Separate webOS host regression suite (no TV connection) |

TV commands: `package`, `check` (dependencies), `logs` (application log), `uninstall`, `info`, `compatibility` (read-only firmware and playback milestones). See [testing](testing.md) for diagnostic modes.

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

Linux settings and logs are under `$XDG_CONFIG_HOME/webzy` (normally `~/.config/webzy`). TV configuration is normally under `/media/developer/temp/io.github.comicox.webzy-config`.

For SDK problems, run `./scripts/diag-ndk.sh`. A custom SDK may also require `perl`, `xz-utils` and git for dependency builds. `./scripts/build-tls-webos.sh` builds the private TLS libraries separately.

## Faster webOS builds

Keep the SDK, downloaded sources and `build/` directory. CI uses ARM64 runners; local x86-64 builds use QEMU. Use `WEBZY_JOBS` to reduce memory use on smaller machines.

## Linux CI dependency downloads

CI and release Linux jobs use `scripts/ci-linux-deps.sh` on Ubuntu 24.04 runners. All explicit build and diagnostic dependencies are retained, but APT recommendations are omitted. Downloads have bounded retries, network and wall-clock timeouts; a failed fetch switches the Ubuntu Azure mirror to the standard Ubuntu archive and retries once before failing the step. Installation uses the downloaded packages and retains normal APT signature verification. The dependency step has a 12-minute limit. Local builds and webOS packaging are unchanged.
