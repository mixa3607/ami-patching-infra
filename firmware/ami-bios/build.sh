#!/usr/bin/env bash
set -euo pipefail

script_dir="$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)"
repo_root="$(CDPATH='' cd -- "$script_dir/../.." && pwd)"
cd "$script_dir"

"$repo_root/original/check.sh" ami-bios.bin AfuEfix64.efi

for required in \
  "$repo_root/tools/uefitool-ne-cli/install/uefitool-ne-cli" \
  "$repo_root/tools/uefitool-oe-cli/install/uefitool-oe-cli" \
  "$repo_root/vendor/ifrextractor/install/ifrextractor" \
  "$repo_root/vendor/uefi-mod-tools/install/uefi-mod-tools" \
  "$repo_root/vendor/cpumicrocodes/install/lga4189/manifest.sha256"; do
  if [[ ! -e "$required" ]]; then
    echo "Missing built dependency: $required" >&2
    exit 1
  fi
done

if [[ -n "${REPO_GIT_REF:-}" ]]; then
  patch_version="$REPO_GIT_REF"
else
  patch_version="$(git -C "$repo_root" tag --points-at HEAD 2>/dev/null | head -n 1 | tr -d '+' || true)"
  if [[ -z "$patch_version" ]]; then
    patch_version="$(git -C "$repo_root" rev-parse --short HEAD 2>/dev/null || echo 'dev')"
  fi
fi

build_dir="$script_dir/build/$patch_version"
rm -rf "$build_dir"
mkdir -p "$build_dir"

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
  --build-context ne_cli="$repo_root/tools/uefitool-ne-cli/install" \
  --build-context oe_cli="$repo_root/tools/uefitool-oe-cli/install" \
  --build-context ifrextractor="$repo_root/vendor/ifrextractor/install" \
  --build-context uefi_mod_tools="$repo_root/vendor/uefi-mod-tools/install" \
  --build-context mcodes="$repo_root/vendor/cpumicrocodes/install/lga4189" \
  --build-context orig="$repo_root/original/files" \
  --build-arg "REPO_GIT_REF=$patch_version" \
  --output "type=local,dest=$build_dir" \
  -f "$script_dir/Dockerfile" \
  .

image_name="IMB760_BIOS_AMI_mixa3607_mod-$patch_version.rom"
iso_name="IMB760_BIOS_AMI_mixa3607_mod-$patch_version.iso"
sha256sum "$build_dir/$image_name" "$build_dir/$iso_name"
