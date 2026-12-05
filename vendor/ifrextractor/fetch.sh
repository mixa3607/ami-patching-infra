#!/usr/bin/env bash
set -euo pipefail
cd -- "$(dirname -- "${BASH_SOURCE[0]}")"

repo="https://github.com/134ARG/IFRExtractor-RS-structured.git"
commit="715ab6d98f5b07a3567ad77846034f86fa66f0ec"

if [[ -x install/ifrextractor ]]; then
  echo "vendor/ifrextractor already installed."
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
test -x "$work/install/ifrextractor"
rm -rf install
mv -- "$work/install" install
echo "Installed ifrextractor $commit in $(pwd)/install"
