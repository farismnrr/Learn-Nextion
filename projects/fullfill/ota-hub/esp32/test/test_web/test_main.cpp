// The console's routes, driven as a browser (or ota.sh) would.
#include <unity.h>

#include "FakeDisplay.h"
#include "Update.h"
#include "WiFi.h"
#include "esp_https_server.h"
#include "esp_ota_ops.h"
#include "esp_tls.h"
#include "logs.h"
#include "telemetry.h"
#include "view.h"
#include "web.h"

// Built on first use, after main.cpp's own display, so fake::uart is this one's.
static Nextion &display() {
  static Nextion instance;
  return instance;
}
static View &screens() {
  static View instance(display());
  return instance;
}
static txsim::Machine &simulation() {
  static txsim::Machine instance(nullptr);
  return instance;
}
static FakeDisplay panel;

static const char *LOGIN = "Basic YWRtaW46dGVzdC1vbmx5LXBhc3M=";  // admin:test-only-pass

static fake::Exchange signedIn() {
  fake::Exchange x;
  x.headers["Authorization"] = LOGIN;
  return x;
}
static fake::Exchange fromConsole(std::deque<fake::Step> body = {}) {
  fake::Exchange x = signedIn();
  x.headers["X-FullFill"] = "1";
  x.body = body;
  return x;
}
static fake::Exchange get(const std::string &target, fake::Exchange x = signedIn()) {
  return fake::request(fake::https, HTTP_GET, target, x);
}
static fake::Exchange post(const std::string &target, fake::Exchange x, long length = -1) {
  return fake::request(fake::https, HTTP_POST, target, x, length);
}
static fake::Step bytes(const std::string &data) { return {data, 0, 0}; }
static fake::Step silence(int error, uint32_t wait) { return {"", error, wait}; }

static std::string file(size_t size) {
  std::string data(size, ' ');
  for (size_t i = 0; i < size; i++) data[i] = static_cast<char>(i * 11 % 251);
  return data;
}

void setUp() {
  panel = FakeDisplay();
  panel.attach();
  fake::uart->rx.clear();
  display().detect();
  WiFi.connected = true;
  Update = UpdateClass();
  fake::restarts = 0;
}
void tearDown() {}

void test_nothing_is_served_without_the_password() {
  const char *routes[] = {"/", "/status", "/logs", "/tx", "/qr"};
  for (const char *route : routes) {
    const fake::Exchange x = get(route, {});
    TEST_ASSERT_EQUAL_STRING("401 Unauthorized", x.status.c_str());
    TEST_ASSERT_EQUAL_STRING("Basic realm=\"FullFill\"", x.responseHeaders.at("WWW-Authenticate").c_str());
  }
  fake::Exchange wrong;
  wrong.headers["Authorization"] = "Basic YWRtaW46bm9wZQ==";
  TEST_ASSERT_EQUAL_STRING("401 Unauthorized", get("/", wrong).status.c_str());
  wrong.headers["Authorization"] = std::string(300, 'A');  // longer than the buffer
  TEST_ASSERT_EQUAL_STRING("401 Unauthorized", get("/", wrong).status.c_str());
}

void test_the_first_login_keeps_a_new_firmware() {
  fake::otaState = ESP_OTA_IMG_PENDING_VERIFY;
  fake::marked = 0;
  get("/status", {});
  TEST_ASSERT_EQUAL_INT(0, fake::marked);
  get("/status");
  get("/status");
  TEST_ASSERT_EQUAL_INT(1, fake::marked);
}

void test_the_page_is_sent_gzipped_once_and_then_cached() {
  const fake::Exchange first = get("/");
  TEST_ASSERT_EQUAL_STRING("200 OK", first.status.c_str());
  TEST_ASSERT_EQUAL_STRING("gzip", first.responseHeaders.at("Content-Encoding").c_str());
  TEST_ASSERT_EQUAL_HEX8(0x1f, static_cast<uint8_t>(first.response[0]));
  TEST_ASSERT_EQUAL_HEX8(0x8b, static_cast<uint8_t>(first.response[1]));

  fake::Exchange again = signedIn();
  again.headers["If-None-Match"] = first.responseHeaders.at("ETag");
  const fake::Exchange second = get("/", again);
  TEST_ASSERT_EQUAL_STRING("304 Not Modified", second.status.c_str());
  TEST_ASSERT_EQUAL_UINT32(0, second.response.size());
}

void test_status_reports_the_board() {
  fake::clock_ms = 65000;
  const fake::Exchange x = get("/status");
  TEST_ASSERT_EQUAL_STRING("application/json", x.type.c_str());
  TEST_CONTAINS("\"model\":\"NX8048P050_011R\",\"baud\":9600", x.response);
  TEST_CONTAINS("\"online\":true,\"ssid\":\"Lab WiFi\",\"ip\":\"192.168.137.106\",\"uptime\":65", x.response);
  TEST_CONTAINS("\"device\":{\"heapFree\":", x.response);
}

void test_status_without_a_network_or_display() {
  WiFi.connected = false;
  panel.present = false;
  display().detect();
  const fake::Exchange x = get("/status");
  TEST_CONTAINS("\"model\":\"\"", x.response);
  TEST_CONTAINS("\"online\":false,\"ssid\":\"\",\"ip\":\"192.168.4.1\"", x.response);
}

void test_the_log_is_handed_out_a_page_at_a_time() {
  const uint32_t from = logger::end();
  for (int i = 0; i < 50; i++) logger::info("T", "baris %d", i);
  fake::Exchange x = get("/logs?since=" + std::to_string(from));
  TEST_CONTAINS("\"next\":" + std::to_string(from + 40) + ",\"lost\":0", x.response);
  TEST_CONTAINS("\"INFO\",\"T\",\"baris 39\"", x.response);
  TEST_LACKS("baris 40", x.response);
  x = get("/logs?since=" + std::to_string(from + 40));
  TEST_CONTAINS("\"next\":" + std::to_string(from + 50), x.response);
  x = get("/logs?since=" + std::to_string(from + 50));
  TEST_CONTAINS("\"lines\":[]}", x.response);
}

void test_lines_that_scrolled_away_are_counted() {
  for (int i = 0; i < 200; i++) logger::info("T", "isi");
  fake::Exchange x = get("/logs?since=1");
  TEST_CONTAINS("\"lost\":" + std::to_string(logger::first() - 1), x.response);
  x = get("/logs");  // no query: from the oldest line, nothing counted as lost
  TEST_CONTAINS("\"lost\":0,\"lines\":[[" + std::to_string(logger::first()), x.response);
  x = get("/logs?other=1");
  TEST_CONTAINS("\"lost\":0", x.response);
}

void test_the_worst_log_line_still_fits_in_one_piece() {
  const uint32_t from = logger::end();
  logger::info("T", "%s", std::string(300, '"').c_str());   // every character needs an escape
  const fake::Exchange x = get("/logs?since=" + std::to_string(from));
  TEST_CONTAINS("\"lines\":[[", x.response);
  TEST_ASSERT_EQUAL_CHAR('}', x.response.back());
  TEST_ASSERT_EQUAL_CHAR(']', x.response[x.response.size() - 2]);
  TEST_CONTAINS("\\\"\\\"\\\"\"]]}", x.response);   // the line is cut, but closed
}

void test_a_change_needs_the_password_and_the_console_header() {
  TEST_ASSERT_EQUAL_STRING("401 Unauthorized", post("/tx?cmd=start", {}).status.c_str());
  TEST_ASSERT_EQUAL_STRING("401 Unauthorized", post("/tx?channel=panas", {}).status.c_str());
  const uint32_t from = logger::end();
  const fake::Exchange x = post("/tx?channel=panas", signedIn());
  TEST_ASSERT_EQUAL_STRING("403 Forbidden", x.status.c_str());
  TEST_CONTAINS("ditolak", logsSince(from));

  fake::uart->tx.clear();
  TEST_ASSERT_EQUAL_STRING("403 Forbidden", post("/tft", signedIn()).status.c_str());
  TEST_ASSERT_EQUAL_STRING("403 Forbidden", post("/firmware", signedIn()).status.c_str());
  TEST_ASSERT_EQUAL_STRING("403 Forbidden", post("/tx?cmd=start", signedIn()).status.c_str());
  TEST_ASSERT_EQUAL(txsim::State::Home, simulation().state());
  TEST_ASSERT_EQUAL_STRING("", fake::uart->tx.c_str());
  TEST_ASSERT_EQUAL_UINT32(0, Update.expected);
}

void test_the_simulated_transaction_is_shown_and_driven() {
  fake::Exchange x = get("/tx");
  TEST_ASSERT_EQUAL_STRING("application/json", x.type.c_str());
  TEST_CONTAINS("\"sim\":true,\"state\":0,\"key\":\"home\"", x.response);
  TEST_CONTAINS("\"body\":\"Dispenser siap digunakan\"", x.response);   // the words of the Nextion's ready screen
  TEST_CONTAINS("\"target\":500", x.response);                            // one size of tumbler
  TEST_LACKS("\"title\"", x.response);

  x = post("/tx?channel=dingin", fromConsole());
  TEST_CONTAINS("\"channel\":\"dingin\"", x.response);
  TEST_ASSERT_EQUAL_STRING("409 Conflict", post("/tx?channel=suam", fromConsole()).status.c_str());
  TEST_ASSERT_EQUAL_STRING("409 Conflict", post("/tx", fromConsole()).status.c_str());
  TEST_ASSERT_EQUAL_STRING("409 Conflict", post("/tx?cmd=pause", fromConsole()).status.c_str());

  x = post("/tx?cmd=start", fromConsole());
  TEST_CONTAINS("\"key\":\"payment\"", x.response);
  TEST_CONTAINS("\"body2\":\"Dingin, 500 ml\"", x.response);
  TEST_ASSERT_EQUAL_STRING("409 Conflict", post("/tx?target=300", fromConsole()).status.c_str());   // the size is not a choice any more
  TEST_ASSERT_EQUAL_STRING("409 Conflict", post("/tx?channel=panas", fromConsole()).status.c_str());  // not while it runs
  TEST_CONTAINS("\"key\":\"payment\"", get("/tx").response);
  x = post("/tx?cmd=cancel", fromConsole());
  TEST_CONTAINS("\"key\":\"reset\"", x.response);
  simulation().tick(fake::clock_ms + 3000);  // and the board is ready again
  TEST_ASSERT_EQUAL(txsim::State::Home, simulation().state());
}

struct WebPayer : txsim::Payer {
  uint16_t serial = 0;
  Phase phase() override { return Phase::Waiting; }
  void begin() override {}
  int secondsLeft() override { return 90; }
  int amount() override { return 2000; }
  uint16_t qrSerial() override { return serial; }
  bool qr(qr::Code &out) override { return serial && qr::encode("hello", 5, out); }
  std::string qrUrl() override { return "https://pay.example/qr/ff-1.png"; }
  void cancel() override {}
  void claim() override {}
  Claim claimState() override { return Claim::None; }
  void finish(bool) override {}
  const char *failure() override { return ""; }
};

void test_the_payment_qr_is_handed_out_as_rows() {
  TEST_CONTAINS("{\"id\":0,\"url\":\"\",\"rows\":[]}", get("/qr").response);  // nothing to pay yet
  WebPayer payer;
  simulation().attach(&payer);
  TEST_CONTAINS("{\"id\":0,\"url\":\"\",\"rows\":[]}", get("/qr").response);  // a server, but no order yet
  payer.serial = 9;
  const fake::Exchange x = get("/qr");
  TEST_ASSERT_EQUAL_STRING("application/json", x.type.c_str());
  TEST_CONTAINS("{\"id\":9,\"url\":\"https://pay.example/qr/ff-1.png\",\"rows\":[\"1111111", x.response);  // the top left finder pattern
  qr::Code code;
  TEST_ASSERT_TRUE(qr::encode("hello", 5, code));
  size_t commas = 0, at = x.response.find("\"rows\"");
  while ((at = x.response.find("\",\"", at)) != std::string::npos) commas++, at++;
  TEST_ASSERT_EQUAL((size_t)code.size() - 1, commas);
  TEST_CONTAINS("]}", x.response);
  simulation().attach(nullptr);
  TEST_CONTAINS("\"qrid\":0", get("/tx").response);
}

void test_a_display_file_reaches_the_display() {
  const std::string data = file(9000);
  const fake::Exchange x = post("/tft?baud=115200", fromConsole({
      bytes(data.substr(0, 3000)),
      silence(HTTPD_SOCK_ERR_TIMEOUT, 10000),  // a slow link is not a lost one
      silence(ESP_TLS_ERR_SSL_WANT_READ, 10000),
      silence(ESP_TLS_ERR_SSL_TIMEOUT, 5000),
      bytes(data.substr(3000)),
  }));
  TEST_ASSERT_EQUAL_STRING("Layar sudah diupdate", x.response.c_str());
  TEST_CONTAINS("whmi-wris 9000,115200,1", panel.log);
  TEST_ASSERT_TRUE(panel.received == data);
  panel.log.clear();
  screens().sync(simulation().snapshot());   // the next pass of the loop
  TEST_CONTAINS("page 0", panel.log);        // back to the ready screen afterwards
}

void test_the_upload_speed_has_a_default() {
  post("/tft", fromConsole({bytes(file(100))}));
  TEST_CONTAINS("whmi-wris 100,512000,1", panel.log);
}

void test_a_display_that_cannot_take_the_file() {
  panel.present = false;
  const fake::Exchange x = post("/tft", fromConsole({bytes(file(5000))}));
  TEST_ASSERT_EQUAL_STRING("500 Internal Server Error", x.status.c_str());
  TEST_CONTAINS("Gagal: display not responding", x.response);
  TEST_ASSERT_EQUAL_UINT32(0, x.body.size());  // the file was still read off the socket
}

void test_an_empty_display_file() {
  TEST_CONTAINS("empty file", post("/tft", fromConsole()).response);
}

static void expectAbort(std::deque<fake::Step> body) {
  const uint32_t from = logger::end();
  panel = FakeDisplay();
  panel.attach();
  const fake::Exchange x = post("/tft", fromConsole(body), 9000);
  TEST_ASSERT_EQUAL_INT(ESP_FAIL, x.result);  // the server drops the connection
  TEST_ASSERT_FALSE(x.answered);
  TEST_CONTAINS("Upload putus setelah 1000 byte", logsSince(from));
  TEST_ASSERT_FALSE(display().connected());
  TEST_CONTAINS("layar: koneksi putus setelah 1000 byte", get("/status").response);
}

void test_a_cut_off_display_upload_is_reported() {
  const std::string part = file(1000);
  expectAbort({bytes(part)});  // closed by the client
  expectAbort({bytes(part), silence(HTTPD_SOCK_ERR_TIMEOUT, 10000), silence(HTTPD_SOCK_ERR_TIMEOUT, 10000),
               silence(HTTPD_SOCK_ERR_TIMEOUT, 10000)});  // 30 s without a byte
  expectAbort({bytes(part), silence(-1, 0)});  // the socket broke
}

void test_new_firmware_is_written_and_the_board_restarts() {
  const std::string image = file(70000);
  const fake::Exchange x = post("/firmware", fromConsole({bytes(image.substr(0, 1)), bytes(image.substr(1))}));
  TEST_ASSERT_EQUAL_STRING("Firmware terpasang, ESP32 restart", x.response.c_str());
  TEST_ASSERT_EQUAL_UINT32(70000, Update.expected);
  TEST_ASSERT_TRUE(Update.written == image);
  TEST_ASSERT_EQUAL_INT(1, fake::restarts);
  TEST_CONTAINS("\"lastUpload\":\"\"", get("/status").response);
}

void test_firmware_that_cannot_fit_is_turned_away() {
  TEST_CONTAINS("lebih besar", post("/firmware", fromConsole(), 0x330001).response);
  TEST_CONTAINS("file kosong", post("/firmware", fromConsole()).response);
  TEST_ASSERT_EQUAL_UINT32(0, Update.expected);
  TEST_ASSERT_EQUAL_INT(0, fake::restarts);
}

void test_a_cut_off_firmware_upload_is_thrown_away() {
  const fake::Exchange x = post("/firmware", fromConsole({bytes(file(500))}), 2000);
  TEST_ASSERT_EQUAL_INT(ESP_FAIL, x.result);
  TEST_ASSERT_TRUE(Update.aborted);
  TEST_ASSERT_EQUAL_INT(0, fake::restarts);
  TEST_CONTAINS("firmware: koneksi putus setelah 500 byte", get("/status").response);
}

void test_firmware_the_flash_rejects_does_not_restart_the_board() {
  Update.endsWell = false;
  fake::Exchange x = post("/firmware", fromConsole({bytes(file(500))}));
  TEST_ASSERT_EQUAL_STRING("Gagal: flash said no", x.response.c_str());
  Update.endsWell = true;
  Update.failed = true;
  x = post("/firmware", fromConsole({bytes(file(500))}));
  TEST_ASSERT_EQUAL_STRING("500 Internal Server Error", x.status.c_str());
  TEST_ASSERT_EQUAL_INT(0, fake::restarts);
}

void test_plain_http_only_points_to_https() {
  fake::Exchange x;
  x.headers["Host"] = "fullfill.local";
  const httpd_method_t methods[] = {HTTP_GET, HTTP_HEAD, HTTP_POST};
  for (httpd_method_t method : methods) {
    const fake::Exchange r = fake::request(fake::http, method, "/status", x);
    TEST_ASSERT_EQUAL_STRING("307 Temporary Redirect", r.status.c_str());
    TEST_ASSERT_EQUAL_STRING("https://fullfill.local/status", r.responseHeaders.at("Location").c_str());
    TEST_ASSERT_EQUAL_UINT32(0, r.response.size());
  }
  TEST_ASSERT_EQUAL_STRING("https://192.168.137.106/",
                           fake::request(fake::http, HTTP_GET, "/", {}).responseHeaders.at("Location").c_str());
  WiFi.connected = false;
  TEST_ASSERT_EQUAL_STRING("https://192.168.4.1/",
                           fake::request(fake::http, HTTP_GET, "/", {}).responseHeaders.at("Location").c_str());
}

void test_the_server_is_https_with_the_full_chain() {
  TEST_ASSERT_TRUE(fake::https.secure);
  TEST_ASSERT_EQUAL_UINT32(2, count(fake::https.certificate, "BEGIN CERTIFICATE"));
  TEST_CONTAINS("PRIVATE KEY", fake::https.key);
  TEST_ASSERT_EQUAL_CHAR('\0', fake::https.certificate.back());  // mbedTLS wants the terminator counted
  TEST_ASSERT_EQUAL_CHAR('\0', fake::https.key.back());
  TEST_ASSERT_EQUAL_INT(3, fake::https.config.max_open_sockets);
  TEST_ASSERT_TRUE(fake::https.config.max_req_hdr_len >= 2048);
  TEST_ASSERT_FALSE(fake::http.secure);
}

void test_a_server_that_does_not_start_is_reported() {
  fake::httpStarts = false;
  const uint32_t from = logger::end();
  TEST_ASSERT_TRUE(startWeb(display(), screens(), simulation()));  // HTTPS is what counts
  TEST_CONTAINS("Redirect HTTP tidak jalan", logsSince(from));
  fake::httpsStarts = false;
  TEST_ASSERT_FALSE(startWeb(display(), screens(), simulation()));
  fake::httpStarts = fake::httpsStarts = true;
}

int main() {
  beginTelemetry();  // the OTA partition's size
  startWeb(display(), screens(), simulation());
  UNITY_BEGIN();
  RUN_TEST(test_nothing_is_served_without_the_password);
  RUN_TEST(test_the_first_login_keeps_a_new_firmware);
  RUN_TEST(test_the_page_is_sent_gzipped_once_and_then_cached);
  RUN_TEST(test_status_reports_the_board);
  RUN_TEST(test_status_without_a_network_or_display);
  RUN_TEST(test_the_log_is_handed_out_a_page_at_a_time);
  RUN_TEST(test_lines_that_scrolled_away_are_counted);
  RUN_TEST(test_the_worst_log_line_still_fits_in_one_piece);
  RUN_TEST(test_a_change_needs_the_password_and_the_console_header);
  RUN_TEST(test_the_simulated_transaction_is_shown_and_driven);
  RUN_TEST(test_the_payment_qr_is_handed_out_as_rows);
  RUN_TEST(test_a_display_file_reaches_the_display);
  RUN_TEST(test_the_upload_speed_has_a_default);
  RUN_TEST(test_a_display_that_cannot_take_the_file);
  RUN_TEST(test_an_empty_display_file);
  RUN_TEST(test_a_cut_off_display_upload_is_reported);
  RUN_TEST(test_new_firmware_is_written_and_the_board_restarts);
  RUN_TEST(test_firmware_that_cannot_fit_is_turned_away);
  RUN_TEST(test_a_cut_off_firmware_upload_is_thrown_away);
  RUN_TEST(test_firmware_the_flash_rejects_does_not_restart_the_board);
  RUN_TEST(test_plain_http_only_points_to_https);
  RUN_TEST(test_the_server_is_https_with_the_full_chain);
  RUN_TEST(test_a_server_that_does_not_start_is_reported);
  return UNITY_END();
}
