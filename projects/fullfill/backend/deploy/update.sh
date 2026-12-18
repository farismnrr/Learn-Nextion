#!/usr/bin/env bash
# Run on the server as root: install or update the backend from its GitHub release.
# It is itself an asset of every release, so the first time you only need to download this file.
#
#   sudo ./update.sh            the newest backend release
#   sudo ./update.sh 0.1.5      a specific version
#
# First time it also installs the systemd service and makes /etc/fullfill-backend.env from the
# example, then stops so you can fill in the keys. Run it again and the service starts.
set -euo pipefail
repo=farismnrr/Learn-Nextion
case "$(uname -m)" in
  x86_64) arch=amd64 ;;
  aarch64|arm64) arch=arm64 ;;
  *) echo "unsupported CPU: $(uname -m)" >&2; exit 1 ;;
esac

# release.sh writes the release's own version here. GitHub's release list can lag a few minutes
# behind a fresh release, so the newest of the two is used and an old list can never win.
self=__VERSION__
[[ $self == __* ]] && self=0.0.0
version=${1:-}
if [[ -z $version ]]; then
  latest=$(curl -fsSL "https://api.github.com/repos/$repo/releases?per_page=30" 2>/dev/null \
    | grep -o '"tag_name": *"backend-v[0-9.]*"' | grep -o '[0-9][0-9.]*' || true)
  version=$(printf '%s\n' "$self" $latest | sort -V | tail -1)
fi
[[ -n $version ]] || { echo "no backend release found" >&2; exit 1; }

bin="fullfill-backend_linux_$arch"
base="https://github.com/$repo/releases/download/backend-v$version"
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
fetch() {
  curl -fsSL -o "$tmp/$1" "$base/$1"
  grep " $1\$" "$tmp/checksums.txt" > "$tmp/$1.sum" || { echo "release $version has no checksum for $1" >&2; exit 1; }
  (cd "$tmp" && sha256sum -c "$1.sum")
}
echo "==> downloading $version"
curl -fsSL -o "$tmp/checksums.txt" "$base/checksums.txt"
fetch "$bin"

install -d /opt/fullfill-backend
install -m 755 "$tmp/$bin" /opt/fullfill-backend/fullfill-backend.new
mv /opt/fullfill-backend/fullfill-backend.new /opt/fullfill-backend/fullfill-backend

unit=/etc/systemd/system/fullfill-backend.service
envfile=/etc/fullfill-backend.env
# The unit is ours, so it is refreshed on every update. The env file is yours and is never touched.
fetch fullfill-backend.service
install -m 644 "$tmp/fullfill-backend.service" "$unit"
systemctl daemon-reload
systemctl enable fullfill-backend >/dev/null 2>&1
if [[ ! -f $envfile ]]; then
  fetch env.example
  install -m 600 "$tmp/env.example" "$envfile"
fi
if grep -q 'replace-with' "$envfile"; then
  echo
  echo "Fill in the keys first:  sudo nano $envfile"
  echo "(Midtrans keys and DEVICE_KEYS; leave REQUIRE_HTTPS out.) Then run ./update.sh again."
  exit 0
fi
systemctl daemon-reload
systemctl restart fullfill-backend
sleep 1
systemctl --no-pager --lines=8 status fullfill-backend || true
/opt/fullfill-backend/fullfill-backend -version
