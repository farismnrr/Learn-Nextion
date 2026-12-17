# FullFill V7 on ESP32-S3

Drives the Nextion with demo screens (no sensors yet) and updates the display and the board over WiFi.

## Wiring

| Nextion | ESP32-S3 |
|---|---|
| 5V (red) | 5V |
| GND (black) | GND |
| TX (blue) | RX / GPIO44 |
| RX (yellow) | TX / GPIO43 |

Use the board's native **USB** port. The **UART** port shares GPIO43/44 with the display.

## First flash (USB cable, from WSL)

In an **administrator** PowerShell, once: `usbipd list`, then `usbipd bind --busid <id of the ESP32>`.
Then in WSL:

```bash
usbipd.exe attach --wsl --busid <id>
pio run -t upload
pio device monitor
```

## Use

Set `WIFI_SSID` / `WIFI_PASSWORD` in `include/secrets.h` to join your network, or leave them empty and
connect to the access point `FullFill-S3` (password: `ADMIN_PASSWORD` in that file).

Open <http://fullfill.local> (or <http://192.168.4.1> on the access point), user `admin`, password
`ADMIN_PASSWORD`. From there:

- show the demo screens,
- upload a new `.tft` to the display,
- upload a new ESP32 firmware (`.pio/build/esp32s3/firmware.bin`).

The console also shows what the board is doing: free RAM and flash, chip, Wi-Fi signal, and a live
log with a level filter, follow and download. The log holds the last 128 lines in RAM and is lost on
restart. It covers the ESP32 only.

The data partition of the default table (1.5 MiB) carries a LittleFS. It is formatted on first boot
only if it is empty.

Without a browser, from WSL:

```bash
./ota.sh                                                              # build and update the ESP32
./ota.sh /mnt/c/Users/<you>/Downloads/nx_test/GUI_Fullfill_V7.tft # update the display
```

## Layout

| Path | What it is |
|---|---|
| `src/main.cpp` | setup, loop, network |
| `src/demo.*` | demo screens, with the Teensy's names and texts |
| `src/web.*` | console routes and over-the-air updates |
| `src/logger.*`, `lib/devlog/` | the device log |
| `src/telemetry.*` | figures for "Informasi perangkat" |
| `src/ota_health.*` | keeping or rolling back a new firmware |
| `web/src/` | the console page; `web/build.py` gzips it into `src/web_page.h` before each build |

## Tests

```bash
pio test -e native                 # log ring buffer, on the computer
cd web && npm ci && npm test       # the console in a real browser, against a stand-in board
```

Both run on GitHub Actions for every push (`.github/workflows/fullfill-esp32.yml`).

## API

All routes use basic auth (user `admin`). Routes that change something also require the header
`X-FullFill: 1`: a browser sends the saved password with requests from other websites too, and those
cannot add that header.

| Route | |
|---|---|
| `GET /status` | display, network, mode, uptime, reset reason, last upload, `device` figures |
| `GET /logs?since=N` | up to 40 log lines numbered `N` or later: `{boot, next, lost, lines}` |
| `POST /screen?name=` | `auto`, `ready`, `quota`, `fill`, `confirm`, `offline` |
| `POST /tft?size=&baud=` | new display file |
| `POST /firmware?size=` | new firmware; refused if larger than the OTA partition |

## Rollback

A firmware installed over the air is on probation. It is kept once the console has been up for 20
seconds; if the board restarts before that, the bootloader starts the previous firmware again. So do
not cut the power in the first half minute after an update.

## When an upload is cut off

The display stays in upload mode: power-cycle it, then run the upload again. `http://fullfill.local/status`
shows where the last upload stopped (`lastUpload`) and why the board last started (`reset`), and the
live log shows the same.
