# Contributing

Read the [architecture guide](docs/architecture.md) for architecture and design invariants. Build locally using [the build guide](docs/building.md), then run the relevant platform tests: `./scripts/dev-desktop.sh conformance` for Linux/shared changes, `./scripts/deploy-tv.sh conformance` for webOS changes, and `./scripts/test-windows-tooling.sh` plus `./scripts/dev-windows.sh test` in UCRT64 for Windows. Changes to transport or playback should include the relevant local integration tests. Keep platform-specific code out of the core and add regression tests for behavior changes.

All first-party C++ targets must compile without warnings under the shared CMake `-Wall -Wextra -Wpedantic -Werror` policy. Fix diagnostics at their source; do not disable warnings to pass CI. Independently built third-party libraries retain their upstream compiler settings.

For behavior changes, update the changelog, relevant user and architecture docs; keep the three version identifiers consistent (`python3 tools/check-version.py`). Documentation-only corrections can keep the release version unchanged before tagging.

Open a focused pull request describing the problem, implementation, testing and any hardware limitations. Use clear commit messages. Do not commit generated build output, tokens, logs containing private URLs, media files, or local SDK installations.

By submitting contributions, you agree to license them under the project's GPL-3.0-or-later terms. Preserve existing third-party notices and identify any new third-party code or assets. Release tags and binary publishing must follow [release process](docs/releases.md) and [dependency licensing](docs/dependency-licensing.md).
