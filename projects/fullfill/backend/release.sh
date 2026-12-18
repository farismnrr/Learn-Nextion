#!/usr/bin/env bash
# Build the backend for the server and publish it as a GitHub release.
#
#   ./release.sh             test, build, then create release backend-v<VERSION>
#   ./release.sh --dry-run   do everything except publish (files stay in dist/)
#
# Bump VERSION first. The release is made from the commit you are on, which must already
# be pushed to origin/main, so what you download is what is in the repo.
set -euo pipefail
cd "$(dirname "$0")"

dry=0
case "${1:-}" in
  "") ;;
  --dry-run) dry=1 ;;
  *) echo "usage: $0 [--dry-run]" >&2; exit 2 ;;
esac

version=$(tr -d '[:space:]' < VERSION)
tag="backend-v$version"
commit=$(git rev-parse --short=12 HEAD)
repo=farismnrr/Learn-Nextion

[[ $version =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || { echo "VERSION must look like 1.2.3, got '$version'" >&2; exit 1; }
if (( ! dry )); then
  if [[ -n $(git status --porcelain -- .) ]]; then
    echo "The backend folder has uncommitted changes. Commit them first." >&2; exit 1
  fi
  git fetch -q origin main || true
  git merge-base --is-ancestor HEAD origin/main || { echo "HEAD is not pushed to origin/main yet. Push first." >&2; exit 1; }
  if gh release view "$tag" --repo "$repo" >/dev/null 2>&1; then
    echo "Release $tag already exists. Bump VERSION." >&2; exit 1
  fi
fi

echo "==> tests"
go vet ./...
go test -race ./...

echo "==> build $tag ($commit)"
rm -rf dist && mkdir dist
for arch in amd64 arm64; do
  CGO_ENABLED=0 GOOS=linux GOARCH=$arch go build -trimpath \
    -ldflags "-s -w -X main.version=$version -X main.commit=$commit" \
    -o "dist/fullfill-backend_linux_$arch" .
done
# The binaries are the release itself: download one and run it. The deploy files sit beside them.
cp .env.example dist/env.example
cp deploy/fullfill-backend.service deploy/Caddyfile deploy/update.sh dist/
sed -i "s/__VERSION__/$version/" dist/update.sh
chmod +x dist/update.sh
(cd dist && sha256sum fullfill-backend_linux_* update.sh fullfill-backend.service env.example Caddyfile > checksums.txt)
ls -lh dist

if (( dry )); then
  echo "Dry run: nothing was published. Files are in $(pwd)/dist"
  exit 0
fi

echo "==> publish $tag"
gh release create "$tag" dist/* \
  --repo "$repo" --target "$(git rev-parse HEAD)" \
  --title "FullFill backend $version" \
  --notes "Build of commit $commit. Binaries for linux amd64 and arm64, ready to run. On the server: download update.sh from this release and run it (see projects/fullfill/backend/README.md)."
echo "Done: https://github.com/$repo/releases/tag/$tag"
