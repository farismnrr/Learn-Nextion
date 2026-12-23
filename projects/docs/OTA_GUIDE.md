# FullFill OTA Guide (ESP32-S3 → Teensy 4.1 → Nextion)

## Arsitektur & Branch

- **Flow:** `PC / WiFi → ESP32-S3 (TX17/RX18 @ 921600) → Teensy 4.1 (Serial2 RX2=7/TX2=8 ↔ Serial1 TX1=1/RX1=0) → Nextion`
- **Branch aktif:**
  - `FullFill_ESP32S3` → `feat/ota-update` (`lib/OtaServer`, `ota.sh`, `usb_flash.py`)
  - `FullFIll_Teensy` → `feat/ota-update` (`lib/OtaBridge` + FlasherX)
  - Standalone hub (tanpa sensor): `projects/fullfill/ota-hub/`

---

## Cara 1 — Flash via 1 Kabel USB ESP32 (`usb_flash.py`)

Cukup colok USB ke ESP32-S3 saja (tanpa WiFi & tanpa USB Teensy). Cek port ESP32 dulu dengan `ls -l /dev/ttyACM*` (misal `/dev/ttyACM1`).

| Target | Command |
| :--- | :--- |
| **ESP32 (`.bin`)** | `cd projects/fullfill/FullFill_ESP32S3 && pio run -t upload --upload-port /dev/ttyACM1` |
| **Teensy (`.hex`)** | `python3 projects/fullfill/FullFill_ESP32S3/usb_flash.py /dev/ttyACM1 projects/fullfill/FullFIll_Teensy/.pio/build/teensy41/firmware.hex` |
| **Nextion (`.tft`)** | `python3 projects/fullfill/FullFill_ESP32S3/usb_flash.py /dev/ttyACM1 "/mnt/c/Users/farismnrr/Downloads/GUI_Fullfill_Dark-theme-v0443.tft" 115200` |

---

## Cara 2 — Flash via WiFi HTTP OTA (`ota.sh` / Web UI)

- **Web Console:** `http://<IP_ESP32>` atau `http://fullfill.local`
- **Token default:** `fullfill-ota` (header `X-OTA-Token` atau Basic Auth `admin:fullfill-ota`)

| Target / Endpoint | Command (`projects/fullfill/FullFill_ESP32S3`) |
| :--- | :--- |
| **ESP32** (`POST /ota/esp32`) | `HOST=<IP_ESP32> ./ota.sh` |
| **Teensy** (`POST /ota/teensy`) | `HOST=<IP_ESP32> ./ota.sh ../FullFIll_Teensy/.pio/build/teensy41/firmware.hex` |
| **Nextion** (`POST /ota/nextion?baud=115200`) | `HOST=<IP_ESP32> ./ota.sh "/path/ke/file.tft" 115200` |
| **Status** (`GET /ota/status`) | `curl -H "X-OTA-Token: fullfill-ota" http://<IP_ESP32>/ota/status` |

---

## Troubleshooting

- **Nextion gagal dengan `Nextion not responding on Serial1` setelah upload terputus:** cabut-colok daya layar Nextion sekali agar keluar dari mode download, lalu ulangi.
- **WiFi tidak bisa diakses dari laptop (Client Isolation):** gunakan **Cara 1 (`usb_flash.py`)** lewat 1 kabel USB ESP32.
- **Teensy tidak mau masuk OTA setelah di-flash firmware lain:** pastikan firmware `.hex` Teensy selalu menyertakan `lib/OtaBridge` + `otaBridgePoll(Serial2, Serial1)` di `loop()`. Jika terlanjur tertimpa, flash ulang sekali via USB Teensy.
