#!/usr/bin/env bash
set -euo pipefail
cd -- "$(dirname -- "${BASH_SOURCE[0]}")"
here="$PWD"
root="$(cd ../.. && pwd)"

if [[ -e output ]]; then
  echo "output/ already exists; remove or move it aside before extracting again." >&2
  exit 1
fi

"$root/original/check.sh" ami-bios.bin

uefiextract="$root/vendor/uefitool-ne/install/uefiextract"
ifrextractor="$root/vendor/ifrextractor/install/ifrextractor"
ne_cli="$root/tools/uefitool-ne-cli/install/uefitool-ne-cli"

for bin in "$uefiextract" "$ifrextractor" "$ne_cli"; do
  if [[ ! -x "$bin" ]]; then
    echo "Missing tool: $bin" >&2
    exit 1
  fi
done

work="$(mktemp -d "$here/.extract.XXXXXX")"
trap 'if [[ $? == 0 ]]; then rm -rf -- "$work"; else echo "Failed extraction retained at $work" >&2; fi' EXIT

mkdir -p "$work/data"
cp -- "$root/original/files/ami-bios.bin" "$work/ami-bios.bin"

"$ne_cli" inspect "$work/ami-bios.bin" --add-paths --pretty --output "$work/data/inspect.json"

(
  cd "$work/data"
  "$uefiextract" "$work/ami-bios.bin" all > "$work/data/uefiextract.log" 2>&1
  mv "$work/ami-bios.bin.dump" "$work/data/ami-bios.bin.dump"
  mv "$work/ami-bios.bin.report.txt" "$work/data/ami-bios.bin.report.txt"
  mv "$work/ami-bios.bin.guids.csv" "$work/data/ami-bios.bin.guids.csv"
)

ifr_count=0
while IFS= read -r -d '' sec_dir; do
  [[ -f "$sec_dir/header.bin" && -f "$sec_dir/body.bin" ]] || continue
  cat "$sec_dir/header.bin" "$sec_dir/body.bin" > "$sec_dir/.section.sct"
  if "$ifrextractor" "$sec_dir/.section.sct" verbose >/dev/null 2>&1; then
    for ifr in "$sec_dir"/.section.sct.*.uefi.ifr.txt; do
      [[ -f "$ifr" ]] || continue
      suffix="${ifr#"$sec_dir"/.section.sct.}"
      mv -- "$ifr" "$sec_dir/$suffix"
      ifr_count=$((ifr_count + 1))
    done
  fi
  rm -f -- "$sec_dir/.section.sct"
done < <(find "$work/data/ami-bios.bin.dump" -type d -name '*PE32 image section' -print0)

mv -- "$work/data" "$here/output"
echo "Extracted AMI BIOS to $here/output ($ifr_count IFR text files)."
