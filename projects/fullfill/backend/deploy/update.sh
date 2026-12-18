#!/usr/bin/env bash
# Run on the server as root: install or update the backend from its GitHub release.
# It is itself an asset of every release, so the first time you only need to download this file.
#
#   sudo ./update.sh            the newest backend release
#   sudo ./update.sh 0.1.1      a specific version
#
# First time: create /etc/fullfill-backend.env (copy env.example, chmod 600) and install
# fullfill-backend.service; this script then does the rest.
set -euo pipefail
repo=farismnrr/Learn-Nextion
case "$(uname -m)" in
  x86_64) arch=amd64 ;;
  aarch64|arm64) arch=arm64 ;;
  *) echo "unsupported CPU: $(uname -m)" >&2; exit 1 ;;
esac

version=${1:-}
if [[ -z $version ]]; then
  version=$(curl -fsSL "https://api.github.com/repos/$repo/releases?per_page=30" \
    | grep -o '"tag_name": *"backend-v[0-9.]*"' | grep -o '[0-9][0-9.]*' | sort -V | tail -1)
fi
[[ -n $version ]] || { echo "no backend release found" >&2; exit 1; }

bin="fullfill-backend_linux_$arch"
base="https://github.com/$repo/releases/download/backend-v$version"
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
echo "==> downloading $bin $version"
curl -fsSL -o "$tmp/$bin" "$base/$bin"
curl -fsSL -o "$tmp/checksums.txt" "$base/checksums.txt"
(cd "$tmp" && grep " $bin\$" checksums.txt | sha256sum -c -)

install -d /opt/fullfill-backend
install -m 755 "$tmp/$bin" /opt/fullfill-backend/fullfill-backend.new
mv /opt/fullfill-backend/fullfill-backend.new /opt/fullfill-backend/fullfill-backend
systemctl daemon-reload
systemctl restart fullfill-backend
sleep 1
systemctl --no-pager --lines=5 status fullfill-backend || true
/opt/fullfill-backend/fullfill-backend -version
