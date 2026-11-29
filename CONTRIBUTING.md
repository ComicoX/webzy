# Contributing

Build locally using [the build guide](docs/building.md), then run `./scripts/dev-desktop.sh conformance`. Changes to transport or playback should include the relevant local integration tests. Keep platform-specific code out of the core and add regression tests for behavior changes.

Open a focused pull request describing the problem, implementation, testing and any hardware limitations. Use clear commit messages. Do not commit generated build output, tokens, logs containing private URLs, media files, or local SDK installations.

By submitting contributions, you agree to license them under the project's GPL-3.0-or-later terms. Preserve existing third-party notices and identify any new third-party code or assets.
