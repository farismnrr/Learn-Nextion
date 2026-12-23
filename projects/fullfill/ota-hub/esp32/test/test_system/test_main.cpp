// The log, the device figures and the rollback bookkeeping.
#include <unity.h>

#include "LittleFS.h"
#include "esp_flash.h"
#include "esp_ota_ops.h"
#include "logs.h"
#include "ota_health.h"
#include "telemetry.h"
#include "WiFi.h"

extern "C" bool verifyRollbackLater();

// The device object as text, from the buffer-based function the firmware uses.
static std::string deviceJson() {
  char out[512];
  TEST_ASSERT_TRUE(::deviceJson(out, sizeof(out)));
  return out;
}

void setUp() {
  LittleFS = LittleFsClass();
  WiFi.connected = true;
  fake::hasDataPartition = fake::partitionReadable = true;
  fake::writtenByteAt = -1;
  fake::hasPartitions = fake::stateKnown = fake::markWorks = true;
  fake::otaState = ESP_OTA_IMG_VALID;
  fake::marked = 0;
  fake::flashReadable = true;
}
void tearDown() {}

void test_the_log_is_numbered_printed_and_readable() {
  const uint32_t from = logger::end();
  fake::clock_ms = 4200;
  logger::info("A", "satu %d", 1);
  logger::warn("B", "dua");
  logger::error("C", "%s", "tiga");
  TEST_ASSERT_EQUAL_STRING("INFO A satu 1\nWARN B dua\nERROR C tiga\n", logsSince(from).c_str());
  TEST_CONTAINS("[WARN] B dua", fake::consoleOut);
  devlog::Entry e;
  TEST_ASSERT_TRUE(logger::next(from, e));
  TEST_ASSERT_EQUAL_UINT32(4200, e.ms);
  TEST_ASSERT_EQUAL_UINT32(1, logger::first());
  TEST_ASSERT_EQUAL_UINT32(from + 3, logger::end());
  TEST_ASSERT_EQUAL_UINT32(logger::bootId(), logger::bootId());
}

// Figures that depend on earlier calls: "no partition" has to be asked first.
void test_figures_without_a_data_partition() {
  fake::hasDataPartition = false;
  beginTelemetry();
  TEST_CONTAINS("\"fs\":null}", deviceJson().c_str());
}

void test_figures_of_a_running_board() {
  ESP.psramSize = 8388608;
  beginTelemetry();
  const std::string json = deviceJson().c_str();
  TEST_CONTAINS("{\"heapFree\":200000,\"heapTotal\":320000,\"heapMin\":150000", json);
  TEST_CONTAINS("\"psramTotal\":8388608", json);
  TEST_CONTAINS("\"appSize\":3342336,\"sketchSize\":1200000,\"otaSize\":3342336,\"flashSize\":16777216", json);
  TEST_CONTAINS("\"chip\":\"ESP32-S3\",\"cpuMHz\":240,\"rssi\":-55", json);
  TEST_CONTAINS("\"fs\":{\"total\":1441792,\"used\":8192}}", json);
  TEST_ASSERT_EQUAL_UINT32(3342336, otaCapacity());
}

void test_figures_that_are_not_available() {
  fake::hasPartitions = false;
  fake::flashReadable = false;
  WiFi.connected = false;
  beginTelemetry();
  const std::string json = deviceJson().c_str();
  TEST_CONTAINS("\"appSize\":0,\"sketchSize\":1200000,\"otaSize\":0,\"flashSize\":0", json);
  TEST_CONTAINS("\"rssi\":null", json);
}

void test_an_empty_partition_gets_a_filesystem() {
  LittleFS.formatted = false;
  const uint32_t from = logger::end();
  beginTelemetry();
  TEST_ASSERT_EQUAL_INT(1, LittleFS.formats);
  TEST_CONTAINS("Filesystem baru dibuat", logsSince(from));
}

void test_a_partition_that_holds_something_is_left_alone() {
  LittleFS.formatted = false;
  fake::writtenByteAt = 0x100000;  // far into the partition
  const uint32_t from = logger::end();
  beginTelemetry();
  TEST_ASSERT_EQUAL_INT(0, LittleFS.formats);
  TEST_CONTAINS("Partisi data tidak dipasang", logsSince(from));
  TEST_CONTAINS("\"fs\":{\"total\":1572864,\"used\":null}", deviceJson().c_str());
}

void test_a_partition_that_cannot_be_read_or_formatted() {
  LittleFS.formatted = false;
  fake::partitionReadable = false;
  beginTelemetry();
  TEST_ASSERT_EQUAL_INT(0, LittleFS.formats);

  fake::partitionReadable = true;
  LittleFS.formatWorks = false;
  beginTelemetry();
  TEST_ASSERT_EQUAL_INT(1, LittleFS.formats);
  TEST_CONTAINS("\"used\":null", deviceJson().c_str());
}

void test_every_reset_reason_has_a_name() {
  const struct {
    esp_reset_reason_t reason;
    const char *name;
  } cases[] = {{ESP_RST_POWERON, "power on"}, {ESP_RST_SW, "software"},     {ESP_RST_PANIC, "crash"},
               {ESP_RST_INT_WDT, "watchdog"}, {ESP_RST_TASK_WDT, "watchdog"}, {ESP_RST_WDT, "watchdog"},
               {ESP_RST_BROWNOUT, "brownout"}, {ESP_RST_UNKNOWN, "other"}};
  for (const auto &c : cases) {
    fake::resetReason = c.reason;
    TEST_ASSERT_EQUAL_STRING(c.name, resetReason());
  }
}

void test_a_new_firmware_is_not_accepted_by_the_core_on_its_own() { TEST_ASSERT_TRUE(verifyRollbackLater()); }

void test_only_a_firmware_on_probation_is_confirmed() {
  TEST_ASSERT_FALSE(firmwarePending());
  confirmFirmware();
  TEST_ASSERT_EQUAL_INT(0, fake::marked);

  fake::otaState = ESP_OTA_IMG_PENDING_VERIFY;
  fake::stateKnown = false;
  TEST_ASSERT_FALSE(firmwarePending());

  fake::stateKnown = true;
  const uint32_t from = logger::end();
  confirmFirmware();
  TEST_ASSERT_EQUAL_INT(1, fake::marked);
  TEST_CONTAINS("Firmware baru dikonfirmasi", logsSince(from));
  TEST_ASSERT_FALSE(firmwarePending());
}

void test_a_confirmation_that_fails_is_not_announced() {
  fake::otaState = ESP_OTA_IMG_PENDING_VERIFY;
  fake::markWorks = false;
  const uint32_t from = logger::end();
  confirmFirmware();
  TEST_LACKS("dikonfirmasi", logsSince(from));
  TEST_ASSERT_TRUE(firmwarePending());
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_the_log_is_numbered_printed_and_readable);
  RUN_TEST(test_figures_without_a_data_partition);
  RUN_TEST(test_figures_of_a_running_board);
  RUN_TEST(test_figures_that_are_not_available);
  RUN_TEST(test_an_empty_partition_gets_a_filesystem);
  RUN_TEST(test_a_partition_that_holds_something_is_left_alone);
  RUN_TEST(test_a_partition_that_cannot_be_read_or_formatted);
  RUN_TEST(test_every_reset_reason_has_a_name);
  RUN_TEST(test_a_new_firmware_is_not_accepted_by_the_core_on_its_own);
  RUN_TEST(test_only_a_firmware_on_probation_is_confirmed);
  RUN_TEST(test_a_confirmation_that_fails_is_not_announced);
  return UNITY_END();
}
