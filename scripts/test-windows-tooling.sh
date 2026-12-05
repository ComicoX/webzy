#!/usr/bin/env bash
# Windows CI tooling tests, using native Python except for POSIX shell fixtures.
# GPL-3.0-or-later.
set -euo pipefail
source "$(dirname "$0")/common.sh"
[[ "${MSYSTEM:-}" == UCRT64 ]] || die 'Run in an MSYS2 UCRT64 shell.'
command -v cmp >/dev/null 2>&1 || die 'Missing cmp; install MSYS2 diffutils (pacman -S --needed diffutils).'
command -v gpg >/dev/null 2>&1 || die 'Missing gpg; install MSYS2 gnupg (pacman -S --needed gnupg).'
for interpreter in /ucrt64/bin/python.exe /usr/bin/python.exe; do
  [[ -x "$interpreter" ]] || die "Missing $interpreter; install the native and MSYS Python packages."
done
# Keep the CMake SDK probe and staging simulation on the native Python path.
for suite in staging release sdk resources; do
  /ucrt64/bin/python.exe "$ROOT/tests/test_windows_${suite}.py"
done
# The collector fixture uses executable POSIX mock scripts, a POSIX PATH and
# GNU archive utilities. MSYS Python provides those semantics on Windows.
/usr/bin/python.exe "$ROOT/tests/test_windows_release_materials.py"
