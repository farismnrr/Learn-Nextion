#!/usr/bin/env bash
# Update the board or the display over WiFi (HTTPS). Reads the admin password from include/secrets.h.
#   ./ota.sh                 build and update the ESP32 firmware
#   ./ota.sh file.tft [baud] update the Nextion display
#   ./ota.sh file.hex        update the Teensy 4.1 firmware via ESP32
# HOST=192.168.137.106 ./ota.sh ...   when fullfill.local does not resolve
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
# The certificate is for this name; HOST only says where to connect.
name_in_certificate=fullfill.local
host=${HOST:-}
secrets=${SECRETS:-$here/include/secrets.h}
ca=$here/certs/ca.crt
base=https://$name_in_certificate

if [ $# -eq 0 ]; then
  (cd "$here" && pio run)
  file=$here/.pio/build/esp32s3/firmware.bin
  url="$base/firmware"
elif [[ $1 == *.hex && -f $1 ]]; then
  file=$1
  url="$base/teensy"
else
  file=$1
  [[ $file == *.tft && -f $file ]] || { echo "not a .tft or .hex file: $file" >&2; exit 2; }
  url="$base/tft?baud=${2:-512000}"
fi

password=$(sed -n 's/^#define ADMIN_PASSWORD "\(.*\)"$/\1/p' "$secrets")
[ -n "$password" ] || { echo "no ADMIN_PASSWORD in $secrets" >&2; exit 2; }
[ -f "$ca" ] || { echo "no $ca: build once (pio run) and flash that firmware" >&2; exit 2; }

name=$(basename -- "$file")

# From WSL only the Windows curl reaches the laptop's hotspot and .local names.
curl=curl
options=(--cacert "$ca")
if command -v curl.exe >/dev/null; then
  curl=curl.exe
  file=$(wslpath -w "$file")
  # Windows looks for a revocation list, which a private CA does not publish.
  options=(--cacert "$(wslpath -w "$ca")" --ssl-revoke-best-effort)
fi
if [ -n "$host" ]; then
  [[ $host == *:* ]] || host=$host:443
  options+=(--connect-to "$name_in_certificate:443:$host")
fi

# The password goes through stdin so it does not show up in the process list.
api() { printf 'user = "admin:%s"\n' "$password" | "$curl" -K - "${options[@]}" "$@"; }

echo "uploading $name to ${host:-$name_in_certificate}"
api -H "X-FullFill: 1" -H "Content-Type: application/octet-stream" -H "Expect:" \
  --fail-with-body --progress-bar --max-time 900 --data-binary "@$file" "$url" || {
  status=$?
  echo
  [[ $name == *.tft ]] && echo "Upload gagal: cabut daya layar, colok lagi, lalu ulangi perintah ini." >&2
  echo "Kalau board masih firmware lama (tanpa HTTPS), upload sekali lewat http://$name_in_certificate." >&2
  exit "$status"
}
echo

# A new firmware is kept once it has answered over HTTPS, so ask until it does.
if [[ $name == *.bin ]]; then
  echo "menunggu board restart..."
  for _ in $(seq 30); do
    sleep 3
    if api --silent --fail --max-time 8 -o "$([ "$curl" = curl.exe ] && echo NUL || echo /dev/null)" "$base/status"; then
      echo "Board online lagi, firmware baru dikonfirmasi."
      exit 0
    fi
  done
  echo "Board belum menjawab lewat HTTPS. Cabut-colok dayanya: firmware lama balik lagi." >&2
  exit 1
fi
