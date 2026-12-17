#!/usr/bin/env bash
# Update the board or the display over WiFi. Reads the admin password from include/secrets.h.
#   ./ota.sh                 build and update the ESP32 firmware
#   ./ota.sh file.tft [baud] update the Nextion display
# HOST=192.168.137.106 ./ota.sh ...   when fullfill.local does not resolve
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
host=${HOST:-fullfill.local}
secrets=${SECRETS:-$here/include/secrets.h}

if [ $# -eq 0 ]; then
  (cd "$here" && pio run)
  file=$here/.pio/build/esp32s3/firmware.bin
  url="http://$host/firmware?size=$(stat -c%s "$file")"
else
  file=$1
  [[ $file == *.tft && -f $file ]] || { echo "not a .tft file: $file" >&2; exit 2; }
  url="http://$host/tft?size=$(stat -c%s "$file")&baud=${2:-512000}"
fi

password=$(sed -n 's/^#define ADMIN_PASSWORD "\(.*\)"$/\1/p' "$secrets")
[ -n "$password" ] || { echo "no ADMIN_PASSWORD in $secrets" >&2; exit 2; }

name=$(basename -- "$file")

# From WSL only the Windows curl reaches the laptop's hotspot and .local names.
curl=curl
if command -v curl.exe >/dev/null; then
  curl=curl.exe
  file=$(wslpath -w "$file")
fi

echo "uploading $name to $host"
# The password goes through stdin so it does not show up in the process list.
printf 'user = "admin:%s"\n' "$password" |
  "$curl" -K - -H "X-FullFill: 1" --fail-with-body --progress-bar --max-time 900 -F "file=@$file" "$url" || {
  status=$?
  echo
  [[ $name == *.tft ]] && echo "Upload gagal: cabut daya layar, colok lagi, lalu ulangi perintah ini." >&2
  exit "$status"
}
echo
