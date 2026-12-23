#pragma once
#include <stddef.h>

struct LittleFsClass {
  bool formatted = true;   // whether there is a filesystem to mount
  bool formatWorks = true;
  int formats = 0;
  size_t total = 1441792, used = 8192;
  bool begin(bool format) {
    if (formatted) return true;
    if (!format) return false;
    formats++;
    return formatted = formatWorks;
  }
  size_t totalBytes() const { return total; }
  size_t usedBytes() const { return used; }
};
inline LittleFsClass LittleFS;
