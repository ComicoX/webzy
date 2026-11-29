# Release process

Webzy uses semantic versions in `CMakeLists.txt`, `pkg/appinfo.json` and `src/plex/models.h`. Version 1.0.1 implements a tag-triggered binary release pipeline for the official repository `ComicoX/webzy`.

## Local build identity

The version shown in Settings (bottom left) and Software update is the actual build identity. Local Git builds use `VERSION-g<12-character-commit>` and append `-dirty` when tracked or untracked changes are present. A source archive without Git metadata uses `VERSION-local`. The build ID is regenerated on each application build, even without reconfiguring CMake. Plex client identity, IPK metadata and release manifests retain the numeric version.

The tag workflow explicitly enables `WEBZY_OFFICIAL_RELEASE` to produce a plain numeric build ID. The stable release supersedes a local build with the same numeric version, or any lower numeric version; a lower stable version never downgrades a local build. An official build does not offer itself again. Install a local desktop build with `./scripts/dev-desktop.sh install` to enable managed self-updates; the executable inside the source build directory remains manual-update only. On TV, a same-version IPK replacement still depends on the firmware installer accepting it.

## GitHub setup and publication

Enable Actions and protect the default branch with CI checks. The release job uses the repository-provided `GITHUB_TOKEN` and `contents: write`; no personal token is required. Review [dependency licensing](dependency-licensing.md), actual redistribution rights, corresponding source and hardware acceptance. Only after approval set the repository Actions variable `WEBZY_BINARY_RELEASE_APPROVED` to `true` (Settings > Secrets and variables > Actions > Variables). The publish job uses the `binary-release` environment; optional environment reviewers can enforce approval. Do not bypass these gates.

Run `python3 tools/check-version.py` and `./scripts/dev-desktop.sh conformance`; commit all changes and wait for branch CI before tagging:

```sh
git add -A
git commit -m "Release v1.0.1 - Automatic cross-platform updates"
git push origin main
# Wait for CI and complete the release acceptance gates before tagging.
git tag -a v1.0.1 -m "Webzy 1.0.1"
git push origin v1.0.1
```

The tag workflow builds and tests Linux, cross-builds and validates the ARM IPK, collects dependency/build materials, then generates manifests and SHA256SUMS from the actual files. Publication is gated on both jobs and distribution approval. A draft is uploaded before publication; an existing published release is not overwritten. Required assets:

- `webzy.ipk`
- `webzy-linux-x86_64`
- `dev.webzy.app.manifest.json`
- `dev.webzy.app.linux-x86_64.manifest.json`
- `SHA256SUMS`
- `webzy-VERSION-source.tar.gz` (VERSION is the tag without `v`)
- `linux-runtime-dependencies.txt`
- `webos-build-materials.tar.gz`, `webos-libraries.txt`, `webos-ipk-contents.txt`

GitHub also provides automatic source ZIP and TAR.GZ downloads. These are distinct from the installer assets. The build materials are inputs to the licensing review, not proof that every redistribution obligation has been fulfilled.

A source-only release cannot be installed by the updater. A failed build or missing asset blocks publication. Verify both build jobs and complete hardware and licensing acceptance before public binary distribution. Headless conformance does not establish successful physical-device installation or relaunch. The separately triggered `webOS package validation` workflow uploads reports, not a public IPK.

## Update behavior

Settings > Account > Check for updates at startup defaults to On and is persisted. Software update provides manual checks regardless of that preference. A newer stable release prompts on startup for supported installations, with No focused by default. Yes downloads the platform asset using HTTPS (128 MiB limit), validates manifest identity/version and SHA-256, and starts installation. Checksums trust the official repository; they are not independent signatures. No private repository credentials are supported.

### Linux

The portable `webzy-linux-x86_64` executable within your home directory, or `$HOME/.local/bin/webzy`, is eligible for in-place updates if the executable and containing directory are user-owned and not group/world-writable. The directory must be writable and searchable; set-ID executables and root sessions are excluded. See [binary installation](building.md#installing-a-published-linux-binary). Install runtime libraries required by the release (see `linux-runtime-dependencies.txt`); the executable is built on Ubuntu 24.04 and older distributions may be incompatible. The staged executable must pass a headless version/loader check before atomic replacement. Webzy shuts down normally and relaunches the new executable. System packages, root sessions and unsupported paths use manual updates. No sudo or automatic rollback.

### LG webOS

The verified IPK is staged privately and a detached helper subscribes to the normal developer installer. It waits for terminal success, checks installed executable and appinfo versions, then requests close/relaunch via the application manager. Actual permissions, service response format and helper survival depend on firmware; hardware verification remains required. If installation or launch cannot be confirmed, logs and the staged package are retained under `/media/developer/temp/webzy-update-*`; use the regular IPK installer if necessary. No automatic rollback.

### Manifest format

Generated by `python3 tools/make-release-assets.py dist VERSION`; never hand-edit hashes. TV manifest fields: `id`, `version`, `ipkUrl`, `ipkHash.sha256`. Linux manifest fields: `id`, `version`, `platform`, `file`, `sha256`. Both use `dev.webzy.app` and the exact stable tag version.
