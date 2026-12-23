#pragma once
#include "esp_partition.h"

enum esp_ota_img_states_t { ESP_OTA_IMG_NEW, ESP_OTA_IMG_PENDING_VERIFY, ESP_OTA_IMG_VALID };

namespace fake {
inline esp_partition_t appPartition = {0x330000}, nextPartition = {0x330000};
inline bool hasPartitions = true, stateKnown = true, markWorks = true;
inline esp_ota_img_states_t otaState = ESP_OTA_IMG_VALID;
inline int marked = 0;
}

inline const esp_partition_t *esp_ota_get_running_partition() {
  return fake::hasPartitions ? &fake::appPartition : nullptr;
}
inline const esp_partition_t *esp_ota_get_next_update_partition(const esp_partition_t *) {
  return fake::hasPartitions ? &fake::nextPartition : nullptr;
}
inline esp_err_t esp_ota_get_state_partition(const esp_partition_t *, esp_ota_img_states_t *state) {
  if (!fake::stateKnown) return ESP_FAIL;
  *state = fake::otaState;
  return ESP_OK;
}
inline esp_err_t esp_ota_mark_app_valid_cancel_rollback() {
  fake::marked++;
  if (!fake::markWorks) return ESP_FAIL;
  fake::otaState = ESP_OTA_IMG_VALID;
  return ESP_OK;
}
