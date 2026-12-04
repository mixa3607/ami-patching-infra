#!/usr/bin/env bash
set -euo pipefail
cd -- "$(dirname -- "${BASH_SOURCE[0]}")"
root="$(cd ../.. && pwd)"

cli="$PWD/install/uefitool-ne-cli"
rom="$root/original/files/ami-bios.bin"
"$root/original/check.sh" ami-bios.bin >/dev/null

work="$(mktemp -d)"
trap 'rm -rf -- "$work"' EXIT

# 1. Inspect detects both NVRAM volumes at expected offsets.
"$cli" inspect "$rom" --add-paths --output "$work/inspect.json"
jq -e '.entities["volume:0x01000000:0x80000"].guid == "FA4974FC-AF1D-4E5D-BDC5-DACD6D27BAEC" and .entities["volume:0x01080000:0x80000"].guid == "FA4974FC-AF1D-4E5D-BDC5-DACD6D27BAEC"' "$work/inspect.json" >/dev/null

# 2. Extract resolves FIT raw file body cleanly.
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
"$cli" extract "$rom" "$work/extract.yaml" "$work/out"
test -s "$work/out/fit.bin"

# 3. Missing GUID fails with non-zero exit code.
cat > "$work/missing.yaml" <<'YAML'
schema_version: 1
outputs:
  - path:
      - kind: region
        subtype: bios
      - kind: file
        guid: 00000000-0000-0000-0000-000000000000
    output: nope.bin
    outputMode: body
YAML
if "$cli" extract "$rom" "$work/missing.yaml" "$work/out2" >/dev/null 2>&1; then
  echo "FAIL: expected non-zero exit for missing GUID" >&2
  exit 1
fi

echo "OK: uefitool-ne-cli smoke tests passed."
