# FullFill backend

A small Go service (standard library only) that makes real **QRIS** payments at Midtrans for the
dispensers and tells them when a QR was really paid. The ESP32 never holds the Midtrans key: it
only talks to this service, and only with its own device key.

```
ESP32 ──https, X-Device-Key──▶ this service ──server key──▶ Midtrans
                                      ▲                         │
                                      └──── webhook ────────────┘
```

## How a payment goes

1. `POST /v1/orders` → `201` with `id`, `qr_string` (draw it as a QR code), `qr_url` (Midtrans' picture of it; the sandbox simulator wants this one), `expires_in`.
   The price comes from the server (`PRICE_IDR`), never from the dispenser. A retry returns the
   same open order, so a flaky link cannot create two QRs.
2. The dispenser polls `GET /v1/orders/{id}` every ~2 s. `status` goes `pending` → `paid`
   (or `expired`, `canceled`, `failed`).
3. When `paid`, `POST /v1/orders/{id}/claim` **right before opening the valve**. It succeeds
   once; a second claim gets `409 already_claimed`. A reboot or a replayed request can therefore
   never fill twice for one payment. Send an `Idempotency-Key` (8 to 64 of `A-Z a-z 0-9 - _ .`)
   and a claim whose answer was lost can be asked again with the same key: it gets the same
   `200` (header `Idempotent-Replayed: true`) instead of `409`. A different key, or none, on an
   already claimed order is still refused. Use a new random key for every claim.
4. When the fill is over, `POST /v1/orders/{id}/finish` with `{"result":"completed"}` (the water ran
   and the tumbler was taken) or `{"result":"interrupted"}` (a fault, or a power cut found at the next
   boot). Saying the same thing twice is fine; a different result afterwards gets `409 already_ended`,
   an order that is not claimed `409 not_claimed`. A claimed order that never gets a result is one an
   operator should look at.
5. `POST /v1/orders/{id}/cancel` withdraws an open QR (customer left). A paid order cannot be
   cancelled (`409`).

Errors are `{"error": "<code>", "message": "..."}`: `401 unauthorized`, `404 not_found`,
`400 bad_request` (a bad Idempotency-Key), `409 not_paid | already_claimed | not_claimed | already_ended | cannot_cancel`, `429 rate_limited`, `502 upstream`.

## Security

- **Nothing is public except two doors.** Every `/v1/orders…` call needs `X-Device-Key`.
  `/healthz` answers `{"ok":true}` and nothing else. `/v1/midtrans/notification` is the Midtrans
  webhook, which cannot carry a device key.
- **One key per dispenser** (`DEVICE_KEYS=id:key,…`, keys of 24+ characters, no sharing). The
  server learns *who* is calling from the key, so dispenser A can never read, cancel or claim
  dispenser B's order (it gets `404`, and nothing is touched).
- Keys are compared in constant time. 10 wrong keys from one address in a minute blocks that
  address for the rest of the minute (`429`).
- **The webhook is never trusted.** Its signature is checked (SHA512 of order id + status code +
  gross amount + server key), and even a valid one only makes the service ask Midtrans for the
  real state. A paid amount that differs from the order is refused.
- **Polling works without the webhook** (the service asks Midtrans itself every few seconds), so
  a lost webhook cannot leave a customer waiting.
- HTTPS only: with `REQUIRE_HTTPS` (default on) requests that the proxy marks as plain http are
  refused. The service listens on `127.0.0.1` and the proxy (Caddy) holds the certificate.
- The service refuses to start if the Midtrans keys and `MIDTRANS_IS_PRODUCTION` disagree
  (a `SB-` sandbox key in production, or the other way round).
- Request bodies are capped at 64 KiB, logs never contain keys, headers or query strings, and the
  order file is `0600`.

## Run it here

```bash
cd projects/fullfill/backend
cp .env.example .env      # then fill it in; .env is git-ignored
go run .
```

```bash
KEY=…                      # the key after "fullfill-01:" in DEVICE_KEYS
curl -s -X POST -H "X-Device-Key: $KEY" localhost:8080/v1/orders
```

Sandbox "payment": open the QRIS simulator at <https://simulator.sandbox.midtrans.com/qris/index>
and paste the `qr_string` (or open the order's QR image URL), then press pay.

`go test -race -cover ./...` runs everything against a fake Midtrans server (`internal/midtranstest`);
no network and no keys needed.

## Settings

See `.env.example`. Real environment variables win over the `.env` file.

| Name | Meaning |
|---|---|
| `MIDTRANS_IS_PRODUCTION`, `MIDTRANS_SERVER_KEY` | environment and key (required) |
| `MIDTRANS_SIGNATURE_SECRET_KEY` | optional second key allowed to sign notifications |
| `DEVICE_KEYS` | `id:key,id:key` (required) |
| `PRICE_IDR` | price of one fill, default `2000` |
| `ORDER_TTL_MINUTES` | how long a QR can be paid, default `5` |
| `ADMIN_KEY` | optional, 24+ characters, opens the report below; empty = no report |
| `ATTENTION_GRACE_MINUTES` | how long a paid order may stay unused before it is reported, default `3` |
| `ADDR`, `DATA_DIR`, `PUBLIC_URL`, `REQUIRE_HTTPS` | where it listens (default `127.0.0.1:8080`, only the proxy can reach it), where orders are kept |

Orders are kept in `DATA_DIR/orders.json` (written after every change, finished orders older than
30 days are dropped). That fits a few dispensers; move to a database if it grows.

## Orders that need a person

Money in and water out is the normal case. These are the others, and the service lists them instead of
hiding them:

| `reason` | What happened | What to do |
|---|---|---|
| `paid_unused` | the customer paid, the dispenser never started (a power cut, a crash, a dead network) | refund in the Midtrans dashboard |
| `interrupted` | the payment was used, but the water did not run (a fault, or a power cut found at the next boot) | refund, or let the customer try again |
| `fill_unreported` | claimed, and the dispenser never said how it ended | check the machine; normally a power cut that is still to be reported |

```bash
curl -s -H "X-Admin-Key: $ADMIN_KEY" https://app.farismunir.my.id/v1/report/attention
# {"count":1,"amount":2000,"orders":[{"id":"ff-...","device_id":"fullfill-01","amount":2000,"status":"paid","reason":"paid_unused","since":"..."}]}

curl -s -X POST -H "X-Admin-Key: $ADMIN_KEY" https://app.farismunir.my.id/v1/report/attention/<id>/resolve   # once dealt with
```

Reading the report first asks Midtrans about every order whose QR ran out while nobody was watching it,
so a payment the machine never learned of shows up as `paid_unused`. The service does the same every
5 minutes and writes `order needs attention` (level WARN, once per order) to the log, which is the
simplest thing to alert on: `journalctl -u fullfill-backend | grep "needs attention"`.

## Midtrans dashboard

Settings → Configuration → **Payment Notification URL**:
`https://app.farismunir.my.id/v1/midtrans/notification`

## Deploy and release

`./release.sh` tests, builds static Linux binaries (amd64 and arm64) and publishes them as the GitHub
release `backend-v<VERSION>` (bump `VERSION` first; the commit must be pushed). `./release.sh --dry-run`
builds without publishing.

The release holds plain binaries (`fullfill-backend_linux_amd64`, `…_arm64`), `checksums.txt`, and the
deploy files (`update.sh`, `fullfill-backend.service`, `Caddyfile`, `env.example`). Nothing to unpack.

On the server, the first time: download `update.sh` and run it. It installs the binary and the systemd service,
creates `/etc/fullfill-backend.env` from `env.example` and stops so you can fill in the keys
(`sudo nano /etc/fullfill-backend.env`; leave `REQUIRE_HTTPS` out). Run it again and the service starts. Add the
`Caddyfile` block to Caddy once.

```bash
cd ~ && curl -fsSLO https://github.com/farismnrr/Learn-Nextion/releases/download/backend-v0.1.5/update.sh && chmod +x update.sh && sudo ./update.sh
```

Every later update is `cd ~ && sudo ./update.sh`: it finds the newest backend release (or take a version:
`sudo ./update.sh 0.1.5`), checks the SHA-256, swaps the binary in and restarts the service.
