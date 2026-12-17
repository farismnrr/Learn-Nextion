#include "telemetry.h"

#include <esp_flash.h>
#include <esp_ota_ops.h>

#include "config.h"

namespace {
uint32_t appSize = 0, sketchSize = 0, nextSize = 0, flashSize = 0;
}

void beginTelemetry() {
  const esp_partition_t *running = esp_ota_get_running_partition();
  const esp_partition_t *next = esp_ota_get_next_update_partition(nullptr);
  appSize = running ? running->size : 0;
  nextSize = next ? next->size : 0;
  sketchSize = ESP.getSketchSize();  // slow: it reads the whole image, so only once
  if (esp_flash_get_physical_size(nullptr, &flashSize) != ESP_OK) flashSize = 0;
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

String deviceJson() {
  String s = "{\"heapFree\":" + String(ESP.getFreeHeap());
  s += ",\"heapTotal\":" + String(ESP.getHeapSize());
  s += ",\"heapMin\":" + String(ESP.getMinFreeHeap());
  // 0 when PSRAM is not enabled in this build.
  s += ",\"psramFree\":" + String(ESP.getFreePsram());
  s += ",\"psramTotal\":" + String(ESP.getPsramSize());
  s += ",\"appSize\":" + String(appSize);
  s += ",\"sketchSize\":" + String(sketchSize);
  s += ",\"otaSize\":" + String(nextSize);
  s += ",\"flashSize\":" + String(flashSize);
  s += ",\"chip\":\"" + String(ESP.getChipModel()) + "\"";
  s += ",\"cpuMHz\":" + String(getCpuFrequencyMhz());
  s += ",\"rssi\":" + (online() ? String(WiFi.RSSI()) : String("null"));
  s += ",\"fs\":null}";  // no filesystem is used
  return s;
}
