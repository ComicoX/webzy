# Release process

Official releases are published at [ComicoX/webzy](https://github.com/ComicoX/webzy/releases). Stable tags use `vMAJOR.MINOR.PATCH`; the tag sets the version for the app, Plex identity, IPK and update manifests. For local development, edit only `VERSION`.

## Local build identity

Local Git builds append `-g<commit>` and, if modified, `-dirty`. Source archives without Git metadata use `-local`. An official build can replace a local build of the same or an older numeric version. A lower version is not offered as an update.

## GitHub setup and publication

Enable GitHub Actions and protect the main branch with CI. The release workflow uses the repository's `GITHUB_TOKEN` with `contents: write`.

Before tagging, check the version with `python3 tools/check-version.py`, run `./scripts/dev-desktop.sh conformance`, complete hardware acceptance and review [dependency licensing](dependency-licensing.md). Commit and push the changes, then tag the accepted version and push the tag. Do not reuse a published tag.

Keep a `## VERSION` section in `CHANGELOG.md`. The workflow uses that section as the GitHub release notes, including when publishing an existing draft. Missing, empty or duplicate sections block publication. The full section is published. The updater displays as many lines as fit and adds `...` if more text remains.

The workflow builds Linux and webOS, verifies artifacts and publishes only when both builds succeed. The release must contain:

- `webzy-VERSION-webos-arm.ipk`
- `webzy-VERSION-linux-x86_64`
- `dev.webzy.app-VERSION.manifest.json`
- `dev.webzy.app-VERSION.linux-x86_64.manifest.json`
- `webzy-VERSION-SHA256SUMS.txt`
- `webzy-VERSION-source.tar.gz`
- `webzy-VERSION-linux-runtime-dependencies.txt`
- `webzy-VERSION-webos-build-materials.tar.gz`
- `webzy-VERSION-webos-libraries.txt`
- `webzy-VERSION-webos-ipk-contents.txt`

`VERSION` is the tag without `v`. Legacy manifest names and `webzy-linux-x86_64` are also included for older clients. GitHub's automatic source archives are not installers. The separate webOS package-validation workflow does not publish releases.

## Update behavior

Administrators manage software updates. Settings → Account → Check for updates at startup is on by default. Software update checks manually regardless of that preference. Installation requires Yes on the confirmation prompt.

Webzy downloads the matching platform asset over HTTPS, verifies its version, identity and SHA-256, then installs and requests relaunch. The official repository is the trust source; checksums are not separate signatures. Source-only releases cannot be installed. No automatic rollback or privilege escalation is provided.

### Linux

The executable and its containing directory must belong to the current user, not be group/world-writable, and allow safe replacement. Root and set-ID executables are excluded. The replacement must pass a version and loader check before installation. If permissions or runtime dependencies prevent an update, install manually using [these instructions](building.md#installing-a-published-linux-binary).

### LG webOS

Updates use the TV's normal developer installer. Webzy checks the installed version before requesting relaunch. Firmware permissions can prevent installation or relaunch. If an update fails, logs and the staged package may remain in `/media/developer/temp/webzy-update-*`; use the regular IPK installer if necessary.

### Manifest format

Generate with `python3 tools/make-release-assets.py dist VERSION`; do not edit hashes manually. TV fields: `id`, `version`, `ipkUrl`, `ipkHash.sha256`. Linux fields: `id`, `version`, `platform`, `file`, `sha256`. Both use `dev.webzy.app` and the exact stable tag version.
