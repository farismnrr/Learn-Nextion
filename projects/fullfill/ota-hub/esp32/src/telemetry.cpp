#include "telemetry.h"

#include <LittleFS.h>
#include <esp_flash.h>
#include <esp_ota_ops.h>
#include <esp_partition.h>

#include "config.h"
#include "logger.h"

namespace {
uint32_t appSize = 0, sketchSize = 0, nextSize = 0, flashSize = 0;
uint32_t fsTotal = 0, fsUsed = 0;
bool fsMounted = false;

// Erased flash reads as all ones.
bool blank(const esp_partition_t *partition) {
  static uint32_t block[1024];
  for (size_t at = 0; at < partition->size; at += sizeof(block)) {
    if (esp_partition_read(partition, at, block, sizeof(block)) != ESP_OK) return false;
    for (uint32_t word : block) {
      if (word != 0xFFFFFFFF) return false;
    }
  }
  return true;
}

// The data partition ("spiffs" in the default table) holds a LittleFS. It is only
// formatted when it is empty: whatever else may be in it is left alone.
void mountFilesystem() {
  const esp_partition_t *partition =
      esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_SPIFFS, nullptr);
  if (!partition) return;
  fsTotal = partition->size;
  fsMounted = LittleFS.begin(false);
  if (!fsMounted && blank(partition)) {
    fsMounted = LittleFS.begin(true);
    if (fsMounted) logger::info("SYSTEM", "Filesystem baru dibuat di partisi kosong");
  }
  if (!fsMounted) {
    logger::warn("SYSTEM", "Partisi data tidak dipasang: isinya bukan LittleFS");
    return;
  }
  fsTotal = LittleFS.totalBytes();
  fsUsed = LittleFS.usedBytes();  // nothing writes to it yet, so once is enough
}
}  // namespace

void beginTelemetry() {
  const esp_partition_t *running = esp_ota_get_running_partition();
  const esp_partition_t *next = esp_ota_get_next_update_partition(nullptr);
  appSize = running ? running->size : 0;
  nextSize = next ? next->size : 0;
  sketchSize = ESP.getSketchSize();  // slow: it reads the whole image, so only once
  if (esp_flash_get_physical_size(nullptr, &flashSize) != ESP_OK) flashSize = 0;
  mountFilesystem();
}

size_t otaCapacity() { return nextSize; }

// Tells a crash or a power dip apart from a normal boot.
const char *resetReason() {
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

bool deviceJson(char *out, size_t size) {
  // null: no data partition. "used" null: the partition is there but not mounted.
  char fs[64] = "null";
  if (fsTotal) {
    if (fsMounted) snprintf(fs, sizeof(fs), "{\"total\":%u,\"used\":%u}", (unsigned)fsTotal, (unsigned)fsUsed);
    else snprintf(fs, sizeof(fs), "{\"total\":%u,\"used\":null}", (unsigned)fsTotal);
  }
  char rssi[12] = "null";
  if (online()) snprintf(rssi, sizeof(rssi), "%d", (int)WiFi.RSSI());
  // psram* are 0 when PSRAM is not enabled in this build.
  const int n = snprintf(out, size,
                         "{\"heapFree\":%u,\"heapTotal\":%u,\"heapMin\":%u,\"psramFree\":%u,\"psramTotal\":%u,"
                         "\"appSize\":%u,\"sketchSize\":%u,\"otaSize\":%u,\"flashSize\":%u,\"chip\":\"%s\","
                         "\"cpuMHz\":%u,\"rssi\":%s,\"fs\":%s}",
                         (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getHeapSize(), (unsigned)ESP.getMinFreeHeap(),
                         (unsigned)ESP.getFreePsram(), (unsigned)ESP.getPsramSize(), (unsigned)appSize,
                         (unsigned)sketchSize, (unsigned)nextSize, (unsigned)flashSize, ESP.getChipModel(),
                         (unsigned)getCpuFrequencyMhz(), rssi, fs);
  return n > 0 && (size_t)n < size;
}
