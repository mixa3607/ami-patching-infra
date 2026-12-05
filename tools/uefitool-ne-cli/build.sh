#!/usr/bin/env bash
set -euo pipefail
cd -- "$(dirname -- "${BASH_SOURCE[0]}")"
repo_root="$(cd ../.. && pwd)"

"$repo_root/vendor/uefitool-ne/fetch.sh"

work="$(mktemp -d .build.XXXXXX)"
trap 'rm -rf -- "$work"' EXIT
docker buildx build --progress=plain --platform linux/amd64 \
  --build-context uefitool="$repo_root/vendor/uefitool-ne/sources" \
  --output "type=local,dest=$work/install" \
  .
test -x "$work/install/uefitool-ne-cli"
rm -rf install
mv -- "$work/install" install
echo "Built uefitool-ne-cli in $(pwd)/install"
