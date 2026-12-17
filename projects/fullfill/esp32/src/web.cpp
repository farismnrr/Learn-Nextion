#include "web.h"

#include <Update.h>
#include <WebServer.h>

#include "config.h"
#include "web_page.h"

static WebServer server(80);
static Nextion *nextion = nullptr;
static Demo *demo = nullptr;
static bool uploadAllowed = false;
static String uploadNote;  // why the last upload was cut off, for /status

// The web server gives up, without answering, after 5 s of silence: too short for a weak hotspot.
constexpr uint32_t UPLOAD_STALL_MS = 30000;

static bool authed() {
  if (server.authenticate("admin", ADMIN_PASSWORD)) return true;
  server.requestAuthentication();
  return false;
}

static String jsonText(const String &value) {
  String out = "\"";
  for (size_t i = 0; i < value.length(); i++) {
    const char c = value[i];
    if (c == '"' || c == '\\') out += '\\';
    if (static_cast<uint8_t>(c) >= 0x20) out += c;
  }
  return out + "\"";
}

// Why the board last started: tells a crash or a power dip apart from a normal boot.
static const char *resetReason() {
  switch (esp_reset_reason()) {
    case ESP_RST_POWERON: return "power on";
    case ESP_RST_SW: return "software";
    case ESP_RST_PANIC: return "crash";
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT: return "watchdog";
    case ESP_RST_BROWNOUT: return "brownout";
    default: return "other";
  }
}

static void handleStatus() {
  if (!authed()) return;
  String s = "{\"model\":" + jsonText(nextion->connected() ? nextion->model() : String());
  s += ",\"baud\":" + String(nextion->baud());
  s += ",\"online\":" + String(online() ? "true" : "false");
  s += ",\"ssid\":" + jsonText(online() ? WiFi.SSID() : String());
  s += ",\"ip\":" + jsonText((online() ? WiFi.localIP() : WiFi.softAPIP()).toString());
  s += ",\"button\":" + jsonText(demo->lastButton());
  s += ",\"mode\":" + jsonText(String(demo->modeName()));
  s += ",\"uptime\":" + String(millis() / 1000);
  s += ",\"reset\":" + jsonText(resetReason());
  s += ",\"lastUpload\":" + jsonText(uploadNote) + "}";
  server.send(200, "application/json", s);
}

static void handleScreen() {
  if (!authed()) return;
  if (!demo->select(server.arg("name"))) return server.send(400, "text/plain", "unknown screen");
  server.send(200, "text/plain", "ok");
}

static void receiveTft() {
  HTTPUpload &upload = server.upload();
  if (upload.status == UPLOAD_FILE_START) {
    uploadAllowed = server.authenticate("admin", ADMIN_PASSWORD);
    if (!uploadAllowed) return;
    server.client().setTimeout(UPLOAD_STALL_MS);
    uploadNote = "";
    const uint32_t baud = server.hasArg("baud") ? server.arg("baud").toInt() : 512000;
    nextion->startUpload(server.arg("size").toInt(), baud);
    Serial.printf("[tft] start %s bytes at %lu\n", server.arg("size").c_str(), static_cast<unsigned long>(baud));
  } else if (upload.status == UPLOAD_FILE_WRITE && uploadAllowed) {
    nextion->writeUpload(upload.buf, upload.currentSize);
  } else if (upload.status == UPLOAD_FILE_ABORTED && uploadAllowed) {
    uploadNote = "layar: koneksi putus setelah " + String(upload.totalSize) + " byte";
    Serial.println("[tft] " + uploadNote);
    nextion->abortUpload();
  }
}

static void finishTft() {
  if (!authed()) return;
  const bool ok = nextion->finishUpload();
  Serial.printf("[tft] %s %s\n", ok ? "done" : "failed", nextion->error().c_str());
  if (!ok) {
    const String why = nextion->error().length() ? nextion->error() : String("no file received");
    return server.send(500, "text/plain", "Gagal: " + why);
  }
  server.send(200, "text/plain", "Layar sudah diupdate");
  demo->show(Screen::Ready);
}

static void receiveFirmware() {
  HTTPUpload &upload = server.upload();
  if (upload.status == UPLOAD_FILE_START) {
    uploadAllowed = server.authenticate("admin", ADMIN_PASSWORD);
    if (!uploadAllowed) return;
    server.client().setTimeout(UPLOAD_STALL_MS);
    uploadNote = "";
    Update.begin(UPDATE_SIZE_UNKNOWN);
  } else if (upload.status == UPLOAD_FILE_WRITE && uploadAllowed) {
    Update.write(upload.buf, upload.currentSize);
  } else if (upload.status == UPLOAD_FILE_END && uploadAllowed) {
    Update.end(true);
  } else if (upload.status == UPLOAD_FILE_ABORTED) {
    uploadNote = "firmware: koneksi putus setelah " + String(upload.totalSize) + " byte";
    Update.abort();
  }
}

static void finishFirmware() {
  if (!authed()) return;
  if (!uploadAllowed || Update.hasError() || !Update.isFinished()) {
    return server.send(500, "text/plain", String("Gagal: ") + Update.errorString());
  }
  server.send(200, "text/plain", "Firmware terpasang, ESP32 restart");
  delay(500);
  ESP.restart();
}

void startWeb(Nextion &display, Demo &screens) {
  nextion = &display;
  demo = &screens;
  server.on("/", HTTP_GET, [] {
    if (authed()) server.send_P(200, "text/html", WEB_PAGE);
  });
  server.on("/status", HTTP_GET, handleStatus);
  server.on("/screen", HTTP_POST, handleScreen);
  server.on("/tft", HTTP_POST, finishTft, receiveTft);
  server.on("/firmware", HTTP_POST, finishFirmware, receiveFirmware);
  server.begin();
}

void handleWeb() { server.handleClient(); }
