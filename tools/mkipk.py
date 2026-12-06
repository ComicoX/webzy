#!/usr/bin/env python3
"""Build a webOS .ipk for Webzy: ar{debian-binary, control.tar.gz, data.tar.gz}.
Layout facts (bare ar member names, packageinfo.json beside the app dir) follow the format
webOS's appinstalld expects; verified by reading PlxNative's packager, NOT yet by installing.
Usage: mkipk.py <binary> <pkg_dir_with_appinfo_and_icons> <out_dir> [stage_dir]"""
import gzip, io, json, sys, tarfile
from pathlib import Path
EPOCH = 1262304000
binary, pkgdir, outdir = map(Path, sys.argv[1:4])
app = json.loads((pkgdir / "appinfo.json").read_text())
legacy_bridge = len(sys.argv) == 6 and sys.argv[5] == '--migration-bridge'
if len(sys.argv) not in (4, 5) and not legacy_bridge:
    raise SystemExit('Usage: mkipk.py BINARY PKG OUT [STAGE [--migration-bridge]]')
if app.get('id') != 'io.github.comicox.webzy' or app.get('type') != 'native' or app.get('main') != 'webzy':
    raise ValueError('Packager requires the canonical new-ID native Webzy appinfo; rebuild stale metadata')
if legacy_bridge:
    app.update(id='dev.webzy.app', title='Webzy (migration)')
aid = app["id"]

def tar_gz(members):  # members: list of (arcname, bytes|None for dir, mode)
    raw = io.BytesIO()
    with tarfile.open(fileobj=raw, mode="w", format=tarfile.GNU_FORMAT) as tf:
        for name, blob, mode in members:
            ti = tarfile.TarInfo(name); ti.mtime = EPOCH; ti.uid = ti.gid = 0; ti.uname = ti.gname = "root"; ti.mode = mode
            if blob is None: ti.type = tarfile.DIRTYPE; tf.addfile(ti)
            else: ti.size = len(blob); tf.addfile(ti, io.BytesIO(blob))
    buf = io.BytesIO()
    with gzip.GzipFile(filename="", mode="wb", fileobj=buf, mtime=0, compresslevel=9) as gz: gz.write(raw.getvalue())
    return buf.getvalue()

appdir = f"usr/palm/applications/{aid}"
files = [("usr", None, 0o755), ("usr/palm", None, 0o755), ("usr/palm/applications", None, 0o755),
         (appdir, None, 0o755), ("usr/palm/packages", None, 0o755), (f"usr/palm/packages/{aid}", None, 0o755)]
files.append((f"{appdir}/{app['main']}", binary.read_bytes(), 0o755))
for f in ("appinfo.json", "icon.png", "largeIcon.png", "webzy.png"):
    files.append((f"{appdir}/{f}", (json.dumps(app, indent=2)+"\n").encode() if f=="appinfo.json" and legacy_bridge else (pkgdir / f).read_bytes(), 0o644))
if len(sys.argv) > 4:
    stage = Path(sys.argv[4])
    for f in ("appfont.ttf", "font-license.txt", "ca-bundle.crt", "relay.txt", "libraries.txt"):
        files.append((f"{appdir}/{f}", (stage / f).read_bytes(), 0o644))
    subtitle_fonts = [stage / name for name in ("DejaVuSerif.ttf", "DejaVuSansMono.ttf") if (stage / name).is_file()]
    if subtitle_fonts:
        notice = stage / "dejavu-subtitle-license.txt"
        if not notice.is_file(): raise ValueError("Missing subtitle font license")
        for f in subtitle_fonts + [notice]:
            files.append((f"{appdir}/{f.name}", f.read_bytes(), 0o644))
    for f in sorted(list(stage.glob("NotoSans*-Regular.ttf"))+list(stage.glob("NotoSansCJK-Regular.ttc"))+list(stage.glob("noto-*-license.txt"))):
        if f.is_file(): files.append((f"{appdir}/{f.name}", f.read_bytes(), 0o644))
    if (stage / "demux-fixture.mkv").is_file():
        files.append((f"{appdir}/demux-fixture.mkv", (stage / "demux-fixture.mkv").read_bytes(), 0o644))
    for p in sorted(list(stage.glob("matrix-*.bin"))+list(stage.glob("fallback-*.mkv"))):
        files.append((f"{appdir}/{p.name}", p.read_bytes(), 0o644))
    if (stage / "feed-fixture.bin").is_file():
        files.append((f"{appdir}/feed-fixture.bin", (stage / "feed-fixture.bin").read_bytes(), 0o644))
    files.append((f"{appdir}/lib", None, 0o755))
    for p in sorted((stage / "lib").iterdir()):
        if not p.is_file() or p.is_symlink() or ".so" not in p.name:
            raise ValueError(f"Unexpected staged file: {p}")
        files.append((f"{appdir}/lib/{p.name}", p.read_bytes(), 0o644))
pkginfo = {"app": aid, "id": aid, "loc_name": app["title"], "package_format_version": 2,
           "vendor": app["vendor"], "version": app["version"]}
files.append((f"usr/palm/packages/{aid}/packageinfo.json", (json.dumps(pkginfo, indent=4) + "\n").encode(), 0o644))
size_kib = sum(len(b) for _, b, _ in files if b) // 1024 + 1
control = (f"Package: {aid}\nVersion: {app['version']}\nSection: misc\nPriority: optional\nArchitecture: arm\n"
           f"Installed-Size: {size_kib}\nMaintainer: Webzy\nLicense: GPL-3.0-or-later\n"
           f"Description: {app['appDescription']}\nwebOS-Package-Format-Version: 2\nwebOS-Packager-Version: webzy-mkipk/1\n").encode()
members = [("debian-binary", b"2.0\n"), ("control.tar.gz", tar_gz([("control", control, 0o644)])), ("data.tar.gz", tar_gz(files))]
outdir.mkdir(parents=True, exist_ok=True)
ipk = outdir / f"{aid}_{app['version']}_arm.ipk"
with open(ipk, "wb") as fh:
    fh.write(b"!<arch>\n")
    for name, blob in members:
        fh.write(f"{name:<16}{EPOCH:<12}{0:<6}{0:<6}{'100644':<8}{len(blob):<10}".encode() + b"\x60\n" + blob)
        if len(blob) % 2: fh.write(b"\n")
print(ipk)
