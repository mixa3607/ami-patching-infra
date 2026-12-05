#!/usr/bin/env bash
set -euo pipefail
cd -- "$(dirname -- "${BASH_SOURCE[0]}")"

repo="https://github.com/LongSoft/UEFITool.git"
commit="5ed01afbd975faf691e4df550ca668f7ce449d89"

if [[ -x install/uefiextract && -d sources/common ]]; then
  echo "vendor/uefitool-ne already installed."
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

if [[ ! -x install/uefiextract ]]; then
  work="$(mktemp -d .fetch.XXXXXX)"
  trap 'rm -rf -- "$work"' EXIT
  docker buildx build --progress=plain --platform linux/amd64 \
    --output "type=local,dest=$work/install" \
    .
  test -x "$work/install/uefiextract"
  rm -rf install
  mv -- "$work/install" install
fi

echo "Installed UEFITool NE $commit in $(pwd)/install"
