#!/usr/bin/env bash
# Collect the exact MSYS2 package sources and installed notices for the staged DLLs.
# The maintainer must still review license obligations and any embedded dependencies.
set -euo pipefail
export LC_ALL=C
source "$(dirname "$0")/common.sh"
[[ "${MSYSTEM:-}" == UCRT64 ]] || die 'Run in a native UCRT64 shell.'
[[ $# == 1 && "$1" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || die 'usage: collect-windows-release-materials.sh VERSION'
version="$1"
command -v cmp >/dev/null 2>&1 || die "Missing cmp; install MSYS2 diffutils (pacman -S --needed diffutils)."
cd "$ROOT"
prefix="${MINGW_PREFIX:-/ucrt64}"
build=build/windows-native
portable="$build/portable"
[[ -f "$portable/.webzy-portable-bundle" && ! -e "$portable/.webzy-development-bundle" ]] || die 'Release staging required.'
[[ ! -e "$portable/appfont.ttf" ]] || die 'CI release must not include a locally installed font.'
[[ "$(cat "$build/webzy-version.txt" | tr -d '\r')" == "$version" ]] || die 'Version mismatch.'
mkdir -p dist
scratch="$(mktemp -d)"
trap 'rm -rf "$scratch"' EXIT
mkdir -p "$scratch/sources" "$scratch/notices" "$scratch/package-info"
owner() { pacman -Qoq "$1"; }
# Only collect source for packages actually shipped and the compiler/static CRT
# inputs used by the standalone updater. No unrelated SDK binaries are copied.
shopt -s nullglob nocaseglob
packages=()
printf 'File\tPackage\tSHA256\n' > "$scratch/runtime.tsv"
for dll in "$portable"/*.dll; do
  name="${dll##*/}"
  sdk="$prefix/bin/$name"
  [[ -f "$sdk" ]] || die "Missing SDK DLL: $name"
  if cmp -s "$dll" "$sdk"; then
    :
  else
    status=$?
    if [[ "$status" == 1 ]]; then
      die "Staged DLL differs from SDK: $name"
    fi
    die "Cannot compare staged DLL with SDK: $name (cmp exit $status); check MSYS2 diffutils and file access."
  fi
  pkg="$(owner "$sdk")"
  packages+=("$pkg")
  printf '%s\t%s\t%s\n' "$name" "$pkg" "$(sha256sum "$dll" | cut -d' ' -f1)" >> "$scratch/runtime.tsv"
done
[[ ${#packages[@]} -gt 0 ]] || die 'No staged DLLs.'
# Include the certificate data and toolchain inputs, even if not DLL imports.
packages+=(mingw-w64-ucrt-x86_64-ca-certificates mingw-w64-ucrt-x86_64-p11-kit mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-headers)
for input in "$(g++ -print-file-name=libstdc++.a)" "$(g++ -print-file-name=libgcc.a)" "$(g++ -print-file-name=crt2.o)" "$(g++ -print-file-name=libucrt.a)" "$(g++ -print-file-name=libwinpthread.a)"; do
  input="$(realpath "$(cygpath -au "$input")")"
  [[ -f "$input" ]] || die "Missing static link input: $input"
  packages+=("$(owner "$input")")
done
mapfile -t packages < <(printf '%s\n' "${packages[@]}" | sort -u)
pacman -Q > "$scratch/installed-packages.txt"
sha256sum "$portable/ca-bundle.crt" > "$scratch/ca-bundle-sha256.txt"
cp LICENSE THIRD_PARTY_NOTICES.md "$scratch/"
cp "$build/CMakeCache.txt" "$scratch/"
# Retain exact link commands and first-party object/relink inputs, like webOS.
ninja -C "$build" -t commands webzy webzy-updater > "$scratch/link-commands.txt"
mkdir -p "$scratch/relink"
cp -r "$build/CMakeFiles/webzy.dir" "$build/CMakeFiles/webzy-updater.dir" "$scratch/relink/"
cp "$build/libwebzy_core.a" "$scratch/relink/"
db="$(cygpath -au "$(pacman-conf DBPath)")"
printf 'Package\tVersion\tSource URL\tSHA256\n' > "$scratch/sources.tsv"
for pkg in "${packages[@]}"; do
  [[ "$pkg" =~ ^mingw-w64-ucrt-x86_64-[A-Za-z0-9._+\-]+$ ]] || die "Unexpected package owner: $pkg"
  installed="$(pacman -Q "$pkg")"
  ver="${installed#* }"
  # The local pacman database records pkgbase separately for split packages.
  base=''
  for desc in "$db"/local/"$pkg"-*/desc; do
    if [[ "$(awk '/^%NAME%$/{getline;print;exit}' "$desc")" == "$pkg" && "$(awk '/^%VERSION%$/{getline;print;exit}' "$desc")" == "$ver" ]]; then
      base="$(awk '/^%BASE%$/{getline;print;exit}' "$desc")"
      break
    fi
  done
  [[ -n "$base" ]] || die "Cannot determine installed source package base for $pkg ($ver)"
  base="${base/mingw-w64-ucrt-x86_64-/mingw-w64-}"
  archive="$base-${ver##*:}.src.tar.zst"
  [[ "$archive" =~ ^mingw-w64-[A-Za-z0-9._+\-]+\.src\.tar\.zst$ ]] || die "Invalid source archive name: $archive"
  url="https://repo.msys2.org/mingw/sources/$archive"
  if [[ ! -s "$scratch/sources/$archive" ]]; then
    echo "Fetching exact source for $pkg ($ver): $archive"
    curl --fail --location --proto "=https" --proto-redir "=https" --cacert "$portable/ca-bundle.crt" --retry 3 --connect-timeout 20 --max-time 600 --output "$scratch/sources/$archive" "$url"
    curl --fail --location --proto "=https" --proto-redir "=https" --cacert "$portable/ca-bundle.crt" --retry 3 --connect-timeout 20 --max-time 120 --output "$scratch/sources/$archive.sig" "$url.sig"
    pacman-key --verify "$scratch/sources/$archive.sig" "$scratch/sources/$archive"
    tar -tf "$scratch/sources/$archive" >/dev/null
  fi
  printf '%s\t%s\t%s\t%s\n' "$pkg" "$ver" "$url" "$(sha256sum "$scratch/sources/$archive" | cut -d' ' -f1)" >> "$scratch/sources.tsv"
  pacman -Qi "$pkg" > "$scratch/package-info/$pkg.txt"
  # Retain the package-provided notices, without flattening their filenames.
  pacman -Ql "$pkg" | while IFS= read -r line; do
    path="${line#* }"
    case "$path" in
      "$prefix/share/licenses/"*|"$prefix/share/doc/"*LICENSE*|"$prefix/share/doc/"*COPYING*|"$prefix/share/doc/"*NOTICE*)
        if [[ -f "$path" ]]; then
          dest="$scratch/notices/$pkg/${path#"$prefix/"}"
          mkdir -p "$(dirname "$dest")"
          cp -L "$path" "$dest"
        fi;;
    esac
  done
done
cp "$scratch/runtime.tsv" "dist/webzy-$version-windows-runtime-dependencies.tsv"
cp "$scratch/sources.tsv" "dist/webzy-$version-windows-source-inventory.tsv"
# Keep a small, separately downloadable notice archive beside the larger sources.
tar -czf "dist/webzy-$version-windows-notices.tar.gz" -C "$scratch" LICENSE THIRD_PARTY_NOTICES.md notices package-info runtime.tsv sources.tsv
# Source archives are already compressed. Use a single tar (GitHub's asset
# limit is 2 GiB); fail rather than silently dropping any source materials.
asset="dist/webzy-$version-windows-build-materials.tar"
tar -cf "$asset" -C "$scratch" .
[[ $(wc -c < "$asset") -lt 2147483648 ]] || die 'Windows build materials exceed GitHub asset limit; split the archive before release.'
tar -tf "$asset" >/dev/null
