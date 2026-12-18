// Copy to secrets.h (git-ignored) and fill in.
#pragma once

// Leave WIFI_SSID empty to run only the board's own access point.
#define WIFI_SSID ""
#define WIFI_PASSWORD ""

// Protects the web page (user "admin") and the fallback access point. At least 8 characters.
#define ADMIN_PASSWORD "change-me-please"

// Real payments: the address of the payment server and this dispenser's key (the part after
// "fullfill-01:" in the server's DEVICE_KEYS). Leave BACKEND_URL empty to keep the simulation,
// where the customer "pays" by itself after a few seconds.
#define BACKEND_URL ""
#define DEVICE_KEY ""

// 1 draws the address of Midtrans' QR picture as the QR, so scanning it with a phone gives a link to paste into
// Midtrans' simulator (sandbox). A real wallet cannot pay such a code: set 0 before going to production.
#define QR_AS_URL 1
