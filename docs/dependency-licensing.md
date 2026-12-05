# Dependency licensing and distribution

Before distributing binaries, verify the licenses and corresponding source of the actual packaged dependencies. See [third-party notices](../THIRD_PARTY_NOTICES.md).

| Component | Expected license / required verification |
| --- | --- |
| Webzy / PlxNative-derived code | GPL-3.0-or-later; retain notices and corresponding source. |
| Open Watch Party test vectors | Apache-2.0; retain included license and notice. |
| FFmpeg | Current configure script does not enable GPL or nonfree options; LGPL-2.1-or-later expected. Verify generated configuration and exact source. Static linking requires a compliant relinking mechanism or other applicable license compliance path. |
| SDL2, SDL2_image, SDL2_ttf | zlib license; inspect optional dependencies separately. |
| libmpv | GPL or LGPL depending on build; verify actual desktop distribution. |
| libass / HarfBuzz / FriBidi / FreeType / libunibreak | ISC / MIT / LGPL-2.1-or-later / FreeType License or GPL / zlib-style respectively; retain exact pinned dependency notices and source as required. |
| libcurl | curl license; webOS links the private OpenSSL 3 stack. |
| OpenSSL 1.1 | Legacy OpenSSL/SSLeay terms; do not package OpenSSL 1.x. |
| OpenSSL 3 | Apache-2.0; GPLv3-compatible. |
| DejaVu and Noto fonts | Retain installed distribution notices, including applicable font licenses. |
| CA bundle | Verify the source distribution's notices and redistribution terms. |
| SDK / firmware | Verify redistribution rights and exact versions. Firmware libraries must not be copied into public packages. |

Review `webzy-VERSION-webos-build-materials.tar.gz` in the linked `sources-vVERSION` companion release for complete source and relinking inputs. The main release uses GitHub’s automatic tagged Webzy source archives. Keep the companion publicly available alongside the distributed binaries. Linux uses distribution-provided shared libraries.

## Release checklist

- Inventory every ELF dependency, static archive, font, certificate bundle and its exact version, origin, digest and license.
- Retain original notices and provide corresponding source, modifications, build recipes and any required relinking materials for the actual distributed binaries.
- Verify SDK redistribution terms, the absence of legacy OpenSSL in the final package, and all transitive dependencies. Do not assume an SDK library is redistributable just because it can be linked.
- Test the rebuilt TLS stack against Plex HTTPS and the relay on supported TV models.
- Complete these checks before tagging. The tagged release workflow requires successful builds for all three platforms; the separate webOS validation workflow does not publish IPKs.

Upstream references: [FFmpeg legal](https://ffmpeg.org/legal.html), [OpenSSL license](https://www.openssl-library.org/source/license/), [GNU license list](https://www.gnu.org/licenses/license-list.html), [libass](https://github.com/libass/libass), [mpv](https://github.com/mpv-player/mpv), [curl](https://curl.se/docs/copyright.html).

Include the font copyright notice for optional DejaVu Serif and Sans Mono faces.

Windows development scripts use MSYS2 UCRT64 target packages (SDL2, SDL2_ttf, SDL2_image, libmpv and its FFmpeg dependencies, libcurl, OpenSSL, libass, libarchive and compiler runtimes) and a packaged public CA trust bundle. The local runtime stage is not a distributable binary release: review the actual transitive DLL closure, package versions, license notices, corresponding sources/build materials and font rights before publishing. Do not ship Windows system libraries or proprietary fonts. The cross toolchain is installed separately by the developer; no SDK binaries or dependency DLLs belong in a source handoff.

Windows release-candidate packaging requires an explicitly selected public CA bundle, excludes the local-development marker and validates the package contract. In the tagged workflow the CA bundle is extracted from the freshly installed MSYS2 public CA package, with no developer/host trust fallback and no locally installed font. `scripts/collect-windows-release-materials.sh` maps each staged DLL byte-for-byte to the owning UCRT64 package, records installed package versions/license metadata and DLL hashes, downloads the exact matching signed MSYS2 source-only tarballs (including split package bases, literal tilde versions, and compiler/CRT/CA sources), verifies detached signatures with GnuPG and a private copy of the installed MSYS2 public keyring and trust database (valid signatures and full or ultimate trust required; no verification state or private keys included), and retains installed notices plus first-party link commands and object files in the release build-materials archive. The collector validates all package bases and exact source filenames before downloads, preserves literal MSYS2 tilde versions, and reports numbered fetch and verification milestones. Missing packages, source archives or signatures fail the release. The publisher requires the inventory, source archive, separate notices archive and validated ZIP/manifest as build-job inputs. The source companion publishes the full build-material archive (including notices and inventories), not the duplicate standalone reports. This is a compliance aid, not a legal determination: inspect source tarballs, embedded/static dependencies, patches, configuration, additional notices and any required relinking materials before tagging, including the independently linked updater helper. MSYS2 is rolling-release, so the exact package versions can change between tags. The source-only tarballs are not necessarily a complete corresponding-source bundle for every embedded dependency. Do not publish until the exact dependency redistribution review is complete.
