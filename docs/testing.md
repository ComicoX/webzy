# Testing

## Regression suite

```sh
./scripts/dev-desktop.sh conformance
```

Runs Linux/shared core and app-flow tests, Open Watch Party protocol vectors and release-note validation. Windows and webOS tooling are excluded from ordinary Linux builds. The internal container cases check stable fixture ordering, empty inputs, median cache eviction with ties, and exact transfer of retired opaque texture handles. No graphical dependencies or TV are required.

For sanitizer builds, set `WEBZY_SANITIZER=address` (ASan/UBSan) or `WEBZY_SANITIZER=thread` (TSan).

## Optional diagnostics

| Command | Purpose |
|---|---|
| `./scripts/dev-desktop.sh rangecheck` | Local HTTP range requests |
| `./scripts/dev-desktop.sh hlscheck` | Local HLS requests |
| `./scripts/dev-desktop.sh demuxcheck [FILE]` | FFmpeg demux and seek |
| `./scripts/dev-desktop.sh wscheck` | Relay diagnostic build |
| `./scripts/dev-desktop.sh resolvecheck [descriptor.json]` | Read-only Plex media matching |
| `./scripts/deploy-tv.sh compatibility` | Read-only firmware, native-library and filtered playback milestone diagnostics |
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

## Virtual input acceptance

Run `./scripts/deploy-tv.sh conformance` on a Linux host with Python 3, Node.js, CMake, GCC, libcurl and OpenSSL development dependencies. It builds a separate `build/webos-host-tests` tree with shared and webOS-specific app-flow regressions, remote input decoding, fake Starfish modern/legacy ABI coverage, virtual input/launcher packaging, private helper and HTTP checks, and TLS staging. It never builds the desktop app or connects to a television. The existing webOS package-validation and release jobs run this command before the native ARM build. No test registers an actual input on CI. The existing webOS host input tests also cover private new-ID storage initialization, successful one-time legacy import, blocked old-directory access, unsafe symlinks and preserving existing new settings. Release layout checks use the real packager to reject exchanged or mislabeled IPKs.

On the rooted TV with Glasshouse Bar selected, install with `launcher` and confirm automatic persistent activation in bar-only mode on a fresh install. Verify no virtual input, no dedicated tile, and no return or retune while replacement is Off; without a DVR, verify the replacement control stays visible and confirmed enable reports a setup error without changing the mode. Verify failed DVR requests give a connection error, stale manager availability does not block a successful fresh check, and disabling is allowed regardless of DVR availability. With an authorized Plex DVR configured, explicitly enable Live TV replacement in Settings and recheck dedicated last-profile/channel startup, CH+/CH−, Guide, Back, full-app tile, all three overlay rows, artwork and Home over other apps. Confirm Home does not tune TV or interrupt the current app. Open another app from Live TV, check tuner cleanup where observable, close it (not just Home), and verify return to the last channel. Repeat with full Webzy, HDMI selection, standby/wake and reboot; deliberate input switches must not trigger return. For missing artwork use `launcher-artwork-status` and the visible error. Confirm `launcher-disable` restores Glasshouse Home routing and `launcher-remove` preserves the native app/data. Test Settings → App information → Webzy Launcher from a full app session: cancel install/disable, disable then re-enable, manager status and version, and repair against a published matching release. On a normal build, bootstrap only the manager and install from Settings; test a missing release, checksum rejection, and no automatic install when disabled. Test an approved native update with the extension enabled, check both installed versions and reboot; check that a disabled launcher stays disabled and that enabled bar-only updates stay bar-only. Disable replacement while keeping Home routing enabled and verify input removal, all rows and normal app switching. Re-enable and verify last-channel restoration. Confirm the manager restart preserves operation acknowledgment. The brief LG Home transition is an accepted limitation; do not assume that fixture success establishes firmware/installer behavior. See [Webzy Launcher](webzy-launcher.md).

The temporary launcher SSH diagnostics use GNU `timeout --foreground --preserve-status` so Ctrl+C retains SSH's interruption status rather than being reported as a deadline expiry on some coreutils versions. Manual terminal checks replace the removed pseudo-terminal interruption and deadline fixtures, which depended on host timeout implementations. The production deadlines remain 630 seconds for `launcher-run` and 1830 seconds for `launcher-home`, with a 10-second termination grace period. Noninteractive installer timeouts retain their existing handling.

## Hardware acceptance

If a crash occurs, run `TV=<tv-ip> ./scripts/deploy-tv.sh compatibility` immediately afterward; it collects selected firmware information, library names, filtered playback milestones from current/previous logs and available kernel crash messages without launching playback or altering settings. A symbol match is not proof of a callable firmware ABI or real decoder compatibility. Older TVs and the optional launcher require separate acceptance.

Before publishing, check actual video and audio on supported devices, remote and pointer navigation, sign-in and profile changes, seeking, track changes, episode switching, progress, Live TV tuning and cleanup, remote Plex stop, and Watch Together with compatible clients. Include long playback sessions and verify that leaving playback releases resources.

Check initial Profile management with Plex only, Emby only and both providers; hiding/restoring profiles, administrator transfer, restart during setup, separate Live TV and VOD quality defaults, regular profile restrictions, preference isolation, startup profile selection and offline startup with the picker disabled. For mixed and Emby-only profiles, verify playback, progress, track changes and session cleanup on the selected server.

Check App information on Linux and webOS, including manual update checks, startup update preference persistence, focus and pointer navigation, and reset confirmation on a disposable installation. Verify administrator access, cache removal and a fresh sign-in after reset; ensure desktop hardware decoding is in Playback and not Interface.

For server speed advice, run a test on each connected Plex and Emby server, compare the estimate against a known network bottleneck, and confirm cancellation with Back and correct focus on remote/pointer. Test missing media, range rejection and server denial; ensure no playback session is created. During playback, test a slow link or sustained stalls, check the suggested quality against the actual bitrate, and verify that the quality advice itself causes no automatic restart or settings change. Repeat during pause, seeking, Watch Together and at the lowest quality. Reconnect or switch profiles and confirm old measurements are not reused. Compare on physical webOS, Linux and Windows; bounded range tests do not establish maximum sustained streaming throughput. Select 4K presets up to 80 Mbps in Settings and player menus, verify persistence and correct requested caps in Plex/Emby (including separate Live TV quality), and check remote/pointer scrolling and Original playback. A server may return a lower resolution or bitrate.

Headless and fake-firmware tests do not verify on-screen rendering, audible output or physical-device compatibility.

## Update acceptance checklist

Use disposable installations and controlled release assets. Check automatic and manual updates, cancellation, checksum rejection, permission failures, successful installation and relaunch, and preservation of settings. A failed installation must not be reported as a successful update.


## Windows development target

`./scripts/dev-windows.sh test` (MSYS2 UCRT64) builds the native application, runs the shared core and upstream room trace tests, and stages its local runtime. Windows tooling and ZIP extraction regressions run only in the Windows-specific test paths. Linux and sanitizer CI do not run those tests or webOS-only checks. The existing native Windows CI and tagged Windows release jobs run `scripts/test-windows-tooling.sh` before the native build: UCRT64 Python runs staging, release, SDK and resource fixtures, and MSYS Python runs the POSIX shell-based release-material fixture. Both Windows jobs explicitly install the MSYS2 `diffutils` package for the byte-for-byte `cmp` check; a missing comparison tool or read error is fatal but is reported separately from a DLL mismatch. Both Windows jobs also explicitly install `gnupg` and `msys2-keyring`. For local UCRT64 tooling tests, install these with `pacman -S --needed diffutils gnupg msys2-keyring`. Windows release-material tests require GnuPG for real source-signature regression. The public test-only signing fixture and detached signature are used with a disposable trust database; tests reject untrusted signers and altered archives and never modify the system keyring. The native Windows build still runs its shared core, ZIP extraction and upstream room trace tests and checks the staged executable with SDK DLLs removed from PATH. The public test-only certificate is explicitly tracked by the repository; it must never be used for runtime TLS trust. POSIX SIGPIPE tests and Linux Fontconfig-specific diagnostics are host-specific; fake Starfish belongs to webOS host tests; shared loopback UDP and storage replacement checks run on Windows too. Linux cross compilation is performed by `./scripts/build-windows-cross.sh`; run the staged application through Wine for initial UI and playback acceptance. Wine and native Windows behavior, including authentication, LAN discovery, TLS, multimedia playback, font coverage, Unicode filesystem paths and activation, require real-platform acceptance. Headless host conformance is not evidence that these work on Windows.

When the host OpenSSL development package is available, shared conformance also compiles the real relay transport and checks DNS/SNI and IPv4/IPv6 certificate identity configuration, including rejection of empty and embedded-NUL identities. These are local parameter checks, not a live TLS handshake or platform acceptance.


### Reproduce Windows CI locally in VS Code

Use native Windows 10/11 (or a Windows VM), MSYS2 UCRT64 and a regular non-elevated user account. Run `pacman -Syu`, restart MSYS2 if requested, complete the update, then `./scripts/dev-windows.sh deps`. Open the repository in VS Code. The checked-in `.vscode/tasks.json` assumes MSYS2 is installed in `C:\msys64`; change its Bash executable path locally if needed. Run **Terminal → Run Task** and select `Webzy: Windows release material tests` for the targeted collector fixtures, `Webzy: Windows tooling` for the exact Windows CI tooling step, or `Webzy: Windows CI (local)` for tooling followed by the native Release build and tests. `Webzy: Collect real Windows release materials` runs actual downloads and signature checks against an already staged official native release bundle (prepare it as described in [releases](releases.md)); it is not the mocked fixture test. The tasks use a UCRT64 login shell and the current working tree, including uncommitted changes. The GitHub Actions extension monitors hosted runs; these tasks actually execute locally. No push, tag, or published release is required.

The equivalent commands from a UCRT64 terminal are:

```sh
/usr/bin/python.exe tests/test_windows_release_materials.py
./scripts/test-windows-tooling.sh
WEBZY_BUILD_TYPE=Release ./scripts/dev-windows.sh test
```

The collector's verification home is created below a disposable `mktemp` directory with a scoped `umask 077`, not explicit `mkdir -m` or `chmod` operations that can fail on MSYS2 Windows mounts. Copies contain only public keys and trust data. The regression simulates denied explicit mode changes and still checks trusted/untrusted signatures. Native Windows acceptance is distinct from Linux conformance. The local CI task does not reproduce all hosted runner setup, artifact upload, system-PATH smoke or live release downloads; see [releases](releases.md) for a local release-material rehearsal.

### Windows update acceptance

Host conformance covers release/manifest identity, Windows asset availability, explicit confirmation and normal quit. Native Windows tests additionally cover real libarchive ZIP extraction and rejection of unsafe members, and Windows tooling covers Python staging/release generation. Native Windows CI compiles the helper and invokes its self-test with SDK DLLs removed from PATH. These tests are not proof that directory moves and process-handle handoff work on the user's Windows or Wine installation. Test only with disposable copies of complete portable bundles, with per-user configuration outside them. Verify success (new stable build ID, first-frame acknowledgement and retained `old/`), corrupted/missing manifests and ZIPs (no install), a wrong-version executable (no replacement), locked directory/permission failures (old bundle preserved), and a valid new package that exits before rendering (rollback). Do not advertise production self-update until these real-platform tests pass.

Shared core conformance checks actual logger output for a maximum `size_t` with `%zu`, mixed argument types, `%td`, `%lld`, and redaction after formatting. On UCRT64 the logger uses the same format-checking dialect as the MinGW standard I/O headers; native Windows GCC CI compiles these calls with warnings-as-errors.

Windows resource regression coverage verifies the ICO directory, the original 256px artwork, metadata for the resolved current and future version, and rejection of version components outside the Windows 16-bit range. Native Windows `all`/`test` additionally inspect both staged executables using Windows resource/version APIs without running them: all icon sizes, file description, product name, both string and numeric versions, copyright and filenames. Explorer icon cache behavior still requires visual confirmation.

For read-ahead and recovery acceptance, pause standalone Plex and Emby VOD and observe the buffer in player Info without position advancement; resume after a throttled download, then seek within and outside the buffered range. Try temporary HTTP interruptions during direct and HLS playback, check that bytes/segments are not skipped, and verify that the native standalone recovery preserves item, quality, last confirmed progress and pause intent without creating duplicate sessions. Verify that explicit Plex termination, permanent errors, Back and cancellation prevent automatic restart. Compare low-latency Live TV and room synchronization and observe actual TV memory use during extended 4K playback. Desktop HTTP reconnect depends on installed libmpv/FFmpeg; test the actual Linux and Windows binaries separately. Host fixtures are not physical playback acceptance.

For Emby browsing/account acceptance, use separate Emby profiles and mixed Plex/Emby connections. Verify that only shared Movies, TV Shows, Watchlist, Collections and Playlists destinations appear and no virtual Emby Live TV view becomes a navigation entry. Test the combined watch history, including Emby-only users. Check saved filter choices, Next Up, cast and related navigation, local extras, favorite and rating changes, hiding from Continue Watching without resetting resume, season watched confirmation and recently watched ordering. Verify collections, a video playlist containing the same movie twice, Play all, queue navigation, autoplay and profile isolation. Test server-denied actions without making unrelated Plex changes.

### webOS package migration acceptance

Before tagging a migration correction, install the new-ID IPK on a TV with the old private directory still present (including a different owner), and launch it normally from the LG tile. Verify the app displays a real screen and can restart, sign in, browse and play. Then test the legacy bridge from the previously supported version: declining the migration must leave a usable app; accepting it must install and request the new ID without closing/removing the old app first. Confirm readable settings import once, or exercise the explicit rooted `migrate-settings` recovery with both directories private and the new app initialized. Verify both logins/settings, preserved legacy data, and the optional launcher with the matching helper. An installer response or headless binary version check alone is not a successful GUI launch.
