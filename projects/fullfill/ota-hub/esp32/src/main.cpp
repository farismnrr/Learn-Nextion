// FullFill V7 on ESP32-S3: drives the Nextion with the same names and values as
// FullFIll_Teensy, plays a simulated transaction on it and on the web console (no
// sensors yet), and updates the display (.tft) and itself (.bin) over WiFi.
#include <Arduino.h>
#include <ESPmDNS.h>
#include <time.h>

#include "config.h"
#include "device_lock.h"
#include "logger.h"
#include "nextion.h"
#include "ota_health.h"
#include "payment.h"
#include "telemetry.h"
#include "view.h"
#include "web.h"

static Nextion nextion;
static View view(nextion);
// The transaction is simulated until the sensors are wired: each step is logged like a real one.
static txsim::Machine transaction([](int level, const char *message) {
  if (level == 2) logger::error("TX", "%s", message);
  else if (level == 1) logger::warn("TX", "%s", message);
  else logger::info("TX", "%s", message);
});
static uint32_t lastDetect = 0;

static void logDisplay() {
  if (nextion.connected()) logger::info("NEXTION", "Serial aktif: %s, %lu baud", nextion.model().c_str(), static_cast<unsigned long>(nextion.baud()));
  else logger::warn("NEXTION", "Layar tidak menjawab, cek kabel dan daya");
}

static void startNetwork() {
  WiFi.onEvent([](WiFiEvent_t event, WiFiEventInfo_t) {
    static bool joined = false;
    if (event == ARDUINO_EVENT_WIFI_STA_GOT_IP) {
      joined = true;
      logger::info("WIFI", "Terhubung ke %s, IP %s", WiFi.SSID().c_str(), WiFi.localIP().toString().c_str());
    } else if (event == ARDUINO_EVENT_WIFI_STA_DISCONNECTED && joined) {
      joined = false;  // the retries that follow are not news
      logger::warn("WIFI", "Koneksi Wi-Fi terputus");
    }
  });
  if (strlen(WIFI_SSID) > 0) {
    WiFi.mode(WIFI_STA);
    WiFi.setSleep(false);  // modem sleep adds hundreds of ms of lag and stalls uploads
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
    const uint32_t start = millis();
    while (!online() && millis() - start < 15000) {
      view.drawReady();
      delay(400);
    }
  }
  if (!online()) {
    WiFi.mode(WIFI_AP_STA);
    WiFi.softAP("FullFill-S3", ADMIN_PASSWORD);
    logger::warn("WIFI", "Mode hotspot FullFill-S3, IP %s", WiFi.softAPIP().toString().c_str());
  }
  MDNS.begin("fullfill");
  MDNS.addService("https", "tcp", 443);
  configTzTime("WIB-7", "pool.ntp.org");
}

void setup() {
  Serial.begin(115200);
#if ARDUINO_USB_CDC_ON_BOOT
  Serial.setTxTimeoutMs(0);  // never block when no computer is listening
#endif
  nextion.begin(NEXTION_RX_PIN, NEXTION_TX_PIN);
  delay(1000);
  logger::info("SYSTEM", "ESP32 boot %s (%s)", FW_VERSION, resetReason());
  beginTelemetry();
  nextion.detect();
  logDisplay();
  view.sync(transaction.snapshot());
  startNetwork();
  startPayment(transaction);
  const bool serving = startWeb(nextion, view, transaction);
  if (!serving) {
    logger::error("WEB", "Server HTTPS gagal jalan");
    if (firmwarePending()) ESP.restart();  // back to the firmware that could be reached
  }
  std::lock_guard<std::mutex> lock(deviceLock);
  view.redraw();
}

// Buttons, detection and the screens, while no web request is using the display.
static void serveDisplay() {
  std::lock_guard<std::mutex> lock(deviceLock);
  const int button = nextion.pollButton();
  if (button == 2) {  // the display reloaded its ready page in the other theme
    view.redraw();
    logger::info("NEXTION", "Tema layar diganti");
  } else if (button >= 0) {  // Tidak / Ya on the paused screen, which has gone back to its first page by itself
    logger::info("NEXTION", "Tombol %s ditekan", button ? "Ya" : "Tidak");
    transaction.command(button ? "resume" : "end", millis());
    view.redraw();
  }

  if (!nextion.connected() && millis() - lastDetect > 5000) {
    static bool reportedMissing = false;
    if (nextion.detect()) view.redraw();
    lastDetect = millis();
    if (nextion.connected() || !reportedMissing) logDisplay();  // say "missing" once
    reportedMissing = !nextion.connected();
  }

  static uint32_t lastReport = 0;
  if (millis() - lastReport > 3000) {
    lastReport = millis();
    const bool up = online();
    char ip[16];
    snprintf(ip, sizeof(ip), "%s", (up ? WiFi.localIP() : WiFi.softAPIP()).toString().c_str());
    if (nextion.connected()) Serial.printf("[status] layar=%s@%lu net=%s%s\n", nextion.model().c_str(), (unsigned long)nextion.baud(), up ? "" : "ap ", ip);
    else Serial.printf("[status] layar=- net=%s%s\n", up ? "" : "ap ", ip);
  }

  transaction.tick(millis());
  static uint32_t lastSync = 0;
  if (millis() - lastSync >= 50) {  // the screen needs no more than that
    lastSync = millis();
    view.sync(transaction.snapshot(), &transaction);
  }
}

void loop() {
  // The hotspot may come up after the board did: keep trying to join it.
  static uint32_t lastJoin = 0;
  if (strlen(WIFI_SSID) > 0 && !online() && WiFi.softAPgetStationNum() == 0 && millis() - lastJoin > 30000) {
    lastJoin = millis();
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  }

  serveDisplay();
  delay(2);
}
