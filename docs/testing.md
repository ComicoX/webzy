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

Check App information on Linux and webOS, including manual update checks, startup update preference persistence, focus and pointer navigation, and reset confirmation on a disposable installation. Verify administrator access, cache removal and a fresh sign-in after reset; ensure desktop hardware decoding is in Playback and not Interface.

Headless and fake-firmware tests do not verify on-screen rendering, audible output or physical-device compatibility.

## Update acceptance checklist

Use disposable installations and controlled release assets. Check automatic and manual updates, cancellation, checksum rejection, permission failures, successful installation and relaunch, and preservation of settings. A failed installation must not be reported as a successful update.


## Windows development target

`./scripts/dev-windows.sh test` (MSYS2 UCRT64) builds the native application, runs the shared core and upstream room trace tests, and stages its local runtime. Local Linux conformance remains an aggregate suite, including Windows staging, release, SDK selection, resources and ZIP extraction regressions. Linux and sanitizer CI set `WEBZY_TEST_WINDOWS_TOOLING=OFF` to exclude Windows-specific tooling and bundle tests; shared core and fake Starfish coverage remain active. The existing native Windows CI and tagged Windows release jobs run `scripts/test-windows-tooling.sh` before the native build: UCRT64 Python runs staging, release, SDK and resource fixtures, and MSYS Python runs the POSIX shell-based release-material fixture. The native Windows build still runs its shared core, ZIP extraction and upstream room trace tests and checks the staged executable with SDK DLLs removed from PATH. The public test-only certificate is explicitly tracked by the repository; it must never be used for runtime TLS trust. POSIX SIGPIPE tests and Linux fake Starfish / Fontconfig-specific diagnostics are Linux-only; shared loopback UDP and storage replacement checks run on Windows too. Linux cross compilation is performed by `./scripts/build-windows-cross.sh`; run the staged application through Wine for initial UI and playback acceptance. Wine and native Windows behavior, including authentication, LAN discovery, TLS, multimedia playback, font coverage, Unicode filesystem paths and activation, require real-platform acceptance. Headless host conformance is not evidence that these work on Windows.

When the host OpenSSL development package is available, shared conformance also compiles the real relay transport and checks DNS/SNI and IPv4/IPv6 certificate identity configuration, including rejection of empty and embedded-NUL identities. These are local parameter checks, not a live TLS handshake or platform acceptance.


### Windows update acceptance

Host conformance covers release/manifest identity, Windows asset availability, explicit confirmation and normal quit, real libarchive ZIP extraction and rejection of unsafe members, and Python staging/release generation. Native Windows CI compiles the helper and invokes its self-test with SDK DLLs removed from PATH. These tests are not proof that directory moves and process-handle handoff work on the user's Windows or Wine installation. Test only with disposable copies of complete portable bundles, with per-user configuration outside them. Verify success (new stable build ID, first-frame acknowledgement and retained `old/`), corrupted/missing manifests and ZIPs (no install), a wrong-version executable (no replacement), locked directory/permission failures (old bundle preserved), and a valid new package that exits before rendering (rollback). Do not advertise production self-update until these real-platform tests pass.

Shared core conformance checks actual logger output for a maximum `size_t` with `%zu`, mixed argument types, `%td`, `%lld`, and redaction after formatting. On UCRT64 the logger uses the same format-checking dialect as the MinGW standard I/O headers; native Windows GCC CI compiles these calls with warnings-as-errors.

Windows resource regression coverage verifies the ICO directory, the original 256px artwork, metadata for the resolved current and future version, and rejection of version components outside the Windows 16-bit range. Native Windows `all`/`test` additionally inspect both staged executables using Windows resource/version APIs without running them: all icon sizes, file description, product name, both string and numeric versions, copyright and filenames. Explorer icon cache behavior still requires visual confirmation.
