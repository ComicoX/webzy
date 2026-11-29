#!/usr/bin/env python3
"""Stage ARM dependencies from the target SDK, never copy host or firmware graphics/glibc.
The firmware-provided set is a deliberate assumption; deploy-tv.sh checks it via ldd on the TV.
"""
import pathlib, re, shutil, subprocess, sys

def readelf(path, arg):
    return subprocess.check_output(['readelf', arg, str(path)], text=True, stderr=subprocess.STDOUT)

def arm32(path):
    h = readelf(path, '-h')
    return bool(re.search(r'Class:\s+ELF32', h) and re.search(r'Machine:\s+ARM\b', h))

def needed(path):
    return re.findall(r'\(NEEDED\).*?\[([^\]]+)\]', readelf(path, '-d'))

# SDL/GLES/EGL and the platform loader must always come from the television.
FIRMWARE = re.compile(r'^(?:ld-linux[^/]*|lib(?:c|m|dl|pthread|rt|resolv|util|nsl|anl|gcc_s|stdc\+\+|SDL2-2\.0|GLESv[12](?:_CM)?|EGL|wayland-(?:client|egl|cursor)|gbm|drm|GL|GLdispatch|luna-service2|pbnjson[^.]*)\.so(?:\..*)?)$')

def stage(binary, sysroot, out, tls_prefix=None):
    if not arm32(binary): raise ValueError(f'not an ARM32 ELF: {binary}')
    if not sysroot.is_dir(): raise ValueError(f'no target sysroot: {sysroot}')
    dirs = [sysroot/'usr/local/lib', sysroot/'usr/lib', sysroot/'lib']
    if tls_prefix is not None:
        dirs.insert(0, tls_prefix/'lib')
    allowed_roots = [sysroot.resolve()] + ([tls_prefix.resolve()] if tls_prefix is not None else [])
    paths = {}
    for root in dirs:
        if root.is_dir():
            for p in sorted(root.rglob('*.so*')):
                if p.is_file(): paths.setdefault(p.name, p)
    pending = needed(binary)
    seen, bundled, firmware = set(), [], []
    # Recreate a dedicated generated staging directory only.
    if out.exists(): shutil.rmtree(out)
    out.mkdir(parents=True)
    while pending:
        name = pending.pop(0)
        if name in seen: continue
        seen.add(name)
        if pathlib.Path(name).name != name: raise ValueError(f'invalid SONAME: {name}')
        if tls_prefix is not None and re.match(r'lib(?:ssl|crypto)\.so\.1(?:\.|$)', name):
            raise ValueError(f'legacy OpenSSL dependency {name}; refusing to package')
        if FIRMWARE.fullmatch(name):
            firmware.append(name); continue
        src = paths.get(name)
        if not src: raise ValueError(f'missing target dependency {name} in {sysroot}')
        # Never follow an absolute symlink out of the SDK (host contamination).
        real = src.resolve()
        if not any(real.is_relative_to(root) for root in allowed_roots) or not arm32(real):
            raise ValueError(f'not a target ARM32 library inside approved target roots: {src}')
        if tls_prefix is not None and name in {'libcurl.so.4','libssl.so.3','libcrypto.so.3'} and not real.is_relative_to(tls_prefix.resolve()):
            raise ValueError(f'{name} did not come from the private TLS build')
        shutil.copyfile(real, out/name)
        bundled.append(name)
        pending.extend(needed(real))
    if tls_prefix is not None and not {'libcurl.so.4','libssl.so.3','libcrypto.so.3'}.issubset(bundled):
        raise ValueError('private TLS dependencies missing from package')
    manifest = '\n'.join(['Bundled target libraries:', *sorted(bundled), '', 'Expected firmware libraries:', *sorted(firmware), ''])
    (out.parent/'libraries.txt').write_text(manifest)
    print(manifest)

if __name__ == '__main__':
    try: stage(*(pathlib.Path(x) for x in sys.argv[1:5]))
    except (ValueError, OSError, subprocess.CalledProcessError) as e:
        sys.exit(f'webOS dependency staging failed: {e}')
