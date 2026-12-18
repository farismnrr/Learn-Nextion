// The whole firmware: setup() and loop() from src/main.cpp.
#include <unity.h>

#include "ESPmDNS.h"
#include "FakeDisplay.h"
#include "WiFi.h"
#include "esp_https_server.h"
#include "esp_ota_ops.h"
#include "logs.h"
#include "secrets.h"

void setup();
void loop();

static FakeDisplay panel;
static uint32_t mark;

static void boot(const char *ssid, bool joins) {
  fake::wifiSsid = ssid;
  WiFi = WiFiClass();
  WiFi.joins = joins;
  mark = logger::end();
  setup();
}
static void loopAfter(uint32_t ms) {
  fake::clock_ms += ms;
  loop();
}
static std::string logs() { return logsSince(mark); }

void setUp() {
  panel = FakeDisplay();
  panel.attach();
  fake::uart->rx.clear();
  fake::uart->tx.clear();
  fake::restarts = 0;
  fake::httpsStarts = true;
  fake::otaState = ESP_OTA_IMG_VALID;
  fake::consoleOut.clear();
}
void tearDown() {}

void test_without_a_network_name_the_board_is_its_own_hotspot() {
  boot("", false);
  TEST_ASSERT_EQUAL_INT(WIFI_AP_STA, WiFi.currentMode);
  TEST_ASSERT_EQUAL_INT(0, WiFi.begins);
  TEST_ASSERT_EQUAL_STRING("FullFill-S3", WiFi.hotspot.c_str());
  TEST_ASSERT_EQUAL_STRING("fullfill", MDNS.name.c_str());
  TEST_ASSERT_EQUAL_INT(443, MDNS.port);
  TEST_ASSERT_EQUAL_STRING("WIB-7", fake::timeZone.c_str());
  TEST_ASSERT_TRUE(fake::https.running);
  TEST_CONTAINS("SYSTEM ESP32 boot ", logs());
  TEST_CONTAINS("NEXTION Serial aktif: NX8048P050_011R, 9600 baud", logs());
  TEST_CONTAINS("Mode hotspot FullFill-S3, IP 192.168.4.1", logs());
  TEST_CONTAINS("page 0", panel.log);
}

void test_it_joins_the_network_it_was_given() {
  boot("Lab WiFi", true);
  TEST_ASSERT_EQUAL_INT(WIFI_STA, WiFi.currentMode);
  TEST_ASSERT_FALSE(WiFi.sleep);
  TEST_ASSERT_EQUAL_STRING("", WiFi.hotspot.c_str());

  mark = logger::end();
  WiFi.emit(ARDUINO_EVENT_WIFI_STA_DISCONNECTED);  // before any connection: not news
  WiFi.emit(ARDUINO_EVENT_WIFI_STA_GOT_IP);
  WiFi.emit(ARDUINO_EVENT_OTHER);
  WiFi.emit(ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
  WiFi.emit(ARDUINO_EVENT_WIFI_STA_DISCONNECTED);  // the retries are not news
  TEST_CONTAINS("Terhubung ke Lab WiFi, IP 192.168.137.106", logs());
  TEST_ASSERT_EQUAL_UINT32(1, count(logs(), "Koneksi Wi-Fi terputus"));
}

// The simulated transaction moves with the loop and says what it does, at each level.
void test_the_simulated_transaction_runs_in_the_loop_and_is_logged() {
  boot("", false);
  fake::Exchange console;
  console.headers["Authorization"] = "Basic YWRtaW46dGVzdC1vbmx5LXBhc3M=";  // admin:test-only-pass
  console.headers["X-FullFill"] = "1";
  auto press = [&](const char *target) { fake::request(fake::https, HTTP_POST, target, console); };

  press("/tx?cmd=start");
  TEST_CONTAINS("TX Otorisasi transaksi · Pindai QR untuk membayar", logs());
  loopAfter(7000);  // the customer pays
  TEST_CONTAINS("INFO TX Otorisasi transaksi · Pembayaran berhasil", logs());
  press("/tx?cmd=fault");
  TEST_CONTAINS("ERROR TX Otorisasi transaksi · Terjadi gangguan pada dispenser", logs());
  press("/tx?cmd=end");
  loopAfter(3000);
  press("/tx?cmd=start");
  press("/tx?cmd=expire");
  TEST_CONTAINS("WARN TX Otorisasi transaksi · Pembayaran kedaluwarsa", logs());
}

void test_a_network_that_stays_away_falls_back_to_the_hotspot() {
  const uint32_t start = fake::clock_ms;
  boot("Lab WiFi", false);
  TEST_ASSERT_TRUE(fake::clock_ms - start >= 15000);
  TEST_ASSERT_EQUAL_STRING("FullFill-S3", WiFi.hotspot.c_str());
}

void test_it_keeps_trying_to_join_while_no_one_uses_the_hotspot() {
  boot("Lab WiFi", false);
  const int before = WiFi.begins;
  loopAfter(31000);
  TEST_ASSERT_EQUAL_INT(before + 1, WiFi.begins);
  loopAfter(1000);
  TEST_ASSERT_EQUAL_INT(before + 1, WiFi.begins);
  WiFi.stations = 1;
  loopAfter(31000);
  TEST_ASSERT_EQUAL_INT(before + 1, WiFi.begins);
  WiFi.stations = 0;
  fake::wifiSsid = "";
  loopAfter(31000);
  TEST_ASSERT_EQUAL_INT(before + 1, WiFi.begins);
}

void test_buttons_on_the_display_are_logged() {
  boot("", false);
  mark = logger::end();
  fake::uart->receive("1\n");
  loopAfter(10);
  fake::uart->receive("0\n");
  loopAfter(10);
  fake::uart->receive("L\n");
  loopAfter(10);
  TEST_CONTAINS("Tombol Ya ditekan", logs());
  TEST_CONTAINS("Tombol Tidak ditekan", logs());
  TEST_CONTAINS("Tema layar diganti", logs());
}

void test_a_missing_display_is_reported_once_and_found_later() {
  panel.present = false;
  boot("", false);
  TEST_CONTAINS("Layar tidak menjawab", logs());
  mark = logger::end();
  loopAfter(6000);
  loopAfter(6000);
  TEST_ASSERT_EQUAL_UINT32(1, count(logs(), "Layar tidak menjawab"));
  TEST_CONTAINS("[status] layar=- net=ap 192.168.4.1", fake::consoleOut);

  panel.present = true;
  mark = logger::end();
  panel.log.clear();
  loopAfter(6000);
  TEST_CONTAINS("Serial aktif", logs());
  TEST_CONTAINS("page ", panel.log);  // the screen is drawn again
  WiFi.connected = true;
  fake::consoleOut.clear();
  loopAfter(4000);
  TEST_CONTAINS("[status] layar=NX8048P050_011R@9600 net=192.168.137.106", fake::consoleOut);
}

void test_a_console_that_cannot_start_rolls_a_new_firmware_back() {
  fake::httpsStarts = false;
  fake::otaState = ESP_OTA_IMG_PENDING_VERIFY;
  boot("", false);
  TEST_CONTAINS("Server HTTPS gagal jalan", logs());
  TEST_ASSERT_EQUAL_INT(1, fake::restarts);
}

void test_a_console_that_cannot_start_does_not_loop_an_old_firmware() {
  fake::httpsStarts = false;
  boot("", false);
  TEST_ASSERT_EQUAL_INT(0, fake::restarts);
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_without_a_network_name_the_board_is_its_own_hotspot);
  RUN_TEST(test_it_joins_the_network_it_was_given);
  RUN_TEST(test_the_simulated_transaction_runs_in_the_loop_and_is_logged);
  RUN_TEST(test_a_network_that_stays_away_falls_back_to_the_hotspot);
  RUN_TEST(test_it_keeps_trying_to_join_while_no_one_uses_the_hotspot);
  RUN_TEST(test_buttons_on_the_display_are_logged);
  RUN_TEST(test_a_missing_display_is_reported_once_and_found_later);
  RUN_TEST(test_a_console_that_cannot_start_rolls_a_new_firmware_back);
  RUN_TEST(test_a_console_that_cannot_start_does_not_loop_an_old_firmware);
  return UNITY_END();
}
