#!/usr/bin/env bash
set -euo pipefail
cd -- "$(dirname -- "${BASH_SOURCE[0]}")"

mkdir -p files
work="$(mktemp -d .fetch.XXXXXX)"
trap 'rm -rf -- "$work"' EXIT

fetch_entry() {
  local path="$1" sha="$2" url="$3" archive_sha="$4" archive_entry="$5"

  if [[ -f "files/$path" ]] && [[ "$(sha256sum "files/$path" | cut -d' ' -f1)" == "$sha" ]]; then
    echo "Present: $path"
    return
  fi

  echo "Downloading $path from $url"
  local tmp="$work/$(basename "$path").download"
  curl -fL --retry 3 -o "$tmp" "$url"

  if [[ "$archive_entry" != "null" && -n "$archive_entry" ]]; then
    if [[ "$archive_sha" != "null" && -n "$archive_sha" ]]; then
      local got_archive
      got_archive="$(sha256sum "$tmp" | cut -d' ' -f1)"
      if [[ "$got_archive" != "$archive_sha" ]]; then
        echo "FAIL: archive SHA-256 mismatch for $url (expected $archive_sha, got $got_archive)" >&2
        exit 1
      fi
    fi
    unzip -p "$tmp" "$archive_entry" > "$work/$path"
    mv -- "$work/$path" "files/$path"
  else
    mv -- "$tmp" "files/$path"
  fi
}

if [[ "$#" -gt 0 ]]; then
  for target in "$@"; do
    row="$(jq -r --arg p "$target" '.files[] | select(.path == $p) | [.path, .sha256, .url, (.archiveSha256 // "null"), (.archiveEntry // "null")] | @tsv' manifest.json)"
    if [[ -z "$row" ]]; then
      echo "FAIL: unknown manifest entry: $target" >&2
      exit 1
    fi
    IFS=$'\t' read -r path sha url archive_sha archive_entry <<< "$row"
    fetch_entry "$path" "$sha" "$url" "$archive_sha" "$archive_entry"
  done
  ./check.sh "$@"
else
  while IFS=$'\t' read -r path sha url archive_sha archive_entry; do
    fetch_entry "$path" "$sha" "$url" "$archive_sha" "$archive_entry"
  done < <(jq -r '.files[] | [.path, .sha256, .url, (.archiveSha256 // "null"), (.archiveEntry // "null")] | @tsv' manifest.json)
  ./check.sh
fi
