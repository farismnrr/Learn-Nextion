#include "web.h"

#include <Update.h>
#include <esp_https_server.h>
#include <esp_tls.h>

#include "config.h"
#include "device_lock.h"
#include "httputil.h"
#include "logger.h"
#include "ota_health.h"
#include "teensy_ota.h"
#include "telemetry.h"
#include "tls_cert.h"
#include "web_page.h"

namespace {

Nextion *nextion = nullptr;
View *view = nullptr;
txsim::Machine *transaction = nullptr;
char uploadNote[64] = "";  // why the last upload was cut off, for /status

// An upload is given up after this long without a byte: a weak hotspot can stall for a while.
constexpr uint32_t UPLOAD_STALL_MS = 30000;

// A bounded text builder on the stack: the console's answers are small, so no heap is needed
// (a String that grows and shrinks on every poll fragments a 320 KB heap). Past its end it
// stops writing and says so, instead of overrunning.
template <size_t N>
class Out {
public:
  void raw(const char *text) {
    const size_t n = strlen(text);
    if (len_ + n >= N) return void(full_ = true);
    memcpy(buf_ + len_, text, n + 1);
    len_ += n;
  }
  void quoted(const char *text) {
    if (len_ + 3 > N) return void(full_ = true);
    len_ += devlog::jsonQuote(text, buf_ + len_, N - len_);
  }
  void number(uint32_t value) {
    char digits[12];
    snprintf(digits, sizeof(digits), "%lu", static_cast<unsigned long>(value));
    raw(digits);
  }
  const char *c_str() const { return buf_; }
  size_t size() const { return len_; }
  bool ok() const { return !full_; }

private:
  char buf_[N] = "";
  size_t len_ = 0;
  bool full_ = false;
};

// Copy a header or a query value into `value`; empty when it is missing or does not fit.
void header(httpd_req_t *req, const char *name, char *value, size_t size) {
  if (httpd_req_get_hdr_value_str(req, name, value, size) != ESP_OK) *value = 0;
}

void arg(httpd_req_t *req, const char *name, char *value, size_t size) {
  char query[128];
  if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK || httpd_query_key_value(query, name, value, size) != ESP_OK)
    *value = 0;
}

esp_err_t reply(httpd_req_t *req, const char *status, const char *type, const char *body, size_t length) {
  httpd_resp_set_status(req, status);
  httpd_resp_set_type(req, type);
  httpd_resp_set_hdr(req, "X-Content-Type-Options", "nosniff");
  return httpd_resp_send(req, body, length);
}
esp_err_t reply(httpd_req_t *req, const char *status, const char *type, const char *body) {
  return reply(req, status, type, body, strlen(body));
}

esp_err_t text(httpd_req_t *req, const char *status, const char *body) { return reply(req, status, "text/plain", body); }

bool authed(httpd_req_t *req) {
  char auth[256];
  header(req, "Authorization", auth, sizeof(auth));
  if (httputil::basicAuthMatches(auth, "admin", ADMIN_PASSWORD)) {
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
  char marker[4];
  header(req, "X-FullFill", marker, sizeof(marker));
  if (!strcmp(marker, "1")) return true;
  logger::warn("WEB", "Permintaan %s ditolak: bukan dari console", req->uri);
  text(req, "403 Forbidden", "Ditolak: kirim dari halaman console");
  return false;
}

// The page only changes with the firmware: the browser keeps its copy and asks by tag.
esp_err_t handlePage(httpd_req_t *req) {
  if (!authed(req)) return ESP_OK;
  httpd_resp_set_hdr(req, "Cache-Control", "no-cache");
  httpd_resp_set_hdr(req, "ETag", WEB_PAGE_ETAG);
  char tag[64];
  header(req, "If-None-Match", tag, sizeof(tag));
  if (!strcmp(tag, WEB_PAGE_ETAG)) {
    httpd_resp_set_status(req, "304 Not Modified");
    return httpd_resp_send(req, nullptr, 0);
  }
  httpd_resp_set_type(req, "text/html");
  httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
  return httpd_resp_send(req, reinterpret_cast<const char *>(WEB_PAGE_GZ), sizeof(WEB_PAGE_GZ));
}

esp_err_t handleStatus(httpd_req_t *req) {
  if (!authed(req)) return ESP_OK;
  Out<1024> out;
  {
    std::lock_guard<std::mutex> lock(deviceLock);
    out.raw("{\"model\":");
    out.quoted(nextion->connected() ? nextion->model().c_str() : "");
    out.raw(",\"baud\":");
    out.number(nextion->baud());
  }
  const bool up = online();
  out.raw(up ? ",\"online\":true,\"ssid\":" : ",\"online\":false,\"ssid\":");
  out.quoted(up ? WiFi.SSID().c_str() : "");
  out.raw(",\"ip\":");
  out.quoted((up ? WiFi.localIP() : WiFi.softAPIP()).toString().c_str());
  out.raw(",\"uptime\":");
  out.number(millis() / 1000);
  out.raw(",\"reset\":");
  out.quoted(resetReason());
  out.raw(",\"lastUpload\":");
  out.quoted(uploadNote);
  char device[512];
  if (!deviceJson(device, sizeof(device))) strcpy(device, "null");
  out.raw(",\"device\":");
  out.raw(device);
  out.raw("}");
  if (!out.ok()) return text(req, "500 Internal Server Error", "Status terlalu panjang");
  return reply(req, "200 OK", "application/json", out.c_str(), out.size());
}

// The simulated transaction: its state now.
esp_err_t handleTx(httpd_req_t *req) {
  if (!authed(req)) return ESP_OK;
  char json[txsim::JSON_MAX];
  {
    std::lock_guard<std::mutex> lock(deviceLock);
    transaction->json(json, sizeof(json));
  }
  return reply(req, "200 OK", "application/json", json);
}

// The payment QR as rows of 0 and 1 (1 is a dark module), a row at a time, for the console's small screen.
// `id` says which order it is, `{"id":0,"rows":[]}` when there is none.
esp_err_t handleQr(httpd_req_t *req) {
  if (!authed(req)) return ESP_OK;
  static qr::Code code;  // the server has one task: one request at a time
  uint32_t id = 0;
  std::string url;
  {
    std::lock_guard<std::mutex> lock(deviceLock);
    if (transaction->qr(code)) {
      id = transaction->snapshot().qrSerial;
      url = transaction->qrUrl();
    }
  }
  httpd_resp_set_status(req, "200 OK");
  httpd_resp_set_type(req, "application/json");
  httpd_resp_set_hdr(req, "X-Content-Type-Options", "nosniff");
  Out<320> head;
  head.raw("{\"id\":");
  head.number(id);
  head.raw(",\"url\":");
  head.quoted(url.c_str());
  head.raw(",\"rows\":[");
  if (httpd_resp_send_chunk(req, head.c_str(), head.size()) != ESP_OK) return ESP_FAIL;
  const int n = id ? code.size() : 0;
  for (int y = 0; y < n; y++) {
    char row[qr::MAX_SIZE + 4];
    size_t length = 0;
    if (y) row[length++] = ',';
    row[length++] = '"';
    for (int x = 0; x < n; x++) row[length++] = code.dark(x, y) ? '1' : '0';
    row[length++] = '"';
    if (httpd_resp_send_chunk(req, row, length) != ESP_OK) return ESP_FAIL;
  }
  httpd_resp_send_chunk(req, "]}", 2);
  return httpd_resp_send_chunk(req, nullptr, 0);
}

// A button press: ?cmd=start or ?channel=normal. Answers with the new state.
esp_err_t handleTxChange(httpd_req_t *req) {
  if (!mayChange(req)) return ESP_OK;
  char cmd[24], channel[24];
  arg(req, "cmd", cmd, sizeof(cmd));
  arg(req, "channel", channel, sizeof(channel));
  std::lock_guard<std::mutex> lock(deviceLock);
  const bool done = *cmd ? transaction->command(cmd, millis()) : transaction->setChannel(channel);
  if (!done) return text(req, "409 Conflict", "Tidak berlaku pada kondisi sekarang");
  char json[txsim::JSON_MAX];
  transaction->json(json, sizeof(json));
  return reply(req, "200 OK", "application/json", json);
}

// Lines numbered `since` or later, a few at a time. Sent in pieces, one line each, so the
// answer never has to exist whole in memory.
esp_err_t handleLogs(httpd_req_t *req) {
  if (!authed(req)) return ESP_OK;
  constexpr uint32_t MAX_LINES = 40;
  char value[16];
  arg(req, "since", value, sizeof(value));
  uint32_t since = strtoul(value, nullptr, 10);
  const uint32_t first = logger::first();
  const uint32_t lost = since > 0 && since < first ? first - since : 0;
  if (since < first) since = first;
  const uint32_t end = logger::end();
  const uint32_t count = end > since ? min(MAX_LINES, end - since) : 0;   // numbers are consecutive

  httpd_resp_set_status(req, "200 OK");
  httpd_resp_set_type(req, "application/json");
  httpd_resp_set_hdr(req, "X-Content-Type-Options", "nosniff");
  Out<128> head;
  head.raw("{\"boot\":");
  head.number(logger::bootId());
  head.raw(",\"next\":");
  head.number(since + count);
  head.raw(",\"lost\":");
  head.number(lost);
  head.raw(",\"lines\":[");
  if (httpd_resp_send_chunk(req, head.c_str(), head.size()) != ESP_OK) return ESP_FAIL;
  devlog::Entry e;
  for (uint32_t n = 0; n < count && logger::next(since, e); n++) {
    Out<384> line;
    if (n) line.raw(",");
    line.raw("[");
    line.number(e.seq);
    line.raw(",");
    line.number(e.ms);
    line.raw(",\"");
    line.raw(devlog::levelName(e.level));
    line.raw("\",");
    line.quoted(e.source);
    line.raw(",");
    line.quoted(e.message);
    line.raw("]");
    if (httpd_resp_send_chunk(req, line.c_str(), line.size()) != ESP_OK) return ESP_FAIL;
    since = e.seq + 1;
  }
  httpd_resp_send_chunk(req, "]}", 2);
  return httpd_resp_send_chunk(req, nullptr, 0);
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
  *uploadNote = 0;
  char wanted[16];
  arg(req, "baud", wanted, sizeof(wanted));
  const uint32_t baud = *wanted ? strtoul(wanted, nullptr, 10) : 512000;
  std::lock_guard<std::mutex> lock(deviceLock);  // the display is ours until the file is in
  logger::info("TFT", "Upload mulai: %u byte, %lu baud", static_cast<unsigned>(req->content_len),
               static_cast<unsigned long>(baud));
  if (!nextion->startUpload(req->content_len, baud)) logger::error("TFT", "%s", nextion->error().c_str());

  size_t received;
  if (!readBody(req, received, [](uint8_t *data, size_t length) { nextion->writeUpload(data, length); })) {
    snprintf(uploadNote, sizeof(uploadNote), "layar: koneksi putus setelah %u byte", static_cast<unsigned>(received));
    logger::error("TFT", "Upload putus setelah %u byte", static_cast<unsigned>(received));
    nextion->abortUpload();
    return ESP_FAIL;
  }
  if (!nextion->finishUpload()) {
    logger::error("TFT", "Upload gagal: %s", nextion->error().c_str());
    char why[96];
    snprintf(why, sizeof(why), "Gagal: %s", nextion->error().c_str());
    return text(req, "500 Internal Server Error", why);
  }
  logger::info("TFT", "Layar sudah diupdate");
  text(req, "200 OK", "Layar sudah diupdate");
  view->redraw();
  return ESP_OK;
}

esp_err_t handleFirmware(httpd_req_t *req) {
  if (!mayChange(req)) return ESP_OK;
  *uploadNote = 0;
  const size_t size = req->content_len;
  if (size == 0 || size > otaCapacity()) {
    logger::error("OTA", "Upload ditolak: %u byte", static_cast<unsigned>(size));
    return text(req, "500 Internal Server Error", "Gagal: file kosong atau lebih besar dari partisi OTA");
  }
  logger::info("OTA", "Upload firmware mulai: %u byte", static_cast<unsigned>(size));
  Update.begin(size);

  size_t received;
  if (!readBody(req, received, [](uint8_t *data, size_t length) { Update.write(data, length); })) {
    snprintf(uploadNote, sizeof(uploadNote), "firmware: koneksi putus setelah %u byte", static_cast<unsigned>(received));
    logger::error("OTA", "Upload putus setelah %u byte", static_cast<unsigned>(received));
    Update.abort();
    return ESP_FAIL;
  }
  if (!Update.end() || Update.hasError()) {
    char why[96];
    snprintf(why, sizeof(why), "Gagal: %s", Update.errorString());
    logger::error("OTA", "Upload gagal: %s", why);
    return text(req, "500 Internal Server Error", why);
  }
  logger::info("OTA", "Firmware terpasang, restart");
  text(req, "200 OK", "Firmware terpasang, ESP32 restart");
  delay(500);
  ESP.restart();
  return ESP_OK;
}

esp_err_t handleTeensy(httpd_req_t *req) {
  if (!mayChange(req)) return ESP_OK;
  *uploadNote = 0;
  const size_t size = req->content_len;
  if (size == 0) {
    logger::error("TEENSY", "Upload ditolak: file kosong");
    return text(req, "500 Internal Server Error", "Gagal: file .hex kosong");
  }
  std::lock_guard<std::mutex> lock(deviceLock);
  logger::info("TEENSY", "Upload OTA mulai: %u byte", static_cast<unsigned>(size));
  TeensyOta ota;
  if (!ota.start(nextion->port())) {
    logger::error("TEENSY", "%s", ota.error().c_str());
    return text(req, "500 Internal Server Error", ("Gagal: " + ota.error()).c_str());
  }

  size_t received = 0;
  bool writeOk = true;
  if (!readBody(req, received, [&](uint8_t *data, size_t length) {
        if (writeOk && !ota.write(data, length)) writeOk = false;
      })) {
    snprintf(uploadNote, sizeof(uploadNote), "teensy: koneksi putus setelah %u byte", static_cast<unsigned>(received));
    logger::error("TEENSY", "Upload putus setelah %u byte", static_cast<unsigned>(received));
    ota.abort();
    return ESP_FAIL;
  }
  if (!writeOk || !ota.finish()) {
    logger::error("TEENSY", "Upload gagal: %s", ota.error().c_str());
    return text(req, "500 Internal Server Error", ("Gagal: " + ota.error()).c_str());
  }

  logger::info("TEENSY", "Firmware Teensy terpasang (%u baris HEX)", static_cast<unsigned>(ota.linesSent()));
  text(req, "200 OK", "Firmware Teensy terpasang, rebooting");
  nextion->detect();
  view->redraw();
  return ESP_OK;
}

// Plain HTTP serves nothing and asks for no password: it points at HTTPS.
esp_err_t redirect(httpd_req_t *req) {
  char host[256];
  header(req, "Host", host, sizeof(host));
  const String fallback = (online() ? WiFi.localIP() : WiFi.softAPIP()).toString();
  const std::string to = httputil::httpsLocation(host, fallback.c_str(), req->uri);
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

bool startWeb(Nextion &display, View &screens, txsim::Machine &simulation) {
  nextion = &display;
  view = &screens;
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
  route(server, "/qr", HTTP_GET, handleQr);
  route(server, "/tx", HTTP_POST, handleTxChange);
  route(server, "/tft", HTTP_POST, handleTft);
  route(server, "/teensy", HTTP_POST, handleTeensy);
  route(server, "/firmware", HTTP_POST, handleFirmware);
  startRedirect();
  return true;
}
