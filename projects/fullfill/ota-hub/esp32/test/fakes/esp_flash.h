#pragma once
#include <stdint.h>

#include "esp_err.h"

namespace fake {
inline uint32_t flashSize = 16777216;
inline bool flashReadable = true;
}
inline esp_err_t esp_flash_get_physical_size(void *, uint32_t *size) {
  if (!fake::flashReadable) return ESP_FAIL;
  *size = fake::flashSize;
  return ESP_OK;
}
