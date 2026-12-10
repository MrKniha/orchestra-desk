#!/usr/bin/env bash
# Writes the unsigned update manifest for a release (spec 14.5); od-update-sign signs it.
#   packaging/make-manifest.sh <version> <channel> <download-base-url> <packages-dir> [notes-file]
# Package files are matched by extension: .msi (windows-x64), -arm64.dmg / .dmg (macos-arm64),
# .AppImage (linux-x86_64-appimage), .deb (linux-x86_64-deb).
set -euo pipefail
version=$1 channel=$2 base=${3%/} dir=$4 notes=${5:-}
entry() {  # <platform> <file>
  local f=$2
  printf '    "%s": {"url": "%s/%s", "sha256": "%s", "size": %s}' "$1" "$base" "$(basename "$f")" \
    "$(sha256sum "$f" | cut -d' ' -f1)" "$(stat -c %s "$f")"
}
entries=()
for f in "$dir"/*; do
  case "$f" in
    *.msi) entries+=("$(entry windows-x64 "$f")") ;;
    *.dmg) entries+=("$(entry macos-arm64 "$f")") ;;
    *.AppImage) entries+=("$(entry linux-x86_64-appimage "$f")") ;;
    *.deb) entries+=("$(entry linux-x86_64-deb "$f")") ;;
  esac
done
[ ${#entries[@]} -gt 0 ] || { echo "no packages in $dir" >&2; exit 1; }
text="Orchestra Desk $version"
[ -n "$notes" ] && text=$(cat "$notes")
json_notes=$(printf '%s' "$text" | sed -e 's/\\/\\\\/g' -e 's/"/\\"/g' | awk 'BEGIN{ORS="\\n"} {print}' | sed 's/\\n$//')
{
  printf '{\n  "schema": 1,\n  "channel": "%s",\n  "version": "%s",\n  "minimumVersion": "0.1.0",\n' "$channel" "$version"
  printf '  "released": "%s",\n  "notes": {"en": "%s"},\n  "packages": {\n' "$(date -u +%F)" "$json_notes"
  (IFS=$'\n'; printf '%s' "${entries[*]}" | sed '$!s/$/,/')
  printf '\n  }\n}\n'
}
