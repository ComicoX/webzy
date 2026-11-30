# Testing

```sh
./scripts/dev-desktop.sh conformance
./scripts/dev-desktop.sh rangecheck
./scripts/dev-desktop.sh hlscheck
./scripts/dev-desktop.sh demuxcheck
```

Conformance runs the regression suite, the 145 upstream Open Watch Party room traces, and the Linux fake-Starfish playback tests. The range/HLS checks use local HTTP fixtures; demuxcheck uses FFmpeg development libraries and the FFmpeg CLI to generate a fixture (or accepts a local media path). Install `libavformat-dev libavcodec-dev libswresample-dev libavutil-dev ffmpeg` for demux tests.

Run `WEBZY_SANITIZER=address ./scripts/dev-desktop.sh conformance` for ASan/UBSan, or `WEBZY_SANITIZER=thread` for TSan. Sanitizer configurations use separate build directories.

The 1.0.3 app-flow regression covers series overview versus season/Continue Watching episode browser, reserved Seasons shelf while loading, immediate focused-episode synopsis, remote and pointer direct playback, watched badges, content-specific No-default confirmation and Plex rating-key targeting, pretty track/subtitle/media labels, preserved resume offset, remote and pointer switching across seasons, missing neighbors at boundaries, failed metadata lookup, outgoing timeline reports, and returning directly to details after switching. See `1.0.3-conformance.txt`.

## Update acceptance checklist

On Linux and TV installations, test startup checking On and Off, manual checks with startup disabled, decline/accept confirmation, rejection of missing or corrupted manifests/assets, and successful installation followed by relaunch into the new version. Confirm settings and profile data survive. Verify incompatible Linux binaries leave the existing executable intact; verify the TV installer reaches terminal success and the installed version matches before relaunch. Also check permission failures report an error without restarting. Use controlled release artifacts and disposable test installations. A fake transport or a green CTest run is not proof of a real update.

## Hardware acceptance

Use `./scripts/deploy-tv.sh matrix` to exercise codec combinations, and `native-suite` for software audio fallback followed by real Plex playback. These diagnostics generate synthetic local fixtures. An API PASS does not prove visible video or audible audio; verify both on the television. DTS hardware decoding may be rejected and requires PCM fallback.

On a real Plex server and both graphical platforms, open a partially watched episode from Home, browse another season, resume the original episode, switch forward and backward across season boundaries, verify the focus labels and pointer areas, and confirm progress in Plex. Check that unavailable neighbors and room playback do not expose standalone switch actions.

For release validation, also test sign-in, profile switching, long VOD playback, held-key seeking, subtitles and tracks where supported, Live TV retuning, tuner cleanup, and Watch Together host/join with a compatible Android client. No hardware test runs in standard GitHub CI.

### Desktop Unicode coverage

Install `fontconfig`, `fonts-noto-core` and `fonts-noto-cjk`, then build the graphical app.

```sh
cmake --build build/desktop --target webzy_fontcheck webzy_unicode_rendercheck
build/desktop/webzy_fontcheck
build/desktop/webzy_unicode_rendercheck
```

The first check verifies installed glyph coverage; the second checks distinct nonblank SDL-rendered pixels.

## Standby-safe installation diagnostics

`./scripts/deploy-tv.sh` builds and installs the native package and runs headless checks over SSH. The TV must be reachable, but the display and graphical app need not be active. Re-run with `./scripts/deploy-tv.sh install-tests`. Host FFmpeg generates temporary synthetic fixtures; these are uploaded, tested using the installed executable and cleaned up. A failure returns nonzero. The native backend is mandatory at compile time; the headless executable checks its version and exercises the real FFmpeg path.

Checks cover package version and dependencies, six combined audio routing and PCM sample decoding cases (TrueHD 5.1 and 96 kHz stereo, DTS core, AC3, E-AC3, AAC), and downmix permission. No live playback or bitmap decoding tests are part of this suite; bitmap subtitles now use Plex server burn-in. DTS-HD MA and TrueHD 7.1 bitstreams are not included. Native TrueHD Starfish input remains unverified. `test` is an alias for `install-tests`.
