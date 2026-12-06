#!/usr/bin/env bash
set -euo pipefail
cd -- "$(dirname -- "${BASH_SOURCE[0]}")"

repo="https://github.com/mixa3607/uefi-mod-tools.git"
commit="89c61bf8f7d6bbff3323ba64595b0efb9d36bc3f"

if [[ -x install/uefi-mod-tools ]]; then
  echo "vendor/uefi-mod-tools already installed."
  exit 0
fi

if [[ ! -d sources/.git ]]; then
  rm -rf sources
  git init -q sources
  git -C sources remote add origin "$repo"
fi

if [[ "$(git -C sources rev-parse HEAD 2>/dev/null || true)" != "$commit" ]]; then
  git -C sources fetch --depth 1 origin "$commit"
  git -C sources checkout --detach "$commit"
fi

work="$(mktemp -d .fetch.XXXXXX)"
trap 'rm -rf -- "$work"' EXIT
docker buildx build --progress=plain --platform linux/amd64 \
  --output "type=local,dest=$work/install" \
  .
test -x "$work/install/uefi-mod-tools"
rm -rf install
mv -- "$work/install" install
echo "Installed uefi-mod-tools $commit in $(pwd)/install"
