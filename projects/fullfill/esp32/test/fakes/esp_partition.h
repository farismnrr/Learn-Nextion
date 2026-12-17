#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "esp_err.h"

struct esp_partition_t {
  uint32_t size;
};
enum { ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_SPIFFS };

namespace fake {
inline esp_partition_t dataPartition = {0x180000};
inline bool hasDataPartition = true, partitionReadable = true;
inline long writtenByteAt = -1;  // one byte that is not erased, or -1
}

inline const esp_partition_t *esp_partition_find_first(int, int, const char *) {
  return fake::hasDataPartition ? &fake::dataPartition : nullptr;
}
inline esp_err_t esp_partition_read(const esp_partition_t *, size_t at, void *out, size_t length) {
  if (!fake::partitionReadable) return ESP_FAIL;
  memset(out, 0xFF, length);
  if (fake::writtenByteAt >= static_cast<long>(at) && fake::writtenByteAt < static_cast<long>(at + length))
    static_cast<uint8_t *>(out)[fake::writtenByteAt - at] = 0;
  return ESP_OK;
}
