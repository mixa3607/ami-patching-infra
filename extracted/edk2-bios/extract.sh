#!/usr/bin/env bash
set -euo pipefail
cd -- "$(dirname -- "${BASH_SOURCE[0]}")"
here="$PWD"
root="$(cd ../.. && pwd)"

if [[ -e output ]]; then
  echo "output/ already exists; remove or move it aside before extracting again." >&2
  exit 1
fi

"$root/original/check.sh" edk2-bios.bin

uefiextract="$root/vendor/uefitool-ne/install/uefiextract"
uefimodtools="$root/vendor/uefi-mod-tools/install/uefi-mod-tools"
ne_cli="$root/tools/uefitool-ne-cli/install/uefitool-ne-cli"

for bin in "$uefiextract" "$uefimodtools" "$ne_cli"; do
  if [[ ! -x "$bin" ]]; then
    echo "Missing tool: $bin" >&2
    exit 1
  fi
done

work="$(mktemp -d "$here/.extract.XXXXXX")"
trap 'if [[ $? == 0 ]]; then rm -rf -- "$work"; else echo "Failed extraction retained at $work" >&2; fi' EXIT

mkdir -p "$work/data/partitions"
cp -- "$root/original/files/edk2-bios.bin" "$work/edk2-bios.bin"

"$ne_cli" inspect "$work/edk2-bios.bin" --add-paths --pretty --output "$work/data/inspect.json"

(
  cd "$work/data"
  "$uefiextract" "$work/edk2-bios.bin" all > "$work/data/uefiextract.log" 2>&1
  mv "$work/edk2-bios.bin.dump" "$work/data/edk2-bios.bin.dump"
  mv "$work/edk2-bios.bin.report.txt" "$work/data/edk2-bios.bin.report.txt"
  mv "$work/edk2-bios.bin.guids.csv" "$work/data/edk2-bios.bin.guids.csv"
)

"$uefimodtools" bin split \
  --input "$work/edk2-bios.bin" \
  --table "$here/partitions-table.json" \
  --output "$work/data/partitions"

mv -- "$work/data" "$here/output"
echo "Extracted EDK2 BIOS to $here/output"
