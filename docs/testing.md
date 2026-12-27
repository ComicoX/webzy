# Testing

## Regression suite

```sh
./scripts/dev-desktop.sh conformance
```

Runs Linux/shared core and app-flow tests, Open Watch Party protocol vectors and release-note validation. Windows and webOS tooling are excluded from ordinary Linux builds. The internal container cases check stable fixture ordering, empty inputs, median cache eviction with ties, and exact transfer of retired opaque texture handles. No graphical dependencies or TV are required.

Clock/saver regression coverage exercises 12/24-hour formatting, midnight/noon, Off, personal preference persistence, caption movement and image/title association, text-free black frames during loading, empty libraries and single-image rest intervals, compact clock typography, wake input and the VOD overlay. On a real TV verify caption contrast and safe margins in all four corners, clock updates, the title tracking the displayed backdrop, playback clock visibility, and no collision with room or channel controls.

For sanitizer builds, set `WEBZY_SANITIZER=address` (ASan/UBSan) or `WEBZY_SANITIZER=thread` (TSan).

## Optional diagnostics

| Command | Purpose |
|---|---|
| `./scripts/dev-desktop.sh rangecheck` | Local HTTP range requests |
| `./scripts/dev-desktop.sh hlscheck` | Local HLS requests |
| `./scripts/dev-desktop.sh demuxcheck [FILE]` | FFmpeg demux and seek |
| `./scripts/dev-desktop.sh wscheck` | Relay diagnostic build |
| `./scripts/dev-desktop.sh resolvecheck [descriptor.json]` | Read-only Plex media matching |
| `./scripts/deploy-tv.sh compatibility` | Read-only firmware, installed package, current directory metadata and filtered startup/playback milestones |
| `./scripts/deploy-tv.sh matrix` | Native codec fixtures |
| `./scripts/deploy-tv.sh native-suite` | Audio fallback and native playback diagnostics |

Demux tests require `libavformat-dev libavcodec-dev libswresample-dev libavutil-dev ffmpeg`. Live TV diagnostics may launch playback; use the default deploy command for standby-safe installation.

### Desktop playback fixture

After configuring the Linux build with `./scripts/dev-desktop.sh conformance`, run `./tools/test-desktop-playback.sh`. The optional target requires the desktop SDL2 and libmpv dependencies, FFmpeg with libx264, and a working SDL video driver. It creates temporary local Matroska and HLS fixtures, checks decoded color output in a hidden SDL window, switches audio and subtitles, seeks, reloads from the measured position, waits for natural completion and checks Stop. Audio tracks contain silence. Verify audible output, caption synchronization, server progress, live tuning and platform-specific playback separately using the [P0 checklist](battle-plan.md).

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

Run `./scripts/deploy-tv.sh conformance` on a Linux host with Python 3, Node.js, CMake, GCC, libcurl and OpenSSL development dependencies. It builds a separate `build/webos-host-tests` tree with shared and webOS-specific app-flow regressions, remote input decoding, fake Starfish modern/legacy ABI coverage, virtual input/launcher packaging, private helper and HTTP checks, and TLS staging. It never builds the desktop app or connects to a television. The fake Starfish fixture also links the private static compiler runtime and applies the same export boundary as the production executable, with three additional SDL window fixture exports. It checks that firmware allocator references bind to the shared C++ runtime, not the executable’s private copy. A dynamic-symbol audit checks the host fixture; the ARM build separately audits its stripped executable. Real native Load and playback still require physical acceptance. The existing webOS package-validation and release jobs run this command before the native ARM build. No test registers an actual input on CI. The existing webOS host input tests also cover current-ID private storage initialization, repair of app-owned directory mode resets, unsafe symlink rejection and preservation of existing settings. Release layout checks use the real packager to reject exchanged or mislabeled IPKs.

On the rooted TV with Glasshouse Bar selected, install with `launcher` and confirm automatic persistent activation in bar-only mode on a fresh install. Verify no virtual input, no dedicated tile, and no return or retune while replacement is Off; without a DVR, verify the replacement control stays visible and confirmed enable reports a setup error without changing the mode. Verify failed DVR requests without recent scoped evidence give a connection error; a temporary failure after a successful check within two minutes can still enable replacement, but expired evidence, another profile, access denial and empty inventory cannot. Confirm the verified private setup record is rewritten at enable even if its contents are unchanged. Stale manager availability does not block a successful fresh check, and disabling is allowed regardless of DVR availability. With an authorized Plex DVR configured, explicitly enable Live TV replacement in Settings and recheck dedicated last-profile/channel startup, CH+/CH−, Guide, Back, full-app tile, all three overlay rows, artwork and Home over other apps. Confirm Home does not tune TV or interrupt the current app. Open another app from Live TV, check tuner cleanup where observable, close it (not just Home), and verify return to the last channel. Repeat with full Webzy, HDMI selection, standby/wake and reboot; deliberate input switches must not trigger return. For missing artwork use `launcher-artwork-status` and the visible error. Confirm `launcher-disable` restores Glasshouse Home routing and `launcher-remove` preserves the native app/data. Test Settings → App information → Webzy Launcher from a full app session: cancel install/disable, disable then re-enable, manager status and version, and repair against a published matching release. On a normal build, bootstrap only the manager and install from Settings; test a missing release, checksum rejection, and no automatic install when disabled. Test an approved native update with the extension enabled, check both installed versions and reboot; check that a disabled launcher stays disabled and that enabled bar-only updates stay bar-only. Disable replacement while keeping Home routing enabled and verify input removal, all rows and normal app switching. Re-enable and verify last-channel restoration. Confirm the manager restart preserves operation acknowledgment. The brief LG Home transition is an accepted limitation; do not assume that fixture success establishes firmware/installer behavior. See [Webzy Launcher](webzy-launcher.md).

The temporary launcher SSH diagnostics use GNU `timeout --foreground --preserve-status` so Ctrl+C retains SSH's interruption status rather than being reported as a deadline expiry on some coreutils versions. Manual terminal checks replace the removed pseudo-terminal interruption and deadline fixtures, which depended on host timeout implementations. The production deadlines remain 630 seconds for `launcher-run` and 1830 seconds for `launcher-home`, with a 10-second termination grace period. Noninteractive installer timeouts retain their existing handling.

## Hardware acceptance

If a crash occurs, run `TV=<tv-ip> ./scripts/deploy-tv.sh compatibility` immediately afterward; it collects selected firmware information, library names, installed package and current private-directory metadata, filtered startup/playback milestones from current/previous logs and available kernel crash messages without launching playback or altering settings. A symbol match is not proof of a callable firmware ABI or real decoder compatibility. Older TVs and the optional launcher require separate acceptance.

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

### webOS 1.0.10 playback acceptance

Upgrade the existing current-ID installation without deleting its private data. Verify both logins, settings, restart and normal tile launch. The app must not inspect old-ID data or display a migration prompt. Confirm playback on LG C3/webOS 26 (reported 1.0.9 regression), then C2/webOS 25 and other accessible firmware generations with the required native APIs. Exercise Plex and Emby original-file playback, HLS, Live TV, pause, seek, track switching, stop and repeated playback. Verify unsupported decoder/ABI cases fail with an actionable error rather than invoking an unavailable interface. If playback crashes, capture the compatibility report using `TV=<TV-IP> ./scripts/deploy-tv.sh compatibility` on an authorized rooted TV. Do not include credentials or authenticated media URLs. The exact C3 crash cause and physical firmware compatibility require device evidence; host fixtures cannot establish either. Firmware without the required exported-window interface is outside the current backend's support.

### 1.0.11 local launch/playback acceptance

The withdrawn 1.0.10 release was reported not to open on LG. Before installing the local corrective build, collect `TV=<tv-ip> ./scripts/deploy-tv.sh compatibility` from the affected installation. Do not uninstall or reset configuration. Install the current-ID package over the existing installation; launch it directly from the TV tile, not the optional launcher. Confirm the UI and existing profiles/settings first, then play ordinary H264 media. The initial candidate checks SDL exported-window symbols without loading the native player library; actual library loading and ABI resolution are deferred to the first playback request. A successful launch does not prove that native playback is available. If either step fails, collect `compatibility` immediately, before `run` clears the current log. The new startup milestones distinguish application entry, private storage, SDL initialization, first UI frame and application initialization. The native milestones identify the library-open and decoder startup boundaries. If there is no entry milestone, inspect the installed binary dependencies (`check`) and firmware launch diagnostics. Do not change sandbox permissions or use another application's identity. Confirm C2/webOS 25 and C3/webOS 26 launch, first playback, pause/seek/stop and repeated playback before publication.

The device log from webOS 10.3.1 established a pre-SDL failure: the current configuration directory was owned by the app but had mode 0777. The local corrective revision repairs that exact state without moving or deleting files. On real hardware, verify ordinary launch, existing account state, a restart and a restart after a TV reboot. If the repair is needed, the startup log records `restored owner-only configuration permissions`; if the OS denies the repair it records the error. Host fixtures cover fresh and existing private directories, mode resets, preserved settings, non-directory and symlink rejection. Do not recursively change modes, remove the directory, or use another app ID. After startup succeeds, reproduce any playback failure and retain the last native milestone before revising the firmware backend.

### Playback reporting and browse-cache acceptance

Use the existing same-ID installation on the available LG TVs. Resume a movie well into its duration, stop during initial seeking, then resume normally; verify the Plex position never temporarily resets to the start. Select an external text subtitle and test both successful and unavailable downloads; the initial pending state must not cause an Off metadata decision. For Live TV, confirm smooth viewing, normal pause/resume and channel changes, sustained buffering visibility when the source really stalls, and ordinary stopped reports and tuner release. Short decoder state changes should not flood the timeline; verify the normal heartbeat and server stop request behavior remain intact. This reporting change does not establish that physical playback never stalls.

Return to Home repeatedly, change shelf preferences, switch profiles and servers, and revisit details and Watchlist after a mutation. Check that cached results are reused only within their intended scope and lifetime, local progress still refreshes and explicit DVR setup verification still uses fresh discovery. Test public cast artwork, missing images at several sizes, and transient transport failures. The missing-image cache must not suppress a valid image indefinitely. Confirm actual startup and repeated native playback on C2/webOS 25, C3/webOS 26 and any additional available firmware before publishing. Headless checks do not replace these device tests.

### Shared input and artwork boundary regressions

Retain coverage for out-of-range JSON and Plex numeric values, non-finite channel numbers and ratings, UTF-8 BOM and malformed subtitle markup, strict WebSocket authority and upgrade status parsing, and explicit missing-artwork invalidation across image sizes. Temporary artwork transport and server failures use bounded retries followed by a five-minute cooldown; permanent image decode failures retain their existing retry limit. No changes to the native firmware interface or updater are required for these checks.

## Remote browsing

1. Try each Home layout with one, two and three rows. Focus a recently added title and refresh while its library responds slowly. Confirm the same title stays selected when it moves. Hide a custom shelf in Settings and check that focus follows the title if available or moves to a nearby card.
2. Open the drawer and select Settings while Live TV availability is still loading. Confirm OK opens Settings even if Live TV appears above it. Only one control should show focus.
3. Filter a library or Discover, scroll several screens down and interrupt a page request. Leave the screen idle and check the failed offset is quiet. Restore connectivity, press Green then OK and confirm the filter, scroll position and selected title survive. Repeat with a pointer. Back during a retry should return immediately without showing late results.
4. Sort Discover by title and by year. Check overlapping pages, distinct editions with the same title and a server that repeats its last page. Verify the last card is reachable and requests stop at the end.

## TV layout checks

Use a test profile with artwork, a partially watched movie, a long Romanian title, an unbroken CJK title and a mixed-script title. Check at 1920×1080 and 1280×720 with the same logical canvas.

1. Switch Home between one, two and three rows. Check the preview title and summary fit above the first shelf. Remaining time appears for partially watched titles in the one-row layout.
2. Open the drawer over bright artwork. Inspect the panel and backdrop for horizontal or vertical gaps. Move between entries and activate an icon and its label separately.
3. Hover the gap between two cards, then click the middle of a card. Check the gap does nothing and the card opens the highlighted title.
4. In Discover, move to the sixth recommendation. Check the first visible card opens the second title. Apply a filter, then verify the seven-column grid and any retry notice leave the bottom labels readable.
5. On LG hardware repeat with the directional pad and Magic Remote. Keep device screenshots and account details private.

## Plex quality switching on webOS

Use a test movie with two identifiable spoken languages. Choose the second track, let playback run for a minute, then switch from Original to 4 Mbps, to another bitrate and back to Original. Repeat while paused. Check that the selected language and position survive each restart, that paused video stays paused and that speech resumes in sync. Repeat with audio downmix enabled and disabled.

If the problem recurs, record the quality pair, audio codec, audio output device and whether a second switch restores sound. Check the native source and first audio feed milestones. An expected track missing from HLS should cause one request for AAC conversion. Confirm that a second missing track reports an error and that a genuine video-only item can still play. Keep authenticated URLs and account information out of reports.
