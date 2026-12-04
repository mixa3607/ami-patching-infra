#!/usr/bin/env bash
set -euo pipefail
cd -- "$(dirname -- "${BASH_SOURCE[0]}")"
root="$(cd ../.. && pwd)"

ne_cli="$root/tools/uefitool-ne-cli/install/uefitool-ne-cli"
oe_cli="$PWD/install/uefitool-oe-cli"
rom="$root/original/files/ami-bios.bin"
"$root/original/check.sh" ami-bios.bin >/dev/null

work="$(mktemp -d)"
trap 'rm -rf -- "$work"' EXIT

# 1. Extract FIT body and re-apply it unchanged via uefitool-oe-cli.
cat > "$work/extract.yaml" <<'YAML'
schema_version: 1
outputs:
  - path:
      - kind: region
        subtype: bios
      - kind: volume
        fsGuid: 61C0F511-A691-4F54-974F-B9A42172CE53
      - kind: file
        guid: B52282EE-9B66-44B9-B1CF-7E5040F787C1
        subtype: raw
    output: fit.bin
    outputMode: body
YAML
"$ne_cli" extract "$rom" "$work/extract.yaml" "$work"

cat > "$work/apply.yaml" <<'YAML'
schema_version: 1
operations:
  - name: fit-roundtrip
    action: replace
    path:
      - kind: region
        subtype: bios
      - kind: volume
        fsGuid: 61C0F511-A691-4F54-974F-B9A42172CE53
      - kind: file
        guid: B52282EE-9B66-44B9-B1CF-7E5040F787C1
        subtype: raw
    input: fit.bin
    inputMode: body
YAML
"$oe_cli" apply "$rom" "$work/apply.yaml" "$work/out.rom"
test "$(stat -c '%s' "$work/out.rom")" -eq 33554432

# 2. Refuses to overwrite existing output image.
if "$oe_cli" apply "$rom" "$work/apply.yaml" "$work/out.rom" >/dev/null 2>&1; then
  echo "FAIL: expected refusal to overwrite existing output" >&2
  exit 1
fi

echo "OK: uefitool-oe-cli smoke tests passed."
