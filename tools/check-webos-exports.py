#!/usr/bin/env python3
"""Reject executable exports that could interpose on firmware libraries."""
import argparse
import re
import subprocess
import sys

HOOK = "_ZN17StarfishMediaAPIs20callbackFunctionHookEixPKc"
WINDOW_FIXTURES = {"SDL_webOSCreateExportedWindow", "SDL_webOSSetExportedWindow",
                   "SDL_webOSDestroyExportedWindow"}


def audit(path, host_fixture=False):
    expected = {HOOK} | (WINDOW_FIXTURES if host_fixture else set())
    output = subprocess.check_output(["readelf", "--wide", "--dyn-syms", path], text=True)
    # ELF copy relocations are storage supplied by the dynamic loader for
    # imported libc objects, not application-defined runtime functions.
    relocations = subprocess.check_output(["readelf", "--wide", "--relocs", path], text=True)
    libc_copies = set(re.findall(r"\bR_\w+_COPY\s+[0-9a-fA-F]+\s+(\w+@GLIBC_[0-9.]+)\s", relocations))
    exports = set()
    for line in output.splitlines():
        fields = line.split()
        if len(fields) < 8 or not fields[0].endswith(":") or not fields[0][:-1].isdigit():
            continue
        _, _, _, kind, binding, visibility, section, name, *_ = fields
        if kind == "OBJECT" and name in libc_copies:
            continue
        if section != "UND" and binding in {"GLOBAL", "WEAK", "UNIQUE"} and visibility in {"DEFAULT", "PROTECTED"}:
            exports.add(name.split("@", 1)[0])
    missing, extra = expected - exports, exports - expected
    if missing or extra:
        raise ValueError(f"missing exports: {sorted(missing)}; unexpected exports: {sorted(extra)}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary")
    parser.add_argument("--host-fixture", action="store_true")
    args = parser.parse_args()
    try:
        audit(args.binary, args.host_fixture)
    except (OSError, ValueError, subprocess.CalledProcessError) as exc:
        sys.exit(f"webOS executable export audit failed: {exc}")
    print("[PASS] native executable export boundary")
