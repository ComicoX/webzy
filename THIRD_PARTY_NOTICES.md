# Third-party notices

- **PlxNative** — Starfish ABI and buffer-feed payload research adapted from the source of PlxNative, copyright 2026 Gleb Linnik, GPL-3.0-or-later. Attribution is preserved in the native playback source files.
- **PlxNative private ASS facade and build recipe** — copyright 2026 Gleb Linnik, GPL-3.0-or-later, in `third_party/plx-ass/` with upstream license and exact dependency pins. Its locally built libass, FreeType, HarfBuzz, FriBidi and libunibreak stack is governed by the corresponding upstream licenses.
- **Open Watch Party** — protocol specification and conformance data from https://github.com/edde746/openwatchparty. The unmodified test vectors are Apache-2.0; see `tests/vectors/NOTICE` and `tests/vectors/LICENSE-openwatchparty`.
- **SDL2, SDL2_ttf, SDL2_image, libcurl, OpenSSL, libmpv and FFmpeg** — external dependencies, governed by their respective upstream licenses and distribution terms. Desktop builds use system libraries; native builds use a locally built FFmpeg subset, a private OpenSSL 3.5.9 (Apache-2.0) and curl 8.23.0 (curl license) stack, and target SDK libraries. The exact source URLs, digests and build options are in `scripts/build-tls-webos.sh`. The tag workflow collects dependency inventories and build materials; public binary publication still requires the checks in [dependency licensing](docs/dependency-licensing.md).
- **DejaVu fonts** — the native package includes a locally installed font and its license notice; the source repository does not distribute the font.

The webOS SDK and television firmware are external dependencies, not part of this repository. Before redistributing an IPK, verify licensing and corresponding-source obligations for all staged libraries and toolchain components. See [release process](docs/releases.md).

See [dependency licensing review](docs/dependency-licensing.md) for the expected licenses, exact-artifact verification requirements and release checklist.

Windows tagged releases use the coherent MSYS2 UCRT64 shared-library closure, including SDL2-compat/SDL3 when applicable, libarchive and the MinGW compiler runtime. Each release includes a Windows DLL/package inventory and a separate build-materials archive with matching MSYS2 source archives, their signatures, installed notices and first-party relinking inputs. The CI CA bundle is extracted from the installed MSYS2 public CA package; no proprietary system font or Windows system DLL is bundled. Review the actual materials for any further corresponding-source and notice obligations before tagging.

### Native HDR and Dolby compatibility protocol references

The Starfish buffer-feed HDR/Dolby payload field names and metadata API are informed by [Kodi 21.3 Starfish video codec](https://github.com/xbmc/xbmc/blob/21.3-Omega/xbmc/cores/VideoPlayer/DVDCodecs/Video/DVDVideoCodecStarfish.cpp) (Copyright 2023 Team Kodi, GPL-2.0-or-later). LG's [deviceInfo documentation](https://webostv.developer.lge.com/develop/references/deviceinfo) describes device capabilities; [Shaka Player webOS platform support](https://github.com/shaka-project/shaka-player) and [lgtv-stremio](https://github.com/CasperEngl/lgtv-stremio/blob/main/docs/dolby-vision.md) are interoperability references. These projects are not bundled as new dependencies. Firmware support, metadata units and playback output require device verification.
