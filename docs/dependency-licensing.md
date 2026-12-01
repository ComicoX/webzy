# Dependency licensing and distribution

This is a source-level review of the build scripts, not certification of a built IPK. The release workflow builds both platform assets and validates them before publication. Maintainers remain responsible for checking the exact artifacts and their corresponding source packages before tagging.

| Component | Expected license / required verification |
| --- | --- |
| Webzy / PlxNative-derived code | GPL-3.0-or-later; retain notices and corresponding source. |
| Open Watch Party test vectors | Apache-2.0; retain included license and notice. |
| FFmpeg | Current configure script does not enable GPL or nonfree options; LGPL-2.1-or-later expected. Verify generated configuration and exact source. Static linking requires a compliant relinking mechanism or other applicable license compliance path. |
| SDL2, SDL2_image, SDL2_ttf | zlib license; inspect optional dependencies separately. |
| libmpv | GPL or LGPL depending on build; verify actual desktop distribution. |
| libass / HarfBuzz / FriBidi / FreeType / libunibreak | ISC / MIT / LGPL-2.1-or-later / FreeType License or GPL / zlib-style respectively; retain exact pinned dependency notices and source as required. |
| libcurl | curl license; native recipe pins 8.23.0 and links the private OpenSSL 3 stack. Verify actual ELF dependencies. |
| OpenSSL 1.1 | Legacy OpenSSL and SSLeay terms; potential GPL incompatibility. The native package now rejects legacy OpenSSL 1.x dependencies. Verify the actual package. |
| OpenSSL 3 | Apache-2.0; GPLv3-compatible alternative. Native recipe pins 3.5.9 and checksums source; ARM compilation and device verification are pending. |
| DejaVu and Noto fonts | Retain installed distribution notices, including applicable font licenses. |
| CA bundle | Verify the source distribution's notices and redistribution terms. |
| SDK / firmware | Verify redistribution rights and exact versions. Firmware libraries must not be copied into public packages. |

The release asset `webzy-VERSION-webos-build-materials.tar.gz` collects fetched archives and relinking inputs. Review its actual contents for completeness; packaging it does not by itself certify compliance. Linux uses distribution-provided shared libraries rather than bundling all runtime dependencies.

## Release checklist

- Inventory every ELF dependency, static archive, font, certificate bundle and its exact version, origin, digest and license.
- Retain original notices and provide corresponding source, modifications, build recipes and any required relinking materials for the actual distributed binaries.
- Verify SDK redistribution terms, the absence of legacy OpenSSL in the final package, and all transitive dependencies. Do not assume an SDK library is redistributable just because it can be linked.
- Test the rebuilt TLS stack against Plex HTTPS and the relay on supported TV models.
- Complete these checks before tagging. The tagged release workflow requires successful builds for both platforms; the separate webOS validation workflow does not publish IPKs.

Upstream references: [FFmpeg legal](https://ffmpeg.org/legal.html), [OpenSSL license](https://www.openssl-library.org/source/license/), [GNU license list](https://www.gnu.org/licenses/license-list.html), [libass](https://github.com/libass/libass), [mpv](https://github.com/mpv-player/mpv), [curl](https://curl.se/docs/copyright.html).

Optional DejaVu Serif and DejaVu Sans Mono subtitle fonts are staged from the host distribution with its copyright notice when available; the packager includes that notice alongside the optional faces. Missing faces use the existing font fallback.
