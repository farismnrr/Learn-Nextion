// FullFill V7 on ESP32-S3: drives the Nextion with the same names and values as
// FullFIll_Teensy, shows demo screens (no sensors yet), and updates the display
// (.tft) and itself (.bin) over WiFi.
#include <Arduino.h>
#include <ESPmDNS.h>
#include <time.h>

#include "config.h"
#include "demo.h"
#include "nextion.h"
#include "web.h"

static Nextion nextion;
static Demo demo(nextion);
static uint32_t lastDetect = 0;

static void startNetwork() {
  if (strlen(WIFI_SSID) > 0) {
    WiFi.mode(WIFI_STA);
    WiFi.setSleep(false);  // modem sleep adds hundreds of ms of lag and stalls uploads
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
    const uint32_t start = millis();
    while (!online() && millis() - start < 15000) {
      demo.drawReady();
      delay(400);
    }
  }
  if (!online()) {
    WiFi.mode(WIFI_AP_STA);
    WiFi.softAP("FullFill-S3", ADMIN_PASSWORD);
  }
  MDNS.begin("fullfill");
  configTzTime("WIB-7", "pool.ntp.org");
}

void setup() {
  Serial.begin(115200);
  Serial.setTxTimeoutMs(0);  // never block when no computer is listening
  nextion.begin(NEXTION_RX_PIN, NEXTION_TX_PIN);
  delay(1000);
  nextion.detect();
  demo.show(Screen::Ready);
  startNetwork();
  startWeb(nextion, demo);
  demo.show(Screen::Ready);
}

void loop() {
  handleWeb();

  // The hotspot may come up after the board did: keep trying to join it.
  static uint32_t lastJoin = 0;
  if (strlen(WIFI_SSID) > 0 && !online() && WiFi.softAPgetStationNum() == 0 && millis() - lastJoin > 30000) {
    lastJoin = millis();
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  }

  const int button = nextion.pollButton();
  if (button == 2) {  // the display reloaded its ready page in the other theme
    demo.themeReloaded();
  } else if (button >= 0) {
    Serial.println(button ? "[button] Ya" : "[button] Tidak");
    demo.pressed(button == 1);
  }

  if (!nextion.connected() && millis() - lastDetect > 5000) {
    if (nextion.detect()) demo.redraw();
    lastDetect = millis();
    Serial.println(nextion.connected() ? "[nextion] " + nextion.model() : String("[nextion] not found"));
  }

  static uint32_t lastReport = 0;
  if (millis() - lastReport > 3000) {
    lastReport = millis();
    Serial.println("[status] layar=" + (nextion.connected() ? nextion.model() + "@" + String(nextion.baud()) : String("-")) +
                   " net=" + (online() ? WiFi.localIP().toString() : "ap " + WiFi.softAPIP().toString()));
  }

  demo.tick();
  delay(2);
}
