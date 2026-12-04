#!/usr/bin/env bash
set -euo pipefail
cd -- "$(dirname -- "${BASH_SOURCE[0]}")"

if [[ ! -d files ]]; then
  echo "FAIL: original/files/ is missing. Run ./original/fetch.sh first." >&2
  exit 1
fi

errors=0

check_entry() {
  local path="$1" expected_size="$2" expected_sha="$3"
  local full="files/$path"

  if [[ -L "$full" ]]; then
    echo "FAIL: symlink not allowed: $path" >&2
    errors=$((errors + 1))
    return
  fi
  if [[ ! -f "$full" ]]; then
    echo "FAIL: missing file: $path" >&2
    errors=$((errors + 1))
    return
  fi

  local actual_size
  actual_size="$(stat -c '%s' "$full")"
  if [[ "$actual_size" != "$expected_size" ]]; then
    echo "FAIL: size mismatch for $path (expected $expected_size, got $actual_size)" >&2
    errors=$((errors + 1))
    return
  fi

  local actual_sha
  actual_sha="$(sha256sum "$full" | cut -d' ' -f1)"
  if [[ "$actual_sha" != "$expected_sha" ]]; then
    echo "FAIL: SHA-256 mismatch for $path (expected $expected_sha, got $actual_sha)" >&2
    errors=$((errors + 1))
  fi
}

if [[ "$#" -gt 0 ]]; then
  for target in "$@"; do
    row="$(jq -r --arg p "$target" '.files[] | select(.path == $p) | [.path, (.size | tostring), .sha256] | @tsv' manifest.json)"
    if [[ -z "$row" ]]; then
      echo "FAIL: unknown manifest entry: $target" >&2
      errors=$((errors + 1))
      continue
    fi
    IFS=$'\t' read -r p s h <<< "$row"
    check_entry "$p" "$s" "$h"
  done
  if [[ "$errors" -gt 0 ]]; then
    exit 1
  fi
  echo "OK: verified $# requested file(s)."
  exit 0
fi

count=0
while IFS=$'\t' read -r p s h; do
  check_entry "$p" "$s" "$h"
  count=$((count + 1))
done < <(jq -r '.files[] | [.path, (.size | tostring), .sha256] | @tsv' manifest.json)

while IFS= read -r -d '' found; do
  rel="${found#files/}"
  if [[ -L "$found" ]]; then
    echo "FAIL: symlink not allowed: $rel" >&2
    errors=$((errors + 1))
    continue
  fi
  if ! jq -e --arg p "$rel" '.files[] | select(.path == $p)' manifest.json >/dev/null; then
    echo "FAIL: unexpected file in original/files/: $rel" >&2
    errors=$((errors + 1))
  fi
done < <(find files -mindepth 1 \( -type f -o -type l \) -print0)

if [[ "$errors" -gt 0 ]]; then
  exit 1
fi
echo "OK: $count baseline files verified (size and SHA-256 match)."
