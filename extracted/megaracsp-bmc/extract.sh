#!/usr/bin/env bash
set -euo pipefail
cd -- "$(dirname -- "${BASH_SOURCE[0]}")"
here="$PWD"
root="$(cd ../.. && pwd)"

if [[ -e output ]]; then
  echo "output/ already exists; remove or move it aside before extracting again." >&2
  exit 1
fi

"$root/original/check.sh" megaracsp-bmc.bin

uefimodtools="$root/vendor/uefi-mod-tools/install/uefi-mod-tools"
if [[ ! -x "$uefimodtools" ]]; then
  echo "Missing tool: $uefimodtools" >&2
  exit 1
fi

work="$(mktemp -d "$here/.extract.XXXXXX")"
trap 'if [[ $? == 0 ]]; then rm -rf -- "$work"; else echo "Failed extraction retained at $work" >&2; fi' EXIT

mkdir -p "$work/data/partitions"
"$uefimodtools" bin split \
  --input "$root/original/files/megaracsp-bmc.bin" \
  --table "$here/partitions.json" \
  --output "$work/data/partitions"

docker buildx build --progress=plain --platform linux/amd64 \
  --build-context parts="$work/data/partitions" \
  --output "type=local,dest=$work/data" \
  .

mv -- "$work/data" "$here/output"
echo "Extracted MegaRAC SP BMC to $here/output"
