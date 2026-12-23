#include "ota_health.h"

#include <esp_ota_ops.h>

#include "logger.h"

// The Arduino core would accept a new image before setup() even runs. This
// (weak in the core) hands that decision to us.
extern "C" bool verifyRollbackLater() { return true; }

bool firmwarePending() {
  esp_ota_img_states_t state;
  return esp_ota_get_state_partition(esp_ota_get_running_partition(), &state) == ESP_OK &&
         state == ESP_OTA_IMG_PENDING_VERIFY;
}

void confirmFirmware() {
  if (!firmwarePending()) return;
  if (esp_ota_mark_app_valid_cancel_rollback() == ESP_OK) logger::info("OTA", "Firmware baru dikonfirmasi");
}
