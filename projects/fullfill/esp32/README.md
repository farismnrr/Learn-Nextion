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

Without a browser, from WSL:

```bash
./ota.sh                                                              # build and update the ESP32
./ota.sh /mnt/c/Users/<you>/Downloads/nx_test/GUI_Fullfill_V7.tft # update the display
```

If a display upload is interrupted, power-cycle the display and upload again.

## Changing the web page

Edit `web/src/`. The next `pio run` rebuilds `src/web_page.h` (generated, not committed).

## When an upload is cut off

The display stays in upload mode: power-cycle it, then run the upload again. `http://fullfill.local/status`
shows where the last upload stopped (`lastUpload`) and why the board last started (`reset`).
