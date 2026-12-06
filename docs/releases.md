# Release process

Official releases are published at [ComicoX/webzy](https://github.com/ComicoX/webzy/releases). Stable tags use `vMAJOR.MINOR.PATCH`; the tag sets the version for the app, Plex identity, IPK and update manifests. For local development, edit only `VERSION`. Before tagging, commit the matching numeric value in `VERSION` so GitHub’s automatic source archives build with the correct baseline.

## Local build identity

Local Git builds append `-g<commit>` and, if modified, `-dirty`. Source archives without Git metadata use `-local`. An official build can replace a local build of the same or an older numeric version. A lower version is not offered as an update.

## GitHub setup and publication

Enable GitHub Actions and protect the main branch with CI. The release workflow uses the repository's `GITHUB_TOKEN` with `contents: write`.

Before tagging, check the version with `python3 tools/check-version.py`, run platform-specific conformance (`./scripts/dev-desktop.sh conformance`, `./scripts/deploy-tv.sh conformance` and native Windows tooling/build tests), complete hardware acceptance and review [dependency licensing](dependency-licensing.md). Commit and push the changes, then tag the accepted version and push the tag. Do not reuse a published tag.

Keep a `## VERSION` section in `CHANGELOG.md`. The workflow uses that section as the GitHub release notes, including when publishing an existing draft. Missing, empty or duplicate sections block publication. The full section is published. The updater displays as many lines as fit and adds `...` if more text remains.

The workflow builds Linux, webOS and native Windows UCRT64 in parallel, verifies artifacts and publishes only when all three builds and their release gates succeed. The stable release has three main downloads:

- `webzy-linux-x86_64`
- `webzy-VERSION-windows-x86_64.zip`
- `webzy-VERSION-webos-arm.ipk`

The remaining assets are the optional launcher IPK/helper and its manifest, a legacy webOS migration IPK, the platform updater manifests (including legacy identity and unversioned TV/Linux compatibility names), and `webzy-VERSION-SHA256SUMS.txt`. Linux has only one executable; all applicable Linux manifests point to it. GitHub generates **Source code (zip)** and **Source code (tar.gz)** automatically from the exact stable tag. Do not generate or upload a duplicate Webzy source archive.

The release notes link to the three installers and a separate `sources-vVERSION` companion release. That companion contains the exact Windows and webOS dependency build-material archives, with a checksum file; inventories, license notices and relinking inputs are retained inside the archives. Other diagnostic reports remain available in the CI job artifacts, not as individual public release downloads. The companion is marked as a prerelease and never latest. It is not installable. Publication requires it to be publicly available and verified against the same source commit and hashes before the stable binary release goes live. If the companion has already been published, reuse the original matching artifacts for a retry; do not overwrite a published companion with different inputs from a later rolling SDK build. Retain the companion as long as the corresponding binaries are distributed. See [dependency licensing](dependency-licensing.md).

The separate webOS package-validation workflow does not publish releases.

## Update behavior

Administrators manage software updates. Settings → App information → Check for updates at startup is on by default. Check for updates checks manually regardless of that preference. Installation requires Yes on the confirmation prompt.

Webzy downloads the matching platform asset over HTTPS, verifies its version, identity and SHA-256, then installs and requests relaunch. The official repository is the trust source; checksums are not separate signatures. Source-only releases cannot be installed. No privilege escalation is provided. Linux and webOS do not provide automatic rollback; the Windows helper attempts rollback if the new application fails to start.

### Linux

The executable and its containing directory must belong to the current user, not be group/world-writable, and allow safe replacement. Root and set-ID executables are excluded. The replacement must pass a version and loader check before installation. If permissions or runtime dependencies prevent an update, install manually using [these instructions](building.md#installing-a-published-linux-binary).

### LG webOS

Updates use the TV's normal developer installer. Webzy checks the installed version before requesting relaunch. Firmware permissions can prevent installation or relaunch. If an update fails, logs and the staged package may remain in `/media/developer/temp/webzy-update-*`; use the regular IPK installer if necessary.

### webOS package identity migration

The main application ID is `io.github.comicox.webzy`. Existing releases installed as `dev.webzy.app` cannot install the new identity as an in-place replacement: their updater validates the old manifest ID and checks the old executable after installing. The stable release therefore includes `webzy-VERSION-webos-migration.ipk`, a compatibility package built from the same verified executable with the old ID and title **Webzy (migration)**. Old updater manifests refer to that package and its own SHA-256; new TV manifests refer to the normal new-ID IPK. Linux and Windows receive old-identity manifest aliases pointing to their unchanged platform binaries. These old-ID compatibility assets are intentional, not stale copies. `dev.webzy.launcher` is the independent optional launcher identity and remains unchanged.

The withdrawn 1.0.9 release used the old app's private directory even when starting the new ID. A differently owned legacy directory could prevent the new process from reaching SDL; uninstalling the app tiles need not delete that private directory. From 1.0.9, the new app owns `/media/developer/temp/io.github.comicox.webzy-config`; the old app retains `/media/developer/temp/dev.webzy.app-config`. The new app imports only an allowlist of owner-private regular configuration files into an absent destination, without modifying legacy data or copying caches, transient mailboxes or privileged launcher requests. The import is staged before activation. If the legacy directory or files are inaccessible or unsafe, the new app starts with its own empty configuration. Existing new-ID configuration is never automatically overwritten. The old app's actual native playback identity is retained when it runs.

The compatibility app remains a normal playable app, not a mandatory migration screen. Use Settings → App information → Check for updates to explicitly request the new package (including at the same numeric version). The helper requires terminal installer success for the new ID, verifies installed metadata and binary identity when visible, and requests launch without closing the legacy app first. If the old sandbox cannot inspect the new installation, it may request launch after the verified package download and exact installer success, but does not claim the new app has started. The migration helper retains its logs. Keep the legacy tile and settings until the new app visibly starts and plays media. The new app gives a one-time migration notice when the legacy package or import marker is visible.

On an authorized rooted TV, if automatic settings import was blocked by different sandbox ownership, first open the new app once so it creates its private configuration. Stop optional auto-return/launcher routing if active. Then run `TV=<TV-IP> ./scripts/deploy-tv.sh migrate-settings` from the corrected source. This explicit recovery closes both native apps, validates private source and destination directories and transfers only allowlisted regular files to the new app's owner. It retains the original legacy directory and a root-private backup of the entire previous new configuration. It does not change legacy ownership, uninstall an app or copy privileged launcher requests. Do not run this if you want to keep newer settings as the active configuration; sign in again instead. A stock unrooted TV may require signing in again if the old sandbox cannot share private files. Reopen the new app and verify both accounts and playback before removing the old tile.

The optional launcher and virtual-input integration use the new app's identity and private configuration path; an older rooted helper may need `launcher-bootstrap` or a matching launcher update. Do not enable automatic TV routing until the new app and launcher are verified. No automatic root or permission bypass is performed.

Keep the bridge and legacy manifests available in later releases for clients upgrading directly from an old ID. The release tooling verifies the identity and version in IPK control, appinfo, packageinfo and installed paths for both packages, before generating hashes. A real fresh install, an update from installed 1.0.8, the second-stage installer, settings access, and launcher/input behavior must be accepted on the TV before release. Firmware may still deny cross-ID installation or launch; if it does, install the main IPK using the ordinary authorized installer, keeping existing configuration intact. Do not claim that migration is proven by host packaging checks. The withdrawn published 1.0.9 tag is not reused.

### Optional Webzy Launcher

The webOS release job generates the three launcher assets using `python3 tools/package-webzy-bar.py dist --release`. The publish job independently verifies their complete deterministic contents against the tagged source with `--verify-release` before computing the release checksums. The overlay IPK contains only the web app. The helper JSON contains only the allowlisted launcher/manager scripts; it is not an executable installer or generic archive. The manifest identifies `dev.webzy.launcher`, the exact stable version, protocol 1, both asset filenames/SHA-256 and installed overlay file hashes. These assets do not replace the required native IPK or any existing updater manifest. Users install the optional manager once through trusted rooted SSH (`launcher` or `launcher-bootstrap`); Settings then manages the matching release assets. Enabled launchers follow official native updates while retaining the independent Live TV replacement preference; bar-only installations stay bar-only. No automatic installation for users without the launcher opt-in. The manager and launcher verify independently; no atomic multi-package rollback. See [Webzy Launcher](webzy-launcher.md#settings-and-release-managed-installation).

### Manifest format

Generate with `python3 tools/make-release-assets.py dist VERSION --require-windows` for official three-platform publication; the flag also requires the Windows build manifest to match the actual ZIP. The older two-argument form supports local Linux/webOS-only candidates. Do not edit hashes manually. TV fields: `id`, `version`, `ipkUrl`, `ipkHash.sha256`. Linux fields: `id`, `version`, `platform`, `file`, `sha256`. Current manifests use `io.github.comicox.webzy` and the exact stable tag version. Legacy manifests use `dev.webzy.app`; old TV manifests must point to the migration IPK, not the new-ID IPK.


## Windows release target

The Windows x86-64 updater uses the same GitHub stable-release check and App information confirmation. Windows assets are `webzy-VERSION-windows-x86_64.zip` and `io.github.comicox.webzy-VERSION.windows-x86_64.manifest.json` (id, version, platform, filename, SHA-256). A release without both assets is not offered for Windows. The native Windows job now participates in tagged release publication. The existing mandatory Linux/webOS gates and compatibility manifest names remain unchanged. The ZIP is a portable bundle, not an installer; extract it fully to a dedicated writable folder before launch.

For an audited release candidate (replace the example CA path with the maintained public trust bundle reviewed for redistribution):

```sh
WEBZY_WINDOWS_RELEASE=1 WEBZY_WINDOWS_CA_BUNDLE=/path/to/audited-public-ca.pem ./scripts/build-windows-cross.sh
python3 tools/package-windows.py --build build/windows-cross --output dist --version 1.0.7
```

On native UCRT64 use the same release variables with `scripts/dev-windows.sh build`, and `python tools/package-windows.py --build build/windows-native --output dist --version 1.0.7`. The release scripts use a stable build identity and optimized build by default. `package-windows.py` requires the stable build ID, rejects local-development bundles, validates the flat ZIP member contract and x86-64 PE application/helper headers, and emits the ZIP and its manifest. The official workflow uses `windows-latest` and a fully updated UCRT64 SDK, explicitly extracts server-auth public trust from the fresh runner's MSYS2 CA package with `p11-kit`, builds with `WEBZY_WINDOWS_RELEASE=1` and `WEBZY_BUILD_TYPE=Release`, runs Windows tooling regressions, shared tests and native PE resource checks, and verifies the stable build ID, standalone helper and a timed UI startup with only Windows system paths on PATH. It stages no local font and does not use a developer's trust store. The existing publish job downloads all three artifacts, independently validates the Windows ZIP/manifest pair, and hashes every published installer and build-material asset. The stable release links to the verified source companion. There is no separate Windows tag or manual upload. The build-material collector requires MSYS2 `diffutils` (`cmp`) to compare staged DLLs byte for byte with their SDK originals; missing files, comparison errors and differences all block publication with distinct diagnostics. It uses GnuPG with a temporary copy of the installed MSYS2 public signing keyring and trust database, requiring a valid signature and full or ultimate signer trust without changing system keyring permissions. It requires exact versioned source archives and signatures from the MSYS2 source repository for every staged DLL owner and compiler/CRT/CA inputs, retains installed license notices, package inventory, checksums and first-party relinking inputs; missing sources or verification failures block publication. Review these materials and any embedded dependencies before tagging. Do not mutate a published release; if the tag is already public, use a new accepted version. The updater helper startup smoke is not end-to-end update/rollback acceptance.

To rehearse the real Windows source collection before tagging, use a fully updated UCRT64 shell and run `./scripts/dev-windows.sh deps`. Run the tooling tests first. For release trust use the same packaged MSYS2 server-auth CA extraction as CI (on a clean, trusted SDK; never use the regression CA or an unreviewed host bundle). Then run the native release build and collector locally:

```sh
./scripts/test-windows-tooling.sh
version="$(tr -d '\r\n' < VERSION)"
mkdir -p build/windows-release-trust
/ucrt64/bin/p11-kit.exe extract --format=pem-bundle --filter=ca-anchors --overwrite --comment --purpose server-auth "$(cygpath -am build/windows-release-trust/ca-bundle.pem)"
export WEBZY_WINDOWS_CA_BUNDLE="$(cygpath -am build/windows-release-trust/ca-bundle.pem)"
unset WEBZY_WINDOWS_FONT
WEBZY_WINDOWS_RELEASE=1 WEBZY_BUILD_TYPE=Release ./scripts/dev-windows.sh test
python tools/package-windows.py --build build/windows-native --output dist --version "$version"
./scripts/collect-windows-release-materials.sh "$version"
```

Inspect the extracted public CA bundle before distribution. The VS Code task `Webzy: Collect real Windows release materials` repeats the final command on an already staged official bundle without rebuilding. The collector resolves and validates every installed package base/version before fetching any archives, accepts literal tilde versions such as `1~1.4.363.0-1`, and reports numbered download and verification milestones rather than curl progress meters. This exercises the live source downloads and signature checks with the currently installed SDK; it does not publish or tag anything. Use a clean staging tree or distinguish stale `dist` artifacts from the current run. The temporary signature verification directory uses a scoped creation mask rather than explicit POSIX permission changes; the installed signing trust remains unchanged. GitHub may have a different SDK snapshot, and local success does not replace the hosted release gates.

Windows downloads are HTTPS-only with certificate and host verification, a 512 MiB compressed limit and checked SHA-256. Extraction is bounded to 1 GiB and 512 flat regular members, rejects traversal, Windows device names, duplicates (case-insensitive), links and encryption, and requires the complete bundle marker and core files. A checked stable-version application and standalone helper must run before handing off. `webzy-updater.exe` is copied into a uniquely named sibling `.webzy-update-{GUID}` transaction, waits on the original process handle, renames the old dedicated installation to `old/`, and activates the extracted bundle by same-volume directory rename. It starts the new app and waits for first-frame acknowledgement; on startup failure it attempts to restore and relaunch the old bundle. No elevation, shell or Python runtime is required. Settings/accounts/cache stay outside the application bundle. Do not place unrelated files or user data in the bundle. This is not a crash-proof atomic two-directory swap: if power loss, access restrictions or external locks prevent rollback, use the transaction's `update.log` and `old/` to recover manually. Retained backups consume disk space; remove old transaction folders manually only after the new version is confirmed working. The trust model is HTTPS + GitHub manifest SHA-256, not independent code signing. Native Windows and Wine transaction acceptance are still required.
