#!/usr/bin/env bash
# Run on the server as root: install or update the backend from its GitHub release.
#
#   sudo ./update.sh            the newest backend release
#   sudo ./update.sh 0.1.0      a specific version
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

name="fullfill-backend_${version}_linux_${arch}"
base="https://github.com/$repo/releases/download/backend-v$version"
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
echo "==> downloading $name"
curl -fsSL -o "$tmp/$name.tar.gz" "$base/$name.tar.gz"
curl -fsSL -o "$tmp/checksums.txt" "$base/checksums.txt"
(cd "$tmp" && grep " ./$name.tar.gz\$" checksums.txt | sha256sum -c -)

tar -C "$tmp" -xzf "$tmp/$name.tar.gz"
install -d /opt/fullfill-backend
install -m 755 "$tmp/$name/fullfill-backend" /opt/fullfill-backend/fullfill-backend.new
mv /opt/fullfill-backend/fullfill-backend.new /opt/fullfill-backend/fullfill-backend
systemctl daemon-reload
systemctl restart fullfill-backend
sleep 1
systemctl --no-pager --lines=5 status fullfill-backend || true
/opt/fullfill-backend/fullfill-backend -version
