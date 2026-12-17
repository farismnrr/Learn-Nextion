// FullFill V7 on ESP32-S3: drives the Nextion with the same names and values as
// FullFIll_Teensy, shows demo screens (no sensors yet), and updates the display
// (.tft) and itself (.bin) over WiFi.
#include <Arduino.h>
#include <ESPmDNS.h>
#include <Update.h>
#include <WebServer.h>
#include <WiFi.h>
#include <time.h>

#include "nextion.h"
#include "web_page.h"

#if __has_include("secrets.h")
#include "secrets.h"
#else
#error "Copy include/secrets.example.h to include/secrets.h and set ADMIN_PASSWORD"
#endif

static_assert(sizeof(ADMIN_PASSWORD) > 8, "ADMIN_PASSWORD needs at least 8 characters");

// Picture IDs, fixed by the HMI (NextionTheme.h DARK_THEME).
constexpr int PIC_WIFI_DOWN = 13, PIC_USED = 15, PIC_FILLING = 17, PIC_WIFI_OFF = 18, PIC_WIFI_ON = 19, PIC_QUOTA = 20;

enum class Screen { Ready, Quota, Fill, Confirm, Offline, Weighing, Done };

static Nextion nextion;
static WebServer server(80);
static Screen screen = Screen::Ready;
static bool autoDemo = true;
static uint32_t screenSince = 0, lastTick = 0, lastDetect = 0;
static int fillPercent = 0;
static String lastButton = "-";
static bool uploadAllowed = false;
static String uploadNote;  // why the last upload was cut off, for /status

// The web server gives up, without answering, after 5 s of silence: too short for a weak hotspot.
constexpr uint32_t UPLOAD_STALL_MS = 30000;

static bool online() { return WiFi.status() == WL_CONNECTED; }

// The board has no battery clock: the time is unknown until NTP answers.
static bool clockReady() { return time(nullptr) > 1700000000; }
static bool loading() { return !clockReady() && millis() < 40000; }

static String clockText(const char *format) {
  struct tm now;
  if (!clockReady() || !getLocalTime(&now, 5)) return "";
  char buffer[32];
  strftime(buffer, sizeof(buffer), format, &now);
  return buffer;
}

static const char *const DAYS[] = {"Minggu", "Senin", "Selasa", "Rabu", "Kamis", "Jumat", "Sabtu"};
static const char *const MONTHS[] = {"Januari", "Februari", "Maret",     "April",   "Mei",      "Juni",
                                     "Juli",    "Agustus",  "September", "Oktober", "November", "Desember"};

// "Kamis, 17 Desember 2026"
static String longDate() {
  struct tm now;
  if (!clockReady() || !getLocalTime(&now, 5)) return "";
  return String(DAYS[now.tm_wday]) + ", " + now.tm_mday + " " + MONTHS[now.tm_mon] + " " + (now.tm_year + 1900);
}

// The HMI shows only the time, cut from this "HH:MM date" string like the Teensy's.
static void header() {
  nextion.num("pWifi.pic", nextion.art(online() ? PIC_WIFI_ON : PIC_WIFI_OFF));
  nextion.text("txtPojokJamTgl", clockText("%H:%M %d/%m/%Y"));
}

// The three sentences of a status screen, as FullFIll_Teensy words them.
static void messages(int picture, const char *first, const char *second, const char *third) {
  nextion.cmd("page 3");
  nextion.num("p1.pic", nextion.art(picture));
  nextion.text("txtMsg01", first);
  nextion.text("txtMsg02", second);
  nextion.text("txtMsg03", third);
  header();
}

// Live parts of the ready screen: a dot animation while joining WiFi and fetching the time.
static void drawReady() {
  nextion.num("pWifi.pic", nextion.art(online() ? PIC_WIFI_ON : PIC_WIFI_OFF));
  if (loading()) {
    static const char *const dots[] = {".", "..", "..."};
    nextion.text("txtHariTgl", online() ? "Menyinkronkan jam" : "Menghubungkan Wi-Fi");
    nextion.text("txtBoxJamTgl", dots[millis() / 400 % 3]);
    nextion.text("txtMsgJam", "Menyiapkan Dispenser");
  } else {
    nextion.text("txtHariTgl", clockReady() ? longDate() : String("Jam belum tersinkron"));
    nextion.text("txtBoxJamTgl", clockReady() ? clockText("%H:%M") : String("--:--"));
    nextion.text("txtMsgJam", "Dispenser siap digunakan");
  }
}

static void show(Screen next) {
  screen = next;
  screenSince = millis();
  switch (next) {
    case Screen::Ready:
      nextion.cmd("page 0");
      drawReady();
      break;
    case Screen::Quota:
      messages(PIC_QUOTA, "Hallo", "Kuota Air Anda yang Tersedia: 1.500,00 ml",
               "Gunakan Sensor Touchless Untuk Alirkan Air ke Tumbler Anda");
      break;
    case Screen::Weighing:
      messages(PIC_USED, "Silakan menunggu, sedang proses penimbangan", "", "Jangan Ambil Tumbler Anda");
      break;
    case Screen::Done:
      messages(PIC_USED, "Transaksi Anda Sudah Selesai", "Pemakaian Air Anda: 296,58 ml", "Silakan Ambil Tumbler Anda");
      break;
    case Screen::Fill:
      fillPercent = 0;
      nextion.cmd("page 4");
      nextion.num("p1.pic", nextion.art(PIC_FILLING));
      nextion.num("ProgBar01.val", 0);
      header();
      break;
    case Screen::Confirm:
      nextion.cmd("page 1");
      header();
      break;
    case Screen::Offline:
      nextion.cmd("page 2");
      nextion.num("p1.pic", nextion.art(PIC_WIFI_DOWN));
      nextion.text("txtMsg01", "Maaf,");
      nextion.text("txtMsg02", "Terjadi Gangguan Pada Koneksi Jaringan");
      nextion.text("txtMsg03", "Out Of Service");
      header();
      break;
  }
}

static void demoTick() {
  const uint32_t age = millis() - screenSince;
  if (screen == Screen::Fill && millis() - lastTick >= 150 && fillPercent < 100) {
    lastTick = millis();
    nextion.num("ProgBar01.val", ++fillPercent);
  }
  if (screen == Screen::Ready && millis() - lastTick >= 400) {
    lastTick = millis();
    drawReady();
  }
  if (!autoDemo || (screen == Screen::Ready && loading())) return;
  if (screen == Screen::Ready && age > 5000) show(Screen::Quota);
  else if (screen == Screen::Quota && age > 5000) show(Screen::Fill);
  else if (screen == Screen::Fill && age > 18000) show(Screen::Weighing);
  else if (screen == Screen::Weighing && age > 3000) show(Screen::Done);
  else if (screen == Screen::Done && age > 5000) show(Screen::Ready);
}

// ── web ──────────────────────────────────────────────────────────────────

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
  static const char *const names[] = {"ready", "quota", "fill", "confirm", "offline", "weighing", "done"};
  String s = "{\"model\":" + jsonText(nextion.connected() ? nextion.model() : String());
  s += ",\"baud\":" + String(nextion.baud());
  s += ",\"online\":" + String(online() ? "true" : "false");
  s += ",\"ssid\":" + jsonText(online() ? WiFi.SSID() : String());
  s += ",\"ip\":" + jsonText((online() ? WiFi.localIP() : WiFi.softAPIP()).toString());
  s += ",\"button\":" + jsonText(lastButton == "-" ? String() : lastButton);
  s += ",\"mode\":" + jsonText(autoDemo ? String("auto") : String(names[static_cast<int>(screen)]));
  s += ",\"uptime\":" + String(millis() / 1000);
  s += ",\"reset\":" + jsonText(resetReason());
  s += ",\"lastUpload\":" + jsonText(uploadNote) + "}";
  server.send(200, "application/json", s);
}

static void handleScreen() {
  if (!authed()) return;
  const String name = server.arg("name");
  autoDemo = name == "auto";
  if (name == "ready" || name == "auto") show(Screen::Ready);
  else if (name == "quota") show(Screen::Quota);
  else if (name == "fill") show(Screen::Fill);
  else if (name == "confirm") show(Screen::Confirm);
  else if (name == "offline") show(Screen::Offline);
  else return server.send(400, "text/plain", "unknown screen");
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
    nextion.startUpload(server.arg("size").toInt(), baud);
    Serial.printf("[tft] start %s bytes at %lu\n", server.arg("size").c_str(), static_cast<unsigned long>(baud));
  } else if (upload.status == UPLOAD_FILE_WRITE && uploadAllowed) {
    nextion.writeUpload(upload.buf, upload.currentSize);
  } else if (upload.status == UPLOAD_FILE_ABORTED && uploadAllowed) {
    uploadNote = "layar: koneksi putus setelah " + String(upload.totalSize) + " byte";
    Serial.println("[tft] " + uploadNote);
    nextion.abortUpload();
  }
}

static void finishTft() {
  if (!authed()) return;
  const bool ok = nextion.finishUpload();
  Serial.printf("[tft] %s %s\n", ok ? "done" : "failed", nextion.error().c_str());
  if (!ok) {
    const String why = nextion.error().length() ? nextion.error() : String("no file received");
    return server.send(500, "text/plain", "Gagal: " + why);
  }
  server.send(200, "text/plain", "Layar sudah diupdate");
  show(Screen::Ready);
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

static void startNetwork() {
  if (strlen(WIFI_SSID) > 0) {
    WiFi.mode(WIFI_STA);
    WiFi.setSleep(false);  // modem sleep adds hundreds of ms of lag and stalls uploads
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
    const uint32_t start = millis();
    while (!online() && millis() - start < 15000) {
      drawReady();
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
  show(Screen::Ready);
  startNetwork();

  server.on("/", HTTP_GET, [] {
    if (authed()) server.send_P(200, "text/html", WEB_PAGE);
  });
  server.on("/status", HTTP_GET, handleStatus);
  server.on("/screen", HTTP_POST, handleScreen);
  server.on("/tft", HTTP_POST, finishTft, receiveTft);
  server.on("/firmware", HTTP_POST, finishFirmware, receiveFirmware);
  server.begin();

  show(Screen::Ready);
}

void loop() {
  server.handleClient();

  // The hotspot may come up after the board did: keep trying to join it.
  static uint32_t lastJoin = 0;
  if (strlen(WIFI_SSID) > 0 && !online() && WiFi.softAPgetStationNum() == 0 && millis() - lastJoin > 30000) {
    lastJoin = millis();
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  }

  const int button = nextion.pollButton();
  if (button == 2) {  // the display reloaded its ready page in the other theme
    screen = Screen::Ready;
    screenSince = millis();
  } else if (button >= 0) {
    lastButton = button ? "Ya" : "Tidak";
    Serial.println("[button] " + lastButton);
    screen = Screen::Ready;  // the HMI already went back to page 0
    show(button ? Screen::Fill : Screen::Ready);
  }

  if (!nextion.connected() && millis() - lastDetect > 5000) {
    if (nextion.detect()) show(screen);
    lastDetect = millis();
    Serial.println(nextion.connected() ? "[nextion] " + nextion.model() : String("[nextion] not found"));
  }

  static uint32_t lastReport = 0;
  if (millis() - lastReport > 3000) {
    lastReport = millis();
    Serial.println("[status] layar=" + (nextion.connected() ? nextion.model() + "@" + String(nextion.baud()) : String("-")) +
                   " net=" + (online() ? WiFi.localIP().toString() : "ap " + WiFi.softAPIP().toString()));
  }

  demoTick();
  delay(2);
}
