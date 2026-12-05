#!/usr/bin/env bash
# Publish the source companion before exposing the stable binary release.
set -euo pipefail
[[ $# == 2 && "$1" =~ ^v(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)$ ]] || { echo 'usage: publish-release.sh vVERSION STAGING' >&2; exit 1; }
tag="$1"; stage="$2"; version="${tag#v}"
: "${GH_REPO:?GitHub repository required}"
source_tag="sources-$tag"
commit="$(git rev-parse HEAD)"
notes="$stage/release-notes.md"
(cd "$stage/release-assets" && sha256sum -c "webzy-$version-SHA256SUMS.txt")
(cd "$stage/release-sources" && sha256sum -c "webzy-$version-source-SHA256SUMS.txt")
# Drafts may be retried, but never mutate a published stable release.
if gh release view "$tag" --json isDraft -q .isDraft > "$stage/stable-state" 2>/dev/null; then
  [[ "$(cat "$stage/stable-state")" == true ]] || { echo 'Release already published; refusing to mutate it' >&2; exit 1; }
fi
# Only allow the source companion tag at the exact same source commit.
check_source_tag() {
  local refs resolved
  refs="$(git ls-remote --tags origin "refs/tags/$source_tag" "refs/tags/$source_tag^{}")"
  if [[ -z "$refs" ]]; then [[ "$1" == optional ]]; return; fi
  resolved="$(awk -v ref="refs/tags/$source_tag^{}" '$2==ref {print $1}' <<< "$refs")"
  if [[ -z "$resolved" ]]; then resolved="$(awk -v ref="refs/tags/$source_tag" '$2==ref {print $1}' <<< "$refs")"; fi
  [[ "$resolved" == "$commit" ]] || { echo 'Source companion tag points to another commit' >&2; exit 1; }
}
check_source_tag optional
# Reject stale draft assets rather than leave unrelated files visible on publish.
check_names() {
  gh release view "$1" --json assets --jq '.assets[].name' > "$stage/asset-names"
  while IFS= read -r name; do
    [[ -z "$name" ]] && continue
    [[ "$name" != */* && -f "$2/$name" ]] || { echo "Unexpected existing asset: $name" >&2; exit 1; }
  done < "$stage/asset-names"
}
if gh release view "$source_tag" --json isDraft -q .isDraft > "$stage/source-state" 2>/dev/null; then
  if [[ "$(cat "$stage/source-state")" == true ]]; then
    check_names "$source_tag" "$stage/release-sources"
    gh release upload "$source_tag" "$stage/release-sources/"* --clobber
    gh release edit "$source_tag" --draft=false --prerelease --latest=false
  fi
else
  gh release create "$source_tag" "$stage/release-sources/"* --target "$commit" \
    --title "Webzy $version — dependency sources" --draft --prerelease --latest=false \
    --notes "Exact bundled dependency sources, notices and relinking materials for [Webzy $version](https://github.com/$GH_REPO/releases/tag/$tag). This is not an installable release. Webzy's own source is in the automatic archives of the stable tag."
  gh release edit "$source_tag" --draft=false --prerelease --latest=false
fi
check_source_tag required
# A retry must reuse the same verified materials; never replace a published
# companion with newly collected rolling-release SDK inputs.
gh api "repos/$GH_REPO/releases/tags/$source_tag" > "$stage/source-release.json"
python3 - "$stage/source-release.json" "$stage/release-sources" <<'PY'
import hashlib, json, sys
from pathlib import Path
release = json.loads(Path(sys.argv[1]).read_text())
if release['draft'] or not release['prerelease']:
    sys.exit('Source companion is not a public non-stable release')
actual = {a['name']: a.get('digest') for a in release['assets']}
expected = {}
for path in Path(sys.argv[2]).iterdir():
    with path.open('rb') as stream:
        expected[path.name] = 'sha256:' + hashlib.file_digest(stream, 'sha256').hexdigest()
if actual != expected:
    sys.exit('Published source companion assets do not match this build; use the original artifacts or a new release version')
PY
if [[ -s "$stage/stable-state" ]]; then
  check_names "$tag" "$stage/release-assets"
  gh release upload "$tag" "$stage/release-assets/"* --clobber
else
  gh release create "$tag" "$stage/release-assets/"* --verify-tag --notes-file "$notes" --title "Webzy $version" --draft
fi
gh release edit "$tag" --notes-file "$notes" --draft=false --latest
