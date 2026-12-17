#include "web.h"

#include <Update.h>
#include <WebServer.h>

#include "config.h"
#include "logger.h"
#include "ota_health.h"
#include "telemetry.h"
#include "web_page.h"

static WebServer server(80);
static Nextion *nextion = nullptr;
static Demo *demo = nullptr;
static bool uploadAllowed = false;
static String uploadRefused;  // why this upload is not being written
static String uploadNote;  // why the last upload was cut off, for /status

// The web server gives up, without answering, after 5 s of silence: too short for a weak hotspot.
constexpr uint32_t UPLOAD_STALL_MS = 30000;

static bool authed() {
  if (server.authenticate("admin", ADMIN_PASSWORD)) return true;
  server.requestAuthentication();
  return false;
}

static String jsonText(const String &value) { return devlog::jsonString(value.c_str()).c_str(); }

// A browser sends the saved password with requests other websites make, too. Only
// this console (and ota.sh) can add a custom header, so a change requires it.
static bool sameConsole() { return server.header("X-FullFill") == "1"; }

static bool mayChange() {
  if (!authed()) return false;
  if (sameConsole()) return true;
  logger::warn("WEB", "Permintaan %s ditolak: bukan dari console", server.uri().c_str());
  server.send(403, "text/plain", "Ditolak: kirim dari halaman console");
  return false;
}

// The page only changes with the firmware: the browser keeps its copy and asks by tag.
static void handlePage() {
  if (!authed()) return;
  server.sendHeader("Cache-Control", "no-cache");
  server.sendHeader("ETag", WEB_PAGE_ETAG);
  if (server.header("If-None-Match") == WEB_PAGE_ETAG) return server.send(304);
  server.sendHeader("Content-Encoding", "gzip");
  server.send_P(200, "text/html", reinterpret_cast<PGM_P>(WEB_PAGE_GZ), sizeof(WEB_PAGE_GZ));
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
  s += ",\"lastUpload\":" + jsonText(uploadNote);
  s += ",\"device\":" + deviceJson() + "}";
  server.send(200, "application/json", s);
}

// Lines numbered `since` or later, a few at a time.
static void handleLogs() {
  if (!authed()) return;
  constexpr int MAX_LINES = 40;
  uint32_t since = strtoul(server.arg("since").c_str(), nullptr, 10);
  const uint32_t first = logger::first();
  const uint32_t lost = since > 0 && since < first ? first - since : 0;
  if (since < first) since = first;

  String lines;
  lines.reserve(4096);
  devlog::Entry e;
  for (int n = 0; n < MAX_LINES && logger::next(since, e); n++) {
    if (n) lines += ',';
    lines += "[" + String(e.seq) + "," + String(e.ms) + ",\"" + devlog::levelName(e.level) + "\",";
    lines += jsonText(e.source) + "," + jsonText(e.message) + "]";
    since = e.seq + 1;
  }
  server.send(200, "application/json",
              "{\"boot\":" + String(logger::bootId()) + ",\"next\":" + String(since) + ",\"lost\":" + String(lost) +
                  ",\"lines\":[" + lines + "]}");
}

static void handleScreen() {
  if (!mayChange()) return;
  const String name = server.arg("name");
  if (!demo->select(name)) return server.send(400, "text/plain", "unknown screen");
  logger::info("DEMO", "Mode layar: %s", name.c_str());
  server.send(200, "text/plain", "ok");
}

static void receiveTft() {
  HTTPUpload &upload = server.upload();
  if (upload.status == UPLOAD_FILE_START) {
    uploadAllowed = server.authenticate("admin", ADMIN_PASSWORD) && sameConsole();
    if (!uploadAllowed) return;
    server.client().setTimeout(UPLOAD_STALL_MS);
    uploadNote = "";
    const uint32_t baud = server.hasArg("baud") ? server.arg("baud").toInt() : 512000;
    logger::info("TFT", "Upload mulai: %ld byte, %lu baud", server.arg("size").toInt(), static_cast<unsigned long>(baud));
    if (!nextion->startUpload(server.arg("size").toInt(), baud)) logger::error("TFT", "%s", nextion->error().c_str());
  } else if (upload.status == UPLOAD_FILE_WRITE && uploadAllowed) {
    nextion->writeUpload(upload.buf, upload.currentSize);
  } else if (upload.status == UPLOAD_FILE_ABORTED && uploadAllowed) {
    uploadNote = "layar: koneksi putus setelah " + String(upload.totalSize) + " byte";
    logger::error("TFT", "Upload putus setelah %u byte", static_cast<unsigned>(upload.totalSize));
    nextion->abortUpload();
    uploadAllowed = false;
  }
}

static void finishTft() {
  const bool received = uploadAllowed;
  uploadAllowed = false;
  if (!mayChange()) return;
  const bool ok = received && nextion->finishUpload();
  if (ok) logger::info("TFT", "Layar sudah diupdate");
  if (!ok) {
    const String why = received && nextion->error().length() ? nextion->error() : String("no file received");
    logger::error("TFT", "Upload gagal: %s", why.c_str());
    return server.send(500, "text/plain", "Gagal: " + why);
  }
  server.send(200, "text/plain", "Layar sudah diupdate");
  demo->show(Screen::Ready);
}

static void receiveFirmware() {
  HTTPUpload &upload = server.upload();
  if (upload.status == UPLOAD_FILE_START) {
    uploadRefused = "";
    uploadAllowed = server.authenticate("admin", ADMIN_PASSWORD) && sameConsole();
    if (!uploadAllowed) return;
    server.client().setTimeout(UPLOAD_STALL_MS);
    uploadNote = "";
    // The client says how big the file is, so a wrong one is turned away before writing.
    const size_t size = strtoul(server.arg("size").c_str(), nullptr, 10);
    if (size > otaCapacity()) {
      uploadRefused = "file lebih besar dari partisi OTA";
      return;
    }
    logger::info("OTA", "Upload firmware mulai: %u byte", static_cast<unsigned>(size));
    confirmFirmware();  // it served this request: keep it as the one to fall back to
    Update.begin(UPDATE_SIZE_UNKNOWN);
  } else if (upload.status == UPLOAD_FILE_WRITE && uploadAllowed && !uploadRefused.length()) {
    Update.write(upload.buf, upload.currentSize);
  } else if (upload.status == UPLOAD_FILE_END && uploadAllowed && !uploadRefused.length()) {
    Update.end(true);
  } else if (upload.status == UPLOAD_FILE_ABORTED) {
    uploadNote = "firmware: koneksi putus setelah " + String(upload.totalSize) + " byte";
    logger::error("OTA", "Upload putus setelah %u byte", static_cast<unsigned>(upload.totalSize));
    Update.abort();
    uploadAllowed = false;
  }
}

static void finishFirmware() {
  const bool received = uploadAllowed;
  uploadAllowed = false;
  if (!mayChange()) return;
  if (!received || uploadRefused.length() || Update.hasError() || !Update.isFinished()) {
    const String why = uploadRefused.length() ? uploadRefused
                       : received             ? String(Update.errorString())
                                              : String("no file received");
    logger::error("OTA", "Upload gagal: %s", why.c_str());
    return server.send(500, "text/plain", "Gagal: " + why);
  }
  logger::info("OTA", "Firmware terpasang, restart");
  server.send(200, "text/plain", "Firmware terpasang, ESP32 restart");
  delay(500);
  ESP.restart();
}

void startWeb(Nextion &display, Demo &screens) {
  nextion = &display;
  demo = &screens;
  server.on("/", HTTP_GET, handlePage);
  static const char *headers[] = {"X-FullFill", "If-None-Match"};
  server.collectHeaders(headers, 2);
  server.on("/status", HTTP_GET, handleStatus);
  server.on("/logs", HTTP_GET, handleLogs);
  server.on("/screen", HTTP_POST, handleScreen);
  server.on("/tft", HTTP_POST, finishTft, receiveTft);
  server.on("/firmware", HTTP_POST, finishFirmware, receiveFirmware);
  server.begin();
}

void handleWeb() { server.handleClient(); }
