#pragma once
#include <stddef.h>
#include <stdint.h>

#include <string>

struct UpdateClass {
  std::string written;
  size_t expected = 0;
  bool endsWell = true, failed = false, aborted = false, ended = false;
  bool begin(size_t size) {
    expected = size;
    written.clear();
    aborted = ended = false;
    return true;
  }
  size_t write(uint8_t *data, size_t length) {
    written.append(reinterpret_cast<char *>(data), length);
    return length;
  }
  bool end() { ended = true; return endsWell; }
  void abort() { aborted = true; }
  bool hasError() const { return failed; }
  const char *errorString() const { return "flash said no"; }
};
inline UpdateClass Update;
