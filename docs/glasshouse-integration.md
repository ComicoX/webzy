# Glasshouse integration — Webzy side, protocol 1

Optional webOS-only integration. Webzy works without Glasshouse. This checkpoint installs an independently packaged transparent Webzy Bar, reversible Home-key test and optional persistent Home routing. Automatic foreground return and Settings-managed updates remain future work.

## Virtual input and native-like Live TV — 1.0.7

The user's webOS 25 TV confirms the registered `MVPD_IP-io.github.comicox.webzy` input appears in LG Inputs, launches Webzy, is active/chosen when selected and persists across power cycles. The native-like mode restores the saved channel, receives CH+/CH− and Guide, and protects Back during playback. Exiting another app still returns to LG Home (or Glasshouse Home); even Glasshouse Bar leaves Webzy merely as the recent input. Webzy is not LG's tuner. Glasshouse needs upstream MVPD_IP catalogue support. No Glasshouse files are patched.

```sh
TV=<tv-ip> ./scripts/deploy-tv.sh --launcher
TV=<tv-ip> ./scripts/deploy-tv.sh launcher-run
```

The first command builds and installs native Webzy, performs the normal headless checks, installs the separate Webzy Bar IPK and its private test helper, and preserves or registers the EIM input. The opt-in `live-service.enabled` marker beside the native executable enables dedicated cold-launch mode. `install --launcher` is equivalent. `launcher-install` installs the bar and enables the input on an already-updated native build. No new native binary is built by `launcher-install`.

Dedicated startup uses the saved authorized Plex profile even if Ask profile at launch is enabled. Mandatory initial setup, a hidden profile, missing credentials and server authorization checks are not bypassed. A saved channel is tuned at the live edge after connection; a missing channel or tune failure leaves the dedicated guide. Back dismisses overlays, but cannot leave dedicated playback or its fallback guide. CH+/CH− and Guide use the native SDL-webOS constants 480, 481 and 495; Red/Blue and Guide action remain fallbacks. Yellow is only the ordinary options menu. Remove the former Browse Webzy footer (the user reported Yellow opened Quality and does not want that exit route). Choose **Webzy** in the bar for ordinary browsing or a media card to enter its details; these transitions stop dedicated playback. An explicit cold Webzy tile honors the normal Ask profile preference; a warm transition uses the already authorized profile. A regular app tile outside our bar still follows the opt-in cold startup policy. Normal Live TV opened within full Webzy is unchanged. OS termination/Exit remains available for system recovery.

## Manual Webzy Bar acceptance

The [Glasshouse custom Home launcher API](https://rorygallagher2024.github.io/glasshouse/development/WRITING-LAUNCHERS/) replaces full-screen Home. The bar is instead a separate webOS overlay (`dev.webzy.launcher`, transparent, `defaultWindowType: overlay`). The three rows are Apps (Live TV, Webzy, Glasshouse ordered visible apps and recognized basic inputs), Continue watching, and combined Recently added, with exactly one row visible. Up/Down switches rows, Left/Right moves focus, OK opens a tile, Back closes. Pointer support is included. Opening the bar reads only; it does not automatically launch or tune Live TV. Media cards use the existing scoped Plex/Emby snapshot and artwork; if missing, open Webzy to populate the cache. Unsupported input routes and folders are not guessed. The bar reads Glasshouse's local `/api/home/catalogue` endpoint at port 8080 by default; set `WEBZY_GLASSHOUSE_PORT` at install time if necessary. With no catalogue it can still show the two Webzy tiles and available cached media.

Keep the terminal open during `launcher-run`. This launches the bar with a temporary local helper session; use Back to dismiss it. The helper is installed in root-owned `/var/lib/webzy-launcher`, runs only for this explicit session (maximum ten minutes), binds to an ephemeral port on 127.0.0.1 and authenticates requests with a per-session random capability. Only fixed projected snapshots, allowlisted cached JPEG/PNG/WebP art and scoped mailbox actions are permitted; there is no directory listing, authenticated media URL, Plex token access, arbitrary shell or LAN listener. Native Webzy storage permissions stay unchanged. TV Node runtime and webOS overlay/launch permissions are prerequisites. Installing the package alone does not enable persistent routing. The separate Home-key test below temporarily redirects Home. The user confirmed overlay layering, focus, navigation and Home-key routing on webOS 25; thumbnails were missing. The new artwork transfer and persistence still require on-device acceptance. A queued command is short-lived; if native launch fails, wait for expiry before retrying. SAM acceptance does not guarantee eventual playback or detail navigation.

## Reversible Home-key test

The TV reported a successful terminal launcher installation (`statusValue: 30`, `details.state: installed`) followed by the subscription's `install has been disconnected.` message. The installer now accepts that exact post-success disconnect, still rejects genuine errors or missing completion and verifies every installed overlay file before installing the helper. For this correction on the already-built native checkpoint, use `launcher-install` instead of rebuilding Webzy.

1. In the Glasshouse dashboard, choose **Glasshouse Bar** as the current launcher (not Glasshouse Home).
2. Install the updated optional overlay and helper with `TV=<tv-ip> ./scripts/deploy-tv.sh launcher-install`.
3. First test `TV=<tv-ip> ./scripts/deploy-tv.sh launcher-run` while playing Live TV; it must open the bar without changing Home routing. Close with Back or Ctrl-C. Then run `TV=<tv-ip> ./scripts/deploy-tv.sh launcher-home`. The terminal reports connection, helper startup, lifecycle subscription, mapping verification and SAM overlay acknowledgement. After the mapping is confirmed, it opens the bar once immediately; close it and press Home over Webzy or another application. Opening the overlay itself never starts Live TV. Keep the terminal open.
4. Stop with Ctrl-C to restore the previous Home mapping. If the SSH session is killed or the TV reboots before restoration, run `TV=<tv-ip> ./scripts/deploy-tv.sh launcher-home-restore` or choose Glasshouse Bar again in the dashboard.

This is a time-limited (30 minutes) compatibility test, not a boot service. It requires the already-active Glasshouse Qt JavaScript filter at `/var/lib/tvweb/remotekeys-filter.js`, with the existing Home target `com.tvweb.homebar`. The helper checks the filter and active chain, subscribes to SAM app life events before redirecting Home, and changes only the `home` value in the existing `glasshouse.remoteKeys` configd object. It never writes the filter chain, Glasshouse state files or LG firmware. A root-only recovery record is created before changing the target; rollback preserves unrelated key mappings and does not override a newer Home selection. If Glasshouse changes the mapping during the test, stop rather than fight it. Unsupported/native filter implementations are refused. No Home takeover is performed merely by installing the package. Do not change the Glasshouse launcher while the test is running.

Interactive commands use a foreground timeout and a forced SSH PTY, replacing the parent deployment shell so terminal interrupts reach the helper. The Luna subscription keeps stdin open and uses a PTY for timely line-delimited replies; failure or missing acknowledgement ends the test before taking Home. One-shot Luna calls have both internal and process-level deadlines. The helper closes its subscription and restores the mapping on shutdown, with the recovery command retained for abrupt loss. The previous user report was a silent terminal hang, ignored Ctrl-C, and Glasshouse Bar still opening; the user subsequently confirmed Home routing and overlay behavior worked, except for media thumbnails.

The private helper remains alive during the test; each matching overlay launch/relaunch event triggers at most one authenticated handoff until close/stop. The helper supplies the random loopback capability via the app's own launch parameters, not a public discovery endpoint or file in the web bundle. Initial unauthenticated overlay waits for that handoff. No background tuning, foreground auto-return or arbitrary shell access is introduced. The user subsequently accepted these behaviors on the TV, except for the thumbnails. If Home mapping fails, the manual `launcher-run` command remains available.

## Persistent Home routing and artwork correction

After the temporary test works, stop it with Ctrl-C, then install the updated native and overlay components. The optional service uses the same verified Glasshouse JS filter and private bridge. With Glasshouse Bar selected, explicitly enable it:

```sh
TV=<tv-ip> ./scripts/deploy-tv.sh --launcher
TV=<tv-ip> ./scripts/deploy-tv.sh launcher-enable
```

`launcher-enable` waits for the private helper and Home mapping acknowledgement, then returns to the shell. The service runs detached, with no SSH dependency or 30-minute timeout. Home opens only the overlay; enabling or starting the helper never tunes Live TV or opens the bar automatically. The documented [Homebrew Channel startup hook](https://github.com/webosbrew/webos-homebrew-channel) is a single symlink `/var/lib/webosbrew/init.d/95-webzy-launcher` to the root-owned Webzy helper boot script. It does not modify Homebrew, Glasshouse or firmware source files. Boot retries are bounded, and the helper refuses incompatible filters or non-Glasshouse-Bar mappings. The service verifies a process's boot ID and start time as well as PID, preserves the root-private Home rollback record, and stops if the mapping is changed externally. It does not keep forcing Home takeover. Failed initialization or loss of the lifecycle subscription restores the previous mapping when possible. The separate foreground test remains available after disabling persistence. On a rooted TV without the Homebrew startup-hook facility, persistent enable is refused. Reboot and quick-start/standby behavior need device testing.

Use `launcher-service-status` for readiness and recent startup diagnostics, and `launcher-disable` to remove the startup hook and stop the process, restoring the previous mapping if still owned. `launcher-home-restore` also disables the persistent service before recovering an interrupted mapping. `launcher-remove` stops it before removing the extension. When reinstalling an enabled extension, stop the service before replacement and re-enable only after successful installation; after a failed reinstall, enable manually. Normal native updates outside this optional installer do not yet coordinate extension lifecycle.

The media rows now request authenticated binary artwork (JPEG/PNG/WebP, up to the native 12 MiB cache file limit), not base64 JSON. The browser uses disposable blob URLs, retries missing/in-progress images with bounded delays, and discards requests when the row or overlay changes. The helper limits concurrent binary transfers and still accepts only keys listed in the current scoped snapshot. Native prefetch accepts WebP, prioritizes the actual deduplicated snapshot cards and alternates the first 25 items of each row. Missing or unsupported artwork remains a placeholder; opening the full app refreshes the cache. Existing credentials and file permissions are unchanged. The actual cause of every missing TV thumbnail is not established by the previous report; verify both rows on-device.

Other terminal commands:

| Command | Purpose |
|---|---|
| `launcher-home` / `launcher-home-restore` | Run the reversible Home-key test / recover the previous mapping. |
| `launcher-enable` / `launcher-disable` | Enable or disable persistent Home routing and boot hook. |
| `launcher-service-status` | Report persistent service state and startup diagnostics. |
| `launcher-package` | Build the standalone web overlay IPK locally in `build/launcher/` (not the SSH helper). |
| `launcher-status` | Read registered EIM inputs. |
| `launcher-remove` | Unregister Webzy, clear opt-in marker and remove bar/helper, retaining native app and data. |
| `input-register` / `input-remove` | Low-level input/marker only, useful for recovery. |

Use the same `TV=... ./scripts/deploy-tv.sh` prefix. Remove the extension before uninstalling Webzy; a normal native update may replace its opt-in marker. Re-run `launcher-install` after an ordinary update if necessary. If an install fails partway, inspect registration and rerun install or remove. Do not share device credentials or unredacted input names. Lifecycle handling (release resources on foreground loss, restore only on eligible app exit/power-on and respect HDMI changes), Glasshouse Input Bar catalogue improvement, Settings-based download and coordinated signed-release asset distribution remain separate checkpoints. This IPK and the separately installed helper are not yet automatic updater release assets.

## Private local interface

Default TV directory: `/media/developer/temp/io.github.comicox.webzy-config` (or Webzy's `WEBZY_CONFIG_DIR`). Keep directory permissions 0700, file permissions 0600. Only a trusted, local Glasshouse service with access to this directory should use the interface. Do not serve the directory through HTTP, change its permissions, or read/copy Webzy's credentials. The authenticated loopback helper only projects allowlisted snapshots and artwork. Use atomic same-directory renames when writing commands, with the directory owner's UID. Never accept mailbox commands from untrusted remote clients.

- `glasshouse-home.json`: protocol `version: 1`, `updated` epoch seconds, opaque `scope`, arrays `continueWatching`, `recentlyAdded`. Items contain `id`, `type`, `title`, `showTitle`, `year`, `duration` and `offset` in milliseconds, `addedAt` epoch seconds and optional `artwork`. Recent items combine movie/show shelves, newest first, deduplicated, up to 50 per row. Continue Watching comes first. Scope identifies the selected server(s) and last-used profile. Plex tile IDs remain numeric; Emby tile IDs have an `e-` prefix. Treat both the scope and tile IDs as opaque, use the matching helper version, and keep the original three rows. Dedicated Live TV replacement remains Plex-only. Snapshot is invalidated on account/server/profile changes. A missing snapshot means show an empty/launch-Webzy state; do not use another profile's data.
- `artwork-cache/<artwork>`: optional existing cache file. Accept only a basename matching `[0-9a-f]{1,16}\.img`; missing images get placeholders. Never construct authenticated URLs from snapshot values. A refresh request can warm artwork for the first 25 items in each row, subject to normal cache limits. Snapshot is not a background Plex service.
- `glasshouse-status.json`: `version`, `pid`, `ready`, `scope`, `liveAvailable`, `liveService`, `liveActive`, `channel`, `screen`, `lastCommandId`, `lastCommandResult`, `updated`. Published on state changes, removed on clean exit. Do not infer process liveness from the file alone: verify PID/executable before treating the process as running. `liveAvailable` is playback capability, not a guarantee a tuner is available. `liveService` indicates dedicated guide/player mode, not foreground ownership or successful tuning.
- `glasshouse-command.json`: single outstanding request. Maximum 4096 bytes. JSON object with integer `version:1`, integer `expires` (epoch seconds, now through now+120), `requestId` (unique 1–64 ASCII letters/digits/underscore/hyphen), `action`, optional `scope`, and `id` for `open`. Write atomically. Wait for acknowledgement before another request; expired or malformed requests are discarded. Immediate duplicate IDs are ignored. Never send URLs, file paths or arbitrary launch arguments.

Example (replace expiry and scope at runtime):

```json
{"version":1,"expires":1700000060,"requestId":"manual-1","action":"liveManual"}
```

Actions:

| Action | Behavior |
|---|---|
| `liveManual` | Explicitly open Live TV, tuning the last successfully presented channel when available; otherwise retain the normal Live TV UI. |
| `liveService` | Opt-in only: enter dedicated mode through authenticated Home. If already in that mode, acknowledge active playback or retry the idle guide. |
| `browse` | Opt-in only: open ordinary Home from dedicated guide/player or suppress default cold tuning before optional profile selection; reactivate existing full-app navigation when already browsing. |
| `open` | Require exact snapshot scope and opaque provider-scoped tile ID from current loaded Home shelves; open detail. Exit live cleanly if necessary. |
| `refresh` | Refresh local Home data and bounded artwork cache, when Home is available. |

Results include `accepted`, `disabled`, `busy`, `notReady`, `scopeMismatch`, `notFound`, `unavailable`, `expired`. Accepted means dispatched, not proof of successful tuning; check `liveActive` and `channel` for actual playback readiness. Incompatible/missing bridge: keep original Glasshouse behavior. Legacy automatic startup, guide and channel mailbox commands remain unsupported. The new explicit service and browse actions do not establish global foreground ownership. Do not force Back into a player that is not playing.

The Glasshouse adapter can write the mailbox before requesting normal SAM launch (`io.github.comicox.webzy`); Webzy defers processing while its Boot screen is active. Do not override the normal sign-in flow. The Glasshouse fork owns overlay scrolling and compatibility fallback. The native Live TV opt-in marker is not a Settings preference. The separately enabled Home helper does not implement automatic Live TV foreground return. No firmware patches or privilege changes are required by Webzy itself.
