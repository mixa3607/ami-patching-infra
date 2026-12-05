#!/usr/bin/env bash
set -euo pipefail
cd -- "$(dirname -- "${BASH_SOURCE[0]}")"
repo_root="$(cd ../.. && pwd)"

"$repo_root/vendor/uefitool-oe/fetch.sh"

work="$(mktemp -d .build.XXXXXX)"
trap 'rm -rf -- "$work"' EXIT
docker buildx build --progress=plain --platform linux/amd64 \
  --build-context uefitool="$repo_root/vendor/uefitool-oe/sources" \
  --output "type=local,dest=$work/install" \
  .
test -x "$work/install/uefitool-oe-cli"
rm -rf install
mv -- "$work/install" install
echo "Built uefitool-oe-cli in $(pwd)/install"
