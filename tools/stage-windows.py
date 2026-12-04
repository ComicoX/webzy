#!/usr/bin/env python3
"""Stage a local Windows development bundle from one target SDK. GPL-3.0-or-later.

No dependency downloads, host libraries, Windows system DLLs or user configuration.
The output is for local development; public distribution needs a licensing audit.
"""
import argparse
import os
from pathlib import Path
import re
import shutil
import ssl
import subprocess
import sys
import tempfile

# System imports are supplied by Windows 10/11 (or Wine), not redistributed.
SYSTEM_DLLS = set("""
advapi32 avicap32 avifil32 avrt bcrypt bcryptprimitives cfgmgr32 clbcatq comctl32 comdlg32
crypt32 cryptbase cryptnet cryptsp d2d1 d3d9 d3d10 d3d10_1 d3d10core d3d11 d3d12
d3dcompiler_47 dbgcore dbghelp dcomp dinput dinput8 dnsapi dsound dwmapi dwrite
dxgi dxva2 gdi32 gdi32full gdiplus hid imagehlp imm32 iphlpapi kernel32 kernelbase ksuser
mf mfplat mfreadwrite mmdevapi mpr msacm32 msasn1 msdmo msimg32 msvcp_win msvcrt
msvfw32 mswsock ncrypt netapi32 normaliz ntdll ntmarta ole32 oleacc oleaut32
opengl32 powrprof propsys psapi rasapi32 rpcrt4 secur32 setupapi shcore shell32
shlwapi sspicli ucrtbase urlmon user32 userenv usp10 uxtheme version wevtapi
windows.storage windowscodecs winhttp wininet winmm winrnr winspool wintrust
winusb wldap32 ws2_32 wsock32 wtsapi32 xmllite
""".split())


def system_import(name):
    name = name.lower()
    return (name.startswith(("api-ms-win-", "ext-ms-win-")) or
            name.removesuffix(".dll").removesuffix(".drv") in SYSTEM_DLLS)


def imports(objdump, path):
    result = subprocess.run([objdump, "-p", str(path)], check=True,
                            capture_output=True, text=True, errors="replace")
    return parse_imports(result.stdout)


def parse_imports(output):
    # GNU objdump and LLVM print import records as "DLL Name:". LLVM also
    # prints the module's own export-table name as "DLL name:" (lowercase n).
    # That name can differ from its installed filename, and is not an import.
    # Keep label matching case-sensitive; filenames are folded by stage().
    return re.findall(r"^[ \t]*DLL Name:[ \t]*([^\s]+)[ \t]*\r?$",
                      output, re.MULTILINE)


def dynamic_imports(path):
    # MSYS2 can provide SDL2.dll via sdl2-compat. Its Windows loader calls
    # LoadLibraryA("SDL3.dll") during process attach, so PE imports alone
    # cannot discover this required runtime. Match the known literal in the
    # selected SDL2 binary, not a package version or an unrelated SDK file.
    if path.name.lower() == "sdl2.dll":
        data = path.read_bytes().lower()
        if b"sdl3.dll\0" in data:
            print("Windows dynamic runtime: SDL2.dll -> SDL3.dll (sdl2-compat)")
            return ["SDL3.dll"]
    return []


def usable_ca_bundle(path):
    # Validate that OpenSSL can actually load CA certificates, not merely a
    # PEM marker or an empty package-install placeholder. Do not load defaults.
    try:
        if not path.is_file():
            return False
        data = path.read_bytes()
        if (b"-----BEGIN CERTIFICATE-----" not in data or
                re.search(rb"-----BEGIN [^\r\n]*PRIVATE KEY-----", data)):
            return False
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
        context.load_verify_locations(cafile=str(path))
        return context.cert_store_stats()["x509_ca"] > 0
    except (OSError, ValueError):
        return False


def is_native_windows():
    return os.name == "nt"


def extract_native_ca_bundle(prefix, destination):
    # Match the UCRT64 update-ca-trust server-auth extraction, but write only
    # to our private staging directory. Never mutate the installed SDK or
    # strip trust/distrust flags from its raw certificate source files.
    tool = prefix / "bin/p11-kit.exe"
    if not tool.is_file():
        raise RuntimeError(f"Missing SDK certificate extractor: {tool}")
    try:
        subprocess.run([str(tool), "extract", "--format=pem-bundle",
                        "--filter=ca-anchors", "--overwrite", "--comment",
                        "--purpose", "server-auth", str(destination)],
                       check=True, capture_output=True, text=True,
                       errors="replace", timeout=60)
    except subprocess.CalledProcessError as error:
        details = (error.stderr or error.stdout or "").strip()
        raise RuntimeError(f"UCRT64 p11-kit extraction failed (exit {error.returncode}): {details}") from error
    except (OSError, subprocess.TimeoutExpired) as error:
        raise RuntimeError(f"UCRT64 p11-kit extraction failed: {error}") from error
    if not usable_ca_bundle(destination):
        raise RuntimeError("UCRT64 p11-kit extraction produced no usable TLS CA bundle")
    return destination


def select_ca_bundle(prefix, release=False, *, scratch=None):
    override = os.environ.get("WEBZY_WINDOWS_CA_BUNDLE")
    if override:
        candidate = Path(override).expanduser().resolve()
        if not usable_ca_bundle(candidate):
            raise RuntimeError(f"Invalid WEBZY_WINDOWS_CA_BUNDLE: {candidate} (expected a usable PEM CA bundle)")
        print(f"Windows {'release candidate' if release else 'development'} CA bundle (explicit override): {candidate}")
        return candidate
    if release:
        raise RuntimeError("Release staging requires an explicitly audited WEBZY_WINDOWS_CA_BUNDLE")
    candidates = [prefix / "etc/pki/ca-trust/extracted/pem/tls-ca-bundle.pem",
                  prefix / "etc/ssl/certs/ca-bundle.crt", prefix / "etc/ssl/cert.pem"]
    for candidate in candidates:
        if usable_ca_bundle(candidate):
            print(f"Windows development CA bundle (SDK): {candidate}")
            return candidate
    extraction_error = ""
    if is_native_windows() and scratch is not None:
        try:
            candidate = extract_native_ca_bundle(prefix, scratch / "extracted-ca-bundle.pem")
        except RuntimeError as error:
            extraction_error = f"\nAutomatic extraction: {error}"
            print(extraction_error.lstrip(), file=sys.stderr)
        else:
            print("Windows development CA bundle (extracted from UCRT64 server-auth trust)")
            return candidate
    if not is_native_windows() and os.environ.get("WEBZY_WINDOWS_HOST_CA_FALLBACK") == "1":
        for candidate in map(Path, ("/etc/ssl/certs/ca-certificates.crt", "/etc/pki/tls/certs/ca-bundle.crt", "/etc/ssl/cert.pem")):
            if usable_ca_bundle(candidate):
                print(f"Windows development CA bundle (Linux host trust; not for redistribution): {candidate}")
                return candidate
    details = "\n".join(f"  {p}" for p in candidates)
    hint = (" On Linux, explicitly select your maintained distro CA bundle, e.g. "
            "WEBZY_WINDOWS_CA_BUNDLE=/etc/ssl/certs/ca-certificates.crt "
            "./scripts/build-windows-cross.sh (local development only)."
            if not is_native_windows() else " Run /ucrt64/bin/update-ca-trust in UCRT64 or select a maintained PEM bundle via WEBZY_WINDOWS_CA_BUNDLE.")
    raise RuntimeError(f"No usable target TLS CA bundle; checked:\n{details}{extraction_error}\n"
                       "Install ca-certificates and populate its trust store." + hint)


def stage(build, prefix, objdump, release=False):
    exe = build / "webzy.exe"
    if not exe.is_file():
        raise RuntimeError(f"Windows executable missing: {exe}")
    files = {p.name.lower(): p for p in (prefix / "bin").iterdir()
             if p.suffix.lower() == ".dll" and p.is_file()}
    # Dynamic libass bridge and image codecs can be loaded by name, not imported.
    seeds = [p for name, p in files.items() if name == "libass-9.dll" or
             name.startswith(("libjpeg", "libpng", "libwebp", "libtiff"))]
    if "libass-9.dll" not in files:
        raise RuntimeError("The target SDK does not contain libass-9.dll")
    helper = build / "webzy-updater.exe"
    if not helper.is_file():
        raise RuntimeError(f"Windows updater helper missing: {helper}")
    helper_imports = [dll for dll in imports(objdump, helper) if not system_import(dll)]
    if helper_imports:
        raise RuntimeError("Windows updater helper must be independent of SDK DLLs: " + ", ".join(helper_imports))
    queue = [exe, helper, *seeds]
    visited = set()
    runtime = []
    # Walk all available branches before reporting unresolved imports. Never
    # publish a partial bundle or infer that an unknown DLL is a system DLL.
    missing = {}
    while queue:
        path = queue.pop()
        name = path.name.lower()
        if name in visited:
            continue
        visited.add(name)
        runtime.append(path)
        for dll in [*imports(objdump, path), *dynamic_imports(path)]:
            dll = dll.lower()
            if system_import(dll):
                continue
            if dll not in files:
                missing.setdefault(dll, set()).add(path.name)
                continue
            queue.append(files[dll])
    if missing:
        details = "\n".join(
            f"  {', '.join(sorted(parents, key=str.casefold))}: missing target runtime {dll}"
            for dll, parents in sorted(missing.items()))
        raise RuntimeError(f"Unresolved Windows runtime imports ({len(missing)} distinct DLLs):\n"
                           f"{details}\nUse a complete UCRT64 SDK; verify any Windows system imports before changing the allowlist.")
    output = build / "portable"
    marker = output / ".webzy-portable-bundle"
    if output.exists() and not ((output / ".webzy-development-bundle").is_file() or
                                (marker.is_file() and marker.read_bytes() == b"Webzy portable bundle v1\n")):
        raise RuntimeError(f"Refusing to overwrite an unmanaged directory: {output}")
    with tempfile.TemporaryDirectory(prefix="stage-", dir=build) as temp:
        scratch = Path(temp)
        ca = select_ca_bundle(prefix, release, scratch=scratch)
        dest = scratch / "portable"
        dest.mkdir()
        for path in runtime:
            shutil.copy2(path, dest / path.name)
        shutil.copy2(ca, dest / "ca-bundle.crt")
        shutil.copy2(build / "largeIcon.png", dest / "largeIcon.png")
        # Wine can use a locally installed, redistributable font. The source
        # archive never contains a system font or a proprietary Windows font.
        font = os.environ.get("WEBZY_WINDOWS_FONT")
        if not font and os.name != "nt" and not release:
            candidate = Path("/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf")
            if candidate.is_file():
                font = str(candidate)
        if font:
            shutil.copy2(font, dest / "appfont.ttf")
        (dest / ".webzy-portable-bundle").write_bytes(b"Webzy portable bundle v1\n")
        if not release:
            (dest / ".webzy-development-bundle").write_text("Local development only.\n", encoding="utf-8")
        if output.exists():
            shutil.rmtree(output)
        dest.rename(output)
    print(f"Windows development bundle: {output / 'webzy.exe'}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", required=True, type=Path)
    parser.add_argument("--prefix", required=True, type=Path)
    parser.add_argument("--objdump", required=True)
    parser.add_argument("--release", action="store_true", help="stage a release candidate with an explicitly audited CA bundle")
    args = parser.parse_args()
    stage(args.build.resolve(), args.prefix.resolve(), args.objdump, args.release)
