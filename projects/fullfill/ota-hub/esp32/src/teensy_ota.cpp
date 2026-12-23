#include "teensy_ota.h"

namespace {
constexpr uint8_t BRIDGE_MAGIC[4] = {0xAA, 0x55, 0xFE, 0xED};
}

bool TeensyOta::start(HardwareSerial &port) {
  port_ = &port;
  line_ = "";
  error_ = "";
  lines_ = 0;
  active_ = false;
  eofAcked_ = false;

  while (port_->available()) port_->read();

  uint8_t pkt[5] = {BRIDGE_MAGIC[0], BRIDGE_MAGIC[1], BRIDGE_MAGIC[2], BRIDGE_MAGIC[3], 0x03};
  port_->write(pkt, sizeof(pkt));
  port_->flush();

  String reply;
  const uint32_t start = millis();
  while (millis() - start < 3000) {
    while (port_->available()) {
      const char c = static_cast<char>(port_->read());
      if (c == '\n') {
        reply.trim();
        if (reply == "OK:TEENSY_OTA") {
          active_ = true;
          return true;
        }
        if (reply.startsWith("ERR:")) {
          error_ = "Teensy menolak OTA: " + reply;
          return false;
        }
        reply = "";
      } else if (c != '\r') {
        reply += c;
      }
    }
    delay(1);
  }
  error_ = "Teensy tidak merespons perintah OTA (cek koneksi Serial2)";
  return false;
}

bool TeensyOta::sendLine(const String &line) {
  if (!active_ || !port_) return false;
  if (line.length() == 0) return true;
  if (line[0] != ':') {
    error_ = "Format bukan Intel HEX (.hex)";
    active_ = false;
    return false;
  }

  port_->print(line);
  port_->print('\n');
  port_->flush();

  const uint32_t start = millis();
  while (millis() - start < 5000) {
    if (port_->available()) {
      const int b = port_->read();
      if (b == 0x06) {
        lines_++;
        return true;
      }
      if (b == 0x04) {
        lines_++;
        eofAcked_ = true;
        return true;
      }
      if (b == 0x15) {
        error_ = "Teensy NAK di baris " + String(lines_ + 1);
        active_ = false;
        return false;
      }
    } else {
      delay(1);
    }
  }
  error_ = "Timeout ACK dari Teensy di baris " + String(lines_ + 1);
  active_ = false;
  return false;
}

bool TeensyOta::write(const uint8_t *data, size_t len) {
  if (!active_) return false;
  for (size_t i = 0; i < len; i++) {
    const char c = static_cast<char>(data[i]);
    if (c == '\r') continue;
    if (c == '\n') {
      line_.trim();
      if (line_.length() > 0) {
        const String current = line_;
        line_ = "";
        if (!sendLine(current)) return false;
      }
    } else {
      line_ += c;
      if (line_.length() > 600) {
        error_ = "Baris HEX terlalu panjang";
        active_ = false;
        return false;
      }
    }
  }
  return true;
}

bool TeensyOta::finish() {
  if (!active_) return false;
  line_.trim();
  if (line_.length() > 0) {
    const String current = line_;
    line_ = "";
    if (!sendLine(current)) return false;
  }
  active_ = false;
  if (!eofAcked_) {
    error_ = "File .hex tidak lengkap (tidak ada record EOF)";
    return false;
  }
  delay(1500);  // wait for Teensy flash_move() + REBOOT
  return true;
}

void TeensyOta::abort() {
  active_ = false;
  line_ = "";
  if (error_.length() == 0) error_ = "Upload Teensy terputus";
}
