#!/usr/bin/env bash
set -euo pipefail

script_dir="$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)"
repo_root="$(CDPATH='' cd -- "$script_dir/../.." && pwd)"
cd "$script_dir"

"$repo_root/original/check.sh" megaracsp-bmc.bin

uefimodtools="$repo_root/vendor/uefi-mod-tools/install/uefi-mod-tools"
if [[ ! -x "$uefimodtools" ]]; then
  echo "Missing built dependency: $uefimodtools" >&2
  exit 1
fi

if [[ -n "${REPO_GIT_REF:-}" ]]; then
  patch_version="$REPO_GIT_REF"
else
  patch_version="$(git -C "$repo_root" tag --points-at HEAD 2>/dev/null | head -n 1 | tr -d '+' || true)"
  if [[ -z "$patch_version" ]]; then
    patch_version="$(git -C "$repo_root" rev-parse --short HEAD 2>/dev/null || echo 'dev')"
  fi
fi

version="$(tr -d '\r\n' < "$script_dir/version.txt")"
case "$version" in
  [0-9][0-9]) ;;
  *) printf 'version.txt must contain exactly two digits: %s\n' "$version" >&2; exit 1 ;;
esac

build_dir="$script_dir/build/$patch_version"
image_name="IMB760_BMC_mixa3607_mod-$version-$patch_version.bin"
rm -rf "$build_dir"
mkdir -p "$build_dir"

source_date_epoch="${SOURCE_DATE_EPOCH:-$(git -C "$repo_root" show -s --format=%ct HEAD 2>/dev/null || echo 0)}"

cache_args=()
if [[ -n "${DOCKER_BUILDX_CACHE_FROM:-}" ]]; then
  cache_args+=(--cache-from "$DOCKER_BUILDX_CACHE_FROM")
fi
if [[ -n "${DOCKER_BUILDX_CACHE_TO:-}" ]]; then
  cache_args+=(--cache-to "$DOCKER_BUILDX_CACHE_TO")
fi

docker buildx build --progress=plain --platform linux/amd64 \
  "${cache_args[@]}" \
  --build-context deno_ws="$repo_root/tools/deno" \
  --build-context uefi_mod_tools="$repo_root/vendor/uefi-mod-tools/install" \
  --build-context orig="$repo_root/original/files" \
  --build-arg "REPO_GIT_REF=$patch_version" \
  --build-arg "SOURCE_DATE_EPOCH=$source_date_epoch" \
  --output "type=local,dest=$build_dir" \
  .

sha256sum "$build_dir/$image_name" "$build_dir/manifest.json"
