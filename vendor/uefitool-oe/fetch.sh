#!/usr/bin/env bash
set -euo pipefail
cd -- "$(dirname -- "${BASH_SOURCE[0]}")"

repo="https://github.com/LongSoft/UEFITool.git"
commit="d9642c53e7b873fcce858ec2bea577f099b966d5"

if [[ -f sources/ffsengine.cpp && "$(git -C sources rev-parse HEAD 2>/dev/null || true)" == "$commit" ]]; then
  echo "vendor/uefitool-oe already fetched."
  exit 0
fi

if [[ ! -d sources/.git ]]; then
  rm -rf sources
  git init -q sources
  git -C sources remote add origin "$repo"
fi

git -C sources fetch --depth 1 origin "$commit"
git -C sources checkout --detach "$commit"
echo "Fetched UEFITool OE $commit in $(pwd)/sources"
