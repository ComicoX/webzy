# Release process

Webzy uses semantic version numbers in `CMakeLists.txt`, `pkg/appinfo.json` and `src/plex/models.h` (client identity). Version 1.0.0 is the first public source release. Tagged source releases are published after the build and test gate; binary distribution is separate.

## GitHub setup

Push the repository to GitHub with Actions enabled. The workflows use the repository-provided `GITHUB_TOKEN`; no personal access token is required. The publish job requests `contents: write`. Protect the default branch and require the CI jobs before merging; enable private vulnerability reporting if available.

## Publish a source release

1. Update all three version fields and `CHANGELOG.md`.
2. Run `python3 tools/check-version.py`, desktop conformance and transport tests. Confirm the CI checks and hardware acceptance appropriate to the changes.
3. Commit the changes, create an annotated tag matching the version, and push it.

```sh
git tag -a v1.0.0 -m "Webzy 1.0.0"
git push origin v1.0.0
```

The release workflow builds and tests the Linux application, checks the tag/version match, creates a source archive from the tagged commit, generates SHA256SUMS, and publishes a GitHub source release with generated notes. A failed build blocks publication. Source releases are intentional at this stage; users build against their system libraries.

## Native binary distribution gate

The manually dispatched **webOS package validation** workflow cross-builds the native IPK and checks its structure. It does not publish or upload the binary. To build an IPK locally, use the command in [building.md](building.md). Before enabling public binary distribution, review the exact dependency licenses and notices, obtain and provide required corresponding source and build instructions for the bundled SDK libraries and FFmpeg, and confirm redistribution rights for every packaged component. Do not distribute proprietary firmware libraries. Confirm actual hardware acceptance and check the exact package digest. The build manifest lists bundled versus expected firmware libraries.

When binary distribution is approved, extend the release workflow to attach the validated IPK, its corresponding-source materials and checksums. Desktop binary packaging is also deferred pending a distribution/compatibility review. Do not claim hardware stability or distribute binaries until the relevant gates are met.

See [dependency licensing review](dependency-licensing.md) for the component inventory and unresolved TLS compatibility gate.

## GitHub updates on TV and desktop

The official repository is configured as `ComicoX/webzy`. Both platforms check it at startup and manually in Settings. Source-only releases do not contain an installable update; the updater checks only stable releases via `/releases/latest`, with tags `vMAJOR.MINOR.PATCH`. Attach installable update assets only after the binary distribution gate above is satisfied. Attach the validated IPK and a UTF-8 JSON asset named `dev.webzy.app.manifest.json` with this structure (replace sample values with the actual version, asset filename and 64-character SHA-256):

```json
{"id":"dev.webzy.app","version":"0.0.36","ipkUrl":"webzy.ipk","ipkHash":{"sha256":"<actual SHA-256>"}}
```

Use `sha256sum webzy.ipk` to obtain the digest. Both assets must be attached to the matching tag. No credentials or private repositories are supported. The checksum trusts the configured repository; it is not an independent signature.

Webzy checks once on launch and via Settings > Account > Software update; installing always requires explicit confirmation. Downloads are HTTPS-only, bounded to 128 MiB, staged privately, and checked before invoking the normal developer installer. The native application may lack permission to call this service on some TVs; use the regular IPK deployment workflow if it refuses. The installer may terminate the app. Acknowledged or uncertain handoff retains the verified file under `/media/developer/temp/webzy-update-*`; remove it manually after confirming installation has finished. No automatic rollback or forced relaunch is implemented. Actual installation remains unverified on hardware.

### Linux desktop updates

All desktop builds check stable releases. In-place updates are enabled only for x86-64 builds with OpenSSL running as the regular owner of `$HOME/.local/bin/webzy`. Source-tree builds and package-manager installations use their normal update method. To opt in from a local build:

```sh
install -d "$HOME/.local/bin"
install -m 755 build/desktop/webzy "$HOME/.local/bin/webzy"
install -m 644 pkg/webzy.png "$HOME/.local/bin/largeIcon.png"
```

Launch that executable directly. Once binary distribution is approved, attach a compatible Linux executable `webzy-linux-x86_64` and `dev.webzy.app.linux-x86_64.manifest.json` to the matching stable tag. Example manifest (replace version and hash with actual values):

```json
{"id":"dev.webzy.app","version":"1.0.1","platform":"linux-x86_64","file":"webzy-linux-x86_64","sha256":"<actual SHA-256>"}
```

Use `sha256sum webzy-linux-x86_64`. HTTPS-only downloads are bounded to 128 MiB, verified, and atomically replace the executable. No sudo, automatic restart, rollback or package-manager modifications. Validate system library compatibility first. Release CI remains source-only pending binary distribution approval.
