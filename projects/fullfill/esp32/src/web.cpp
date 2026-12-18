#include "web.h"

#include <Update.h>
#include <esp_https_server.h>
#include <esp_tls.h>

#include "config.h"
#include "device_lock.h"
#include "httputil.h"
#include "logger.h"
#include "ota_health.h"
#include "telemetry.h"
#include "tls_cert.h"
#include "web_page.h"

namespace {

Nextion *nextion = nullptr;
Demo *demo = nullptr;
txsim::Machine *transaction = nullptr;
String uploadNote;  // why the last upload was cut off, for /status

// An upload is given up after this long without a byte: a weak hotspot can stall for a while.
constexpr uint32_t UPLOAD_STALL_MS = 30000;

String jsonText(const String &value) { return devlog::jsonString(value.c_str()).c_str(); }

String header(httpd_req_t *req, const char *name) {
  char value[256];
  return httpd_req_get_hdr_value_str(req, name, value, sizeof(value)) == ESP_OK ? String(value) : String();
}

String arg(httpd_req_t *req, const char *name) {
  char query[128], value[32];
  if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK) return String();
  return httpd_query_key_value(query, name, value, sizeof(value)) == ESP_OK ? String(value) : String();
}

esp_err_t reply(httpd_req_t *req, const char *status, const char *type, const String &body) {
  httpd_resp_set_status(req, status);
  httpd_resp_set_type(req, type);
  httpd_resp_set_hdr(req, "X-Content-Type-Options", "nosniff");
  return httpd_resp_send(req, body.c_str(), body.length());
}

esp_err_t text(httpd_req_t *req, const char *status, const String &body) {
  return reply(req, status, "text/plain", body);
}

bool authed(httpd_req_t *req) {
  if (httputil::basicAuthMatches(header(req, "Authorization").c_str(), "admin", ADMIN_PASSWORD)) {
    // Someone reaching the console over HTTPS is the proof a new firmware is good.
    static bool confirmed = false;
    if (!confirmed) confirmFirmware();
    confirmed = true;
    return true;
  }
  httpd_resp_set_hdr(req, "WWW-Authenticate", "Basic realm=\"FullFill\"");
  text(req, "401 Unauthorized", "Login dulu");
  return false;
}

// A browser sends the saved password with requests other websites make, too. Only
// this console (and ota.sh) can add a custom header, so a change requires it.
bool mayChange(httpd_req_t *req) {
  if (!authed(req)) return false;
  if (header(req, "X-FullFill") == "1") return true;
  logger::warn("WEB", "Permintaan %s ditolak: bukan dari console", req->uri);
  text(req, "403 Forbidden", "Ditolak: kirim dari halaman console");
  return false;
}

// The page only changes with the firmware: the browser keeps its copy and asks by tag.
esp_err_t handlePage(httpd_req_t *req) {
  if (!authed(req)) return ESP_OK;
  httpd_resp_set_hdr(req, "Cache-Control", "no-cache");
  httpd_resp_set_hdr(req, "ETag", WEB_PAGE_ETAG);
  if (header(req, "If-None-Match") == WEB_PAGE_ETAG) {
    httpd_resp_set_status(req, "304 Not Modified");
    return httpd_resp_send(req, nullptr, 0);
  }
  httpd_resp_set_type(req, "text/html");
  httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
  return httpd_resp_send(req, reinterpret_cast<const char *>(WEB_PAGE_GZ), sizeof(WEB_PAGE_GZ));
}

esp_err_t handleStatus(httpd_req_t *req) {
  if (!authed(req)) return ESP_OK;
  String s;
  {
    std::lock_guard<std::mutex> lock(deviceLock);
    s = "{\"model\":" + jsonText(nextion->connected() ? nextion->model() : String());
    s += ",\"baud\":" + String(nextion->baud());
    s += ",\"button\":" + jsonText(demo->lastButton());
    s += ",\"mode\":" + jsonText(String(demo->modeName()));
  }
  s += ",\"online\":" + String(online() ? "true" : "false");
  s += ",\"ssid\":" + jsonText(online() ? WiFi.SSID() : String());
  s += ",\"ip\":" + jsonText((online() ? WiFi.localIP() : WiFi.softAPIP()).toString());
  s += ",\"uptime\":" + String(millis() / 1000);
  s += ",\"reset\":" + jsonText(resetReason());
  s += ",\"lastUpload\":" + jsonText(uploadNote);
  s += ",\"device\":" + deviceJson() + "}";
  return reply(req, "200 OK", "application/json", s);
}

// The simulated transaction: its state now.
esp_err_t handleTx(httpd_req_t *req) {
  if (!authed(req)) return ESP_OK;
  std::lock_guard<std::mutex> lock(deviceLock);
  return reply(req, "200 OK", "application/json", transaction->json().c_str());
}

// A button press: ?cmd=start, ?channel=normal or ?target=500. Answers with the new state.
esp_err_t handleTxChange(httpd_req_t *req) {
  if (!mayChange(req)) return ESP_OK;
  const String cmd = arg(req, "cmd"), channel = arg(req, "channel"), target = arg(req, "target");
  std::lock_guard<std::mutex> lock(deviceLock);
  const bool done = cmd.length()       ? transaction->command(cmd.c_str(), millis())
                    : channel.length() ? transaction->setChannel(channel.c_str())
                                       : transaction->setTarget(target.toInt());
  if (!done) return text(req, "409 Conflict", "Tidak berlaku pada kondisi sekarang");
  return reply(req, "200 OK", "application/json", transaction->json().c_str());
}

// Lines numbered `since` or later, a few at a time.
esp_err_t handleLogs(httpd_req_t *req) {
  if (!authed(req)) return ESP_OK;
  constexpr int MAX_LINES = 40;
  uint32_t since = strtoul(arg(req, "since").c_str(), nullptr, 10);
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
  return reply(req, "200 OK", "application/json",
               "{\"boot\":" + String(logger::bootId()) + ",\"next\":" + String(since) + ",\"lost\":" + String(lost) +
                   ",\"lines\":[" + lines + "]}");
}

esp_err_t handleScreen(httpd_req_t *req) {
  if (!mayChange(req)) return ESP_OK;
  const String name = arg(req, "name");
  std::lock_guard<std::mutex> lock(deviceLock);
  if (!demo->select(name)) return text(req, "400 Bad Request", "unknown screen");
  logger::info("DEMO", "Mode layar: %s", name.c_str());
  return text(req, "200 OK", "ok");
}

// Feeds the request body, which is the file itself, to `take` piece by piece.
// False when the connection closed or nothing came for UPLOAD_STALL_MS.
template <typename Take>
bool readBody(httpd_req_t *req, size_t &received, Take take) {
  static uint8_t buffer[2048];  // the server has one task: one request at a time
  received = 0;
  uint32_t lastData = millis();
  while (received < req->content_len) {
    const int n = httpd_req_recv(req, reinterpret_cast<char *>(buffer), min(sizeof(buffer), req->content_len - received));
    if (n > 0) {
      take(buffer, static_cast<size_t>(n));
      received += n;
      lastData = millis();
    } else {
      const bool quiet = n == HTTPD_SOCK_ERR_TIMEOUT || n == ESP_TLS_ERR_SSL_WANT_READ || n == ESP_TLS_ERR_SSL_TIMEOUT;
      if (!quiet || millis() - lastData >= UPLOAD_STALL_MS) return false;
    }
  }
  return true;
}

esp_err_t handleTft(httpd_req_t *req) {
  if (!mayChange(req)) return ESP_OK;
  uploadNote = "";
  const String wanted = arg(req, "baud");
  const uint32_t baud = wanted.length() ? wanted.toInt() : 512000;
  std::lock_guard<std::mutex> lock(deviceLock);  // the display is ours until the file is in
  logger::info("TFT", "Upload mulai: %u byte, %lu baud", static_cast<unsigned>(req->content_len),
               static_cast<unsigned long>(baud));
  if (!nextion->startUpload(req->content_len, baud)) logger::error("TFT", "%s", nextion->error().c_str());

  size_t received;
  if (!readBody(req, received, [](uint8_t *data, size_t length) { nextion->writeUpload(data, length); })) {
    uploadNote = "layar: koneksi putus setelah " + String(received) + " byte";
    logger::error("TFT", "Upload putus setelah %u byte", static_cast<unsigned>(received));
    nextion->abortUpload();
    return ESP_FAIL;
  }
  if (!nextion->finishUpload()) {
    logger::error("TFT", "Upload gagal: %s", nextion->error().c_str());
    return text(req, "500 Internal Server Error", "Gagal: " + nextion->error());
  }
  logger::info("TFT", "Layar sudah diupdate");
  text(req, "200 OK", "Layar sudah diupdate");
  demo->show(Screen::Ready);
  return ESP_OK;
}

esp_err_t handleFirmware(httpd_req_t *req) {
  if (!mayChange(req)) return ESP_OK;
  uploadNote = "";
  const size_t size = req->content_len;
  if (size == 0 || size > otaCapacity()) {
    logger::error("OTA", "Upload ditolak: %u byte", static_cast<unsigned>(size));
    return text(req, "500 Internal Server Error", "Gagal: file kosong atau lebih besar dari partisi OTA");
  }
  logger::info("OTA", "Upload firmware mulai: %u byte", static_cast<unsigned>(size));
  Update.begin(size);

  size_t received;
  if (!readBody(req, received, [](uint8_t *data, size_t length) { Update.write(data, length); })) {
    uploadNote = "firmware: koneksi putus setelah " + String(received) + " byte";
    logger::error("OTA", "Upload putus setelah %u byte", static_cast<unsigned>(received));
    Update.abort();
    return ESP_FAIL;
  }
  if (!Update.end() || Update.hasError()) {
    const String why = Update.errorString();
    logger::error("OTA", "Upload gagal: %s", why.c_str());
    return text(req, "500 Internal Server Error", "Gagal: " + why);
  }
  logger::info("OTA", "Firmware terpasang, restart");
  text(req, "200 OK", "Firmware terpasang, ESP32 restart");
  delay(500);
  ESP.restart();
  return ESP_OK;
}

// Plain HTTP serves nothing and asks for no password: it points at HTTPS.
esp_err_t redirect(httpd_req_t *req) {
  const String fallback = (online() ? WiFi.localIP() : WiFi.softAPIP()).toString();
  const std::string to = httputil::httpsLocation(header(req, "Host").c_str(), fallback.c_str(), req->uri);
  // Temporary, so a board that rolled back to older firmware is not stuck behind a cached redirect.
  httpd_resp_set_status(req, "307 Temporary Redirect");
  httpd_resp_set_hdr(req, "Location", to.c_str());
  return httpd_resp_send(req, nullptr, 0);
}

void route(httpd_handle_t server, const char *uri, httpd_method_t method, esp_err_t (*handler)(httpd_req_t *)) {
  httpd_uri_t entry = {};
  entry.uri = uri;
  entry.method = method;
  entry.handler = handler;
  httpd_register_uri_handler(server, &entry);
}

void startRedirect() {
  httpd_config_t config = HTTPD_DEFAULT_CONFIG();
  config.max_open_sockets = 2;
  config.max_req_hdr_len = 2048;
  config.lru_purge_enable = true;
  config.uri_match_fn = httpd_uri_match_wildcard;
  httpd_handle_t server = nullptr;
  if (httpd_start(&server, &config) != ESP_OK) {
    logger::warn("WEB", "Redirect HTTP tidak jalan");
    return;
  }
  route(server, "/*", HTTP_GET, redirect);
  route(server, "/*", HTTP_HEAD, redirect);
  route(server, "/*", HTTP_POST, redirect);
}

}  // namespace

bool startWeb(Nextion &display, Demo &screens, txsim::Machine &simulation) {
  nextion = &display;
  demo = &screens;
  transaction = &simulation;

  httpd_ssl_config_t config = HTTPD_SSL_CONFIG_DEFAULT();
  config.servercert = reinterpret_cast<const uint8_t *>(TLS_CHAIN_PEM);
  config.servercert_len = sizeof(TLS_CHAIN_PEM);
  config.prvtkey_pem = reinterpret_cast<const uint8_t *>(TLS_KEY_PEM);
  config.prvtkey_len = sizeof(TLS_KEY_PEM);
  config.httpd.stack_size = 12288;
  config.httpd.max_open_sockets = 3;  // each TLS session holds some 40 KB of heap
  config.httpd.lru_purge_enable = true;
  config.httpd.max_req_hdr_len = 2048;  // browsers send long header sets
  config.httpd.recv_wait_timeout = 10;
  config.httpd.send_wait_timeout = 10;

  httpd_handle_t server = nullptr;
  if (httpd_ssl_start(&server, &config) != ESP_OK) return false;
  route(server, "/", HTTP_GET, handlePage);
  route(server, "/status", HTTP_GET, handleStatus);
  route(server, "/logs", HTTP_GET, handleLogs);
  route(server, "/tx", HTTP_GET, handleTx);
  route(server, "/tx", HTTP_POST, handleTxChange);
  route(server, "/screen", HTTP_POST, handleScreen);
  route(server, "/tft", HTTP_POST, handleTft);
  route(server, "/firmware", HTTP_POST, handleFirmware);
  startRedirect();
  return true;
}
