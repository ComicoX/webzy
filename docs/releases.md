# Release process

The official repository is `ComicoX/webzy`. A pushed stable tag (`vMAJOR.MINOR.PATCH`) is the authoritative version for both release builds. GitHub Actions passes the tag as `WEBZY_RELEASE_TAG`; CMake resolves it once and generates the application version, Plex identity and webOS `appinfo.json` from `pkg/appinfo.json.in`. IPK metadata, release assets and manifests use the same numeric version. No separate version edits or approval variables are required.

For local builds, `VERSION` is the numeric baseline (edit this single file if developing ahead of the latest tag). CMake selects the highest reachable stable Git tag if it is newer than that baseline. Reconfigure after changing tags or use the normal build scripts, which reconfigure automatically. Without Git metadata, the baseline is used. The published `webzy-VERSION-source.tar.gz` embeds the exact tag version; GitHub's automatically generated source archives contain the committed baseline, which may be older.

## Local build identity

The version shown in Settings (bottom left) and Software update is the actual build identity. Local Git builds use `VERSION-g<12-character-commit>` and append `-dirty` when tracked or untracked changes are present. A source archive without Git metadata uses `VERSION-local`. The build ID is regenerated on each application build, even without reconfiguring CMake. Plex client identity, IPK metadata and release manifests retain the numeric version.

The tag workflow explicitly enables `WEBZY_OFFICIAL_RELEASE` to produce a plain numeric build ID. The stable release supersedes a local build with the same numeric version, or any lower numeric version; a lower stable version never downgrades a local build. An official build does not offer itself again. User-owned local desktop builds can self-update directly; installing with `./scripts/dev-desktop.sh install` is optional. On TV, a same-version IPK replacement still depends on the firmware installer accepting it.

## GitHub setup and publication

Enable Actions and protect the default branch with CI checks. The release job uses the repository-provided `GITHUB_TOKEN` and `contents: write`; no personal token is required. Review [dependency licensing](dependency-licensing.md), actual redistribution rights, corresponding source and hardware acceptance. No custom repository approval variable or environment is required.

Run `python3 tools/check-version.py` (or `python3 tools/check-version.py v1.0.3` to resolve a release tag) and `./scripts/dev-desktop.sh conformance`; commit all changes and wait for branch CI before tagging (example for the next eligible release; do not tag until the gates are met):

```sh
git add -A
git commit -m "Prepare next release"
git push origin main
# Wait for CI and complete the release acceptance gates before tagging.
git tag -a v1.0.3 -m "Webzy 1.0.3"
git push origin v1.0.3
```

The tag workflow builds and tests Linux, cross-builds and validates the ARM IPK, collects dependency/build materials, then generates manifests and SHA256SUMS from the actual files. Publication requires both successful build jobs and asset verification. A draft is uploaded before publication; an existing published release is not overwritten. Required assets:

- `webzy-VERSION-webos-arm.ipk`
- `webzy-VERSION-linux-x86_64`
- `dev.webzy.app-VERSION.manifest.json`
- `dev.webzy.app-VERSION.linux-x86_64.manifest.json`
- `webzy-VERSION-SHA256SUMS.txt`
- `webzy-VERSION-source.tar.gz` (VERSION is the tag without `v`)
- `webzy-VERSION-linux-runtime-dependencies.txt`
- `webzy-VERSION-webos-build-materials.tar.gz`, `webzy-VERSION-webos-libraries.txt`, `webzy-VERSION-webos-ipk-contents.txt`

VERSION is the numeric release tag without `v`. For upgrades from older clients, the release also includes the two legacy unversioned manifests and a compatibility copy named `webzy-linux-x86_64`. New clients prefer versioned manifests and fall back to legacy names on HTTP 404.

GitHub also provides automatic source ZIP and TAR.GZ downloads. These are distinct from the installer assets. The build materials are inputs to the licensing review, not proof that every redistribution obligation has been fulfilled.

A source-only release cannot be installed by the updater. A failed build or missing asset blocks publication. Verify both build jobs and complete hardware and licensing acceptance before public binary distribution. Headless conformance does not establish successful physical-device installation or relaunch. The separately triggered `webOS package validation` workflow uploads reports, not a public IPK.

## Update behavior

Settings > Account > Check for updates at startup defaults to On and is persisted. Software update provides manual checks and installation confirmation regardless of that preference. A newer stable release prompts on startup and after manual checks for supported installations, with No focused by default. Yes downloads the platform asset using HTTPS (128 MiB limit), validates manifest identity/version and SHA-256, and starts installation. Checksums trust the official repository; they are not independent signatures. No private repository credentials are supported.

### Linux

The running Linux executable can be updated in place regardless of its filename or location, provided the executable and containing directory are user-owned and not group/world-writable. The directory must be writable and searchable; set-ID executables and root sessions are excluded. See [binary installation](building.md#installing-a-published-linux-binary). Install runtime libraries required by the release (see `webzy-VERSION-linux-runtime-dependencies.txt`); the executable is built on Ubuntu 24.04 and older distributions may be incompatible. The staged executable must pass a headless version/loader check before atomic replacement. Webzy shuts down normally and relaunches the new executable. If replacement is not permitted, the updater reports an installation error. No sudo or automatic rollback.

### LG webOS

The verified IPK is staged privately and a detached helper subscribes to the normal developer installer using `luna-send-pub` when available, otherwise `luna-send`. It waits for terminal success, checks installed executable and appinfo versions, then requests close/relaunch via the application manager. Actual permissions, service response format and helper survival depend on firmware; hardware verification remains required. If installation or launch cannot be confirmed, logs and the staged package are retained under `/media/developer/temp/webzy-update-*`; use the regular IPK installer if necessary. No automatic rollback.

### Manifest format

Generated by `python3 tools/make-release-assets.py dist VERSION`; never hand-edit hashes. TV manifest fields: `id`, `version`, `ipkUrl`, `ipkHash.sha256`. Linux manifest fields: `id`, `version`, `platform`, `file`, `sha256`. Both use `dev.webzy.app` and the exact stable tag version.
