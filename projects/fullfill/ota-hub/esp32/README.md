# FullFill V7 on ESP32-S3

Drives the Nextion with a simulated transaction (no sensors yet) and updates the display and the board over WiFi.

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

Open <https://fullfill.local> (or <https://192.168.4.1> on the access point), user `admin`, password
`ADMIN_PASSWORD`. The browser warns about the certificate the first time (see [HTTPS](#https));
continue anyway. The console has two pages (tabs in the header):

- **Pengisian air**: the water-fill flow in 13 states, with a scene for each. It is a **simulation**
  until the sensors are wired: `lib/txsim/` plays the flow (payment, tumbler, weighing, pouring with the
  pump slowing down, pause, expiry, fault) from the time and from the buttons, and logs each step. Pick
  a channel (the lit one, and the tumbler in its slot, follow it), press "Mulai", or try "Pembayaran
  kedaluwarsa" and "Gangguan dispenser". One size of tumbler only: 500 ml, 350 g empty, Rp 2.000.
  **The Nextion shows the same thing**: `src/view.*` draws the V7 screens from the simulation's
  snapshot, and the small screen of the dispenser in the page is drawn with the same texts (QR
  included). The page also lists the last device log lines, with "Unduh log" for what the page holds (the
  board keeps the last 128 lines in RAM; they are lost on restart).
- **Informasi perangkat**: free heap, app flash, filesystem, physical flash, chip, Wi-Fi signal, uptime
  and the display's model, baud rate and resolution, read from the board; and the uploads of a new
  `.tft` (to the display) and a new ESP32 firmware (`.pio/build/esp32s3/firmware.bin`).

`POST /screen` and the demo screens are gone: the display follows the simulation.

The data partition of the default table (1.5 MiB) carries a LittleFS. It is formatted on first boot
only if it is empty.

Without a browser, from WSL:

```bash
./ota.sh                                                              # build and update the ESP32
./ota.sh /mnt/c/Users/<you>/Downloads/nx_test/GUI_Fullfill_V7.tft # update the display
```

## HTTPS

The console is served over HTTPS only; plain HTTP redirects to it. No public certificate authority
may certify a `.local` name or a private address, so `certs.py` (run by every build) makes a private
one in `certs/`:

- `ca.crt` signs `server.crt`; the board sends both (the full chain). ECDSA P-256.
- The server certificate covers `fullfill.local`, `fullfill` and `192.168.4.1`, for 825 days. A build
  within 30 days of the end makes a new one.
- `certs/` and `src/tls_cert.h` hold private keys and are git-ignored. A `firmware.bin` contains the
  server key, like it contains your WiFi password: do not publish it.

Nothing needs installing on the laptop or phone: the browser warns once, you continue, and the
traffic is encrypted. The warning means the browser cannot tell your board from an impostor. To
remove it, import `certs/ca.crt` (never `ca.key`) as a trusted authority; it can only vouch for the
board's name and private addresses. `./ota.sh` already checks the board against it.

Upgrading from a firmware without HTTPS: upload the new `firmware.bin` once through the old page at
`http://fullfill.local`, then open `https://fullfill.local`.

## Real payments

Set `BACKEND_URL` (`https://...`, the Go backend in `../backend`) and `DEVICE_KEY` (the part after `fullfill-01:` in the
server's `DEVICE_KEYS`) in `include/secrets.h` (see `secrets.example.h`). Then **Mulai** makes a real Midtrans QRIS order:

- the QR on the Nextion and the console is the `qr_string` of that order; the screen waits until the server says `paid`
  (polled every second, with a Midtrans status check after 2 s if still pending), and a QR that runs out ends in the expired screen;
- right before the water runs the payment is **claimed** on the server, once: a refused or unanswered claim is a device error
  and nothing is poured;
- cancelling an unpaid order cancels it on the server; cancelling a **paid** one cannot, it is logged as needing a refund;
- TLS is checked against the core's Mozilla bundle and needs the clock, so nothing is sent before NTP answers.

For sandbox tests `#define QR_AS_URL 1` makes the QR hold the address of Midtrans' QR picture (`qr_url`), so scanning it with
a phone's camera gives a link for the simulator. No wallet can pay such a code: keep it 0 outside the sandbox.

With either left empty the transaction stays the simulation that "pays" by itself after 6 s.

The Nextion has no QR component, so the firmware draws the modules as `fill` rectangles over the white tile of the payment
page. It uses `baud=115200` during live QR display and returns to 9600 when leaving the page.
The ESP32 updates the clock directly and refreshes one QR row at a time while the order is pending.
There is no separate display timeout.


### If the power goes in the middle of a payment

The board writes the order it is working on to the flash (NVS key `pay/order`) **before** each step:
QR shown, claim sent, payment used up. At the next boot, before anything else, it asks the server what
became of it and says so in the log (`/logs`, level warn or error):

| What was left behind | What the board does | Log |
|---|---|---|
| QR shown, nobody paid | cancels the order | `Order dari boot sebelumnya dibatalkan` |
| QR shown, **paid**, not used | cannot cancel it: flagged | `PERLU REFUND: ... sudah dibayar` |
| Claim sent, answer unknown | repeats the claim with the same `Idempotency-Key` | if it had gone through: `PERLU REFUND: ... sudah dipakai`, and the order is reported `interrupted` |
| Payment used, fill cut short | reports `interrupted` | `PERLU DICEK` |

The claim carries a random `Idempotency-Key`, the same for every repeat of one claim, so a lost answer
is not mistaken for "someone else already used it". If the server cannot be reached the board keeps trying
for a few minutes (WiFi and the clock come up first), and the record stays in the flash until it worked.

## Layout

| Path | What it is |
|---|---|
| `src/main.cpp` | setup, loop, network |
| `src/view.*` | the V7 screens, one per simulated state, with the Teensy's texts |
| `src/web.*` | HTTPS server, routes and over-the-air updates |
| `certs.py`, `lib/httputil/` | certificates; login check and redirect target |
| `src/logger.*`, `lib/devlog/` | the device log |
| `lib/txsim/` | the water-fill transaction (13 states); simulated, or following the payment server when one is attached |
| `lib/payclient/`, `src/payment.*` | the real payment: order, poll, claim and cancel against the Go backend; `src/payment.cpp` is the HTTPS client and the network task |
| `lib/qrcode/` | QR encoder (byte mode, level L, versions 1 to 14), checked module for module against `segno` (`test/gen_qr_vectors.py`) |
| `src/telemetry.*` | figures for "Informasi perangkat" |
| `src/ota_health.*` | keeping or rolling back a new firmware |
| `web/src/` | the console page; `web/build.py` gzips it into `src/web_page.h` before each build |
| `web/art/` | the 26 scenes (13 states, dark and light): `source/` is the design package's, `character.py` redraws the woman with the proportions of a figure drawing, `scenes/` is what the page embeds (`python3 web/art/character.py web/art/scenes`) |
| `test/`, `web/test/` | tests; `test/fakes/` stands in for the hardware |

## Tests

No board needed. Once:

```bash
uv venv .venv && uv pip install --python .venv/bin/python -r requirements-dev.txt
(cd web && npm ci && npx playwright install chromium)
```

Then:

```bash
./coverage.sh            # everything, with the coverage gates
./coverage.sh cpp        # or one part: cpp, py, web
pio test -e native       # firmware tests without measuring
```

| Part | What runs | Fails below |
|---|---|---|
| `cpp` | all of `src/` and `lib/` against stand-ins for the hardware (`test/fakes/`) | 100% lines and functions, 95% branches |
| `web` | the console in a real browser, against a stand-in board | 100% lines and functions, 98% branches |
| `py` | `certs.py`, `web/build.py`, `version.py`, and `ota.sh` with a stand-in `curl`; the scenes match `character.py` | 100% lines and branches (`ota.sh` is tested, not measured) |

The stand-ins behave the way we expect the chip, its libraries and the display to behave. Passing
tests show the firmware's logic is right under that assumption, not that it works on the board.

GitHub Actions runs the same gates on every push (`.github/workflows/fullfill-esp32.yml`).

## API

All routes use basic auth (user `admin`). Routes that change something also require the header
`X-FullFill: 1`: a browser sends the saved password with requests from other websites too, and those
cannot add that header.

| Route | |
|---|---|
| `GET /status` | display, network, uptime, reset reason, last upload, `device` figures |
| `GET /tx` | the simulated transaction: state, the display's texts (`label`, `head`, `detail`, `body`, `body2`, `value`), step, readings, what the footer buttons do |
| `GET /qr` | the payment QR as `{id, rows}`, rows of `0`/`1`; `{id: 0, rows: []}` when there is none. `GET /tx` has `sim:false`, `qrid` and `qrleft` while a real server is attached |
| `GET /logs?since=N` | up to 40 log lines numbered `N` or later: `{boot, next, lost, lines}` |
| `POST /tx?cmd=` | `start`, `cancel`, `pause`, `resume`, `end`, `expire`, `fault`; or `?channel=panas\|normal\|dingin` (idle only). 409 when not allowed now |
| `POST /tft?baud=` | new display file; the body is the file |
| `POST /firmware` | new firmware, the body is the file; refused if larger than the OTA partition |

## Rollback

A firmware installed over the air is on probation. It is kept once someone has logged in to it over
HTTPS (opening the console does that, and `./ota.sh` does it for you); if the board restarts before
that, the bootloader starts the previous firmware again.

## When an upload is cut off

The display stays in upload mode: power-cycle it, then run the upload again. `https://fullfill.local/status`
shows where the last upload stopped (`lastUpload`) and why the board last started (`reset`), and the
live log shows the same.

## Memory

The board has about 320 KB of heap, shared with the TLS sessions, so the request path builds no
`String`s that grow: `/status`, `/logs` and `/tx` write into small stack buffers (`/logs` sends one line
per chunk), the Nextion texts are printed piece by piece, and header/query values are copied into fixed
arrays. Everything is bounded: a value that does not fit is cut, never written past its buffer.
The native tests also run clean under AddressSanitizer and UBSan:

```bash
PLATFORMIO_BUILD_FLAGS="-fsanitize=address,undefined -fno-sanitize-recover=undefined -g" pio test -e native
```
