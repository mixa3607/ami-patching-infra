#!/usr/bin/env bash
set -euo pipefail
cd -- "$(dirname -- "${BASH_SOURCE[0]}")"

repo="https://github.com/platomav/CPUMicrocodes.git"
commit="8bdf34aec2052ab12ae017eb21fe395f6329f6c4"

if [[ -f install/lga4189/manifest.sha256 ]]; then
  echo "vendor/cpumicrocodes already installed."
  exit 0
fi

if [[ ! -d sources/.git ]]; then
  rm -rf sources
  git clone --no-checkout "$repo" sources
fi

if ! git -C sources cat-file -e "${commit}^{commit}" 2>/dev/null; then
  git -C sources fetch origin
fi
git -C sources checkout --detach "$commit"

work="$(mktemp -d .fetch.XXXXXX)"
trap 'rm -rf -- "$work"' EXIT
mkdir -p "$work/lga4189"

count=0
while read -r obj path; do
  [[ -n "${path:-}" && "$path" == Intel/cpu606A*.bin ]] || continue
  base="$(basename "$path")"
  dest="$work/lga4189/$base"
  if [[ -f "$dest" ]]; then
    continue
  fi
  git -C sources cat-file -p "$obj" > "$dest"
  count=$((count + 1))
done < <(git -C sources rev-list --objects "$commit" -- 'Intel/cpu606A*')

if [[ "$count" -eq 0 ]]; then
  echo "FAIL: no cpu606A* microcodes extracted" >&2
  exit 1
fi

(cd "$work/lga4189" && LC_ALL=C sha256sum cpu606A*.bin | sort -k2 > manifest.sha256)
rm -rf install
mkdir -p install
mv -- "$work/lga4189" install/lga4189
echo "Extracted $count LGA4189 microcode files ($commit) into $(pwd)/install/lga4189"
