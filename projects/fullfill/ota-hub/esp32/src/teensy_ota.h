#pragma once
#include <Arduino.h>

class TeensyOta {
public:
  bool start(HardwareSerial &port);
  bool write(const uint8_t *data, size_t len);
  bool finish();
  void abort();
  const String &error() const { return error_; }
  size_t linesSent() const { return lines_; }

private:
  bool sendLine(const String &line);

  HardwareSerial *port_ = nullptr;
  String line_;
  String error_;
  size_t lines_ = 0;
  bool active_ = false;
  bool eofAcked_ = false;
};
