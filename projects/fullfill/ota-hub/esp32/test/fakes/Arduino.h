// Stand-in for the Arduino core, for tests on the computer. Time only moves when
// the code under test waits, so nothing here sleeps.
#pragma once
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <algorithm>
#include <deque>
#include <functional>
#include <string>

#define PROGMEM
#define SERIAL_8N1 0
using std::min;

namespace fake {
inline uint32_t clock_ms = 0;
inline time_t epoch = 0;  // wall clock; 0 means NTP has not answered
inline bool localTimeWorks = true;
inline std::string timeZone;
inline std::string consoleOut;  // what went to the USB serial
inline int restarts = 0;
inline uint32_t cpuMHz = 240;
}  // namespace fake

inline uint32_t millis() { return fake::clock_ms; }
inline void delay(uint32_t ms) { fake::clock_ms += ms; }

inline time_t fakeTime(time_t *) { return fake::epoch; }
#define time(pointer) fakeTime(pointer)

inline void configTzTime(const char *zone, const char *) { fake::timeZone = zone; }
inline bool getLocalTime(struct tm *out, uint32_t = 5000) {
  if (!fake::localTimeWorks) return false;
  gmtime_r(&fake::epoch, out);
  return true;
}

class String {
public:
  String() = default;
  String(const char *s) : s_(s ? s : "") {}
  String(const std::string &s) : s_(s) {}
  explicit String(int v) : s_(std::to_string(v)) {}
  explicit String(unsigned v) : s_(std::to_string(v)) {}
  explicit String(long v) : s_(std::to_string(v)) {}
  explicit String(unsigned long v) : s_(std::to_string(v)) {}

  const char *c_str() const { return s_.c_str(); }
  unsigned length() const { return s_.size(); }
  void reserve(unsigned n) { s_.reserve(n); }
  char operator[](unsigned i) const { return i < s_.size() ? s_[i] : 0; }
  int indexOf(char c, int from = 0) const { return at(s_.find(c, from < 0 ? 0 : from)); }
  int indexOf(const char *text, int from = 0) const { return at(s_.find(text, from < 0 ? 0 : from)); }
  String substring(int from, int to) const { return String(s_.substr(from, to - from)); }
  bool endsWith(const char *tail) const {
    const size_t n = strlen(tail);
    return s_.size() >= n && s_.compare(s_.size() - n, n, tail) == 0;
  }
  long toInt() const { return atol(s_.c_str()); }

  String &operator+=(const String &other) { s_ += other.s_; return *this; }
  String &operator+=(const char *other) { s_ += other; return *this; }
  String &operator+=(char c) { s_ += c; return *this; }

  bool operator==(const String &other) const { return s_ == other.s_; }
  bool operator==(const char *other) const { return s_ == other; }

  friend String operator+(String a, const String &b) { return a += b; }
  friend String operator+(String a, const char *b) { return a += b; }
  friend String operator+(const char *a, const String &b) { return String(a) += b; }
  friend String operator+(String a, int v) { return a += String(v); }
  friend String operator+(String a, long v) { return a += String(v); }

private:
  static int at(size_t i) { return i == std::string::npos ? -1 : static_cast<int>(i); }
  std::string s_;
};

// A UART. Tests read what was written in `tx`, queue bytes in `rx`, and may
// answer each write through `onWrite`.
class HardwareSerial {
public:
  explicit HardwareSerial(int);
  std::deque<uint8_t> rx;
  std::string tx;
  uint32_t baud = 0;
  std::function<void(const std::string &)> onWrite;

  void setRxBufferSize(size_t) {}
  void begin(uint32_t rate, int, int, int) { baud = rate; }
  void updateBaudRate(uint32_t rate) { baud = rate; }
  void flush() {}
  int available() const { return rx.size(); }
  int read() {
    if (rx.empty()) return -1;
    const uint8_t b = rx.front();
    rx.pop_front();
    return b;
  }
  size_t write(const uint8_t *data, size_t length) {
    const std::string bytes(reinterpret_cast<const char *>(data), length);
    tx += bytes;
    if (onWrite) onWrite(bytes);
    return length;
  }
  size_t print(const char *text) { return write(reinterpret_cast<const uint8_t *>(text), strlen(text)); }
  size_t print(const String &text) { return print(text.c_str()); }
  size_t printf(const char *format, ...) {
    char buffer[128];
    va_list args;
    va_start(args, format);
    vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
    return print(buffer);
  }
  void receive(const std::string &bytes) { rx.insert(rx.end(), bytes.begin(), bytes.end()); }
};

namespace fake {
inline HardwareSerial *uart = nullptr;  // the display's port
}
inline HardwareSerial::HardwareSerial(int) { fake::uart = this; }

struct UsbSerial {
  void begin(uint32_t) {}
  void setTxTimeoutMs(uint32_t) {}
  void println(const String &line) { fake::consoleOut += std::string(line.c_str()) + "\n"; }
  void printf(const char *format, ...) {
    char buffer[256];
    va_list args;
    va_start(args, format);
    vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
    fake::consoleOut += buffer;
  }
};
inline UsbSerial Serial;

struct EspClass {
  uint32_t freeHeap = 200000, heapSize = 320000, minFreeHeap = 150000;
  uint32_t freePsram = 0, psramSize = 0, sketchSize = 1200000;
  const char *chip = "ESP32-S3";
  uint32_t getFreeHeap() const { return freeHeap; }
  uint32_t getHeapSize() const { return heapSize; }
  uint32_t getMinFreeHeap() const { return minFreeHeap; }
  uint32_t getFreePsram() const { return freePsram; }
  uint32_t getPsramSize() const { return psramSize; }
  uint32_t getSketchSize() const { return sketchSize; }
  const char *getChipModel() const { return chip; }
  void restart() { fake::restarts++; }
};
inline EspClass ESP;

inline uint32_t esp_random() { return 0x1234abcd; }
inline uint32_t getCpuFrequencyMhz() { return fake::cpuMHz; }

enum esp_reset_reason_t {
  ESP_RST_UNKNOWN, ESP_RST_POWERON, ESP_RST_SW, ESP_RST_PANIC,
  ESP_RST_INT_WDT, ESP_RST_TASK_WDT, ESP_RST_WDT, ESP_RST_BROWNOUT,
};
namespace fake {
inline esp_reset_reason_t resetReason = ESP_RST_POWERON;
}
inline esp_reset_reason_t esp_reset_reason() { return fake::resetReason; }

typedef int portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED 0
#define portENTER_CRITICAL(mux) (void)(mux)
#define portEXIT_CRITICAL(mux) (void)(mux)
