#include "logger.h"

#include <Arduino.h>
#include <stdarg.h>

namespace logger {
namespace {

devlog::Ring ring;
portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;  // WiFi events run on another task

void write(devlog::Level level, const char *source, const char *format, va_list args) {
  char message[sizeof(devlog::Entry::message) + 8];
  vsnprintf(message, sizeof(message), format, args);
  const uint32_t now = millis();
  portENTER_CRITICAL(&lock);
  ring.add(now, level, source, message);
  portEXIT_CRITICAL(&lock);
  Serial.printf("[%s] %s %s\n", devlog::levelName(level), source, message);
}

}  // namespace

#define LOG_FUNCTION(name, level)                           \
  void name(const char *source, const char *format, ...) { \
    va_list args;                                           \
    va_start(args, format);                                 \
    write(level, source, format, args);                     \
    va_end(args);                                           \
  }

LOG_FUNCTION(info, devlog::Level::Info)
LOG_FUNCTION(warn, devlog::Level::Warn)
LOG_FUNCTION(error, devlog::Level::Error)

bool next(uint32_t from, devlog::Entry &out) {
  portENTER_CRITICAL(&lock);
  const bool found = ring.next(from, out);
  portEXIT_CRITICAL(&lock);
  return found;
}

uint32_t first() {
  portENTER_CRITICAL(&lock);
  const uint32_t n = ring.first();
  portEXIT_CRITICAL(&lock);
  return n;
}

uint32_t end() {
  portENTER_CRITICAL(&lock);
  const uint32_t n = ring.end();
  portEXIT_CRITICAL(&lock);
  return n;
}

uint32_t bootId() {
  static const uint32_t id = esp_random();
  return id;
}

}  // namespace logger
