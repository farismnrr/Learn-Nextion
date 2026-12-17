#pragma once
#include "Arduino.h"

enum wl_status_t { WL_IDLE_STATUS, WL_CONNECTED, WL_DISCONNECTED };
enum wifi_mode_t { WIFI_OFF, WIFI_STA, WIFI_AP, WIFI_AP_STA };
enum WiFiEvent_t { ARDUINO_EVENT_WIFI_STA_GOT_IP, ARDUINO_EVENT_WIFI_STA_DISCONNECTED, ARDUINO_EVENT_OTHER };
struct WiFiEventInfo_t {};

struct IPAddress {
  const char *text;
  String toString() const { return String(text); }
};

struct WiFiClass {
  bool connected = false;
  bool joins = false;  // whether begin() succeeds
  wifi_mode_t currentMode = WIFI_OFF;
  int begins = 0, stations = 0, rssi = -55;
  bool sleep = true;
  std::string hotspot, network = "Lab WiFi";
  std::function<void(WiFiEvent_t, WiFiEventInfo_t)> handler;

  wl_status_t status() const { return connected ? WL_CONNECTED : WL_DISCONNECTED; }
  String SSID() const { return String(network); }
  IPAddress localIP() const { return {"192.168.137.106"}; }
  IPAddress softAPIP() const { return {"192.168.4.1"}; }
  int RSSI() const { return rssi; }
  void mode(wifi_mode_t wanted) { currentMode = wanted; }
  void setSleep(bool on) { sleep = on; }
  void begin(const char *, const char *) {
    begins++;
    if (joins) connected = true;
  }
  void softAP(const char *name, const char *) { hotspot = name; }
  int softAPgetStationNum() const { return stations; }
  void onEvent(std::function<void(WiFiEvent_t, WiFiEventInfo_t)> f) { handler = f; }
  void emit(WiFiEvent_t event) { handler(event, {}); }
};
inline WiFiClass WiFi;
