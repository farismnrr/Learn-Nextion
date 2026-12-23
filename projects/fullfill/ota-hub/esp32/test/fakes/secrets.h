// Secrets for the tests. The network name is a variable so both kinds of build,
// with and without a network to join, can be exercised.
#pragma once

namespace fake {
inline const char *wifiSsid = "";
}
#define WIFI_SSID fake::wifiSsid
#define WIFI_PASSWORD "wifi-test-pass"
#define ADMIN_PASSWORD "test-only-pass"
#define BACKEND_URL ""
#define DEVICE_KEY ""
